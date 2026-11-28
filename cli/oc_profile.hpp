// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
// .ocp profile text <-> oc_config. One file, used unchanged on both systems.
#pragma once
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include "oc_core.h"
}
#include "oc_decimal.hpp"

struct oc_profile {
    oc_config cfg;
    std::string name = "OneCurve";
    int mouse_dpi = 0;          // advisory: the DPI the curve was made for
    std::string note;
};

namespace ocp {

inline std::string trim(std::string s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

inline bool parse_points(std::istream& in, oc_accel_cfg& a, int& lineno, std::string& err)
{
    std::string line;
    std::vector<std::pair<uint32_t, uint32_t>> pts;
    while (std::getline(in, line)) {
        lineno++;
        auto h = line.find('#');
        if (h != std::string::npos) line.resize(h);
        line = trim(line);
        if (line.empty()) continue;
        if (line == "end") break;
        for (auto& ch : line) if (ch == ',' || ch == ';' || ch == '\t') ch = ' ';
        std::istringstream ss(line);
        std::string xs, ys, extra;
        ss >> xs >> ys;
        if (ys.empty() || (ss >> extra)) { err = "line " + std::to_string(lineno) + ": expected 'x y'"; return false; }
        uint32_t x, y;
        if (!ocdec::parse_f32(xs, x) || !ocdec::parse_f32(ys, y)) { err = "line " + std::to_string(lineno) + ": bad number"; return false; }
        pts.push_back({ x, y });
    }
    if (pts.size() > OC_LUT_CAP / 2) { err = "more than 257 points"; return false; }
    a.length = (oc_u32)(pts.size() * 2);
    for (size_t i = 0; i < pts.size(); i++) { a.data[2 * i] = pts[i].first; a.data[2 * i + 1] = pts[i].second; }
    return true;
}

// Parses a profile; on error returns false and fills err.
inline bool parse(std::istream& in, oc_profile& p, std::string& err)
{
    oc_default_config(&p.cfg);
    std::map<std::string, std::string> kv;
    std::string line;
    int lineno = 0;
    bool have_x = false, have_y = false;
    while (std::getline(in, line)) {
        lineno++;
        if (lineno == 1 && line.size() >= 3 && (unsigned char)line[0] == 0xEF) line = line.substr(3); // BOM
        auto h = line.find('#');
        if (h != std::string::npos) line.resize(h);
        line = trim(line);
        if (line.empty()) continue;
        if (line == "points:" || line == "points_y:") {
            bool y = line == "points_y:";
            if (!parse_points(in, y ? p.cfg.y : p.cfg.x, lineno, err)) return false;
            (y ? have_y : have_x) = true;
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) { err = "line " + std::to_string(lineno) + ": expected key = value"; return false; }
        kv[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }

    auto take = [&](const char* k, std::string& out) { auto it = kv.find(k); if (it == kv.end()) return false; out = it->second; kv.erase(it); return true; };
    auto num = [&](const char* k, oc_f64& out) -> bool {
        std::string v; if (!take(k, v)) return true;
        if (!ocdec::parse_f64(v, out)) { err = std::string("bad number for ") + k + ": " + v; return false; }
        return true;
    };
    auto integer = [&](const char* k, int& out) -> bool {
        std::string v; if (!take(k, v)) return true;
        char* e; long n = strtol(v.c_str(), &e, 10);
        if (*e || v.empty()) { err = std::string("bad integer for ") + k; return false; }
        out = (int)n; return true;
    };

    std::string v;
    if (take("name", v)) p.name = v;
    if (take("note", v)) p.note = v;
    int rate = p.cfg.polling_rate, dpi = p.cfg.dpi;
    if (!integer("mouse_dpi", p.mouse_dpi) || !integer("polling_rate", rate) || !integer("dpi_normalize", dpi)) return false;
    p.cfg.polling_rate = rate;
    p.cfg.dpi = dpi;
    if (take("speed", v)) {
        if (v == "whole") p.cfg.dist_mode = OC_DIST_WHOLE;
        else if (v == "separate" || v == "per-axis") p.cfg.dist_mode = OC_DIST_SEPARATE;
        else if (v == "max") p.cfg.dist_mode = OC_DIST_MAX;
        else { err = "speed must be whole, separate or max"; return false; }
    }
    oc_f64 sens = OC_F64_ONE;
    if (!num("sens", sens)) return false;
    p.cfg.output_dpi = oc_mul(OC_F64_THOUSAND, sens);
    if (!num("output_dpi", p.cfg.output_dpi)) return false;
    if (!num("yx_ratio", p.cfg.yx_ratio) || !num("left_ratio", p.cfg.lr_ratio) || !num("up_ratio", p.cfg.ud_ratio) ||
        !num("rotation", p.cfg.rotation_deg) || !num("speed_min", p.cfg.speed_min) || !num("speed_max", p.cfg.speed_max) ||
        !num("domain_x", p.cfg.domain_x) || !num("domain_y", p.cfg.domain_y) ||
        !num("range_x", p.cfg.range_x) || !num("range_y", p.cfg.range_y))
        return false;
    oc_direction(p.cfg.rotation_deg, &p.cfg.rot_x, &p.cfg.rot_y);
    if (take("enabled", v)) p.cfg.enabled = (v == "1" || v == "yes" || v == "true");

    auto curve = [&](const char* ck, const char* ok, oc_accel_cfg& a, bool have) -> bool {
        std::string c = have ? "table" : "none", o = "sensitivity";
        take(ck, c);
        take(ok, o);
        if (c == "none") { std::memset(&a, 0, sizeof(a)); a.mode = OC_MODE_NOACCEL; return true; }
        if (c != "table") { err = std::string(ck) + " must be table or none"; return false; }
        if (!have) { err = std::string(ck) + " = table needs a points block"; return false; }
        a.mode = OC_MODE_LUT;
        if (o == "sensitivity") a.velocity = 0;
        else if (o == "velocity") a.velocity = 1;
        else { err = std::string(ok) + " must be sensitivity or velocity"; return false; }
        return true;
    };
    if (!curve("curve", "table_output", p.cfg.x, have_x)) return false;
    if (p.cfg.dist_mode == OC_DIST_SEPARATE) {
        if (have_y || kv.count("curve_y")) { if (!curve("curve_y", "table_output_y", p.cfg.y, have_y)) return false; }
        else p.cfg.y = p.cfg.x;
    } else if (have_y || kv.count("curve_y")) {
        err = "points_y / curve_y only apply with speed = separate"; return false;
    }
    if (!kv.empty()) { err = "unknown setting: " + kv.begin()->first; return false; }
    oc_canonicalize(&p.cfg);
    if (const char* e = oc_validate(&p.cfg)) { err = e; return false; }
    return true;
}

inline bool load(const std::string& path, oc_profile& p, std::string& err)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot open " + path; return false; }
    if (!parse(f, p, err)) { err = path + ": " + err; return false; }
    return true;
}

inline std::string F(oc_f64 v) { return ocdec::format_f64(v); }

inline void write_points(std::ostream& o, const oc_accel_cfg& a, const char* key)
{
    o << key << "\n";
    for (oc_u32 i = 0; i < a.length / 2; i++)
        o << "  " << ocdec::format_f32(a.data[2 * i]) << " " << ocdec::format_f32(a.data[2 * i + 1]) << "\n";
    o << "end\n";
}

inline std::string to_text(const oc_profile& p)
{
    const oc_config& c = p.cfg;
    std::ostringstream o;
    o << "# OneCurve profile. Apply the same file on Windows and Linux:\n"
         "#   onecurve apply <this file>\n"
         "# Both systems then run bit-identical arithmetic; compare the fingerprints.\n";
    o << "name = " << p.name << "\n";
    if (!p.note.empty()) o << "note = " << p.note << "\n";
    if (p.mouse_dpi) o << "mouse_dpi = " << p.mouse_dpi << "        # set the mouse to this DPI on both systems\n";
    o << "polling_rate = " << c.polling_rate << "   # mouse report rate; each report counts as 1000/rate ms\n";
    if (!c.enabled) o << "enabled = no\n";
    if (c.dpi) o << "dpi_normalize = " << c.dpi << "\n";
    o << "speed = " << (c.dist_mode == OC_DIST_SEPARATE ? "separate" : c.dist_mode == OC_DIST_MAX ? "max" : "whole") << "\n";
    oc_f64 sens = oc_div(c.output_dpi, OC_F64_THOUSAND);
    if (oc_mul(OC_F64_THOUSAND, sens) == c.output_dpi) o << "sens = " << F(sens) << "\n";
    else o << "output_dpi = " << F(c.output_dpi) << "\n";
    auto opt = [&](const char* k, oc_f64 v, oc_f64 def) { if (v != def) o << k << " = " << F(v) << "\n"; };
    opt("yx_ratio", c.yx_ratio, OC_F64_ONE);
    opt("left_ratio", c.lr_ratio, OC_F64_ONE);
    opt("up_ratio", c.ud_ratio, OC_F64_ONE);
    opt("rotation", c.rotation_deg, 0);
    opt("speed_min", c.speed_min, 0);
    opt("speed_max", c.speed_max, 0);
    opt("domain_x", c.domain_x, OC_F64_ONE);
    opt("domain_y", c.domain_y, OC_F64_ONE);
    opt("range_x", c.range_x, OC_F64_ONE);
    opt("range_y", c.range_y, OC_F64_ONE);
    auto curve = [&](const oc_accel_cfg& a, const char* ck, const char* ok, const char* pk) {
        if (a.mode == OC_MODE_NOACCEL) { o << ck << " = none\n"; return; }
        o << ck << " = table\n" << ok << " = " << (a.velocity ? "velocity" : "sensitivity") << "\n";
        o << "# x = speed in counts/ms (after dpi_normalize), y = " << (a.velocity ? "output speed" : "sensitivity multiplier") << "\n";
        write_points(o, a, pk);
    };
    curve(c.x, "curve", "table_output", "points:");
    if (c.dist_mode == OC_DIST_SEPARATE && std::memcmp(&c.x, &c.y, sizeof(c.x)))
        curve(c.y, "curve_y", "table_output_y", "points_y:");
    return o.str();
}

inline std::string fingerprint_str(const oc_config& c)
{
    oc_u64 h = oc_fingerprint(&c);
    char b[32];
    snprintf(b, sizeof b, "%04x-%04x-%04x-%04x", (unsigned)(h >> 48) & 0xffff, (unsigned)(h >> 32) & 0xffff,
             (unsigned)(h >> 16) & 0xffff, (unsigned)h & 0xffff);
    return b;
}

inline std::string summary(const oc_config& c)
{
    std::ostringstream o;
    auto D = [](oc_f64 v) { double d; std::memcpy(&d, &v, 8); return d; };
    o << "  state       " << (c.enabled ? "on" : "OFF (pass-through)") << "\n";
    o << "  timing      fixed " << F(oc_div(OC_F64_THOUSAND, oc_from_i32(c.polling_rate))) << " ms per report (" << c.polling_rate << " Hz lock)\n";
    o << "  speed       " << (c.dist_mode == OC_DIST_SEPARATE ? "per axis" : c.dist_mode == OC_DIST_MAX ? "whole (max)" : "whole (euclidean)")
      << (c.dpi ? ", input normalised from " + std::to_string(c.dpi) + " DPI" : ", raw counts/ms") << "\n";
    o << "  sens        " << F(oc_div(c.output_dpi, OC_F64_THOUSAND)) << "x";
    if (c.yx_ratio != OC_F64_ONE) o << ", y/x " << F(c.yx_ratio);
    if (c.rotation_deg != 0) o << ", rotation " << F(c.rotation_deg) << " deg";
    o << "\n";
    auto cv = [&](const oc_accel_cfg& a, const char* label) {
        o << "  " << label;
        if (a.mode == OC_MODE_NOACCEL) { o << "none (flat)\n"; return; }
        float x0, y0, x1, y1;
        std::memcpy(&x0, &a.data[0], 4); std::memcpy(&y0, &a.data[1], 4);
        std::memcpy(&x1, &a.data[a.length - 2], 4); std::memcpy(&y1, &a.data[a.length - 1], 4);
        char b[200];
        snprintf(b, sizeof b, "table, %u points, %s, x %g..%g, y %g..%g\n", a.length / 2,
                 a.velocity ? "velocity" : "sensitivity", x0, x1, y0, y1);
        o << b;
    };
    cv(c.x, c.dist_mode == OC_DIST_SEPARATE ? "curve x     " : "curve       ");
    if (c.dist_mode == OC_DIST_SEPARATE) cv(c.y, "curve y     ");
    (void)D;
    return o.str();
}

} // namespace ocp
