// SPDX-License-Identifier: GPL-2.0-or-later
// Import curves from other tools into a OneCurve profile.
//  - YeetMouse / leetmouse .cfg (and the older ra-apply .cfg): LUT mode, exact.
//  - Raw Accel settings.json: lookup/no-accel exact; formula curves (classic,
//    natural, jump, power, synchronous) are compiled to a 257-point table with
//    Raw Accel's own formula code, and the table is what both systems run.
#pragma once
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "oc_rawaccel.hpp"
#include "oc_json.hpp"
#include "oc_profile.hpp"

namespace ocimp {

inline std::string read_file(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

inline uint32_t f32_bits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }

// ---------------------------------------------------------------- .cfg
inline bool from_cfg(const std::string& text, oc_profile& p, std::string& err, std::string& notes)
{
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        line = ocp::trim(line);
        auto eq = line.find('=');
        if (eq != std::string::npos) kv[ocp::trim(line.substr(0, eq))] = ocp::trim(line.substr(eq + 1));
    }
    if (kv["accelMode"] != "AccelMode_Lut" && kv["AccelerationMode"] != "6") {
        err = "only YeetMouse lookup-table (AccelMode_Lut) configs can be imported exactly; "
              "export the curve as a table first";
        return false;
    }
    auto num = [&](const char* k, double def) { auto it = kv.find(k); return it == kv.end() ? def : strtod(it->second.c_str(), nullptr); };
    struct { const char* k; double neutral; } must[] = {
        {"outCap", 0}, {"inCap", 0}, {"offset", 0}, {"preScale", 1}, {"rotation", 0}, {"as_threshold", 0}, {"as_angle", 0} };
    for (auto& m : must)
        if (num(m.k, m.neutral) != m.neutral) { err = std::string(m.k) + " is not neutral; OneCurve cannot model it exactly"; return false; }

    std::string data = kv["LUT_data"];
    std::vector<std::pair<double, double>> pts;
    std::stringstream ss(data);
    std::string pt;
    while (std::getline(ss, pt, ';')) {
        if (pt.empty()) continue;
        auto c = pt.find(',');
        if (c == std::string::npos) { err = "bad LUT point '" + pt + "'"; return false; }
        uint64_t xb, yb;
        if (!ocdec::parse_f64(pt.substr(0, c), xb) || !ocdec::parse_f64(pt.substr(c + 1), yb)) { err = "bad LUT number"; return false; }
        pts.push_back({ oc_d(xb), oc_d(yb) });
    }
    if (pts.size() < 2 || pts.size() > 257) { err = "LUT needs 2..257 points (has " + std::to_string(pts.size()) + ")"; return false; }

    oc_default_config(&p.cfg);
    p.cfg.x.mode = OC_MODE_LUT;
    p.cfg.x.velocity = 0;                          // YeetMouse LUT y = sensitivity
    p.cfg.x.length = (oc_u32)(pts.size() * 2);
    for (size_t i = 0; i < pts.size(); i++) {
        // same rounding as the previous Windows writer: decimal -> double -> float
        p.cfg.x.data[2 * i] = f32_bits((float)pts[i].first);
        p.cfg.x.data[2 * i + 1] = f32_bits((float)pts[i].second);
    }
    uint64_t sens = OC_F64_ONE, ratio = OC_F64_ONE;
    if (kv.count("sens") && !ocdec::parse_f64(kv["sens"], sens)) { err = "bad sens"; return false; }
    if (kv.count("ratioYX") && !ocdec::parse_f64(kv["ratioYX"], ratio)) { err = "bad ratioYX"; return false; }
    p.cfg.output_dpi = oc_mul(OC_F64_THOUSAND, sens);
    p.cfg.yx_ratio = ratio;
    p.cfg.polling_rate = 1000;
    oc_canonicalize(&p.cfg);
    p.name = "imported YeetMouse table";
    notes += "note: YeetMouse x units are counts/ms, kept as raw counts (dpi_normalize = 0); polling rate set to 1000 Hz, edit if your mouse differs\n";
    if (const char* e = oc_validate(&p.cfg)) { err = e; return false; }
    return true;
}

// ---------------------------------------------------------- settings.json
inline bool jnum(const ocjson::Value* v, double& out)
{
    if (!v || v->kind != ocjson::Value::Number) return false;
    uint64_t b;
    if (!ocdec::parse_f64(v->num, b)) return false;
    out = oc_d(b);
    return true;
}

inline bool jbool(const ocjson::Value* v, bool& out)
{
    if (!v || v->kind != ocjson::Value::Bool) return false;
    out = v->b;
    return true;
}

inline bool read_accel(const ocjson::Value* j, ra::accel_args& a, std::string& err)
{
    if (!j || j->kind != ocjson::Value::Object) { err = "missing accel parameters"; return false; }
    a = {};
    const ocjson::Value* m = j->get("mode");
    std::string mode = m && m->kind == ocjson::Value::String ? m->str : "";
    static const std::pair<const char*, ra::accel_mode> modes[] = {
        {"classic", ra::accel_mode::classic}, {"jump", ra::accel_mode::jump}, {"natural", ra::accel_mode::natural},
        {"synchronous", ra::accel_mode::synchronous}, {"power", ra::accel_mode::power},
        {"lut", ra::accel_mode::lookup}, {"noaccel", ra::accel_mode::noaccel} };
    bool found = false;
    for (auto& md : modes) if (mode == md.first) { a.mode = md.second; found = true; }
    if (!found) { err = "unknown accel mode '" + mode + "'"; return false; }
    jbool(j->get("Gain / Velocity"), a.gain);
    jnum(j->get("inputOffset"), a.input_offset);
    jnum(j->get("outputOffset"), a.output_offset);
    jnum(j->get("acceleration"), a.acceleration);
    jnum(j->get("decayRate"), a.decay_rate);
    jnum(j->get("gamma"), a.gamma);
    jnum(j->get("motivity"), a.motivity);
    jnum(j->get("exponentClassic"), a.exponent_classic);
    jnum(j->get("scale"), a.scale);
    jnum(j->get("exponentPower"), a.exponent_power);
    jnum(j->get("limit"), a.limit);
    jnum(j->get("syncSpeed"), a.sync_speed);
    jnum(j->get("smooth"), a.smooth);
    if (auto c = j->get("Cap / Jump")) { jnum(c->get("x"), a.cap.x); jnum(c->get("y"), a.cap.y); }
    if (auto cm = j->get("Cap mode"); cm && cm->kind == ocjson::Value::String) {
        if (cm->str == "in_out") a.cap_mode = ra::cap_mode::io;
        else if (cm->str == "input") a.cap_mode = ra::cap_mode::in;
        else a.cap_mode = ra::cap_mode::out;
    }
    if (auto d = j->get("data"); d && d->kind == ocjson::Value::Array) {
        if (d->arr.size() > ra::LUT_RAW_DATA_CAPACITY) { err = "lookup table too long"; return false; }
        for (size_t i = 0; i < d->arr.size(); i++) {
            uint64_t b;
            if (d->arr[i].kind != ocjson::Value::Number) { err = "bad table value"; return false; }
            uint32_t fb;
            if (!ocdec::parse_f32(d->arr[i].num, fb)) { err = "bad table value"; return false; }
            (void)b;
            std::memcpy(&a.data[i], &fb, 4);
        }
        a.length = (int)d->arr.size();
    }
    return true;
}

// Compile a Raw Accel formula curve into a 257-point sensitivity table.
inline bool compile_formula(const ra::accel_args& args, oc_accel_cfg& out, std::string& notes, const char* axis)
{
    ra::accel_union u = {};
    u.init(args);
    auto f = [&](double x) { return u.visit([&](auto& impl) { return impl(x, args); }, args); };
    const int N = 257;
    const double xmax = 400.0;              // counts/ms (or in/s with DPI normalisation)
    std::vector<double> xs(N);
    for (int i = 0; i < N; i++) {           // dense near zero, where curves bend most
        double t = (double)i / (N - 1);
        xs[i] = xmax * t * t;
    }
    std::memset(&out, 0, sizeof(out));
    out.mode = OC_MODE_LUT;
    out.velocity = 0;
    out.length = 2 * N;
    for (int i = 0; i < N; i++) {
        float x = (float)xs[i];
        if (i && !(x > (float)xs[i - 1])) x = nextafterf((float)xs[i - 1], 1e30f);
        double y = f(x > 0 ? x : 1e-9);
        if (!std::isfinite(y)) { notes += "formula is not finite somewhere; cannot compile\n"; return false; }
        out.data[2 * i] = f32_bits(x);
        out.data[2 * i + 1] = f32_bits((float)y);
    }
    // measure the table against the formula, through OneCurve's own lookup
    oc_config probe;
    oc_default_config(&probe);
    probe.x = out;
    oc_canonicalize(&probe);
    double worst = 0, at = 0;
    for (int k = 0; k <= 20000; k++) {
        double x = 1e-3 * std::pow(xmax / 1e-3, k / 20000.0);
        // lerp between knots exactly like the driver (float knots)
        int lo = 0;
        float fx[2], fy[2];
        for (int i = 1; i < N; i++) {
            float xi; std::memcpy(&xi, &out.data[2 * i], 4);
            if (x < xi) { lo = i - 1; break; }
            lo = i - 1;
        }
        std::memcpy(&fx[0], &out.data[2 * lo], 4); std::memcpy(&fy[0], &out.data[2 * lo + 1], 4);
        std::memcpy(&fx[1], &out.data[2 * lo + 2], 4); std::memcpy(&fy[1], &out.data[2 * lo + 3], 4);
        double t = (x - fx[0]) / (double)(fx[1] - fx[0]);
        double y = fy[0] + t * (fy[1] - fy[0]);
        double r = f(x);
        double e = std::fabs(y - r) / (std::fabs(r) > 1e-9 ? std::fabs(r) : 1e-9);
        if (e > worst) { worst = e; at = x; }
    }
    char b[200];
    snprintf(b, sizeof b, "note: %s formula compiled to a 257-point table up to %g; max deviation from the formula %.4f%% (at %.3g)\n",
             axis, xmax, worst * 100, at);
    notes += b;
    return true;
}

inline bool accel_to_oc(const ra::accel_args& a, oc_accel_cfg& out, std::string& err, std::string& notes, const char* axis)
{
    std::memset(&out, 0, sizeof(out));
    if (a.mode == ra::accel_mode::noaccel) { out.mode = OC_MODE_NOACCEL; return true; }
    if (a.mode == ra::accel_mode::lookup) {
        if (a.length < 4 || a.length > OC_LUT_CAP || (a.length & 1)) { err = "lookup table needs 2..257 points"; return false; }
        out.mode = OC_MODE_LUT;
        out.velocity = a.gain;
        out.length = (oc_u32)a.length;
        std::memcpy(out.data, a.data, 4 * a.length);
        return true;
    }
    if (!compile_formula(a, out, notes, axis)) { err = "could not compile the formula curve"; return false; }
    return true;
}

inline bool from_settings_json(const std::string& text, oc_profile& p, std::string& err, std::string& notes)
{
    ocjson::Value root;
    if (!ocjson::parse(text, root, err)) { err = "settings.json: " + err; return false; }
    const ocjson::Value* profiles = root.get("profiles");
    if (!profiles || profiles->kind != ocjson::Value::Array || profiles->arr.empty()) { err = "settings.json has no profiles"; return false; }
    if (profiles->arr.size() > 1) notes += "note: settings.json has several profiles; importing the first one\n";
    const ocjson::Value& pj = profiles->arr[0];

    oc_default_config(&p.cfg);
    if (auto n = pj.get("name"); n && n->kind == ocjson::Value::String) p.name = n->str;
    double d;
    auto set = [&](const ocjson::Value* v, oc_f64& field) { if (jnum(v, d)) field = oc_u(d); };
    if (auto v = pj.get("Stretches domain for horizontal vs vertical inputs")) { set(v->get("x"), p.cfg.domain_x); set(v->get("y"), p.cfg.domain_y); }
    if (auto v = pj.get("Stretches accel range for horizontal vs vertical inputs")) { set(v->get("x"), p.cfg.range_x); set(v->get("y"), p.cfg.range_y); }
    set(pj.get("Output DPI"), p.cfg.output_dpi);
    set(pj.get("Y/X output DPI ratio (vertical sens multiplier)"), p.cfg.yx_ratio);
    set(pj.get("L/R output DPI ratio (left sens multiplier)"), p.cfg.lr_ratio);
    set(pj.get("U/D output DPI ratio (up sens multiplier)"), p.cfg.ud_ratio);
    set(pj.get("Degrees of rotation"), p.cfg.rotation_deg);
    set(pj.get("Input Speed Cap"), p.cfg.speed_max);
    double snap = 0;
    jnum(pj.get("Degrees of angle snapping"), snap);
    if (snap != 0) notes += "warning: angle snapping is dropped (it needs atan() in the driver, which is not reproducible)\n";

    bool whole = true;
    double lp = 2, h1 = 0, h2 = 0, h3 = 0;
    if (auto s = pj.get("Input speed calculation parameters")) {
        jbool(s->get("Whole/combined accel (set false for 'by component' mode)"), whole);
        jnum(s->get("lpNorm"), lp);
        jnum(s->get("Time in ms after which an input is weighted at half its original value."), h1);
        jnum(s->get("Time in ms after which scale is weighted at half its original value."), h2);
        jnum(s->get("Time in ms after which an output is weighted at half its original value."), h3);
    }
    if (h1 > 0 || h2 > 0 || h3 > 0) notes += "warning: smoothing is dropped (it needs pow() in the driver, which is not reproducible)\n";
    if (!whole) p.cfg.dist_mode = OC_DIST_SEPARATE;
    else if (lp >= ra::MAX_NORM || lp <= 0) p.cfg.dist_mode = OC_DIST_MAX;
    else {
        if (lp != 2) notes += "warning: Lp norm " + std::to_string(lp) + " replaced by euclidean (2)\n";
        p.cfg.dist_mode = OC_DIST_WHOLE;
    }
    if (p.cfg.dist_mode != OC_DIST_SEPARATE && p.cfg.range_x != p.cfg.range_y) {
        notes += "warning: different X/Y range weights in whole mode need atan(); using the X weight for both\n";
        p.cfg.range_y = p.cfg.range_x;
    }

    ra::accel_args ax, ay;
    if (!read_accel(pj.get("Whole or horizontal accel parameters"), ax, err)) return false;
    if (!accel_to_oc(ax, p.cfg.x, err, notes, p.cfg.dist_mode == OC_DIST_SEPARATE ? "horizontal" : "curve")) return false;
    if (p.cfg.dist_mode == OC_DIST_SEPARATE) {
        if (!read_accel(pj.get("Vertical accel parameters"), ay, err)) return false;
        if (!accel_to_oc(ay, p.cfg.y, err, notes, "vertical")) return false;
    }

    p.cfg.polling_rate = 1000;
    if (auto dc = root.get("defaultDeviceConfig")) {
        double dpi = 0, rate = 0;
        jnum(dc->get("DPI (normalizes input speed unit: counts/ms -> in/s)"), dpi);
        jnum(dc->get("Polling rate Hz (keep at 0 for automatic adjustment)"), rate);
        p.cfg.dpi = (int)dpi;
        if (rate >= OC_POLL_MIN && rate <= OC_POLL_MAX) p.cfg.polling_rate = (int)rate;
        else notes += "note: polling rate not set in settings.json; using 1000 Hz (edit polling_rate to match the mouse)\n";
        bool lock = false;
        jbool(dc->get("Use constant time interval based on polling rate"), lock);
        if (!lock) notes += "note: Raw Accel was measuring report timing; OneCurve always uses the fixed interval on both systems\n";
    }
    oc_direction(p.cfg.rotation_deg, &p.cfg.rot_x, &p.cfg.rot_y);
    oc_canonicalize(&p.cfg);
    if (const char* e = oc_validate(&p.cfg)) { err = e; return false; }
    return true;
}

} // namespace ocimp

inline bool oc_import(const std::string& path, oc_profile& p, std::string& err, std::string& notes)
{
    std::string text = ocimp::read_file(path);
    if (text.empty()) { err = "cannot read " + path; return false; }
    size_t i = text.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
    if (i != std::string::npos && text[i] == '{') return ocimp::from_settings_json(text, p, err, notes);
    if (text.find("LUT_data") != std::string::npos || text.find("accelMode") != std::string::npos)
        return ocimp::from_cfg(text, p, err, notes);
    err = "unknown format (expected a YeetMouse .cfg or a Raw Accel settings.json)";
    return false;
}
