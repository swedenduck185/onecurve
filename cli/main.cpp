// SPDX-License-Identifier: GPL-2.0-or-later
// onecurve: apply one mouse curve with identical arithmetic on Windows and Linux.
//
// Windows: drives the signed Raw Accel 1.7.x driver directly (no .NET).
// Linux:   drives the onecurve kernel module through /dev/onecurve.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <ctime>

#include "oc_profile.hpp"
#include "oc_import.hpp"
#include "oc_compare.hpp"

#ifdef _WIN32
#include "oc_rawaccel.hpp"
#include "rawaccel-io.hpp"
#include "sha256.hpp"
#include <windows.h>
#include <shlobj.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#endif

static const char* VERSION = "1.1.0";
#ifdef OC_EMBED
#include "embedded_profile.h"   // generated: static const char OC_EMBEDDED_PROFILE[]
#else
static const char* OC_EMBEDDED_PROFILE = nullptr;
#endif
static bool g_embedded_fallback = false;
static FILE* g_out = stdout;
static FILE* g_log = nullptr;

static void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[8192];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_out) fputs(buf, g_out);
    if (g_log) { fputs(buf, g_log); fflush(g_log); }
}

// ===================================================================== backends
struct backend_state {
    bool ok = false;           // driver reachable
    bool exact = false;        // driver state is something OneCurve reproduces exactly
    std::string why;           // reason when !ok or !exact
    oc_config cfg{};
    std::string extra;         // driver-specific info lines
};

#ifdef _WIN32
// sha256 of the rawaccel.sys build whose machine code OneCurve replicates.
static const char* VERIFIED_DRIVER_SHA256 = "8a62c4deef2774b43a7363b352eda79897533a1080c9c26ffeff0559e43358d7";

static std::string driver_hash()
{
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring path = std::wstring(sys) + L"\\drivers\\rawaccel.sys";
    // A 32-bit process would be redirected; we are always 64-bit.
    std::ifstream f(path.c_str(), std::ios::binary);
    if (!f) return "";
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(f)), {});
    return sha256_hex(d.data(), d.size());
}

static backend_state read_driver()
{
    backend_state st;
    try {
        auto v = ra::valid_version_or_throw();
        auto bytes = ra::read();
        auto* base = reinterpret_cast<ra::io_base*>(bytes.get());
        auto* ms = reinterpret_cast<ra::modifier_settings*>(bytes.get() + sizeof(ra::io_base));
        st.ok = true;
        char b[200];
        std::string h = driver_hash();
        snprintf(b, sizeof b, "  driver      Raw Accel %d.%d.%d, %s\n", v.major, v.minor, v.patch,
                 h == VERIFIED_DRIVER_SHA256 ? "verified build (sha256 8a62c4de...)" :
                 h.empty() ? "build not checked (cannot read rawaccel.sys)" : "UNVERIFIED build - exactness not proven for it");
        st.extra = b;
        if (base->device_data_size != 0) {
            st.why = "per-device overrides are set (OneCurve uses one default profile)";
        } else if (base->modifier_data_size != 1) {
            st.why = base->modifier_data_size == 0 ? "no curve loaded (driver default = no acceleration)" : "more than one profile loaded";
        } else {
            st.why = rawaccel_to_oc(base->default_dev_cfg, *ms, st.cfg);
        }
        st.exact = st.why.empty();
    } catch (const std::exception& e) {
        st.why = std::string("Raw Accel driver: ") + e.what() +
                 " (install the official Raw Accel 1.7.x driver: run installer.exe from the Raw Accel release once)";
    }
    return st;
}

static bool write_driver(const oc_config& c, std::string& err)
{
    try {
        ra::valid_version_or_throw();
        std::vector<std::byte> buf(sizeof(ra::io_base) + sizeof(ra::modifier_settings));
        auto* base = new (buf.data()) ra::io_base{};
        auto* ms = new (buf.data() + sizeof(ra::io_base)) ra::modifier_settings{};
        oc_to_rawaccel(c, base->default_dev_cfg, *ms);
        base->modifier_data_size = 1;
        base->device_data_size = 0;
        ra::write(buf.data());
        return true;
    } catch (const std::exception& e) {
        err = std::string("Raw Accel driver: ") + e.what();
        return false;
    }
}
#else
static const char* DEV = "/dev/onecurve";

static std::string slurp(const char* path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ocp::trim(ss.str());
}

static backend_state read_driver()
{
    backend_state st;
    int fd = open(DEV, O_RDONLY);
    if (fd < 0) {
        st.why = errno == ENOENT ? "kernel module not loaded (modprobe onecurve)" :
                 errno == EACCES ? "permission denied on /dev/onecurve (run as root)" : strerror(errno);
        return st;
    }
    ssize_t n = read(fd, &st.cfg, sizeof(st.cfg));
    close(fd);
    if (n != (ssize_t)sizeof(st.cfg)) { st.why = "short read from /dev/onecurve (module/tool version mismatch?)"; return st; }
    st.ok = true;
    if (const char* e = oc_validate(&st.cfg)) st.why = e;
    st.exact = st.why.empty();
    std::string stats = slurp("/sys/module/onecurve/parameters/stats");
    if (!stats.empty()) st.extra = "  module      " + stats + "\n";
    return st;
}

static bool write_driver(const oc_config& c, std::string& err)
{
    int fd = open(DEV, O_WRONLY);
    if (fd < 0) {
        err = errno == ENOENT ? "kernel module not loaded (modprobe onecurve)" :
              errno == EACCES ? "permission denied on /dev/onecurve (run as root)" : strerror(errno);
        return false;
    }
    ssize_t n = write(fd, &c, sizeof(c));
    int e = errno;
    close(fd);
    if (n != (ssize_t)sizeof(c)) { err = std::string("kernel rejected the config: ") + strerror(e) + " (see dmesg)"; return false; }
    return true;
}
#endif

// ===================================================================== commands
static int usage()
{
    fprintf(stderr,
        "onecurve %s - one mouse curve, bit-identical on Windows and Linux\n\n"
        "  onecurve apply <profile.ocp>      load the curve into the driver and verify it\n"
        "  onecurve status                   show what the driver is running (+ fingerprint)\n"
        "  onecurve show <profile.ocp>       check a profile and print its fingerprint\n"
        "  onecurve export [out.ocp]         save what the driver is running as a profile\n"
        "  onecurve import <file> [out.ocp]  convert another tool's curve (see below)\n"
        "  onecurve sim <profile.ocp> <dx> <dy> [reports]  print exact output counts\n"
        "  onecurve compare <a.ocp> <b.ocp>  how far apart two profiles are (multiplier and counts)\n"
        "  onecurve off                      pass the mouse through unchanged\n"
#ifdef _WIN32
        "  onecurve install <profile.ocp>    copy the profile to %%ProgramData%%\\OneCurve and re-apply it\n"
        "                                    at every logon, unlock and mouse plug-in (scheduled task)\n"
        "  onecurve uninstall                remove the scheduled task\n"
#endif
        "\nimport reads (format is detected; --from forces one):\n"
        "  Raw Accel settings.json, YeetMouse .cfg/config.h, leetmouse config.h, maccel settings,\n"
        "  Custom Curve Pro .ccurve / p1.dat, CustomCurve 4 profiles.json, libinput 'custom' curves\n"
        "  (Hyprland/sway config), any 'speed value' point list (CSV/TSV); on Linux also the live\n"
        "  driver: onecurve import yeetmouse|leetmouse|maccel\n"
        "  options: --rate HZ  --dpi N  --profile NAME  --max-speed V  --velocity  --from FORMAT  --driver-math\n"
        "\nSame profile + same mouse DPI and polling rate = same cursor movement, count for count.\n",
        VERSION);
    return 2;
}

static int cmd_show(const std::string& path)
{
    oc_profile p;
    std::string err;
    if (!ocp::load(path, p, err)) { say("error: %s\n", err.c_str()); return 1; }
    say("%s\n%s", p.name.c_str(), ocp::summary(p.cfg).c_str());
    if (p.mouse_dpi) say("  mouse       set to %d DPI, %d Hz\n", p.mouse_dpi, p.cfg.polling_rate);
    say("  fingerprint %s\n", ocp::fingerprint_str(p.cfg).c_str());
    return 0;
}

static int cmd_status()
{
    backend_state st = read_driver();
    if (!st.ok) { say("error: %s\n", st.why.c_str()); return 1; }
    say("%s", st.extra.c_str());
    if (!st.exact) {
        say("  state       driver is running something OneCurve cannot mirror exactly:\n              %s\n", st.why.c_str());
        return 3;
    }
    say("%s", ocp::summary(st.cfg).c_str());
    say("  fingerprint %s\n", ocp::fingerprint_str(st.cfg).c_str());
    return 0;
}

static int apply_cfg(const oc_config& c, const std::string& label)
{
    std::string err;
    if (!write_driver(c, err)) { say("error: %s\n", err.c_str()); return 1; }
    backend_state st = read_driver();
    if (!st.ok || !st.exact) { say("error: read-back failed: %s\n", st.why.c_str()); return 1; }
    if (std::memcmp(&st.cfg, &c, sizeof(c))) { say("error: read-back differs from what was written\n"); return 1; }
    say("applied %s\n%s%s  fingerprint %s (read back from the driver)\n", label.c_str(), st.extra.c_str(),
        ocp::summary(st.cfg).c_str(), ocp::fingerprint_str(st.cfg).c_str());
    return 0;
}

static int cmd_apply(const std::string& path, bool only_if_different)
{
    oc_profile p;
    std::string err;
    if (!ocp::load(path, p, err)) {
        if (!(g_embedded_fallback && OC_EMBEDDED_PROFILE)) { say("error: %s\n", err.c_str()); return 1; }
        std::istringstream in(OC_EMBEDDED_PROFILE);
        std::string err2;
        if (!ocp::parse(in, p, err2)) { say("error: %s; built-in profile also failed: %s\n", err.c_str(), err2.c_str()); return 1; }
        say("note: %s; using the built-in copy of the profile\n", err.c_str());
    }
    if (only_if_different) {
        backend_state st = read_driver();
        if (st.ok && st.exact && !std::memcmp(&st.cfg, &p.cfg, sizeof(p.cfg))) {
            say("already active: %s, fingerprint %s\n", p.name.c_str(), ocp::fingerprint_str(p.cfg).c_str());
            return 0;
        }
    }
    int r = apply_cfg(p.cfg, "'" + p.name + "'");
    if (!r && p.mouse_dpi)
        say("  reminder    mouse must be at %d DPI and %d Hz (same on both systems)\n", p.mouse_dpi, p.cfg.polling_rate);
    return r;
}

static int cmd_off()
{
    backend_state st = read_driver();
    oc_config c;
    if (st.ok && st.exact) c = st.cfg; else { oc_default_config(&c); oc_canonicalize(&c); }
    c.enabled = 0;
    return apply_cfg(c, "pass-through (curve kept, disabled)");
}

static int cmd_export(const char* out)
{
    backend_state st = read_driver();
    if (!st.ok || !st.exact) { say("error: %s\n", st.why.c_str()); return 1; }
    oc_profile p;
    p.cfg = st.cfg;
    p.name = "exported from driver";
    std::string text = ocp::to_text(p);
    if (out) {
        std::ofstream f(out, std::ios::binary);
        f << text;
        if (!f) { say("error: cannot write %s\n", out); return 1; }
        say("wrote %s (fingerprint %s)\n", out, ocp::fingerprint_str(p.cfg).c_str());
    } else {
        fputs(text.c_str(), stdout);
    }
    return 0;
}

static int cmd_import(std::vector<std::string> a)
{
    ocimp::Options o;
    std::string in, out;
    for (size_t i = 1; i < a.size(); i++) {
        auto val = [&](const char* what) -> std::string {
            if (i + 1 >= a.size()) { say("error: %s needs a value\n", what); exit(2); }
            return a[++i];
        };
        const std::string& k = a[i];
        if (k == "--from") o.from = val("--from");
        else if (k == "--profile") o.profile = val("--profile");
        else if (k == "--rate") o.rate = atoi(val("--rate").c_str());
        else if (k == "--dpi") o.dpi = atoi(val("--dpi").c_str());
        else if (k == "--max-speed") o.max_speed = atof(val("--max-speed").c_str());
        else if (k == "--velocity") o.velocity = true;
        else if (k == "--driver-math") o.driver_math = true;
        else if (k.size() > 1 && k[0] == '-' && k != "-") { say("error: unknown option %s\n", k.c_str()); return 2; }
        else if (in.empty()) in = k;
        else if (out.empty()) out = k;
        else return usage();
    }
    if (in.empty()) return usage();
    if (o.rate && (o.rate < OC_POLL_MIN || o.rate > OC_POLL_MAX)) { say("error: --rate must be %d..%d\n", OC_POLL_MIN, OC_POLL_MAX); return 2; }
    oc_profile p;
    std::string err, source;
    std::vector<std::string> notes, warnings;
    if (!oc_import(in, o, p, source, notes, warnings, err)) { say("error: %s\n", err.c_str()); return 1; }
    std::string text = ocp::to_text(p);
    // the written text must reproduce the config exactly
    std::istringstream back(text);
    oc_profile chk;
    if (!ocp::parse(back, chk, err) || std::memcmp(&chk.cfg, &p.cfg, sizeof(p.cfg))) {
        say("internal error: profile text does not round-trip (%s)\n", err.c_str());
        return 1;
    }
    FILE* info = out.empty() ? stderr : stdout;
    if (!out.empty()) {
        std::ofstream f(out, std::ios::binary);
        f << text;
        if (!f) { say("error: cannot write %s\n", out.c_str()); return 1; }
    } else {
        fputs(text.c_str(), stdout);
    }
    fprintf(info, "read     %s\n", source.c_str());
    for (auto& n : notes) fprintf(info, "note     %s\n", n.c_str());
    for (auto& w : warnings) fprintf(info, "WARNING  %s\n", w.c_str());
    if (!out.empty()) fprintf(info, "wrote    %s\n", out.c_str());
    fprintf(info, "fingerprint %s\n", ocp::fingerprint_str(p.cfg).c_str());
    return 0;
}

static int cmd_compare(const std::vector<std::string>& a)
{
    std::string pa, pb;
    double maxrel = -1;
    for (size_t i = 1; i < a.size(); i++) {
        if (a[i] == "--max" && i + 1 < a.size()) maxrel = atof(a[++i].c_str());
        else if (pa.empty()) pa = a[i];
        else if (pb.empty()) pb = a[i];
        else return usage();
    }
    if (pb.empty()) return usage();
    oc_profile A, B;
    std::string err;
    if (!ocp::load(pa, A, err) || !ocp::load(pb, B, err)) { say("error: %s\n", err.c_str()); return 1; }
    if (A.cfg.polling_rate != B.cfg.polling_rate)
        say("note: polling rates differ (%d vs %d Hz); compared at %d Hz\n", A.cfg.polling_rate, B.cfg.polling_rate, A.cfg.polling_rate);
    if (!std::memcmp(&A.cfg, &B.cfg, sizeof(A.cfg))) { say("identical (fingerprint %s)\n", ocp::fingerprint_str(A.cfg).c_str()); return 0; }
    occmp::Diff d = occmp::diff(A.cfg, B.cfg);
    say("multiplier  max difference %.5f%% at %.4g counts/ms (%.9g vs %.9g)\n", d.max_rel * 100, d.at, d.a_at, d.b_at);
    say("strokes     1000 reports of 1..200 counts: largest gap %lld counts (at %d counts/report: %lld vs %lld)\n",
        d.max_counts, d.stroke_dx, d.stroke_a, d.stroke_b);
    if (A.cfg.yx_ratio != B.cfg.yx_ratio || A.cfg.rotation_deg != B.cfg.rotation_deg || A.cfg.dist_mode != B.cfg.dist_mode)
        say("note: Y/X ratio, rotation or speed mode differ too (only the X axis is compared above)\n");
    return (maxrel >= 0 && d.max_rel > maxrel) ? 1 : 0;
}

static int cmd_sim(const std::string& path, int dx, int dy, int n)
{
    oc_profile p;
    std::string err;
    if (!ocp::load(path, p, err)) { say("error: %s\n", err.c_str()); return 1; }
    oc_params prm;
    oc_prepare(&p.cfg, &prm);
    oc_state st{};
    long long sx = 0, sy = 0;
    for (int i = 0; i < n; i++) {
        oc_i32 x = dx, y = dy;
        oc_process(&prm, &st, &x, &y);
        sx += x; sy += y;
        if (n <= 20) say("report %d: in (%d,%d) -> out (%d,%d)\n", i + 1, dx, dy, x, y);
    }
    say("total after %d reports: in (%lld,%lld) -> out (%lld,%lld)\n", n, (long long)dx * n, (long long)dy * n, sx, sy);
    return 0;
}

#ifdef _WIN32
static std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

static std::wstring program_data_dir()
{
    wchar_t* pd = nullptr;
    std::wstring dir = L"C:\\ProgramData";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &pd))) { dir = pd; CoTaskMemFree(pd); }
    return dir + L"\\OneCurve";
}

static std::wstring self_dir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    return s.substr(0, s.find_last_of(L'\\'));
}

static int run_hidden(const std::wstring& cmdline)
{
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
    buf.push_back(0);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

static const char* TASK_XML =
"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
"<Task version=\"1.3\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
"  <RegistrationInfo><Description>OneCurve: re-apply the mouse curve to the Raw Accel driver</Description></RegistrationInfo>\r\n"
"  <Triggers>\r\n"
"    <BootTrigger><Enabled>true</Enabled><Delay>PT5S</Delay></BootTrigger>\r\n"
"    <LogonTrigger><Enabled>true</Enabled></LogonTrigger>\r\n"
"    <SessionStateChangeTrigger><Enabled>true</Enabled><StateChange>SessionUnlock</StateChange></SessionStateChangeTrigger>\r\n"
"    <EventTrigger><Enabled>true</Enabled><Delay>PT2S</Delay>\r\n"
"      <Subscription>&lt;QueryList&gt;&lt;Query Id=\"0\" Path=\"Microsoft-Windows-Kernel-PnP/Configuration\"&gt;&lt;Select Path=\"Microsoft-Windows-Kernel-PnP/Configuration\"&gt;*[System[(EventID=410)]]&lt;/Select&gt;&lt;/Query&gt;&lt;/QueryList&gt;</Subscription>\r\n"
"    </EventTrigger>\r\n"
"  </Triggers>\r\n"
"  <Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
"  <Settings>\r\n"
"    <MultipleInstancesPolicy>Queue</MultipleInstancesPolicy>\r\n"
"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
"    <ExecutionTimeLimit>PT1M</ExecutionTimeLimit><Priority>5</Priority>\r\n"
"  </Settings>\r\n"
"  <Actions Context=\"Author\"><Exec><Command>%EXE%</Command><Arguments>--quiet apply --if-different \"%PROFILE%\"</Arguments></Exec></Actions>\r\n"
"</Task>\r\n";

static int cmd_install(const std::string& profile_path)
{
    oc_profile p;
    std::string err;
    if (!ocp::load(profile_path, p, err)) { say("error: %s\n", err.c_str()); return 1; }
    std::wstring dir = program_data_dir();
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring prof = dir + L"\\active.ocp", exe = dir + L"\\onecurve.exe";
    if (!CopyFileW(widen(profile_path).c_str(), prof.c_str(), FALSE)) { say("error: cannot copy profile to ProgramData (run as administrator)\n"); return 1; }
    wchar_t me[MAX_PATH];
    GetModuleFileNameW(nullptr, me, MAX_PATH);
    if (_wcsicmp(me, exe.c_str()) && !CopyFileW(me, exe.c_str(), FALSE)) { say("error: cannot copy onecurve.exe to ProgramData\n"); return 1; }

    std::string xml = TASK_XML;
    auto put = [&](const std::string& k, const std::wstring& v) {
        std::string nv(v.begin(), v.end());
        for (size_t at; (at = xml.find(k)) != std::string::npos;) xml.replace(at, k.size(), nv);
    };
    put("%EXE%", exe);
    put("%PROFILE%", prof);
    std::wstring xml_path = dir + L"\\task.xml";
    {
        // schtasks wants UTF-16 for an encoding="UTF-16" document
        std::ofstream f(xml_path.c_str(), std::ios::binary);
        f.put((char)0xFF); f.put((char)0xFE);
        for (char ch : xml) { f.put(ch); f.put(0); }
    }
    int r = run_hidden(L"schtasks.exe /Create /F /TN \"\\OneCurve\\Apply curve\" /XML \"" + xml_path + L"\"");
    if (r != 0) { say("error: schtasks /Create failed (%d); run as administrator\n", r); return 1; }
    say("installed: task \\OneCurve\\Apply curve runs %ls at boot, logon, unlock and mouse plug-in\n", exe.c_str());
    return cmd_apply(std::string(prof.begin(), prof.end()), false);
}

static int cmd_uninstall()
{
    int r = run_hidden(L"schtasks.exe /Delete /F /TN \"\\OneCurve\\Apply curve\"");
    say(r == 0 ? "removed the OneCurve scheduled task\n" : "no OneCurve scheduled task found\n");
    return 0;
}
#endif

int main(int argc, char** argv)
{
    std::vector<std::string> a(argv + 1, argv + argc);
    bool quiet = false;
    std::string log_path;

#ifdef _WIN32
    // Legacy hook: the older setup ran "ra-apply-silent.exe ensure <cfg> ...".
    // If this binary sits under that name it applies the installed profile.
    {
        wchar_t me[MAX_PATH];
        GetModuleFileNameW(nullptr, me, MAX_PATH);
        std::wstring m = me;
        std::wstring base = m.substr(m.find_last_of(L'\\') + 1);
        if (!_wcsicmp(base.c_str(), L"ra-apply-silent.exe") || !_wcsicmp(base.c_str(), L"ra-apply.exe")) {
            // profile next to the exe first (always readable by the task), then ProgramData
            std::wstring dir = m.substr(0, m.find_last_of(L'\\'));
            std::wstring prof = dir + L"\\onecurve.ocp";
            if (GetFileAttributesW(prof.c_str()) == INVALID_FILE_ATTRIBUTES) prof = program_data_dir() + L"\\active.ocp";
            std::wstring logs = dir + L"\\..\\logs";
            std::wstring log = (GetFileAttributesW(logs.c_str()) != INVALID_FILE_ATTRIBUTES) ? logs + L"\\onecurve.log" : program_data_dir() + L"\\onecurve.log";
            a = { "--log", std::string(log.begin(), log.end()), "--quiet", "apply", "--if-different", std::string(prof.begin(), prof.end()) };
            g_embedded_fallback = true;
        }
    }
#endif
    while (!a.empty() && (a[0] == "--quiet" || a[0] == "-q" || a[0] == "--log")) {
        if (a[0] == "--log" && a.size() > 1) { log_path = a[1]; a.erase(a.begin()); }
        else quiet = true;
        a.erase(a.begin());
    }
    if (quiet) {
        g_out = nullptr;
#ifdef _WIN32
        if (log_path.empty()) { std::wstring d = program_data_dir(); CreateDirectoryW(d.c_str(), nullptr); std::wstring l = d + L"\\onecurve.log"; log_path.assign(l.begin(), l.end()); }
#endif
    }
    if (!log_path.empty()) {
        g_log = fopen(log_path.c_str(), "a");
        if (g_log) {
            time_t t = time(nullptr);
            char b[64];
            strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", localtime(&t));
            fprintf(g_log, "---- %s", b);
            for (auto& s : a) fprintf(g_log, " %s", s.c_str());
            fprintf(g_log, "\n");
        }
    }
    if (a.empty()) return usage();
    const std::string cmd = a[0];
    int r;
    if (cmd == "apply" && a.size() == 2) r = cmd_apply(a[1], false);
    else if (cmd == "apply" && a.size() == 3 && a[1] == "--if-different") r = cmd_apply(a[2], true);
    else if (cmd == "status" && a.size() == 1) r = cmd_status();
    else if (cmd == "show" && a.size() == 2) r = cmd_show(a[1]);
    else if (cmd == "export" && a.size() <= 2) r = cmd_export(a.size() == 2 ? a[1].c_str() : nullptr);
    else if (cmd == "import" && a.size() >= 2) r = cmd_import(a);
    else if (cmd == "sim" && (a.size() == 4 || a.size() == 5)) r = cmd_sim(a[1], atoi(a[2].c_str()), atoi(a[3].c_str()), a.size() == 5 ? atoi(a[4].c_str()) : 1);
    else if (cmd == "off" && a.size() == 1) r = cmd_off();
    else if (cmd == "compare" && a.size() >= 3) r = cmd_compare(a);
    else if (cmd == "simseq" && a.size() == 2) {   // stdin "dx dy" per report -> output counts
        oc_profile p; std::string err;
        if (!ocp::load(a[1], p, err)) { say("error: %s\n", err.c_str()); r = 1; }
        else {
            oc_params prm; oc_prepare(&p.cfg, &prm); oc_state st{};
            int dx, dy;
            while (scanf("%d %d", &dx, &dy) == 2) { oc_i32 x = dx, y = dy; oc_process(&prm, &st, &x, &y); printf("%d %d\n", x, y); }
            r = 0;
        }
    }
    else if (cmd == "compile" && a.size() == 3) {   // binary config for tests/harness
        oc_profile p; std::string err;
        if (!ocp::load(a[1], p, err)) { say("error: %s\n", err.c_str()); r = 1; }
        else { std::ofstream f(a[2], std::ios::binary); f.write((const char*)&p.cfg, sizeof(p.cfg)); r = f ? 0 : 1; }
    }
#ifdef _WIN32
    else if (cmd == "install" && a.size() == 2) r = cmd_install(a[1]);
    else if (cmd == "uninstall" && a.size() == 1) r = cmd_uninstall();
#endif
    else if (cmd == "--version" || cmd == "version") { say("onecurve %s (Raw Accel 1.7.1 exact arithmetic)\n", VERSION); r = 0; }
    else r = usage();
    if (g_log) fprintf(g_log, "exit %d\n", r), fclose(g_log);
    return r;
}
