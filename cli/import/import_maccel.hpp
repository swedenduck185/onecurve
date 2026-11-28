// SPDX-License-Identifier: GPL-2.0-or-later
// maccel (github.com/Gnarus-G/maccel): live /sys/module/maccel/parameters,
// its reset scripts (/var/opt/maccel/resets/set_last_*_value.sh), or a
// "NAME = value" text file with decimal values.
// Curves follow driver/accel/{linear,natural,synchronous}.h and accel.h.
#pragma once
#include "import_common.hpp"
#include "../drivers/driver_eval.h"
#include "curve_models.hpp"

namespace ocimp {

// fixed: values are Q32.32 integers (sysfs / reset scripts); otherwise decimals,
// converted the way maccel's own CLI converts them (fpt_rconst).
// The curve is evaluated by maccel's own driver code (third_party/maccel).
inline bool from_maccel_kv(const std::map<std::string, std::string>& kv, bool fixed, const std::string& what,
                           Import& im, std::string& err, const Options& o = Options())
{
    oc_mc_params P{};
    auto get = [&](const char* k, int64_t& dst, double def) {
        auto it = kv.find(k);
        std::string v = it == kv.end() ? "" : ocp::trim(it->second);
        bool is_int = !v.empty() && v.find_first_not_of("-0123456789") == std::string::npos;
        if (v.empty()) { dst = oc_mc_from_double(def); return; }
        if (fixed || (is_int && v.size() >= 6)) {          // raw Q32.32 (a decimal that long would be absurd)
            if (!is_int) { double d; if (to_double(v, d)) dst = oc_mc_from_double(d); return; }
            dst = strtoll(v.c_str(), nullptr, 10);
            return;
        }
        double d;
        if (to_double(v, d)) dst = oc_mc_from_double(d);
    };
    get("sens_mult", P.sens_mult, 1);
    get("yx_ratio", P.yx_ratio, 1);
    get("input_dpi", P.input_dpi, 1000);
    get("angle_rotation", P.angle_rotation, 0);
    get("accel", P.accel, 0);
    get("offset", P.offset, 0);
    get("output_cap", P.output_cap, 0);
    get("decay_rate", P.decay_rate, 0.1);
    get("limit", P.limit, 1.5);
    get("gamma", P.gamma, 1);
    get("smooth", P.smooth, 0.5);
    get("motivity", P.motivity, 1.5);
    get("sync_speed", P.sync_speed, 5);
    P.mode = 0;
    auto mit = kv.find("mode");
    if (mit != kv.end()) {
        std::string m = lower(ocp::trim(mit->second));
        if (m == "0" || m == "linear") P.mode = 0;
        else if (m == "1" || m == "natural") P.mode = 1;
        else if (m == "2" || m == "synchronous") P.mode = 2;
        else if (m == "3" || m == "no_accel" || m == "noaccel") P.mode = 3;
        else { err = "unknown maccel MODE '" + m + "'"; return false; }
    }
    auto D = [](int64_t v) { return (double)v / 4294967296.0; };
    static const char* names[] = { "linear", "natural", "synchronous", "no accel" };
    im.source = "maccel " + what + ", mode " + names[P.mode];
    im.p.name = std::string("imported from maccel (") + names[P.mode] + ")";
    oc_config& c = im.p.cfg;
    double dpi = D(P.input_dpi), sens = D(P.sens_mult);
    if (!(dpi > 0)) { err = "maccel INPUT_DPI must be > 0"; return false; }
    if (P.mode == 2 && !(D(P.motivity) > 1 && D(P.sync_speed) > 0)) { err = "maccel synchronous needs MOTIVITY > 1 and SYNC_SPEED > 0"; return false; }
    oc_mc_setup(&P);
    oc_fixed_take_fault();
    if (sens == 0) { err = "maccel SENS_MULT is 0"; return false; }
    // maccel scales counts by 1000/INPUT_DPI before both the speed and the
    // output - the same as Raw Accel's DPI field.
    double dpi_r = std::round(dpi);
    double k = 1;                      // table x -> maccel's normalised speed
    if (dpi_r == dpi && dpi_r >= 1 && dpi_r <= 1e6) {
        c.dpi = (int)dpi_r;
        im.p.mouse_dpi = c.dpi;
        set_sens(c, sens);
    } else {
        k = 1000.0 / dpi;
        set_sens(c, sens * k);
    }
    if (P.mode == 3) im.x.none = true;
    else {
        ocmodel::Maccel M;
        M.mode = P.mode; M.accel = D(P.accel); M.offset = D(P.offset); M.out_cap = D(P.output_cap);
        M.decay = D(P.decay_rate); M.limit = D(P.limit); M.gamma = D(P.gamma); M.smooth = D(P.smooth);
        M.motivity = D(P.motivity); M.sync = D(P.sync_speed);
        if (o.driver_math) im.x.fn.sens = [sens, k](double v) { return oc_mc_sens(v * k) / sens; };
        else im.x.fn.sens = [M, k](double v) { return M.f(v * k); };
        im.x.fn.vmax = 1000;   // raw counts/ms (finalize converts)
        // where did the old driver's fixed-point math drift from its own formula?
        double worst = 0, at = 0, dv = 0, mv = 0;
        for (int i = 0; i <= 4000; i++) {
            double v = std::pow(10.0, -0.5 + 3.5 * i / 4000);     // raw counts/ms, 0.3 .. 1000
            double s = v * 1000.0 / dpi;                           // maccel's normalised speed
            double a = oc_mc_sens(s) / sens, b = M.f(s);
            double e = std::fabs(a - b) / std::max(std::fabs(b), 1e-4);
            if (e > worst) { worst = e; at = v; dv = a; mv = b; }
        }
        if (oc_fixed_take_fault()) {
            im.warnings.push_back("maccel's driver hits a divide error with these settings at some speed (in the kernel that is a crash)");
            worst = 0;
        }
        if (worst > 5e-3) {
            char b[400];
            snprintf(b, sizeof b, "your maccel driver's fixed-point math drifts from its own formula with these settings "
                     "(at %.4g counts/ms it applies %.6g x, the formula says %.6g x); %s", at, dv, mv,
                     o.driver_math ? "imported the driver's output (--driver-math)" : "imported the formula; --driver-math copies the driver's output instead");
            im.warnings.push_back(b);
        }
        double off = D(P.offset) / k;
        if (off > 0) im.x.fn.kinks.push_back(off);
        if (P.mode == 0 && D(P.output_cap) > 0 && D(P.accel) > 0) {
            // where accel*(s-o)^2/s reaches |cap-1|
            double cap = std::fabs(D(P.output_cap) - 1), a = D(P.accel), o = D(P.offset);
            double bq = -(2 * a * o + cap), disc = bq * bq - 4 * a * a * o * o;
            if (disc >= 0) im.x.fn.kinks.push_back((-bq + std::sqrt(disc)) / (2 * a) / k);
        }
        if (P.mode == 2) {
            double sm = D(P.smooth);
            if (sm == 0 || 0.5 / sm >= 16) {
                double gc = D(P.gamma) / std::log(D(P.motivity));
                im.x.fn.kinks.push_back(std::exp(std::log(D(P.sync_speed)) - 1 / gc) / k);
                im.x.fn.kinks.push_back(std::exp(std::log(D(P.sync_speed)) + 1 / gc) / k);
            }
        }
        im.x.label = std::string("maccel ") + names[P.mode] + " curve";
    }
    c.yx_ratio = oc_u(D(P.yx_ratio));
    if (P.angle_rotation != 0) set_rotation(c, D(P.angle_rotation));
    im.notes.push_back("curve = maccel's formula, exactly (its driver code is used to check for fixed-point drift)");
    im.notes.push_back("maccel truncates like Raw Accel and carries the remainder");
    return true;
}

// /var/opt/maccel/resets: files "set_last_NAME_value.sh" containing "echo V > .../NAME;"
inline bool read_maccel_resets(const std::string& dir, std::map<std::string, std::string>& kv)
{
    static const char* names[] = { "SENS_MULT", "YX_RATIO", "INPUT_DPI", "ANGLE_ROTATION", "ACCEL", "OFFSET",
                                   "OUTPUT_CAP", "DECAY_RATE", "LIMIT", "GAMMA", "SMOOTH", "MOTIVITY", "SYNC_SPEED", "MODE" };
    bool any = false;
    for (auto n : names) {
        std::ifstream f(dir + "/set_last_" + n + "_value.sh");
        if (!f) continue;
        std::string line;
        std::getline(f, line);
        std::istringstream ls(line);
        std::string echo, val;
        ls >> echo >> val;
        if (echo == "echo" && !val.empty()) { kv[lower(n)] = val; any = true; }
    }
    return any;
}

} // namespace ocimp
