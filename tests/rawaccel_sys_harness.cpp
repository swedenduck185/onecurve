// SPDX-License-Identifier: GPL-2.0-or-later
//
// Runs the REAL Windows driver code (rawaccel.sys 1.7.1, the signed binary)
// on Linux and compares it, packet by packet and bit by bit, with OneCurve's
// Linux kernel arithmetic (oc_process) and with a straight port of the Raw
// Accel C++ source.
//
// The PE image is mapped at its preferred base; the two WDF calls and the
// class-service callback that RawaccelCallback makes are replaced with stubs,
// everything else (all floating point) is the driver's own machine code.
//
//   g++ -O2 -fshort-wchar -std=c++20 -I../core -I../third_party/rawaccel-common \
//       rawaccel_sys_harness.cpp ../core/oc_core.c ../core/oc_soft.c -o harness
//   ./harness /path/to/rawaccel.sys [cases] [packets-per-case] [profile.ocb]
#include <sys/mman.h>
#include <xmmintrin.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <vector>
#include <string>
#include <fstream>

#include "oc_rawaccel.hpp"

static_assert(sizeof(wchar_t) == 2, "build with -fshort-wchar to match the Windows layout");

#define MSABI __attribute__((ms_abi))

// ---- driver structures (driver/driver.h, MOUSE_INPUT_DATA) ---------------
struct CONNECT_DATA { void* ClassDeviceObject; void* ClassService; };
struct mod_raw { void* cb_x; void* cb_y; double output_dpi_adjustment_factor; };
struct DEVICE_EXTENSION {
    bool enable;
    bool keep_time;
    bool set_extra_info;
    double input_dpi_normalization_factor;
    long long counter;
    ra::time_clamp clamp;
    mod_raw mod;                       // ra::modifier (private members)
    vec2d carry;
    CONNECT_DATA UpperConnectData;
    ra::modifier_settings mod_settings;
    ra::speed_processor speed_processor;
    wchar_t dev_id[ra::MAX_DEV_ID_LEN];
};
static_assert(sizeof(ra::modifier) == sizeof(mod_raw));
// offsets read off the driver's machine code
static_assert(offsetof(DEVICE_EXTENSION, input_dpi_normalization_factor) == 0x8);
static_assert(offsetof(DEVICE_EXTENSION, clamp) == 0x18);
static_assert(offsetof(DEVICE_EXTENSION, mod) == 0x28);
static_assert(offsetof(DEVICE_EXTENSION, carry) == 0x40);
static_assert(offsetof(DEVICE_EXTENSION, UpperConnectData) == 0x50);
static_assert(offsetof(DEVICE_EXTENSION, mod_settings) == 0x60);
static_assert(offsetof(DEVICE_EXTENSION, speed_processor) == 0x14a0);
static_assert(offsetof(DEVICE_EXTENSION, mod_settings.prof.output_dpi) == 0x13b8);
static_assert(offsetof(DEVICE_EXTENSION, mod_settings.data.rot_direction) == 0x1400);

struct MOUSE_INPUT_DATA {
    uint16_t UnitId, Flags;
    uint32_t Buttons, RawButtons;
    int32_t LastX, LastY;
    uint32_t ExtraInformation;
};
static_assert(sizeof(MOUSE_INPUT_DATA) == 0x18 && offsetof(MOUSE_INPUT_DATA, LastX) == 0xc);

// ---- driver image -----------------------------------------------------------
static const uint64_t IMAGE_BASE = 0x140000000ULL;
static const uint32_t RVA_CALLBACK = 0x1a40;     // RawaccelCallback
static const uint32_t RVA_CB_NOACCEL = 0x1680;   // callback_template<accel_noaccel>
static const uint32_t RVA_CB_LOOKUP = 0x1690;    // callback_template<lookup>
static const uint32_t RVA_WDF_FUNCTIONS = 0xab48;
static const uint32_t RVA_WDF_GLOBALS = 0xab50;

static uint8_t* img;
static DEVICE_EXTENSION* g_dev;
static void* fake_wdf_table[512];
static uint64_t g_counter;

MSABI static void* stub_get_wdf_handle(void*, void* devobj) { return devobj; }
MSABI static void* stub_get_context(void*, void*, void*) { return g_dev; }
MSABI static void stub_class_service(void*, MOUSE_INPUT_DATA* s, MOUSE_INPUT_DATA* e, unsigned long* consumed) { *consumed = (unsigned long)(e - s); }
MSABI static long long stub_qpc(long long* freq) { if (freq) *freq = 10000000; return (long long)(g_counter += 10000); }
MSABI static void stub_trap() { fprintf(stderr, "driver called an unexpected import\n"); abort(); }

static void load_image(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 0x400) { fprintf(stderr, "cannot read %s\n", path); exit(2); }
    uint32_t pe = *(uint32_t*)&d[0x3c];
    uint16_t nsec = *(uint16_t*)&d[pe + 6], optsz = *(uint16_t*)&d[pe + 20];
    uint8_t* opt = &d[pe + 24];
    uint32_t size_image = *(uint32_t*)(opt + 56), size_headers = *(uint32_t*)(opt + 60);
    uint64_t base = *(uint64_t*)(opt + 24);
    if (base != IMAGE_BASE) { fprintf(stderr, "unexpected image base\n"); exit(2); }
    img = (uint8_t*)mmap((void*)IMAGE_BASE, size_image, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (img != (uint8_t*)IMAGE_BASE) { perror("mmap"); exit(2); }
    memcpy(img, d.data(), size_headers);
    for (int i = 0; i < nsec; i++) {
        uint8_t* s = &d[pe + 24 + optsz + 40 * i];
        uint32_t vsz = *(uint32_t*)(s + 8), va = *(uint32_t*)(s + 12), rsz = *(uint32_t*)(s + 16), raw = *(uint32_t*)(s + 20);
        memcpy(img + va, d.data() + raw, rsz < vsz ? rsz : vsz);
    }
    // imports: point everything at a trap, except the performance counter
    uint32_t imp_rva = *(uint32_t*)(opt + 112 + 8);
    for (uint8_t* desc = img + imp_rva; *(uint32_t*)(desc + 12); desc += 20) {
        uint32_t oft = *(uint32_t*)desc, ft = *(uint32_t*)(desc + 16);
        uint64_t* names = (uint64_t*)(img + (oft ? oft : ft));
        uint64_t* iat = (uint64_t*)(img + ft);
        for (int k = 0; names[k]; k++) {
            const char* nm = (names[k] >> 63) ? "" : (const char*)(img + (uint32_t)names[k] + 2);
            iat[k] = !strcmp(nm, "KeQueryPerformanceCounter") ? (uint64_t)&stub_qpc : (uint64_t)&stub_trap;
        }
    }
    for (auto& p : fake_wdf_table) p = (void*)&stub_trap;
    fake_wdf_table[0xf0 / 8] = (void*)&stub_get_wdf_handle;     // WdfWdmDeviceGetWdfDeviceHandle
    fake_wdf_table[0x650 / 8] = (void*)&stub_get_context;       // WdfObjectGetTypedContextWorker
    *(void***)(img + RVA_WDF_FUNCTIONS) = fake_wdf_table;
    *(void**)(img + RVA_WDF_GLOBALS) = (void*)0x1234;
}

typedef void (MSABI* ra_callback_t)(void*, MOUSE_INPUT_DATA*, MOUSE_INPUT_DATA*, unsigned long*);

static void* cb_for(ra::accel_mode m)
{
    if (m == ra::accel_mode::lookup) return img + RVA_CB_LOOKUP;
    if (m == ra::accel_mode::noaccel) return img + RVA_CB_NOACCEL;
    fprintf(stderr, "unsupported accel mode\n");
    exit(2);
}

// DeviceSetup as read from the driver (RVA 0x17f0 and the modifier ctor).
static void setup_device(DEVICE_EXTENSION* d, const ra::device_config& cfg, const ra::modifier_settings& ms)
{
    memset((void*)d, 0, sizeof(*d));
    d->enable = !cfg.disable;
    d->set_extra_info = cfg.set_extra_info;
    volatile double thousand = 1000.0, milli = 0.001;
    d->input_dpi_normalization_factor = cfg.dpi > 0 ? thousand / cfg.dpi : 1.0;
    d->keep_time = !(cfg.poll_time_lock && cfg.polling_rate > 0);
    double interval = thousand / cfg.polling_rate;
    d->clamp = { interval, interval };
    d->mod_settings = ms;
    d->mod.cb_x = cb_for(ms.prof.accel_x.mode);
    d->mod.cb_y = cb_for(ms.prof.accel_y.mode);
    d->mod.output_dpi_adjustment_factor = ms.prof.output_dpi * milli;
    d->speed_processor.init(ms.prof.speed_processor_args);
    d->UpperConnectData = { (void*)0x5678, (void*)&stub_class_service };
}

// ---- random configs -----------------------------------------------------
static uint64_t rs[2] = { 0x1234567890abcdefULL, 0xfedcba0987654321ULL };
static uint64_t rnd() {
    uint64_t s1 = rs[0]; const uint64_t s0 = rs[1]; rs[0] = s0; s1 ^= s1 << 23;
    rs[1] = s1 ^ s0 ^ (s1 >> 17) ^ (s0 >> 26); return rs[1] + s0;
}
static double urand(double lo, double hi) { return lo + (hi - lo) * (double)(rnd() >> 11) / 9007199254740992.0; }
static bool chance(int pct) { return (int)(rnd() % 100) < pct; }

static void random_lut(oc_accel_cfg& a)
{
    memset(&a, 0, sizeof(a));
    if (chance(12)) { a.mode = OC_MODE_NOACCEL; return; }
    a.mode = OC_MODE_LUT;
    a.velocity = chance(30);
    int n = chance(20) ? 2 + (int)(rnd() % 6) : 2 + (int)(rnd() % 256);
    double scale = chance(50) ? urand(0.5, 3) : urand(0.01, 400);
    float x = chance(40) ? 0.0f : (float)urand(0, scale);
    for (int i = 0; i < n; i++) {
        float y = a.velocity ? (float)(x * urand(0.1, 3) + urand(0, 2)) : (float)urand(0.05, 5);
        memcpy(&a.data[2 * i], &x, 4);
        memcpy(&a.data[2 * i + 1], &y, 4);
        float step = (float)(chance(10) ? urand(1e-3, 1e-2) * scale : urand(0.01, 1.5) * scale);
        float nx = x + step;
        if (!(nx > x)) nx = nextafterf(x, 1e30f);
        x = nx;
    }
    a.length = 2 * n;
}

static void random_config(oc_config& c)
{
    oc_default_config(&c);
    static const int rates[] = { 125, 250, 500, 1000, 1000, 1000, 2000, 4000, 8000 };
    c.polling_rate = chance(85) ? rates[rnd() % 9] : 125 + (int)(rnd() % 7876);
    c.dpi = chance(70) ? 0 : 100 + (int)(rnd() % 32000);
    c.dist_mode = (oc_u32)(rnd() % 3);
    if (!chance(40)) c.output_dpi = oc_u(chance(50) ? urand(100, 5000) : (double)(100 * (1 + rnd() % 50)));
    if (chance(35)) c.yx_ratio = oc_u(urand(0.25, 4));
    if (chance(25)) c.lr_ratio = oc_u(urand(0.25, 4));
    if (chance(25)) c.ud_ratio = oc_u(urand(0.25, 4));
    if (chance(35)) {
        c.rotation_deg = oc_u(chance(50) ? urand(-180, 180) : (double)((int)(rnd() % 721) - 360));
        oc_direction(c.rotation_deg, &c.rot_x, &c.rot_y);
    }
    if (chance(25)) {
        double a = urand(0, 50), b = urand(0, 200);
        c.speed_min = oc_u(a < b ? a : b);
        c.speed_max = oc_u(a < b ? b : a);
    }
    if (chance(30)) { c.domain_x = oc_u(urand(0.2, 5)); c.domain_y = oc_u(urand(0.2, 5)); }
    if (chance(30)) {
        double r = urand(0, 2);
        c.range_x = oc_u(r);
        c.range_y = oc_u(c.dist_mode == OC_DIST_SEPARATE && chance(50) ? urand(0, 2) : r);
    }
    random_lut(c.x);
    random_lut(c.y);
    if (c.dist_mode != OC_DIST_SEPARATE) c.y = c.x;
    oc_canonicalize(&c);
}

static int32_t random_count()
{
    uint64_t r = rnd() % 1000;
    if (r < 5) return 0;
    if (r < 700) return (int32_t)(rnd() % 61) - 30;
    if (r < 950) return (int32_t)(rnd() % 255) - 127;
    if (r < 995) return (int32_t)(rnd() % 4001) - 2000;
    if (r < 998) return (int32_t)(rnd() % 65535) - 32767;
    return (int32_t)rnd();   // anything, including INT_MIN
}

// ---- straight source port (what a non-/fp:fast build of the C++ would do) --
struct source_model {
    ra::modifier mod;
    ra::speed_processor sp;
    ra::modifier_settings ms;
    double dpi_factor, time;
    vec2d carry{};
    void init(const ra::device_config& cfg, const ra::modifier_settings& m) {
        ms = m; mod = ra::modifier(ms); sp.init(ms.prof.speed_processor_args);
        dpi_factor = cfg.dpi > 0 ? 1000.0 / cfg.dpi : 1;
        time = 1000.0 / cfg.polling_rate;
    }
    void packet(int32_t& x, int32_t& y) {
        if (!x && !y) return;
        vec2d in = { (double)x, (double)y };
        mod.modify(in, sp, ms, dpi_factor, time);
        double cx = in.x + carry.x, cy = in.y + carry.y;
        int32_t ox = (int32_t)cx, oy = (int32_t)cy;
        double rx = cx - ox, ry = cy - oy;
        if (fabs(rx) < 1 && fabs(ry) < 1) { carry = { rx, ry }; x = ox; y = oy; }
    }
};

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s rawaccel.sys [cases] [packets] [config.ocb]\n", argv[0]); return 2; }
    long cases = argc > 2 ? atol(argv[2]) : 2000;
    long npk = argc > 3 ? atol(argv[3]) : 2000;
    const char* fixed = argc > 4 ? argv[4] : nullptr;
    _mm_setcsr(0x1F80);
    load_image(argv[1]);
    auto callback = (ra_callback_t)(img + RVA_CALLBACK);

    static DEVICE_EXTENSION dev;
    g_dev = &dev;
    long long packets = 0, core_mismatch = 0, source_mismatch = 0, carry_mismatch = 0, rejected = 0;
    long bad_cases = 0;

    for (long ci = 0; ci < cases; ci++) {
        oc_config c;
        if (fixed) {
            std::ifstream f(fixed, std::ios::binary);
            f.read((char*)&c, sizeof(c));
            if (!f) { fprintf(stderr, "cannot read %s\n", fixed); return 2; }
        } else {
            random_config(c);
        }
        if (const char* e = oc_validate(&c)) { fprintf(stderr, "generator made an invalid config: %s\n", e); return 2; }

        ra::device_config dcfg;
        static ra::modifier_settings ms;
        oc_to_rawaccel(c, dcfg, ms);
        setup_device(&dev, dcfg, ms);

        oc_params prm;
        oc_prepare(&c, &prm);
        oc_state st{};
        static source_model src;
        src.init(dcfg, ms);

        long case_bad = 0;
        long done = 0;
        while (done < npk) {
            int batch = 1 + (int)(rnd() % 4);
            MOUSE_INPUT_DATA pk[4]{};
            int32_t in_x[4], in_y[4];
            for (int i = 0; i < batch; i++) {
                in_x[i] = random_count();
                in_y[i] = chance(20) ? 0 : random_count();
                pk[i].LastX = in_x[i];
                pk[i].LastY = in_y[i];
            }
            unsigned long consumed = 0;
            callback((void*)0x9999, pk, pk + batch, &consumed);
            for (int i = 0; i < batch; i++) {
                int32_t x = in_x[i], y = in_y[i];
                if (!oc_process(&prm, &st, &x, &y) && (in_x[i] || in_y[i])) rejected++;
                int32_t sx = in_x[i], sy = in_y[i];
                src.packet(sx, sy);
                if (x != pk[i].LastX || y != pk[i].LastY) {
                    if (core_mismatch < 10)
                        fprintf(stderr, "case %ld: in (%d,%d) driver (%d,%d) onecurve (%d,%d)\n",
                                ci, in_x[i], in_y[i], pk[i].LastX, pk[i].LastY, x, y);
                    core_mismatch++; case_bad++;
                }
                if (sx != pk[i].LastX || sy != pk[i].LastY) source_mismatch++;
                packets++;
            }
            if (oc_u(dev.carry.x) != st.carry_x || oc_u(dev.carry.y) != st.carry_y) {
                if (carry_mismatch < 10) fprintf(stderr, "case %ld: carry differs\n", ci);
                carry_mismatch++; case_bad++;
            }
            done += batch;
        }
        if (case_bad) bad_cases++;
    }
    printf("rawaccel.sys vs OneCurve: %ld configs, %lld packets\n", cases, packets);
    printf("  OneCurve kernel arithmetic: %lld output mismatches, %lld carry mismatches (%lld packets passed through by both)\n",
           core_mismatch, carry_mismatch, rejected);
    printf("  plain port of the Raw Accel C++ source: %lld mismatches (%.4f%%)\n", source_mismatch,
           packets ? 100.0 * source_mismatch / packets : 0.0);
    return (core_mismatch || carry_mismatch) ? 1 : 0;
}
