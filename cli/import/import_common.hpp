// SPDX-License-Identifier: GPL-2.0-or-later
// Shared representation for every importer: the source tool's pipeline is
// reduced to OneCurve's (Raw Accel's) pipeline - fixed report interval, speed,
// table(s), output scale, Y/X ratio, rotation - and each curve is either an
// exact table or a function that oc_fit compiles into a table.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "oc_rawaccel.hpp"
#include "../oc_profile.hpp"
#include "oc_fit.hpp"

namespace ocimp {

struct Options {
    std::string from;          // force a format ("" = detect)
    std::string profile;       // profile name inside multi-profile files
    int rate = 0;              // polling rate override (0 = from file or 1000)
    int dpi = 0;               // mouse DPI (advisory / for formats that need it)
    double max_speed = 0;      // fit range override (counts/ms)
    bool velocity = false;     // generic point lists: y is output speed
    bool driver_math = false;  // YeetMouse/maccel: copy the driver's fixed-point output, not the formula
};

// One curve: exact table, or a function to compile.
struct AxisCurve {
    bool none = false;                 // no acceleration (multiplier 1)
    bool exact = false;
    oc_accel_cfg table{};              // valid when exact
    ocfit::Curve fn;                   // valid when !exact && !none
    std::string label = "curve";
};

struct Import {
    std::string source;                // human description of what was read
    oc_profile p;                      // non-curve fields filled by the importer
    AxisCurve x, y;                    // y only used with OC_DIST_SEPARATE
    std::vector<std::string> notes;    // informational
    std::vector<std::string> warnings; // something could not be carried over
    int default_rate = 1000;
    bool rate_known = false;
};

inline std::string lower(std::string s)
{
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

inline std::string read_file(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

inline bool to_double(const std::string& s0, double& out)
{
    std::string s = ocp::trim(s0);
    while (!s.empty() && (s.back() == 'f' || s.back() == 'F' || s.back() == ';' || s.back() == ',')) s.pop_back();
    if (s.empty()) return false;
    uint64_t b;
    if (ocdec::parse_f64(s, b)) { out = oc_d(b); return std::isfinite(out); }
    char* end = nullptr;
    out = strtod(s.c_str(), &end);
    return end && *end == 0 && std::isfinite(out);
}

inline std::string fmt(double v)
{
    char b[64];
    snprintf(b, sizeof b, "%.10g", v);
    return b;
}

// key = value / key=value / #define KEY value, comments with // or #.
inline std::map<std::string, std::string> parse_kv(const std::string& text, bool lowercase_keys = true)
{
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        auto cpos = line.find("//");
        if (cpos != std::string::npos) line.resize(cpos);
        line = ocp::trim(line);
        if (line.empty()) continue;
        std::string k, v;
        if (line.rfind("#define", 0) == 0) {
            std::istringstream ls(line.substr(7));
            ls >> k;
            std::getline(ls, v);
        } else {
            if (line[0] == '#') continue;
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            k = line.substr(0, eq);
            v = line.substr(eq + 1);
        }
        k = ocp::trim(k);
        v = ocp::trim(v);
        if (lowercase_keys) k = lower(k);
        if (!k.empty()) kv[k] = v;
    }
    return kv;
}

// Exact table from points, with the source's extrapolation semantics.
// tail: 'l' = linear extrapolation (Raw Accel, YeetMouse, libinput), 'f' = flat.
inline bool exact_table(const std::vector<std::pair<double, double>>& pts0, bool velocity, char tail,
                        AxisCurve& out, std::string& err, std::vector<std::string>& notes)
{
    std::vector<std::pair<double, double>> pts = pts0;
    if (pts.size() < 2) { err = "a table needs at least 2 points"; return false; }
    for (size_t i = 1; i < pts.size(); i++)
        if (!(pts[i].first > pts[i - 1].first)) { err = "table x values must increase (at x = " + fmt(pts[i].first) + ")"; return false; }
    if (pts[0].first < 0) { err = "table x values must be >= 0"; return false; }
    if (tail == 'f' && pts.back().second != pts[pts.size() - 2].second) {
        double nx = pts.back().first * 1.0001 + 1e-6;
        pts.push_back({ nx, pts.back().second });
    }
    // drop interior points that lie exactly on the line through their neighbours
    if (pts.size() > OC_LUT_CAP / 2) {
        std::vector<std::pair<double, double>> keep{ pts[0] };
        for (size_t i = 1; i + 1 < pts.size(); i++) {
            auto a = keep.back(), b = pts[i], c = pts[i + 1];
            float fa = (float)a.second, fb = (float)b.second, fc = (float)c.second;
            double t = ((double)(float)b.first - (float)a.first) / ((double)(float)c.first - (float)a.first);
            double lerp = fa + (fc - (double)fa) * t;
            if (std::fabs(lerp - fb) > 0.5 * std::fabs(std::nextafter(fb, 1e30f) - fb)) keep.push_back(b);
        }
        keep.push_back(pts.back());
        if (keep.size() < pts.size())
            notes.push_back("dropped " + std::to_string(pts.size() - keep.size()) +
                            " table points that lie exactly on straight segments (no change to the curve)");
        pts = keep;
    }
    if (pts.size() > OC_LUT_CAP / 2) {
        // too many genuinely different points: fit the source's own lerp
        auto src = pts;
        out.exact = false;
        out.fn.sens = [src, velocity](double x) {
            size_t n = src.size();
            if (x <= src[0].first) return velocity ? (x > 0 ? src[0].second / x : src[0].second / std::max(src[0].first, 1e-9)) : src[0].second;
            size_t hi = std::upper_bound(src.begin(), src.end(), x, [](double v, const std::pair<double, double>& p) { return v < p.first; }) - src.begin();
            size_t a = std::min(hi - 1, n - 2), b = a + 1;
            double t = (x - src[a].first) / (src[b].first - src[a].first);
            double y = src[a].second + (src[b].second - src[a].second) * t;
            return velocity ? y / x : y;
        };
        out.fn.vmax = src.back().first;
        out.fn.flat_tail = tail == 'f';
        notes.push_back("the source table has " + std::to_string(src.size()) +
                        " distinct points; Raw Accel holds 257, so it is refitted");
        return true;
    }
    std::memset(&out.table, 0, sizeof(out.table));
    out.exact = true;
    out.table.mode = OC_MODE_LUT;
    out.table.velocity = velocity;
    out.table.length = (oc_u32)(2 * pts.size());
    for (size_t i = 0; i < pts.size(); i++) {
        float fx = (float)pts[i].first;
        if (i && !(fx > ocfit::bits_f32(out.table.data[2 * i - 2]))) {
            err = "two table x values collapse to the same single-precision number near " + fmt(pts[i].first);
            return false;
        }
        out.table.data[2 * i] = ocfit::f32_bits(fx);
        out.table.data[2 * i + 1] = ocfit::f32_bits((float)pts[i].second);
    }
    return true;
}

inline void set_sens(oc_config& c, double sens) { c.output_dpi = oc_u(1000.0 * sens); }

inline void set_rotation(oc_config& c, double degrees)
{
    c.rotation_deg = oc_u(degrees);
    oc_direction(c.rotation_deg, &c.rot_x, &c.rot_y);
}

// Turns the Import into a validated profile; compiles function curves.
inline bool finalize(Import& im, const Options& o, std::string& err)
{
    oc_config& c = im.p.cfg;
    c.polling_rate = o.rate ? o.rate : im.default_rate;
    if (!o.rate && !im.rate_known)
        im.notes.push_back("polling rate set to " + std::to_string(c.polling_rate) +
                           " Hz; use --rate to match your mouse (both systems use this fixed report interval)");
    if (o.dpi) im.p.mouse_dpi = o.dpi;
    double ips = (c.dpi > 0 ? 1000.0 / c.dpi : 1.0) * c.polling_rate / 1000.0;
    auto one = [&](AxisCurve& a, oc_accel_cfg& dst, bool yaxis) -> bool {
        if (a.none) { std::memset(&dst, 0, sizeof(dst)); dst.mode = OC_MODE_NOACCEL; return true; }
        if (a.exact) { dst = a.table; im.notes.push_back(a.label + ": exact table, " + std::to_string(a.table.length / 2) + " points"); return true; }
        a.fn.ips = ips;
        a.fn.dist = (int)c.dist_mode;
        a.fn.wx = oc_d(yaxis ? c.domain_y : c.domain_x);
        a.fn.wy = oc_d(yaxis ? c.domain_x : c.domain_y);
        // vmax is given in raw counts/ms; the table's x is DPI-normalised when c.dpi is set
        if (o.max_speed > 0) a.fn.vmax = o.max_speed;
        if (!(a.fn.vmax > 0)) a.fn.vmax = 1000;
        if (c.dpi > 0) a.fn.vmax *= 1000.0 / c.dpi;
        ocfit::Result r;
        if (!ocfit::compile(a.fn, r, err)) { err = a.label + ": " + err; return false; }
        dst = r.cfg;
        im.notes.push_back(ocfit::describe(r, a.label.c_str()));
        if (r.max_err > 1e-3)
            im.warnings.push_back(a.label + ": the table is more than 0.1% away from the original curve somewhere; "
                                  "try --max-speed to focus the 257 points on the speeds you use");
        return true;
    };
    if (!one(im.x, c.x, false)) return false;
    if (c.dist_mode == OC_DIST_SEPARATE) { if (!one(im.y, c.y, true)) return false; }
    else std::memset(&c.y, 0, sizeof(c.y));
    oc_canonicalize(&c);
    if (const char* e = oc_validate(&c)) { err = std::string("result is not valid: ") + e; return false; }
    return true;
}

inline Import new_import(const std::string& source)
{
    Import im;
    im.source = source;
    oc_default_config(&im.p.cfg);
    im.p.name = source;
    return im;
}

} // namespace ocimp
