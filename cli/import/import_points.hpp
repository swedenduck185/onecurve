// SPDX-License-Identifier: GPL-2.0-or-later
// libinput custom acceleration (Hyprland / sway / anything that passes
// "custom <step> <points...>" to libinput) and generic point lists
// (CSV/TSV/space separated "speed value" pairs from any tool or spreadsheet).
#pragma once
#include "import_common.hpp"

namespace ocimp {

// Finds "custom <step> <v0> <v1> ..." (libinput motion function). Also accepts
// Hyprland's "accel_profile = custom ..." and Lua "accel_profile = \"custom ...\"".
inline bool find_libinput_custom(const std::string& text, double& step, std::vector<double>& pts)
{
    std::string t = text;
    size_t at = 0;
    while ((at = t.find("custom", at)) != std::string::npos) {
        size_t i = at + 6;
        std::vector<double> v;
        for (;;) {
            while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == ',')) i++;
            size_t j = i;
            while (j < t.size() && (std::isdigit((unsigned char)t[j]) || t[j] == '.' || t[j] == '-' || t[j] == '+' || t[j] == 'e' || t[j] == 'E')) j++;
            if (j == i) break;
            double d;
            if (!to_double(t.substr(i, j - i), d)) break;
            v.push_back(d);
            i = j;
        }
        if (v.size() >= 3) { step = v[0]; pts.assign(v.begin() + 1, v.end()); return true; }
        at += 6;
    }
    return false;
}

inline bool from_libinput(const std::string& text, Import& im, std::string& err)
{
    double step;
    std::vector<double> v;
    if (!find_libinput_custom(text, step, v)) { err = "no libinput 'custom <step> <points...>' found"; return false; }
    if (!(step > 0)) { err = "libinput custom step must be > 0"; return false; }
    std::vector<std::pair<double, double>> pts;
    for (size_t i = 0; i < v.size(); i++) pts.push_back({ i * step, v[i] });
    im.source = "libinput custom acceleration (" + std::to_string(v.size()) + " points, step " + fmt(step) + ")";
    im.p.name = "imported from libinput custom acceleration";
    // libinput: x = device units/ms (no DPI normalisation), y = output speed,
    // linear interpolation, linear extrapolation past the last point.
    if (!exact_table(pts, true, 'l', im.x, err, im.notes)) return false;
    im.x.label = "libinput custom curve";
    im.notes.push_back("libinput applied the curve to unrounded deltas with measured timing; OneCurve uses the fixed interval and carries remainders like Raw Accel");
    im.warnings.push_back("set the compositor's own acceleration to flat with sensitivity 0 after switching, or the two will stack");
    return true;
}

// Generic: lines with two numbers. '#', '//' comments and a header line are ignored.
inline bool from_points(const std::string& text, Import& im, const Options& o, std::string& err)
{
    std::vector<std::pair<double, double>> pts;
    std::istringstream in(text);
    std::string line;
    int lineno = 0, skipped = 0;
    while (std::getline(in, line)) {
        lineno++;
        for (const char* c : { "#", "//" }) { auto h = line.find(c); if (h != std::string::npos) line.resize(h); }
        for (auto& ch : line) if (ch == ',' || ch == ';' || ch == '\t' || ch == '|') ch = ' ';
        std::istringstream ls(line);
        std::string a, b, extra;
        if (!(ls >> a)) continue;
        double x, y;
        if (!(ls >> b) || !to_double(a, x) || !to_double(b, y)) {
            if (pts.empty() && skipped == 0) { skipped++; continue; }     // header
            err = "line " + std::to_string(lineno) + ": expected 'speed value'";
            return false;
        }
        pts.push_back({ x, y });
    }
    if (pts.size() < 2) { err = "need at least 2 points"; return false; }
    im.source = "point list (" + std::to_string(pts.size()) + " points, y = " + (o.velocity ? "output speed" : "sensitivity") + ")";
    im.p.name = "imported point list";
    if (!exact_table(pts, o.velocity, 'l', im.x, err, im.notes)) return false;
    im.x.label = "point list";
    im.notes.push_back("x read as speed in counts/ms, y as " + std::string(o.velocity ? "output speed (--velocity)" : "sensitivity multiplier (use --velocity if y is output speed)") +
                       "; linear between points and past the last one (Raw Accel lookup-table rules)");
    return true;
}

} // namespace ocimp
