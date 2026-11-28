// SPDX-License-Identifier: GPL-2.0-or-later
// How far apart two profiles are: the per-report multiplier at every speed a
// report can have, and real strokes run through the exact core.
#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "oc_rawaccel.hpp"
#include "import/oc_fit.hpp"

namespace occmp {

// multiplier on raw counts for a report along x at raw speed v (counts/ms)
inline double mult(const oc_config& c, double v)
{
    if (!c.enabled) return 1;
    double dpi_f = c.dpi > 0 ? 1000.0 / c.dpi : 1.0;
    double s = v * dpi_f * oc_d(c.domain_x);
    double scale = 1;
    if (c.x.mode == OC_MODE_LUT) {
        std::vector<float> xs, ys;
        for (unsigned i = 0; i < c.x.length / 2; i++) {
            xs.push_back(ocfit::bits_f32(c.x.data[2 * i]));
            ys.push_back(ocfit::bits_f32(c.x.data[2 * i + 1]));
        }
        scale = ocfit::lut_eval(xs, ys, c.x.velocity, s);
        scale = (scale - 1) * oc_d(c.range_x) + 1;
    }
    return scale * dpi_f * oc_d(c.output_dpi) * 0.001;
}

struct Diff {
    double max_rel = 0, at = 0, a_at = 0, b_at = 0;   // multiplier
    long long max_counts = 0;                          // over 1000-report strokes
    int stroke_dx = 0;
    long long stroke_a = 0, stroke_b = 0;
};

inline Diff diff(const oc_config& a, const oc_config& b, double vmax = 1000)
{
    Diff d;
    double ips = a.polling_rate / 1000.0;
    auto check = [&](double v) {
        double x = mult(a, v), y = mult(b, v);
        double e = std::fabs(x - y) / std::max(std::fabs(x), 1e-6);
        if (e > d.max_rel) { d.max_rel = e; d.at = v; d.a_at = x; d.b_at = y; }
    };
    for (int i = 0; i <= 256; i++)
        for (int j = i; j <= 256; j++)
            if ((i || j) && std::sqrt(i * i + j * j) * ips <= vmax) check(std::sqrt(i * i + j * j) * ips);
    for (int i = 0; i <= 2000; i++) { double v = 256 * ips + (vmax - 256 * ips) * i / 2000; if (v > 0 && v <= vmax) check(v); }
    // strokes: 1000 identical reports of dx counts, through the real per-report code
    oc_params pa, pb;
    oc_prepare(&a, &pa);
    oc_prepare(&b, &pb);
    for (int dx = 1; dx <= 200 && dx * ips <= vmax; dx++) {
        oc_state sa{}, sb{};
        long long ta = 0, tb = 0;
        for (int k = 0; k < 1000; k++) {
            oc_i32 x1 = dx, y1 = 0, x2 = dx, y2 = 0;
            oc_process(&pa, &sa, &x1, &y1);
            oc_process(&pb, &sb, &x2, &y2);
            ta += x1; tb += x2;
        }
        if (std::llabs(ta - tb) > d.max_counts || (d.stroke_dx == 0)) {
            if (std::llabs(ta - tb) >= d.max_counts) { d.max_counts = std::llabs(ta - tb); d.stroke_dx = dx; d.stroke_a = ta; d.stroke_b = tb; }
        }
    }
    return d;
}

} // namespace occmp
