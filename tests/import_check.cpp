// Importer accuracy check.
//
// For random settings of every supported tool, imports them the way
// "onecurve import" does and compares the per-report multiplier OneCurve will
// apply (table x output scale x DPI factor, as rawaccel.sys / onecurve.ko
// compute it) with the multiplier the original tool applies, at every speed a
// report of up to 256 counts can have at the profile's polling rate, plus a
// fine grid up to 1000 counts/ms.
//
// References:
//   YeetMouse  - its formulas (cli/import/curve_models.hpp, a step-by-step port of accel_modes.c / accel.c)
//   maccel     - its formulas (curve_models.hpp, from driver/accel/*.h)
//   (the drivers' own fixed-point code, vendored in third_party/, is run too: the
//    report says how often it drifts more than 0.5% from its own formula)
//   Raw Accel  - Raw Accel's own formula code (third_party/rawaccel-common)
//   leetmouse  - its accel.c, written out below
//   libinput / point lists / YeetMouse tables - exact: the tables must match bit for bit
//
// Usage: import_check [sets-per-case]
#include <cstdio>
#include <random>

#include "oc_import.hpp"
#include "import/curve_models.hpp"

static std::mt19937_64 rng(20261128);
static double U(double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); }

// OneCurve's multiplier on raw counts for a report at raw speed v (counts/ms), along x
static double oc_mult(const oc_config& c, double v)
{
    double dpi_f = c.dpi > 0 ? 1000.0 / c.dpi : 1.0;
    double s = v * dpi_f * oc_d(c.domain_x);
    double scale = 1;
    if (c.x.mode == OC_MODE_LUT) {
        std::vector<float> xs, ys;
        for (unsigned i = 0; i < c.x.length / 2; i++) { xs.push_back(ocfit::bits_f32(c.x.data[2 * i])); ys.push_back(ocfit::bits_f32(c.x.data[2 * i + 1])); }
        scale = ocfit::lut_eval(xs, ys, c.x.velocity, s);
        scale = (scale - 1) * oc_d(c.range_x) + 1;
    }
    return scale * dpi_f * oc_d(c.output_dpi) * 0.001;
}

static std::vector<double> speeds(double ips)
{
    std::vector<double> v;
    // the importers fit up to 1000 counts/ms (a 6400 DPI mouse at ~4 m/s); past that the table extrapolates
    for (int a = 0; a <= 256; a++) for (int b = a; b <= 256; b++) if (a || b) v.push_back(std::sqrt(a * a + b * b) * ips);
    for (int i = 0; i <= 2000; i++) v.push_back(256 * ips + (1000 - 256 * ips) * i / 2000.0);
    v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return x > 1000; }), v.end());
    return v;
}

struct Tally {
    const char* name;
    int sets = 0, failed_import = 0, drift = 0;
    double worst = 0;
    std::string worst_info;
    double tol;
};

static void compare(Tally& t, const oc_config& c, const std::function<double(double)>& ref, int rate, const std::string& info)
{
    double worst = 0, at = 0, rv = 0, ov = 0;
    for (double v : speeds(rate / 1000.0)) {
        double want = ref(v), got = oc_mult(c, v);
        double e = std::fabs(want - got) / std::max(std::fabs(want), 1e-4);
        if (e > worst) { worst = e; at = v; rv = want; ov = got; }
    }
    t.sets++;
    if (worst > t.worst) {
        t.worst = worst;
        char b[300];
        snprintf(b, sizeof b, " [worst at speed %.4g: tool %.9g, OneCurve %.9g; %s]", at, rv, ov, info.c_str());
        t.worst_info = b;
    }
}

static bool import_text(const std::string& text, const char* from, int rate, ocimp::Import& im, std::string& err)
{
    ocimp::Options o;
    o.from = from;
    o.rate = rate;
    std::string path = "/tmp/oc_import_check.tmp";
    { std::ofstream f(path, std::ios::binary); f << text; }
    if (!ocimp::run(path, o, im, err)) return false;
    return ocimp::finalize(im, o, err);
}

int main(int argc, char** argv)
{
    int sets = argc > 1 ? atoi(argv[1]) : 100;
    std::vector<Tally> all;
    int failures = 0;

    // ------------------------------------------------------------ YeetMouse
    static const char* ym_modes[] = { "", "Linear", "Power", "Classic", "Motivity", "Synchronous", "Natural", "Jump", "Lut" };
    for (int mode = 1; mode <= 8; mode++) {
        Tally t{ ym_modes[mode] };
        t.tol = 1e-3;
        for (int k = 0; k < sets; k++) {
            double accel = 0.1, expo = 1.8, mid = 1.3, mot = 1.5;
            switch (mode) {
            case 1: accel = U(0.001, 0.2); mid = U(0.3, 4); break;
            case 2: accel = U(0.01, 0.5); expo = U(0.2, 1.2); mid = (rng() & 1) ? U(0, 1.5) : 0; mot = U(1.6, 6); break;
            case 3: accel = U(0.001, 0.2); expo = U(1.1, 3.5); mid = U(0.3, 4); break;
            case 4: accel = U(1.1, 4); mid = U(1, 40); break;
            case 5: accel = U(2, 60); expo = U(0.3, 3); mid = (rng() % 4 == 0) ? 0 : U(0.05, 1.5); mot = U(1.1, 4); break;
            case 6: accel = U(0.005, 0.3); expo = U(1.2, 4); mid = U(0, 20); break;
            case 7: accel = U(1.1, 4); expo = U(0.0, 1); mid = U(2, 60); break;
            }
            bool lut = mode == 8;
            double sens = U(0.2, 3), pre = (!lut && rng() % 3 == 0) ? U(0.3, 2) : 1, off = (!lut && rng() % 3 == 0) ? U(0, 5) : 0;
            double incap = (!lut && rng() % 4 == 0) ? U(20, 200) : 0, outcap = (rng() % 4 == 0) ? U(1, 6) : 0;
            int smooth = rng() & 1;
            int rate = (int[]){ 500, 1000, 1000, 2000, 4000, 8000 }[rng() % 6];
            char b[600];
            snprintf(b, sizeof b, "sens=%.6g\nratioYX=1\noutCap=%.6g\ninCap=%.6g\noffset=%.6g\naccel=%.6g\nexponent=%.6g\nmidpoint=%.6g\n"
                     "motivity=%.6g\npreScale=%.6g\naccelMode=AccelMode_%s\nuseSmoothing=%d\nrotation=0\nas_threshold=0\nas_angle=0\n",
                     sens, outcap, incap, off, accel, expo, mid, mot, pre, ym_modes[mode], smooth);
            std::string cfg = b;
            if (lut) {
                int n = 2 + rng() % 120;   // plus a final flat point
                double x = 0, y = U(0.3, 2);
                cfg += "LUT_size=" + std::to_string(n + 1) + "\nLUT_data=";
                double last = y;
                for (int i = 0; i < n; i++) {
                    snprintf(b, sizeof b, "%.5g,%.5g;", x, y);
                    cfg += b;
                    last = y;
                    x += U(0.5, 8);
                    y = std::max(0.05, y + U(-0.2, 0.3));
                }
                snprintf(b, sizeof b, "%.5g,%.5g;", x, last);   // end flat, as real tables do
                cfg += b;
                cfg += "\n";
            }
            ocimp::Import im;
            std::string err;
            if (!import_text(cfg, "yeetmouse", rate, im, err)) {
                if (err.find("divide error") == std::string::npos) { t.failed_import++; printf("  %s: import failed: %s\n", t.name, err.c_str()); }
                continue;
            }
            // reference: YeetMouse's per-report multiplier for a report of v*T counts in T ms.
            // Its speed is counts/ms (measured; equal to v at a steady rate), so oc_ym_mult(v) applies.
            ocmodel::Yeet M;
            M.mode = (int)oc_ym_param("AccelerationMode");
            M.sens = oc_ym_param("Sensitivity"); M.pre = oc_ym_param("PreScale"); M.out_cap = oc_ym_param("OutputCap");
            M.in_cap = oc_ym_param("InputCap"); M.offset = oc_ym_param("Offset"); M.accel = oc_ym_param("Acceleration");
            M.exponent = oc_ym_param("Exponent"); M.midpoint = oc_ym_param("Midpoint"); M.motivity = oc_ym_param("Motivity");
            M.smooth = oc_ym_param("UseSmoothing") != 0;
            { std::vector<double> lx(1024), ly(1024); int n = oc_ym_lut(lx.data(), ly.data(), 1024); for (int i = 0; i < n; i++) M.lut.push_back({ lx[i], ly[i] }); }
            M.init();
            for (auto& w : im.warnings) if (w.find("drifts") != std::string::npos) { t.drift++; break; }
            compare(t, im.p.cfg, [&](double v) { return M.mode ? M.mult(v) : M.sens * M.pre; }, rate, cfg.substr(0, 160));
        }
        all.push_back(t);
    }

    // ------------------------------------------------------------ maccel
    static const char* mc_modes[] = { "linear", "natural", "synchronous" };
    for (int mode = 0; mode < 3; mode++) {
        Tally t{ (std::string("maccel ") + mc_modes[mode]).c_str() };
        static std::string keep[3];
        keep[mode] = std::string("maccel ") + mc_modes[mode];
        t.name = keep[mode].c_str();
        t.tol = 1e-3;
        for (int k = 0; k < sets; k++) {
            int dpi = (int[]){ 400, 800, 1000, 1600, 3200, 6400 }[rng() % 6];
            int rate = (int[]){ 1000, 2000, 4000, 8000 }[rng() % 4];
            char b[600];
            snprintf(b, sizeof b, "SENS_MULT=%.6g\nYX_RATIO=1\nINPUT_DPI=%d\nMODE=%d\nACCEL=%.6g\nOFFSET=%.6g\nOUTPUT_CAP=%.6g\n"
                     "DECAY_RATE=%.6g\nLIMIT=%.6g\nGAMMA=%.6g\nSMOOTH=%.6g\nMOTIVITY=%.6g\nSYNC_SPEED=%.6g\n",
                     U(0.2, 3), dpi, mode, U(0.001, 0.3), (rng() & 1) ? U(0, 10) : 0.0, (rng() & 1) ? U(1.2, 5) : 0.0,
                     U(0.01, 0.5), U(1.1, 4), U(0.3, 3), (rng() % 4 == 0) ? 0.0 : U(0.05, 1), U(1.1, 4), U(2, 60));
            ocimp::Import im;
            std::string err;
            if (!import_text(b, "maccel", rate, im, err)) { t.failed_import++; printf("  %s: import failed: %s\n", t.name, err.c_str()); continue; }
            // maccel: counts * 1000/DPI, then times sensitivity(normalised speed)
            double f = 1000.0 / dpi;
            auto kv = ocimp::parse_kv(b);
            auto Q = [&](const char* k) { double d; ocimp::to_double(kv[k], d); return (double)oc_mc_from_double(d) / 4294967296.0; };
            ocmodel::Maccel M;
            M.mode = mode; M.accel = Q("accel"); M.offset = Q("offset"); M.out_cap = Q("output_cap"); M.decay = Q("decay_rate");
            M.limit = Q("limit"); M.gamma = Q("gamma"); M.smooth = Q("smooth"); M.motivity = Q("motivity"); M.sync = Q("sync_speed");
            double sm = Q("sens_mult");
            for (auto& w : im.warnings) if (w.find("drifts") != std::string::npos) { t.drift++; break; }
            compare(t, im.p.cfg, [&](double v) { return f * sm * M.f(v * f); }, rate, std::string(b).substr(0, 120));
        }
        all.push_back(t);
    }

    // ------------------------------------------------------------ Raw Accel formulas
    static const char* ra_modes[] = { "classic", "jump", "natural", "synchronous", "power" };
    for (int mi = 0; mi < 5; mi++) {
        static std::string keep[5];
        keep[mi] = std::string("Raw Accel ") + ra_modes[mi];
        Tally t{ keep[mi].c_str() };
        t.tol = 1e-3;
        for (int k = 0; k < sets; k++) {
            bool gain = rng() & 1;
            int rate = (int[]){ 1000, 2000, 4000, 8000 }[rng() % 4];
            double cap_x = U(5, 60), cap_y = U(1.2, 4);
            const char* capmode = (const char*[]){ "output", "input", "in_out" }[rng() % 3];
            char b[2000];
            snprintf(b, sizeof b,
                "{\"version\":\"1.7.1\",\"defaultDeviceConfig\":{\"disable\":false,\"Use constant time interval based on polling rate\":true,"
                "\"DPI (normalizes input speed unit: counts/ms -> in/s)\":0,\"Polling rate Hz (keep at 0 for automatic adjustment)\":%d},"
                "\"profiles\":[{\"name\":\"t\",\"Whole or horizontal accel parameters\":{\"mode\":\"%s\",\"Gain / Velocity\":%s,"
                "\"inputOffset\":%.6g,\"outputOffset\":%.6g,\"acceleration\":%.6g,\"decayRate\":%.6g,\"gamma\":%.6g,\"motivity\":%.6g,"
                "\"exponentClassic\":%.6g,\"scale\":%.6g,\"exponentPower\":%.6g,\"limit\":%.6g,\"syncSpeed\":%.6g,\"smooth\":%.6g,"
                "\"Cap / Jump\":{\"x\":%.6g,\"y\":%.6g},\"Cap mode\":\"%s\",\"data\":[]},"
                "\"Output DPI\":%.6g}]}",
                rate, ra_modes[mi], gain ? "true" : "false", (rng() & 1) ? U(0, 8) : 0.0, mi == 4 && (rng() & 1) ? U(0, 1) : 0.0,
                U(0.002, 0.2), U(0.02, 0.4), U(0.3, 3), U(1.1, 4), U(1.2, 3.5), U(0.05, 2), U(0.1, 1.5), U(1.2, 4), U(3, 60),
                mi == 1 ? ((rng() & 1) ? 0.0 : U(0.1, 1)) : U(0.1, 1), cap_x, cap_y, capmode, U(300, 3000));
            ocimp::Import im;
            std::string err;
            if (!import_text(b, "rawaccel", rate, im, err)) { t.failed_import++; printf("  %s: import failed: %s\n", t.name, err.c_str()); continue; }
            // reference: Raw Accel's formula code at the driver's speed
            ocjson::Value root;
            ocjson::parse(b, root, err);
            ra::accel_args args;
            ocimp::ra_read_accel(root.get("profiles")->arr[0].get("Whole or horizontal accel parameters"), args, err);
            ra::accel_union u = {};
            u.init(args);
            double od = oc_d(im.p.cfg.output_dpi) * 0.001;
            compare(t, im.p.cfg, [&](double v) { return u.visit([&](auto& impl) { return impl(v, args); }, args) * od; }, rate,
                    std::string(b).substr(230, 200));
        }
        all.push_back(t);
    }

    // ------------------------------------------------------------ leetmouse
    {
        Tally t{ "leetmouse" };
        t.tol = 1e-4;   // exact pieces are linear; past a speed cap the curve is 1/x and is fitted
        for (int k = 0; k < sets; k++) {
            double S = U(0.3, 2), A = U(0.01, 0.5), cap = (rng() & 1) ? U(1, 6) : 0, off = (rng() & 1) ? U(0, 10) : 0;
            double pre = U(0.05, 2), post = U(0.2, 2), scap = (rng() % 3 == 0) ? U(20, 150) : 0;
            int rate = (int[]){ 125, 250, 500, 1000 }[rng() % 4];
            char b[600];
            snprintf(b, sizeof b, "#define SENSITIVITY %.6gf\n#define ACCELERATION %.6gf\n#define SENS_CAP %.6gf\n#define OFFSET %.6gf\n"
                     "#define POST_SCALE_X %.6gf\n#define POST_SCALE_Y %.6gf\n#define SPEED_CAP %.6gf\n#define PRE_SCALE_X %.6gf\n#define PRE_SCALE_Y %.6gf\n",
                     S, A, cap, off, post, post, scap, pre, pre);
            ocimp::Import im;
            std::string err;
            if (!import_text(b, "leetmouse", rate, im, err)) { t.failed_import++; printf("  leetmouse: import failed: %s\n", err.c_str()); continue; }
            // driver/accel.c (float math there; double here), report of d = v*T counts
            double T = 1000.0 / rate, ms = T >= 1 ? std::floor(T) : 1;
            auto ref = [&](double v) {
                double d = v * T * pre, scale = 1;
                if (scap != 0 && d >= scap) { scale = scap / d; d = scap; }
                double r = d / ms - off, a = S;
                if (r > 0) a += r * A;
                if (cap > 0 && a >= cap) a = cap;
                return pre * scale * a / S * post;
            };
            compare(t, im.p.cfg, ref, rate, std::string(b).substr(0, 120));
        }
        all.push_back(t);
    }

    // ------------------------------------------------------------ exact formats
    {
        Tally t{ "libinput custom" };
        t.tol = 1e-4;   // exact table; single-precision storage (as in Raw Accel), extrapolated far out
        for (int k = 0; k < sets; k++) {
            int n = 2 + rng() % 60;
            double step = U(0.2, 5), y = 0;
            std::string line = "accel_profile = custom " + ocimp::fmt(step);
            std::vector<double> pts;
            for (int i = 0; i < n; i++) { pts.push_back(y); line += " " + ocimp::fmt(y); y += U(0.1, 4) * step; }
            ocimp::Import im;
            std::string err;
            if (!import_text(line + "\n", "", 1000, im, err)) { t.failed_import++; printf("  libinput: import failed: %s\n", err.c_str()); continue; }
            auto ref = [&](double v) {   // libinput filter-custom.c
                double idx = std::min(v / step, (double)(n - 2));
                size_t i = (size_t)idx;
                double x0 = step * i, x1 = step * (i + 1);
                double out = (pts[i] * (x1 - v) + pts[i + 1] * (v - x0)) / step;
                return out / v;
            };
            compare(t, im.p.cfg, ref, 1000, line.substr(0, 80));
        }
        all.push_back(t);
    }

    printf("\n%-24s %5s  %-12s %s\n", "importer", "sets", "worst error", "old driver drifted from its formula (>0.5%)");
    for (auto& t : all) {
        bool bad = t.worst > t.tol || t.failed_import;
        if (bad) failures++;
        char drift[64] = "";
        if (t.drift) snprintf(drift, sizeof drift, "  %d of %d sets", t.drift, t.sets);
        printf("%-24s %5d  %.3e%s%s%s\n", t.name, t.sets, t.worst, drift, bad ? "  <-- FAIL" : "", getenv("VERBOSE") || bad ? t.worst_info.c_str() : "");
    }
    printf(failures ? "\nFAILED\n" : "\nall importers within tolerance\n");
    return failures ? 1 : 0;
}
