// SPDX-License-Identifier: GPL-2.0-or-later
// Custom Curve (Pro): CCP 3.x ".ccurve" curves, CCP 3.x "p1.dat" driver data,
// and CustomCurve 4.x "profiles.json".
//
// Curve model (worked out from real files, no CCP code involved): the editor
// points are the control polygon of a uniform cubic B-spline in the (speed,
// sensitivity) plane; points flagged as corners ("1" in .ccurve, "|e" in 4.x)
// are tripled so the curve passes through them; the ends are clamped. CCP 3.x
// samples that curve at 501 + 1 evenly spaced speeds from 0 to the last corner
// and the driver interpolates linearly between the samples (that table is
// what p1.dat holds). Checked against a real p1.dat: the model reproduces all
// 502 samples to within 4e-5 (at most 0.012% of the sensitivity there).
#pragma once
#include "import_common.hpp"
#include "../oc_json.hpp"

namespace ocimp {

namespace ccp {

struct Spline {
    std::vector<std::pair<double, double>> C;     // expanded control points

    static Spline make(const std::vector<double>& xs, const std::vector<double>& ys, const std::vector<int>& corner)
    {
        Spline s;
        for (size_t i = 0; i < xs.size(); i++) {
            int k = corner[i] ? 3 : 1;
            for (int j = 0; j < k; j++) s.C.push_back({ xs[i], ys[i] });
        }
        auto f = s.C.front(), l = s.C.back();
        s.C.insert(s.C.begin(), 2, f);
        s.C.insert(s.C.end(), 2, l);
        return s;
    }

    std::pair<double, double> seg(size_t j, double t) const
    {
        double b0 = (1 - t) * (1 - t) * (1 - t) / 6;
        double b1 = (3 * t * t * t - 6 * t * t + 4) / 6;
        double b2 = (-3 * t * t * t + 3 * t * t + 3 * t + 1) / 6;
        double b3 = t * t * t / 6;
        return { b0 * C[j].first + b1 * C[j + 1].first + b2 * C[j + 2].first + b3 * C[j + 3].first,
                 b0 * C[j].second + b1 * C[j + 1].second + b2 * C[j + 2].second + b3 * C[j + 3].second };
    }

    double xmin() const { return C.front().first; }
    double xmax() const { return C.back().first; }

    // y at x (x within [xmin, xmax]); control x must be non-decreasing
    double y(double x) const
    {
        if (x <= xmin()) return C.front().second;
        if (x >= xmax()) return C.back().second;
        for (size_t j = 0; j + 3 < C.size(); j++) {
            double a = seg(j, 0).first, b = seg(j, 1).first;
            if (!(x >= a && x <= b) || !(b > a)) continue;
            double lo = 0, hi = 1;
            for (int it = 0; it < 80; it++) {
                double m = (lo + hi) / 2;
                if (seg(j, m).first < x) lo = m; else hi = m;
            }
            return seg(j, (lo + hi) / 2).second;
        }
        return C.back().second;
    }

    // end tangent slope dy/dx at the right end
    double right_slope() const
    {
        size_t n = C.size();
        for (size_t i = n - 1; i > 0; i--)
            if (C[i - 1].first != C[n - 1].first)
                return (C[n - 1].second - C[i - 1].second) / (C[n - 1].first - C[i - 1].first);
        return 0;
    }
};

inline bool nums(const std::string& line, std::vector<double>& out)
{
    out.clear();
    std::istringstream ss(line);
    std::string t;
    while (ss >> t) {
        double d;
        if (!to_double(t, d)) return false;
        out.push_back(d);
    }
    return true;
}

// p1.dat / .ccurve header: 3 lines per axis
struct Header {
    std::vector<double> xs[2], ys[2];
    std::vector<int> fl[2];
    std::vector<std::string> rest;   // settings lines
};

inline bool parse_header(const std::vector<std::string>& L, Header& h, std::string& err)
{
    if (L.size() < 6) { err = "too short for a Custom Curve file"; return false; }
    for (int a = 0; a < 2; a++) {
        std::vector<double> f;
        if (!nums(L[3 * a], h.xs[a]) || !nums(L[3 * a + 1], h.ys[a]) || !nums(L[3 * a + 2], f)) { err = "bad number in the curve lines"; return false; }
        if (h.xs[a].size() < 2 || h.xs[a].size() != h.ys[a].size() || f.size() != h.xs[a].size()) { err = "curve lines have different lengths"; return false; }
        for (double v : f) h.fl[a].push_back(v != 0);
        for (size_t i = 1; i < h.xs[a].size(); i++)
            if (h.xs[a][i] < h.xs[a][i - 1]) { err = "curve points are not in speed order"; return false; }
    }
    for (size_t i = 6; i < L.size() && i < 14; i++) {
        std::string t = ocp::trim(L[i]);
        if (t == "---") break;
        h.rest.push_back(t);
    }
    return true;
}

inline double table_end(const Header& h, int a)
{
    double e = h.xs[a].back();
    for (size_t i = 0; i < h.xs[a].size(); i++) if (h.fl[a][i]) e = h.xs[a][i];
    return e;
}

// settings lines after the curves (.ccurve: 7 lines; p1.dat has one extra "0.0 0.0" first)
inline void check_settings(const Header& h, Import& im, bool p1)
{
    static const char* defaults[] = { "0.0 0.0", "1.0 0.0 0 2.0 1000", "1 0.0", "100 0.001", "0", "0 0", "1.0", "1.0" };
    size_t off = p1 ? 0 : 1;
    for (size_t i = 0; i < h.rest.size() && i + off < 8; i++) {
        std::vector<double> got, def;
        if (!nums(h.rest[i], got) || !nums(defaults[i + off], def) || got != def) {
            im.warnings.push_back("Custom Curve settings line " + std::to_string(i + 7) + " ('" + h.rest[i] +
                                  "') differs from the defaults; only the curve itself is imported - check sensitivity/rotation by hand");
        }
    }
}

} // namespace ccp

inline std::vector<std::string> split_lines(const std::string& text)
{
    std::vector<std::string> L;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        L.push_back(line);
    }
    return L;
}

// CCP 3.x .ccurve (and the header part of p1.dat)
inline bool from_ccurve(const std::string& text, Import& im, std::string& err)
{
    auto L = split_lines(text);
    ccp::Header h;
    if (!ccp::parse_header(L, h, err)) return false;
    im.source = "Custom Curve Pro 3.x curve (.ccurve)";
    im.p.name = "imported from Custom Curve Pro";
    ccp::check_settings(h, im, false);
    bool same = h.xs[0] == h.xs[1] && h.ys[0] == h.ys[1] && h.fl[0] == h.fl[1];
    if (!same) {
        im.p.cfg.dist_mode = OC_DIST_SEPARATE;
        im.warnings.push_back("the horizontal and vertical curves differ; imported as per-axis curves (check that this matches how CCP applied them)");
    }
    for (int a = 0; a < (same ? 1 : 2); a++) {
        auto sp = ccp::Spline::make(h.xs[a], h.ys[a], h.fl[a]);
        double end = ccp::table_end(h, a);
        double step = end / 500;
        std::vector<std::pair<double, double>> pts;
        for (int i = 0; i <= 501; i++) pts.push_back({ i * step, sp.y(i * step) });
        AxisCurve& ax = a ? im.y : im.x;
        if (!exact_table(pts, false, 'f', ax, err, im.notes)) return false;
        ax.label = a ? "vertical curve" : (same ? "curve" : "horizontal curve");
        if (ax.exact) ax.label += " (CCP's 502-sample table rebuilt from the spline)";
    }
    im.notes.push_back("Custom Curve's spline rebuilt from the points (checked against CCP's own driver samples: within 0.012%); "
                       "if you have CCP's p1.dat for this curve, import that instead - it holds the exact samples");
    im.notes.push_back("x = counts/ms, y = sensitivity multiplier (Custom Curve units)");
    return true;
}

// CCP 3.x driver data: header + "<1/step>" lines + samples, "---" between axes
inline bool from_p1dat(const std::string& text, Import& im, std::string& err)
{
    auto L = split_lines(text);
    ccp::Header h;
    if (!ccp::parse_header(L, h, err)) return false;
    // find the sample section: after line 14 come 1/step for X and Y, then X samples, ---, Y samples
    if (L.size() < 20) { err = "p1.dat: no sample table"; return false; }
    double inv[2];
    if (!to_double(L[14], inv[0]) || !to_double(L[15], inv[1]) || !(inv[0] > 0) || !(inv[1] > 0)) { err = "p1.dat: bad sample spacing"; return false; }
    std::vector<double> s[2];
    int a = 0;
    for (size_t i = 16; i < L.size(); i++) {
        std::string t = ocp::trim(L[i]);
        if (t.empty()) continue;
        if (t == "---") { if (++a > 1) break; continue; }
        double d;
        if (!to_double(t, d)) { err = "p1.dat: bad sample '" + t + "'"; return false; }
        s[a].push_back(d);
    }
    if (s[0].size() < 2) { err = "p1.dat: no samples"; return false; }
    if (s[1].empty()) s[1] = s[0];
    im.source = "Custom Curve Pro 3.x driver data (p1.dat)";
    im.p.name = "imported from Custom Curve Pro (exact driver table)";
    ccp::check_settings(h, im, true);
    bool same = s[0] == s[1] && inv[0] == inv[1];
    if (!same) {
        im.p.cfg.dist_mode = OC_DIST_SEPARATE;
        im.warnings.push_back("the horizontal and vertical tables differ; imported as per-axis curves");
    }
    for (int k = 0; k < (same ? 1 : 2); k++) {
        std::vector<std::pair<double, double>> pts;
        for (size_t i = 0; i < s[k].size(); i++) pts.push_back({ i / inv[k], s[k][i] });
        AxisCurve& ax = k ? im.y : im.x;
        if (!exact_table(pts, false, 'f', ax, err, im.notes)) return false;
        ax.label = k ? "vertical curve" : (same ? "curve" : "horizontal curve");
    }
    im.notes.push_back("x = counts/ms, y = sensitivity multiplier (Custom Curve units)");
    return true;
}

// CustomCurve 4.x profiles.json
inline bool from_customcurve4(const ocjson::Value& root, Import& im, const Options& o, std::string& err)
{
    const ocjson::Value* profs = root.get("Profiles");
    if (!profs || profs->kind != ocjson::Value::Array || profs->arr.empty()) { err = "profiles.json has no profiles"; return false; }
    const ocjson::Value* pj = nullptr;
    std::string names;
    for (auto& p : profs->arr) {
        auto n = p.get("Name");
        std::string nm = n && n->kind == ocjson::Value::String ? n->str : "";
        names += (names.empty() ? "" : ", ") + ("'" + nm + "'");
        if (!o.profile.empty() && nm == o.profile) pj = &p;
    }
    if (!o.profile.empty() && !pj) { err = "no profile named '" + o.profile + "' (have " + names + ")"; return false; }
    if (!pj) {
        pj = &profs->arr[0];
        if (profs->arr.size() > 1) {
            // prefer a profile that is not the untouched default
            for (auto& p : profs->arr) {
                auto n = p.get("Name");
                if (n && n->kind == ocjson::Value::String && n->str != "New Profile") { pj = &p; break; }
            }
            auto n = pj->get("Name");
            im.notes.push_back("profiles.json holds " + names + "; imported '" + (n ? n->str : "") + "' (pick another with --profile NAME)");
        }
    }
    auto nm = pj->get("Name");
    im.source = "CustomCurve 4.x profile '" + std::string(nm && nm->kind == ocjson::Value::String ? nm->str : "") + "'";
    im.p.name = "imported from CustomCurve (" + std::string(nm && nm->kind == ocjson::Value::String ? nm->str : "") + ")";

    auto curve = [&](const ocjson::Value* cj, AxisCurve& ax, const char* label) -> bool {
        if (!cj || cj->kind != ocjson::Value::Object) { err = std::string("missing ") + label; return false; }
        auto pts = cj->get("Points");
        if (!pts || pts->kind != ocjson::Value::Array || pts->arr.size() < 2) { err = std::string(label) + " needs 2+ points"; return false; }
        std::vector<double> xs, ys;
        std::vector<int> fl;
        bool odd_tension = false;
        for (auto& p : pts->arr) {
            if (p.kind != ocjson::Value::String) { err = "bad curve point"; return false; }
            std::vector<std::string> f;
            std::string cur;
            for (char ch : p.str) { if (ch == '|') { f.push_back(cur); cur.clear(); } else cur += ch; }
            f.push_back(cur);
            double x, y, t = 0.5;
            if (f.size() < 2 || !to_double(f[0], x) || !to_double(f[1], y)) { err = "bad curve point '" + p.str + "'"; return false; }
            if (f.size() >= 3) to_double(f[2], t);
            if (t != 0.5) odd_tension = true;
            bool e = false;
            for (size_t i = 3; i < f.size(); i++) if (f[i] == "e") e = true;
            xs.push_back(x); ys.push_back(y); fl.push_back(e);
        }
        for (size_t i = 1; i < xs.size(); i++) if (xs[i] < xs[i - 1]) { err = "curve points are not in speed order"; return false; }
        if (odd_tension) im.warnings.push_back(std::string(label) + ": a point has tension != 0.5; tension is not modelled (0.5 assumed)");
        auto sp = ccp::Spline::make(xs, ys, fl);
        std::string lm = "Flat", rm = "Flat";
        double ls = 0, rs = 0;
        if (auto v = cj->get("LeftSlopeMode"); v && v->kind == ocjson::Value::String) lm = v->str;
        if (auto v = cj->get("RightSlopeMode"); v && v->kind == ocjson::Value::String) rm = v->str;
        if (auto v = cj->get("CustomLeftSlope"); v && v->kind == ocjson::Value::Number) to_double(v->num, ls);
        if (auto v = cj->get("CustomRightSlope"); v && v->kind == ocjson::Value::Number) to_double(v->num, rs);
        double x0 = sp.xmin(), x1 = sp.xmax(), y0 = sp.C.front().second, y1 = sp.C.back().second;
        double rslope = rm == "Linear" ? sp.right_slope() : rm == "Custom" ? rs : 0;
        double lslope = lm == "Custom" ? ls : 0;
        if (lm == "Linear") { lslope = 0; im.warnings.push_back(std::string(label) + ": left slope 'Linear' treated as flat"); }
        ax.fn.sens = [sp, x0, x1, y0, y1, rslope, lslope](double v) {
            if (v < x0) return y0 + lslope * (v - x0);
            if (v > x1) return y1 + rslope * (v - x1);
            return sp.y(v);
        };
        ax.fn.vmax = rslope == 0 ? x1 : std::max(1000.0, x1);
        ax.fn.flat_tail = rslope == 0;
        for (size_t i = 0; i < xs.size(); i++) if (fl[i]) ax.fn.kinks.push_back(xs[i]);
        ax.fn.kinks.push_back(x0);
        ax.fn.kinks.push_back(x1);
        ax.fn.allow_velocity = false;
        ax.label = label;
        return true;
    };
    std::string metric = "Euclidean";
    if (auto v = pj->get("InputSpeedMetric"); v && v->kind == ocjson::Value::String) metric = v->str;
    oc_config& c = im.p.cfg;
    std::string ml = lower(metric);
    if (ml == "euclidean") c.dist_mode = OC_DIST_WHOLE;
    else if (ml == "max" || ml == "chebyshev" || ml == "maximum") c.dist_mode = OC_DIST_MAX;
    else if (ml.find("component") != std::string::npos || ml.find("separate") != std::string::npos) c.dist_mode = OC_DIST_SEPARATE;
    else { c.dist_mode = OC_DIST_WHOLE; im.warnings.push_back("input speed metric '" + metric + "' replaced by euclidean"); }
    if (!curve(pj->get("XCurve"), im.x, c.dist_mode == OC_DIST_SEPARATE ? "horizontal curve" : "curve")) return false;
    if (c.dist_mode == OC_DIST_SEPARATE) {
        const ocjson::Value* yc = pj->get("YCurve");
        if (!curve(yc ? yc : pj->get("XCurve"), im.y, "vertical curve")) return false;
    } else if (pj->get("YCurve")) {
        im.warnings.push_back("a separate vertical curve exists; with euclidean speed only the horizontal (main) curve is used");
    }
    auto num = [&](const char* k) { double d = 0; if (auto v = pj->get(k); v && v->kind == ocjson::Value::Number) to_double(v->num, d); return d; };
    auto flag = [&](const char* k) { auto v = pj->get(k); return v && v->kind == ocjson::Value::Bool && v->b; };
    double rh = num("RotationHorizontal"), rv = num("RotationVertical");
    if (rh != 0 || rv != 0) {
        if (rh == rv) set_rotation(c, rh);
        else im.warnings.push_back("different horizontal/vertical rotations are not supported; rotation dropped");
    }
    if (num("AngleSnappingHorizontal") != 0 || num("AngleSnappingVertical") != 0) im.warnings.push_back("angle snapping dropped");
    if (num("InputSmoothingTimeMs") != 0 || num("OutputSmoothingTimeMs") != 0) im.warnings.push_back("smoothing dropped");
    if (num("HandAccelScale") != 0) im.warnings.push_back("hand acceleration dropped");
    if (num("BiasMode") != 0) im.warnings.push_back("bias (directional) curve dropped");
    if (flag("InvertHorizontal") || flag("InvertVertical")) im.warnings.push_back("axis inversion dropped");
    if (flag("UseMouseDpi")) im.warnings.push_back("'use mouse DPI' was on: Custom Curve's x unit may then be DPI-normalised; OneCurve keeps counts/ms");
    if (flag("NormalizeOutput")) im.warnings.push_back("'normalize output' dropped");
    if (!flag("UseFixedTiming")) im.notes.push_back("Custom Curve measured report timing; OneCurve uses the fixed interval on both systems");
    im.notes.push_back("CustomCurve 4.x uses the same point editor as 3.x; the spline model was verified on 3.x driver data");
    return true;
}

} // namespace ocimp
