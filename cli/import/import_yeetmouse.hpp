// SPDX-License-Identifier: GPL-2.0-or-later
// YeetMouse (.cfg plain text, config.h, or a live /sys/module/yeetmouse/parameters)
// and leetmouse (config.h or /sys/module/leetmouse/parameters).
//
// The curve functions follow the YeetMouse kernel driver (driver/accel.c,
// driver/accel_modes.c, GPL-2.0) step for step, in double precision instead of
// its Q32.32 fixed point; that is the curve the driver approximates.
#pragma once
#include "import_common.hpp"
#include "../drivers/driver_eval.h"
#include "curve_models.hpp"

namespace ocimp {

namespace yeet {

enum Mode { Current = 0, Linear, Power, Classic, Motivity, Synchronous, Natural, Jump, Lut, CustomCurve };

static const char* const mode_names[] = { "current", "linear", "power", "classic", "motivity",
                                          "synchronous", "natural", "jump", "lut", "custom curve" };

inline int mode_from_string(const std::string& v, bool numeric_is_old, bool& ok)
{
    ok = true;
    std::string s = lower(ocp::trim(v));
    double d;
    if (to_double(s, d)) {
        int n = (int)d;
        if (numeric_is_old) n = n + (n > 4 ? 2 : 0);   // pre-synchronous numbering (YeetMouse ImportAny)
        if (n < 0 || n > CustomCurve) { ok = false; return 0; }
        return n;
    }
    if (s.rfind("accelmode_", 0) == 0) s = s.substr(10);
    static const std::pair<const char*, int> names[] = {
        {"current", Current}, {"linear", Linear}, {"power", Power}, {"classic", Classic}, {"motivity", Motivity},
        {"synchronous", Synchronous}, {"natural", Natural}, {"jump", Jump}, {"lut", Lut}, {"customcurve", CustomCurve} };
    for (auto& n : names) if (s == n.first) return n.second;
    ok = false;
    return 0;
}

inline bool parse_lut(const std::string& data, std::vector<std::pair<double, double>>& out, std::string& err)
{
    std::vector<double> nums;
    std::string cur;
    auto flush = [&]() -> bool {
        if (cur.empty()) return true;
        double d;
        if (!to_double(cur, d)) { err = "bad LUT number '" + cur + "'"; return false; }
        nums.push_back(d);
        cur.clear();
        return true;
    };
    for (char ch : data) {
        if (ch == ',' || ch == ';' || std::isspace((unsigned char)ch)) { if (!flush()) return false; }
        else cur += ch;
    }
    if (!flush()) return false;
    if (nums.size() % 2) { err = "LUT has an odd count of numbers"; return false; }
    out.clear();
    for (size_t i = 0; i + 1 < nums.size(); i += 2) {
        // YeetMouse's parser skips an exact duplicate (x,y) pair
        if (!out.empty() && out.back().first == nums[i] && out.back().second == nums[i + 1]) continue;
        out.push_back({ nums[i], nums[i + 1] });
    }
    return true;
}

} // namespace yeet

// kv: lower-case keys. style: 'c' = .cfg (degrees, old numeric modes), 'h' = config.h
// (radians, old numeric modes), 's' = sysfs (radians, current numeric modes).
// The curve is evaluated by YeetMouse's own driver code (third_party/yeetmouse).
inline bool from_yeetmouse_kv(const std::map<std::string, std::string>& kv, char style, Import& im, std::string& err,
                              const Options& o = Options())
{
    using namespace yeet;
    auto raw = [&](std::initializer_list<const char*> keys) -> std::string {
        for (auto k : keys) { auto it = kv.find(k); if (it != kv.end()) return ocp::trim(it->second); }
        return "";
    };
    std::vector<std::string> names, values;
    auto put = [&](const char* name, const std::string& v) {
        if (v.empty()) return;
        double d;
        if (!to_double(v, d)) return;
        names.push_back(name); values.push_back(v);
    };
    put("Sensitivity", raw({ "sens", "sensitivity" }));
    put("RatioYX", raw({ "ratioyx", "ratio_yx", "sens_y", "sensitivity_y" }));
    put("OutputCap", raw({ "outcap", "output_cap", "outputcap" }));
    put("InputCap", raw({ "incap", "input_cap", "inputcap" }));
    put("Offset", raw({ "offset" }));
    put("Acceleration", raw({ "accel", "acceleration" }));
    put("Exponent", raw({ "exponent" }));
    put("Midpoint", raw({ "midpoint" }));
    put("Motivity", raw({ "motivity" }));
    put("PreScale", raw({ "prescale" }));
    put("UseSmoothing", raw({ "usesmoothing", "use_smoothing" }));
    const double D2R = M_PI / 180;
    auto angle = [&](const char* name, std::initializer_list<const char*> keys) {
        std::string v = raw(keys);
        double d;
        if (v.empty() || !to_double(v, d)) return;
        if (style == 'c') { char b[64]; snprintf(b, sizeof b, "%.12f", d * D2R); v = b; }
        names.push_back(name); values.push_back(v);
    };
    angle("RotationAngle", { "rotation", "rotation_angle", "rotationangle" });
    angle("AngleSnap_Threshold", { "as_threshold", "angle_snapping_threshold", "anglesnap_threshold" });
    angle("AngleSnap_Angle", { "as_angle", "angle_snapping_angle", "anglesnap_angle" });

    std::string mode_s = raw({ "accelmode", "acceleration_mode", "accelerationmode" });
    if (mode_s.empty()) { err = "no acceleration mode in the YeetMouse config"; return false; }
    bool ok;
    int mode = mode_from_string(mode_s, style != 's', ok);
    if (!ok) { err = "unknown YeetMouse acceleration mode '" + mode_s + "'"; return false; }
    names.push_back("AccelerationMode"); values.push_back(std::to_string(mode));

    std::vector<std::pair<double, double>> lut;
    std::string lut_s = raw({ "lut_data", "lutdatabuf" });
    if (mode == Lut || mode == CustomCurve) {
        if (!parse_lut(lut_s, lut, err)) return false;
        double n = 0;
        std::string ns = raw({ "lut_size", "lutsize" });
        if (!ns.empty() && to_double(ns, n) && n > 0 && n < lut.size()) lut.resize((size_t)n);
        std::string buf;
        char b[80];
        for (auto& q : lut) { snprintf(b, sizeof b, "%.17g,%.17g;", q.first, q.second); buf += b; }
        names.push_back("LutSize"); values.push_back(std::to_string(lut.size()));
        names.push_back("LutDataBuf"); values.push_back(buf);
    }

    std::vector<const char*> np, vp;
    for (size_t i = 0; i < names.size(); i++) { np.push_back(names[i].c_str()); vp.push_back(values[i].c_str()); }
    char msg[1024];
    oc_fixed_take_fault();
    int ran = oc_ym_setup(np.data(), vp.data(), (int)np.size(), msg, sizeof msg);
    if (oc_fixed_take_fault()) {
        err = "YeetMouse's driver hits a divide error with these parameters (it would crash the kernel); nothing to import";
        return false;
    }
    double sens = oc_ym_param("Sensitivity"), pre = oc_ym_param("PreScale"), ratio = oc_ym_param("RatioYX");
    double out_cap = oc_ym_param("OutputCap"), in_cap = oc_ym_param("InputCap"), offset = oc_ym_param("Offset");

    im.source = std::string("YeetMouse ") + (style == 'c' ? ".cfg" : style == 'h' ? "config.h" : "live driver parameters") +
                ", mode " + mode_names[mode];
    im.p.name = std::string("imported from YeetMouse (") + mode_names[mode] + ")";
    oc_config& c = im.p.cfg;
    if (ran == Current && mode != Current) {
        std::string m = ocp::trim(msg);
        im.warnings.push_back("YeetMouse rejects these parameters" + (m.empty() ? std::string("") : " (" + m + ")") +
                              " and runs no acceleration; imported that");
    }
    if (ran == Current) {
        im.x.none = true;
        double m = sens;
        if (out_cap > 0) m = std::min(out_cap, m);
        set_sens(c, m * pre);
        c.yx_ratio = oc_u(ratio);
    } else {
        if (out_cap > 0 && ratio != 1)
            im.warnings.push_back("output cap with a Y/X ratio: YeetMouse caps each axis separately; OneCurve caps X and scales Y by the ratio");
        double outer = sens * pre;
        bool plain = pre == 1 && in_cap == 0 && offset == 0 && out_cap == 0;
        if ((ran == Lut || ran == CustomCurve) && plain) {
            // the table itself, exactly (stored as single-precision floats, like Raw Accel)
            std::vector<std::string> n2;
            if (!exact_table(lut, false, 'l', im.x, err, n2)) return false;
            for (auto& s2 : n2) im.notes.push_back(s2);
        }
        if (!im.x.exact) {
            // the formula, exactly, with the parameter values the driver parsed
            ocmodel::Yeet M;
            M.mode = ran;
            M.sens = sens; M.pre = pre; M.out_cap = out_cap; M.in_cap = in_cap; M.offset = offset;
            M.accel = oc_ym_param("Acceleration"); M.exponent = oc_ym_param("Exponent");
            M.midpoint = oc_ym_param("Midpoint"); M.motivity = oc_ym_param("Motivity");
            M.smooth = oc_ym_param("UseSmoothing") != 0;
            if (ran == Lut || ran == CustomCurve) {
                std::vector<double> lx(1024), ly(1024);
                int n = oc_ym_lut(lx.data(), ly.data(), 1024);
                for (int i = 0; i < n; i++) M.lut.push_back({ lx[i], ly[i] });
            }
            if (!M.init()) { err = "YeetMouse parameters: " + M.invalid; return false; }
            if (o.driver_math) im.x.fn.sens = [outer](double v) { return oc_ym_mult(v) / outer; };   // globals stay set
            else im.x.fn.sens = [M, outer](double v) { return M.mult(v) / outer; };
            im.x.fn.vmax = 1000;
            if (in_cap > 0) {
                im.x.fn.vmax = std::min(1000.0, in_cap / pre * 1.0001);
                im.x.fn.kinks.push_back(in_cap / pre);
                im.x.fn.flat_tail = true;
            }
            // at the offset the curve switches from g(0.001) to g(0+): a step when they differ
            if (offset > 0) im.x.fn.steps.push_back(offset / pre);
            if (ran == Lut || ran == CustomCurve)
                for (auto& q : M.lut)
                    if (im.x.fn.kinks.size() < 200) im.x.fn.kinks.push_back((q.first + offset) / pre);
            if (ran == Jump && !M.smooth && M.r == 0) im.x.fn.steps.push_back((M.midpoint + offset) / pre);
            if (ran == Synchronous && M.useClamp && !M.smooth)
                for (double L : { -1.0, 1.0 }) im.x.fn.kinks.push_back((std::exp(L / M.gammaConst + M.logSync) + offset) / pre);
            if (ran == Synchronous && M.useClamp)
                im.warnings.push_back("YeetMouse's driver has a sign bug in synchronous with smoothness 0: it jumps from 1/motivity "
                                      "to motivity at one speed instead of the smooth clamp its GUI draws; imported the curve the GUI draws");
            // where did the old driver's fixed-point math drift from its own formula?
            double worst = 0, at = 0, dv = 0, mv = 0;
            for (int i = 0; i <= 4000; i++) {
                double v = std::pow(10.0, -0.5 + 3.5 * i / 4000);     // 0.3 .. 1000 counts/ms
                double a = oc_ym_mult(v), b = M.mult(v);
                double e = std::fabs(a - b) / std::max(std::fabs(b), 1e-4);
                if (e > worst) { worst = e; at = v; dv = a; mv = b; }
            }
            if (oc_fixed_take_fault()) worst = 1, dv = NAN;
            if (worst > 5e-3) {
                char b[400];
                snprintf(b, sizeof b, "your YeetMouse driver's fixed-point math drifts from its own formula with these settings "
                         "(at %.4g counts/ms it applies %.6g, the formula says %.6g); %s", at, dv, mv,
                         o.driver_math ? "imported the driver's output (--driver-math)" : "imported the formula; --driver-math copies the driver's output instead");
                im.warnings.push_back(b);
            }
            im.x.label = std::string("YeetMouse ") + mode_names[ran] + " curve";
        }
        set_sens(c, outer);
        c.yx_ratio = oc_u(ratio);
    }
    double rot = oc_ym_param("RotationAngle");
    if (rot != 0) set_rotation(c, rot * 180 / M_PI);
    if (oc_ym_param("AngleSnap_Threshold") != 0)
        im.warnings.push_back("angle snapping dropped (it needs atan() in the driver, which cannot be made bit-identical)");
    im.notes.push_back("parameters parsed and checked by YeetMouse's own driver code; curve = its formula, exactly");
    im.notes.push_back("YeetMouse rounds to nearest, Raw Accel truncates; both carry the remainder, so totals agree to within 1 count");
    return true;
}

inline bool from_leetmouse_kv(const std::map<std::string, std::string>& kv, Import& im, const Options& o, std::string& err)
{
    auto get = [&](std::initializer_list<const char*> keys, double def) {
        for (auto k : keys) {
            auto it = kv.find(k);
            double d;
            if (it != kv.end() && to_double(it->second, d)) return d;
        }
        return def;
    };
    double preX = get({ "pre_scale_x", "prescalex" }, 1), preY = get({ "pre_scale_y", "prescaley" }, 1);
    double postX = get({ "post_scale_x", "postscalex" }, 1), postY = get({ "post_scale_y", "postscaley" }, 1);
    double speed_cap = get({ "speed_cap", "speedcap" }, 0);
    double S = get({ "sensitivity" }, 1), A = get({ "acceleration" }, 0);
    double cap = get({ "sens_cap", "sensitivitycap" }, 0), off = get({ "offset" }, 0);
    if (S == 0) { err = "leetmouse SENSITIVITY is 0"; return false; }
    im.source = "leetmouse config";
    im.p.name = "imported from leetmouse";
    oc_config& c = im.p.cfg;
    int rate = o.rate ? o.rate : 1000;
    double T = 1000.0 / rate;
    // leetmouse divides by whole milliseconds (integer ktime / 1e6), falling
    // back to the last value (initially 1) when that is 0.
    double ms = T >= 1 ? std::floor(T) : 1;
    if (T != ms) im.notes.push_back("leetmouse measures time in whole milliseconds; at " + std::to_string(rate) +
                                    " Hz it divides by " + fmt(ms) + " ms, reproduced");
    // speed is computed on prescaled counts: domain weights carry anisotropic prescale
    double p = preX;
    c.domain_x = oc_u(1.0);
    c.domain_y = oc_u(preY / preX);
    if (preX != preY) im.notes.push_back("different X/Y prescale carried as Raw Accel domain weights");
    auto g = [=](double v) {           // v = speed on X-prescaled counts per ms (OneCurve's speed * p)
        double rate_ = v * T;           // magnitude per report
        double scale = 1;
        if (speed_cap != 0 && rate_ >= speed_cap) { scale = speed_cap / rate_; rate_ = speed_cap; }
        double r = rate_ / ms - off;
        double a = S;
        if (r > 0) a += r * A;
        if (cap > 0 && a >= cap) a = cap;
        return scale * a / S;
    };
    im.x.fn.sens = [g, p](double v) { return g(v * p); };
    im.x.fn.vmax = 1000;
    if (speed_cap > 0) im.x.fn.kinks.push_back(speed_cap / T / p);
    if (off > 0) im.x.fn.kinks.push_back((off * ms / T) / p);
    if (cap > 0 && A != 0) im.x.fn.kinks.push_back(((cap - S) / A + off) * ms / T / p);
    im.x.label = "leetmouse curve";
    if (speed_cap > 0)
        im.notes.push_back("leetmouse's speed cap also limits output speed; reproduced inside the curve");
    set_sens(c, preX * postX);
    c.yx_ratio = oc_u((preY * postY) / (preX * postX));
    im.default_rate = rate;
    im.rate_known = o.rate != 0;
    return true;
}

// Reads a /sys/module/<name>/parameters style directory into lower-case kv.
inline bool read_param_dir(const std::string& dir, std::map<std::string, std::string>& kv)
{
    static const char* names[] = {
        "AccelerationMode", "InputCap", "Sensitivity", "RatioYX", "OutputCap", "Offset", "PreScale", "Acceleration",
        "Exponent", "Midpoint", "Motivity", "UseSmoothing", "LutSize", "LutDataBuf", "RotationAngle",
        "AngleSnap_Threshold", "AngleSnap_Angle",
        "PreScaleX", "PreScaleY", "SpeedCap", "SensitivityCap", "PostScaleX", "PostScaleY",
        "SENS_MULT", "YX_RATIO", "INPUT_DPI", "ANGLE_ROTATION", "ACCEL", "OFFSET", "OUTPUT_CAP", "DECAY_RATE",
        "LIMIT", "GAMMA", "SMOOTH", "MOTIVITY", "SYNC_SPEED", "MODE" };
    bool any = false;
    for (auto n : names) {
        std::ifstream f(dir + "/" + n);
        if (!f) continue;
        std::stringstream ss;
        ss << f.rdbuf();
        kv[lower(n)] = ocp::trim(ss.str());
        any = true;
    }
    return any;
}

} // namespace ocimp
