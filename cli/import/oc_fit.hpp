// SPDX-License-Identifier: GPL-2.0-or-later
// Compile any speed -> sensitivity function into a Raw Accel lookup table
// (<= 257 float knots, linear interpolation, linear extrapolation past the
// last knot - exactly how rawaccel.sys and onecurve.ko read a table).
//
// The table, not the formula, is what both systems then run, so Windows and
// Linux still agree bit for bit; the fit only decides how close that shared
// table is to the original tool's curve.
//
// With a fixed report interval the driver can only ever look up a discrete
// set of speeds: |(dx, dy)| * ips for integer counts. Up to a few hundred
// counts per report the fit is measured at exactly those speeds; above that
// they are dense, so a fine grid plus a search inside every table segment is
// used. The reported deviation is the worst case over all of them.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include "oc_core.h"
}

namespace ocfit {

inline uint32_t f32_bits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
inline float bits_f32(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

struct Curve {
    std::function<double(double)> sens;    // sensitivity multiplier at speed v (v >= 0)
    double vmax = 0;                       // fit up to this speed (table extrapolates beyond)
    std::vector<double> kinks;             // non-smooth points: always knots
    std::vector<double> steps;             // discontinuities: knots just below and above
    bool allow_velocity = true;            // may store y as output velocity if that fits better
    bool flat_tail = false;                // source holds the last value constant past vmax
    // how speeds arise (set by the importer's finalize step)
    double ips = 0;                        // speed of one count per report; 0 = unknown
    int dist = OC_DIST_WHOLE;              // whole / separate / max
    double wx = 1, wy = 1;                 // domain weights (wx = this axis in separate mode)
};

struct Result {
    oc_accel_cfg cfg{};
    double max_err = 0, at = 0;            // relative error at every speed the driver can see, up to vmax
    double tail_err = 0, tail_at = 0;      // relative error on (vmax, 4 vmax]
    int points = 0;
    bool velocity = false;
};

// Table reader with the driver's semantics (double replica, for measuring).
inline double lut_eval(const std::vector<float>& xs, const std::vector<float>& ys, bool velocity, double x)
{
    size_t n = xs.size();
    if (x <= 0) return velocity ? 0 : ys[0];
    size_t lo = std::upper_bound(xs.begin(), xs.end(), x,
                                 [](double v, float k) { return v < (double)k; }) - xs.begin();
    double y;
    if (lo == 0) {
        y = ys[0];
        if (velocity) y /= xs[0];
        return y;
    }
    size_t a = std::min(lo - 1, n - 2), b = a + 1;
    double t = (x - xs[a]) / (double)(xs[b] - xs[a]);
    y = ys[a] + (ys[b] - (double)ys[a]) * t;
    if (velocity) y /= x;
    return y;
}

inline double rel_err(double got, double want, double scale)
{
    double e = std::fabs(got - want) / std::max(std::fabs(want), scale);
    return std::isfinite(e) ? e : 1e30;
}

constexpr int REACH = 256;     // counts per report up to which speeds are enumerated exactly

// Every speed the driver can compute from reports of up to REACH counts.
inline std::vector<double> reachable(const Curve& c, double& covered)
{
    std::vector<double> g;
    covered = 0;
    if (!(c.ips > 0)) return g;
    if (c.dist == OC_DIST_SEPARATE) {
        for (int a = 1; a <= REACH; a++) g.push_back(a * c.wx * c.ips);
        covered = REACH * c.wx * c.ips;
    } else {
        bool sym = c.wx == c.wy;
        for (int a = 0; a <= REACH; a++)
            for (int b = sym ? a : 0; b <= REACH; b++) {
                if (!a && !b) continue;
                double x = a * c.wx, y = b * c.wy;
                g.push_back((c.dist == OC_DIST_MAX ? std::max(x, y) : std::sqrt(x * x + y * y)) * c.ips);
            }
        covered = REACH * std::min(c.wx, c.wy) * c.ips;
    }
    std::sort(g.begin(), g.end());
    g.erase(std::unique(g.begin(), g.end()), g.end());
    return g;
}

struct Grid {
    std::vector<double> v, want;   // sorted by v
    double covered = 0;            // below this, v holds every reachable speed
    double lo = 0;                 // slowest speed the driver can see
};

inline Grid make_grid(const Curve& c)
{
    Grid G;
    std::vector<double> g = reachable(c, G.covered);
    G.lo = g.empty() ? 1e-3 : g.front() * 0.999;
    double start = std::max(G.covered, G.lo);
    const int N = 4000;
    if (start < c.vmax) {
        for (int i = 0; i <= N; i++) g.push_back(start + (c.vmax - start) * i / N);
        for (int i = 0; i <= N; i++) g.push_back(start * std::pow(c.vmax / start, (double)i / N));
    }
    for (double k : c.kinks)
        for (double d : { -1e-4, -1e-6, 1e-6, 1e-4 }) {
            double v = k * (1 + d);
            if (v >= start && v <= c.vmax) g.push_back(v);
        }
    g.erase(std::remove_if(g.begin(), g.end(), [&](double v) { return !(v > 0) || v > c.vmax; }), g.end());
    std::sort(g.begin(), g.end());
    g.erase(std::unique(g.begin(), g.end()), g.end());
    G.v = g;
    return G;
}

// Knot positions with density ~ sqrt(|f''| / |f|) (equidistributes the
// interpolation error); M of them across the grid.
inline std::vector<double> density_knots(const std::vector<double>& x, const std::vector<double>& f, double scale, int M)
{
    std::vector<double> out;
    size_t n = x.size();
    if (n < 5 || M < 2) return out;
    std::vector<double> rho(n, 0);
    for (size_t i = 1; i + 1 < n; i++) {
        double h1 = x[i] - x[i - 1], h2 = x[i + 1] - x[i];
        if (!(h1 > 0 && h2 > 0)) continue;
        double d2 = 2 * ((f[i + 1] - f[i]) / h2 - (f[i] - f[i - 1]) / h1) / (h1 + h2);
        rho[i] = std::sqrt(std::fabs(d2) / std::max(std::fabs(f[i]), scale));
        if (!std::isfinite(rho[i])) rho[i] = 0;
    }
    std::vector<double> sorted(rho);
    std::sort(sorted.begin(), sorted.end());
    double clip = sorted[(size_t)(0.97 * (n - 1))];          // kinks/steps would grab every knot
    double mean = 0;
    for (auto& r : rho) { r = std::min(r, clip); mean += r; }
    mean /= n;
    if (!(mean > 0)) mean = 1;
    std::vector<double> cum(n, 0);
    for (size_t i = 1; i < n; i++)
        cum[i] = cum[i - 1] + (0.5 * (rho[i] + rho[i - 1]) + 0.05 * mean) * (x[i] - x[i - 1]);
    double total = cum.back();
    if (!(total > 0)) return out;
    size_t j = 0;
    for (int k = 1; k < M; k++) {
        double t = total * k / M;
        while (j + 2 < n && cum[j + 1] < t) j++;
        double a = cum[j], b = cum[j + 1];
        double fr = b > a ? (t - a) / (b - a) : 0;
        out.push_back(x[j] + fr * (x[j + 1] - x[j]));
    }
    return out;
}

inline bool fit_mode(const Curve& c, bool velocity, Grid G, double scale, Result& r, std::string& err,
                     const std::vector<double>& seed)
{
    std::vector<float> xs;
    auto add = [&](double x) { if (x >= 0 && x <= c.vmax) xs.push_back((float)x); };
    add(0);
    add(c.vmax);
    for (double k : c.kinks) add(k);
    for (double k : seed) add(k);
    for (double s : c.steps) {
        float f = (float)s;
        if (f > 0) { xs.push_back(std::nextafter(f, 0.0f)); xs.push_back(f); xs.push_back(std::nextafter(f, 1e30f)); }
    }
    std::sort(xs.begin(), xs.end());
    xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
    for (double st : c.steps) {          // keep each step's three knots adjacent
        float f = (float)st, lo = std::nextafter(f, 0.0f), hi = std::nextafter(f, 1e30f);
        xs.erase(std::remove_if(xs.begin(), xs.end(), [&](float x) { return x > lo && x < hi && x != f; }), xs.end());
    }
    const size_t cap = OC_LUT_CAP / 2 - (c.flat_tail ? 1 : 0);
    if (xs.size() > cap) { err = "curve has too many corners for one table"; return false; }
    auto yval = [&](float x) -> float {
        double s = c.sens(x);
        return (float)(velocity ? s * x : s);
    };
    std::vector<float> ys;
    for (float x : xs) ys.push_back(yval(x));
    if (velocity && xs[0] == 0) ys[0] = 0;   // velocity table: line through the origin

    std::vector<double> e(G.v.size());
    std::vector<char> dead(G.v.size(), 0);
    auto recompute = [&](double from, double to) {
        size_t i = std::lower_bound(G.v.begin(), G.v.end(), from) - G.v.begin();
        for (; i < G.v.size() && G.v[i] <= to; i++)
            e[i] = dead[i] ? 0 : rel_err(lut_eval(xs, ys, velocity, G.v[i]), G.want[i], scale);
    };
    auto insert_grid = [&](double v, double w) {
        size_t i = std::lower_bound(G.v.begin(), G.v.end(), v) - G.v.begin();
        if (i < G.v.size() && G.v[i] == v) return false;
        G.v.insert(G.v.begin() + i, v);
        G.want.insert(G.want.begin() + i, w);
        e.insert(e.begin() + i, 0);
        dead.insert(dead.begin() + i, 0);
        return true;
    };
    recompute(-1, 1e300);
    for (int round = 0;; round++) {
        while (xs.size() < cap) {
            size_t wi = std::max_element(e.begin(), e.end()) - e.begin();
            if (e.empty() || e[wi] < 2e-7) break;
            float nx = (float)G.v[wi];
            auto it = std::lower_bound(xs.begin(), xs.end(), nx);
            if (it != xs.end() && *it == nx) { dead[wi] = 1; e[wi] = 0; continue; }
            size_t pos = it - xs.begin();
            xs.insert(xs.begin() + pos, nx);
            ys.insert(ys.begin() + pos, yval(nx));
            double a = pos ? xs[pos - 1] : -1;
            double b = pos + 2 >= xs.size() ? 1e300 : xs[pos + 1];   // the last segment also covers extrapolation
            recompute(a, b);
        }
        if (round >= 8 || xs.size() >= cap) break;
        // Above the enumerated range, kinks can hide between grid points:
        // look inside every segment there and keep going while anything is off.
        size_t added = 0;
        for (size_t k = 0; k + 1 < xs.size(); k++) {
            double a = xs[k], b = xs[k + 1];
            if (b <= G.covered) continue;
            for (int j = 1; j < 32; j++) {
                double v = a + (b - a) * j / 32;
                if (v < std::max(G.lo, G.covered) || v > c.vmax) continue;
                double w = c.sens(v);
                if (!std::isfinite(w)) continue;
                if (rel_err(lut_eval(xs, ys, velocity, v), w, scale) > 2e-7 && insert_grid(v, w)) added++;
            }
        }
        if (!added) break;
        recompute(-1, 1e300);
    }
    // honest final number: grid plus a look inside every segment above the enumerated range
    r.max_err = 0; r.at = 0;
    auto measure = [&](double v, double w) {
        double er = rel_err(lut_eval(xs, ys, velocity, v), w, scale);
        if (er > r.max_err) { r.max_err = er; r.at = v; }
    };
    for (size_t i = 0; i < G.v.size(); i++) measure(G.v[i], G.want[i]);
    for (size_t k = 0; k + 1 < xs.size(); k++) {
        double a = xs[k], b = xs[k + 1];
        if (b <= G.covered) continue;
        for (int j = 1; j < 64; j++) {
            double v = a + (b - a) * j / 64;
            if (v < std::max(G.lo, G.covered) || v > c.vmax) continue;
            double w = c.sens(v);
            if (std::isfinite(w)) measure(v, w);
        }
    }
    if (c.flat_tail && ys[ys.size() - 1] != ys[ys.size() - 2] && !velocity) {
        // the source holds the last value: make the last segment flat
        xs.push_back(std::max(std::nextafter(xs.back(), 1e30f), (float)(c.vmax * 1.0001)));
        ys.push_back(ys.back());
    }
    r.tail_err = 0; r.tail_at = 0;
    for (int i = 1; i <= 400; i++) {
        double v = c.vmax * (1 + 3.0 * i / 400);
        double er = rel_err(lut_eval(xs, ys, velocity, v), c.sens(v), scale);
        if (er > r.tail_err) { r.tail_err = er; r.tail_at = v; }
    }
    std::memset(&r.cfg, 0, sizeof(r.cfg));
    r.cfg.mode = OC_MODE_LUT;
    r.cfg.velocity = velocity;
    r.cfg.length = (oc_u32)(2 * xs.size());
    for (size_t i = 0; i < xs.size(); i++) {
        if (!std::isfinite(ys[i]) || std::fabs(ys[i]) > 1e6) {
            err = "the curve leaves the driver's range (|y| <= 1e6) near speed " + std::to_string(xs[i]);
            return false;
        }
        r.cfg.data[2 * i] = f32_bits(xs[i]);
        r.cfg.data[2 * i + 1] = f32_bits(ys[i]);
    }
    r.points = (int)xs.size();
    r.velocity = velocity;
    return true;
}

inline bool compile_once(const Curve& c, Result& out, std::string& err)
{
    if (!(c.vmax > 0)) { err = "internal: no speed range"; return false; }
    Grid G = make_grid(c);
    if (G.v.empty()) { err = "no speeds to fit"; return false; }
    double top = 0;
    G.want.resize(G.v.size());
    for (size_t i = 0; i < G.v.size(); i++) {
        G.want[i] = c.sens(G.v[i]);
        if (!std::isfinite(G.want[i])) { err = "the curve is not finite at speed " + std::to_string(G.v[i]); return false; }
        top = std::max(top, std::fabs(G.want[i]));
    }
    double scale = std::max(1e-4 * std::min(1.0, top), 1e-12);   // relative error; floor far below any real sensitivity

    // smooth grid for the knot density estimate
    std::vector<double> dx, df, dv;
    for (int i = 0; i <= 3000; i++) {
        double v = G.lo * std::pow(c.vmax / G.lo, i / 3000.0);
        double f = c.sens(v);
        if (!std::isfinite(f)) continue;
        dx.push_back(v); df.push_back(f); dv.push_back(f * v);
    }
    std::vector<double> seed_s = density_knots(dx, df, scale, 200);
    std::vector<double> seed_v = density_knots(dx, dv, scale * std::max(1.0, c.vmax), 200);

    bool have = false;
    std::string e_first;
    auto consider = [&](bool vel, const std::vector<double>& seed) {
        if (vel && (!c.allow_velocity || c.flat_tail)) return;
        Result r;
        std::string e;
        if (!fit_mode(c, vel, G, scale, r, e, seed)) { if (e_first.empty()) e_first = e; return; }
        double score = r.max_err * (vel ? 1.5 : 1.0);     // prefer sensitivity tables unless velocity is clearly better
        double best = out.max_err * (out.velocity ? 1.5 : 1.0);
        if (!have || score < best) { out = r; have = true; }
    };
    consider(false, {});
    if (!have || out.max_err > 1e-6) consider(false, seed_s);
    if (!have || out.max_err > 1e-6) consider(true, {});
    if (!have || out.max_err > 1e-6) consider(true, seed_v);
    if (!have) { err = e_first; return false; }
    return true;
}

// As compile_once; if the curve grows past the driver's value range, the
// table is ended at a lower speed (it then extrapolates its last segment).
inline bool compile(const Curve& c0, Result& out, std::string& err)
{
    Curve c = c0;
    for (int i = 0; i < 40; i++) {
        if (compile_once(c, out, err)) return true;
        if (err.find("driver's range") == std::string::npos || c.vmax < 1) return false;
        c.vmax *= 0.7;
        c.flat_tail = false;
    }
    return false;
}

inline std::string describe(const Result& r, const char* what)
{
    char b[400];
    snprintf(b, sizeof b, "%s compiled to a %d-point %s table up to speed %g: max deviation %.5f%% (at %.4g)",
             what, r.points, r.velocity ? "velocity" : "sensitivity",
             (double)bits_f32(r.cfg.data[r.cfg.length - 2]), r.max_err * 100, r.at);
    std::string s = b;
    if (r.tail_err > 1e-4) {
        snprintf(b, sizeof b, "; past that it extrapolates (%.3f%% off by speed %.4g)", r.tail_err * 100, r.tail_at);
        s += b;
    }
    return s;
}

} // namespace ocfit
