// SPDX-License-Identifier: GPL-2.0-or-later
// Raw Accel settings.json (1.5 - 1.7 layout). Lookup tables and no-accel are
// carried over exactly; formula curves (classic, natural, jump, power,
// synchronous) are evaluated with Raw Accel's own formula code and compiled
// into a table, which both systems then run identically.
#pragma once
#include "import_common.hpp"
#include "../oc_json.hpp"

namespace ocimp {

inline bool jnum(const ocjson::Value* v, double& out)
{
    if (!v || v->kind != ocjson::Value::Number) return false;
    return to_double(v->num, out);
}

inline bool jbool(const ocjson::Value* v, bool& out)
{
    if (!v || v->kind != ocjson::Value::Bool) return false;
    out = v->b;
    return true;
}

inline bool ra_read_accel(const ocjson::Value* j, ra::accel_args& a, std::string& err)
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
    if (!found) { err = "unknown Raw Accel accel mode '" + mode + "'"; return false; }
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
            if (d->arr[i].kind != ocjson::Value::Number) { err = "bad table value"; return false; }
            uint32_t fb;
            if (!ocdec::parse_f32(d->arr[i].num, fb)) { err = "bad table value"; return false; }
            std::memcpy(&a.data[i], &fb, 4);
        }
        a.length = (int)d->arr.size();
    }
    return true;
}

inline bool ra_axis(const ra::accel_args& a, AxisCurve& out, std::string& err, const char* label)
{
    out.label = label;
    if (a.mode == ra::accel_mode::noaccel) { out.none = true; return true; }
    if (a.mode == ra::accel_mode::lookup) {
        if (a.length < 4 || a.length > OC_LUT_CAP || (a.length & 1)) { err = "lookup table needs 2..257 points"; return false; }
        std::memset(&out.table, 0, sizeof(out.table));
        out.exact = true;
        out.table.mode = OC_MODE_LUT;
        out.table.velocity = a.gain;
        out.table.length = (oc_u32)a.length;
        std::memcpy(out.table.data, a.data, 4 * a.length);
        return true;
    }
    struct Holder { ra::accel_union u = {}; };
    auto h = std::make_shared<Holder>();
    h->u.init(a);
    auto args = std::make_shared<ra::accel_args>(a);
    out.fn.sens = [h, args](double x) {
        double v = x > 1e-9 ? x : 1e-9;
        return h->u.visit([&](auto& impl) { return impl(v, *args); }, *args);
    };
    out.fn.vmax = 1000;
    for (double k : { a.input_offset, a.cap.x, a.sync_speed }) if (k > 0) out.fn.kinks.push_back(k);
    if (a.mode == ra::accel_mode::jump && a.smooth == 0 && a.cap.x > 0) out.fn.steps.push_back(a.cap.x);
    static const char* names[] = { "classic", "jump", "natural", "synchronous", "power", "lookup", "noaccel" };
    int mi = (int)a.mode;
    out.label = std::string(label) + " (Raw Accel " + (mi >= 0 && mi < 7 ? names[mi] : "?") + (a.gain ? ", gain" : "") + ")";
    return true;
}

inline bool from_rawaccel_json(const ocjson::Value& root, Import& im, const Options& o, std::string& err)
{
    const ocjson::Value* profiles = root.get("profiles");
    if (!profiles || profiles->kind != ocjson::Value::Array || profiles->arr.empty()) { err = "settings.json has no profiles"; return false; }
    const ocjson::Value* pj = &profiles->arr[0];
    std::string names;
    bool found = o.profile.empty();
    for (auto& p : profiles->arr) {
        auto n = p.get("name");
        std::string nm = n && n->kind == ocjson::Value::String ? n->str : "";
        names += (names.empty() ? "'" : ", '") + nm + "'";
        if (!o.profile.empty() && nm == o.profile) { pj = &p; found = true; }
    }
    if (!found) { err = "no profile named '" + o.profile + "' (have " + names + ")"; return false; }
    if (profiles->arr.size() > 1 && o.profile.empty())
        im.notes.push_back("settings.json has profiles " + names + "; imported the first (pick with --profile NAME)");

    oc_config& c = im.p.cfg;
    std::string pname = "Raw Accel";
    if (auto n = pj->get("name"); n && n->kind == ocjson::Value::String) pname = n->str;
    im.source = "Raw Accel settings.json, profile '" + pname + "'";
    im.p.name = "imported from Raw Accel (" + pname + ")";
    double d;
    auto set = [&](const ocjson::Value* v, oc_f64& field) { if (jnum(v, d)) field = oc_u(d); };
    if (auto v = pj->get("Stretches domain for horizontal vs vertical inputs")) { set(v->get("x"), c.domain_x); set(v->get("y"), c.domain_y); }
    if (auto v = pj->get("Stretches accel range for horizontal vs vertical inputs")) { set(v->get("x"), c.range_x); set(v->get("y"), c.range_y); }
    set(pj->get("Output DPI"), c.output_dpi);
    set(pj->get("Y/X output DPI ratio (vertical sens multiplier)"), c.yx_ratio);
    set(pj->get("L/R output DPI ratio (left sens multiplier)"), c.lr_ratio);
    set(pj->get("U/D output DPI ratio (up sens multiplier)"), c.ud_ratio);
    double rot = 0;
    if (jnum(pj->get("Degrees of rotation"), rot) && rot != 0) set_rotation(c, rot);
    set(pj->get("Input Speed Cap"), c.speed_max);
    double snap = 0;
    jnum(pj->get("Degrees of angle snapping"), snap);
    if (snap != 0) im.warnings.push_back("angle snapping dropped (it needs atan() in the driver, which cannot be made bit-identical)");

    bool whole = true;
    double lp = 2, h1 = 0, h2 = 0, h3 = 0;
    if (auto s = pj->get("Input speed calculation parameters")) {
        jbool(s->get("Whole/combined accel (set false for 'by component' mode)"), whole);
        jnum(s->get("lpNorm"), lp);
        jnum(s->get("Time in ms after which an input is weighted at half its original value."), h1);
        jnum(s->get("Time in ms after which scale is weighted at half its original value."), h2);
        jnum(s->get("Time in ms after which an output is weighted at half its original value."), h3);
    }
    if (h1 > 0 || h2 > 0 || h3 > 0) im.warnings.push_back("smoothing dropped (it needs pow() in the driver, which cannot be made bit-identical)");
    if (!whole) c.dist_mode = OC_DIST_SEPARATE;
    else if (lp >= ra::MAX_NORM || lp <= 0) c.dist_mode = OC_DIST_MAX;
    else {
        if (lp != 2) im.warnings.push_back("Lp norm " + fmt(lp) + " replaced by euclidean (2)");
        c.dist_mode = OC_DIST_WHOLE;
    }
    if (c.dist_mode != OC_DIST_SEPARATE && c.range_x != c.range_y) {
        im.warnings.push_back("different X/Y range weights in whole mode need atan(); using the X weight for both");
        c.range_y = c.range_x;
    }
    ra::accel_args ax, ay;
    if (!ra_read_accel(pj->get("Whole or horizontal accel parameters"), ax, err)) return false;
    if (!ra_axis(ax, im.x, err, c.dist_mode == OC_DIST_SEPARATE ? "horizontal curve" : "curve")) return false;
    if (c.dist_mode == OC_DIST_SEPARATE) {
        if (!ra_read_accel(pj->get("Vertical accel parameters"), ay, err)) return false;
        if (!ra_axis(ay, im.y, err, "vertical curve")) return false;
    }

    if (auto dc = root.get("defaultDeviceConfig")) {
        double dpi = 0, rate = 0;
        jnum(dc->get("DPI (normalizes input speed unit: counts/ms -> in/s)"), dpi);
        jnum(dc->get("Polling rate Hz (keep at 0 for automatic adjustment)"), rate);
        c.dpi = (int)dpi;
        if (dpi > 0) im.p.mouse_dpi = (int)dpi;
        if (rate >= OC_POLL_MIN && rate <= OC_POLL_MAX) { im.default_rate = (int)rate; im.rate_known = true; }
        bool lock = false;
        jbool(dc->get("Use constant time interval based on polling rate"), lock);
        if (!lock) im.notes.push_back("Raw Accel was measuring report timing; OneCurve always uses the fixed interval on both systems");
    }
    if (auto dv = root.get("devices"); dv && dv->kind == ocjson::Value::Array && !dv->arr.empty())
        im.notes.push_back("per-device entries in settings.json are ignored; the default device config was used");
    return true;
}

} // namespace ocimp
