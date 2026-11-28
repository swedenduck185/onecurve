// SPDX-License-Identifier: GPL-2.0-or-later
// The curves YeetMouse and maccel define, evaluated exactly (double precision).
//
// Both drivers compute these formulas in Q32.32 fixed point; normally the
// result agrees with the exact formula to ~1e-5, but for some settings their
// fixed-point pow/exp/tanh break down (values pinned at 1, spikes outside the
// curve's own range, a sign bug in YeetMouse's synchronous clamp). OneCurve
// imports the formula and uses the drivers' own code (third_party/, through
// drivers/driver_eval.h) only to tell the user where their old driver deviated.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace ocmodel {

// ---------------------------------------------------------------- YeetMouse
// Follows driver/accel_modes.c + accel.c (and its parameter checks), with the
// synchronous clamp as the YeetMouse GUI and Raw Accel define it (-1 / +1).
struct Yeet {
    enum Mode { Current = 0, Linear, Power, Classic, Motivity, Synchronous, Natural, Jump, Lut, CustomCurve };
    double sens = 1, out_cap = 0, in_cap = 0, offset = 0, pre = 1;
    double accel = 0.1, exponent = 1.8, midpoint = 1.3, motivity = 1.5;
    bool smooth = true;
    int mode = Linear;
    std::vector<std::pair<double, double>> lut;
    std::string invalid;

    double cap_x = 0, cap_y = 0, gain_constant = 0, sign = 1;
    double offset_x = 0, power_constant = 0;
    double r = 0, C0 = 0;
    double aux_accel = 0, aux_const = 0;
    double logMot = 0, gammaConst = 0, logSync = 0, sharp = 0, sharpRecip = 0, minSens = 0, maxSens = 0;
    bool useClamp = false;
    std::vector<double> sync;
    static constexpr int SS = -3, SE = 9, SN = 8, SCAP = (SE - SS) * SN + 1;

    double sync_legacy(double x) const
    {
        if (useClamp) {
            double L = gammaConst * (std::log(x) - logSync);
            if (L < -1) return minSens;
            if (L > 1) return maxSens;
            return std::exp(L * logMot);
        }
        if (x == accel) return 1;
        double delta = std::log(x) - logSync;
        double e = std::pow(std::tanh(std::pow(gammaConst * std::fabs(delta), sharp)), sharpRecip);
        if (delta < 0) e = -e;
        return std::exp(e * logMot);
    }

    void sync_build()
    {
        sync.clear();
        double sum = 0, prev = 0;
        for (int e = 0; e < SE - SS; ++e) {
            double es = std::ldexp(1.0, e + SS) / SN;
            for (int i = 0; i < SN; ++i) {
                double b = (i + SN) * es, iv = (b - prev) / 2;
                for (int p = 1; p <= 2; ++p) sum += sync_legacy(prev + p * iv) * iv;
                prev = b;
                sync.push_back(sum);
            }
        }
        double b = std::ldexp(1.0, SE), iv = (b - prev) / 2;
        for (int p = 1; p <= 2; ++p) sum += sync_legacy(prev + p * iv) * iv;
        sync.push_back(sum);
    }

    double sync_eval(double x) const
    {
        int e = std::min(std::max(std::ilogb(x), SS), SE - 1);
        double idxF = SN * ((e - SS) + (std::ldexp(x, -e) - 1));
        int idx = std::min((int)std::floor(idxF), SCAP - 2);
        if (idx >= 0) return (sync[idx] + (sync[idx + 1] - sync[idx]) * (idxF - idx)) / x;
        return sync[0] / std::ldexp(1.0, SS);
    }

    bool init()
    {
        double as1 = accel - 1, es1 = exponent - 1;
        switch (mode) {
        case Synchronous:
            if (motivity <= 1) { invalid = "synchronous needs motivity > 1"; return false; }
            logMot = std::log(motivity);
            gammaConst = exponent / logMot;
            logSync = std::log(accel);
            sharp = midpoint == 0 ? 16 : 0.5 / midpoint;
            sharpRecip = 1 / sharp;
            useClamp = sharp >= 16;
            minSens = 1 / motivity;
            maxSens = motivity;
            if (smooth) sync_build();
            break;
        case Linear:
            if (accel == 0) { invalid = "linear needs acceleration != 0"; return false; }
            if (smooth) {
                cap_y = midpoint - 1;
                if (cap_y != 0) {
                    if (cap_y < 0) { cap_y = -cap_y; sign = -1; }
                    cap_x = (cap_y / 2) / accel;
                }
                gain_constant = (-cap_y * cap_x) / 2;
            }
            break;
        case Classic:
            if (smooth && (exponent == 0 || es1 == 0)) { invalid = "classic with smoothing needs exponent != 0 and != 1"; return false; }
            if (smooth) {
                cap_y = midpoint - 1;
                if (cap_y != 0) {
                    if (cap_y < 0) { cap_y = -cap_y; sign = -1; }
                    cap_x = std::pow(cap_y / exponent, 1 / es1) / accel;
                }
                gain_constant = -((exponent - 1) / exponent) * (cap_y * cap_x);
            }
            break;
        case Natural:
            if (es1 == 0) { invalid = "natural needs exponent != 1"; return false; }
            if (accel == 0) { invalid = "natural needs acceleration != 0"; return false; }
            aux_accel = accel / std::fabs(es1);
            aux_const = -es1 / aux_accel;
            break;
        case Jump: {
            if (midpoint == 0) { invalid = "jump needs midpoint != 0"; return false; }
            double si = exponent * midpoint;
            r = si < 1 ? 0 : 2 * M_PI / si;
            double rm = r * midpoint;
            if (r == 0) C0 = 1;
            else if (rm < 16) C0 = as1 * (std::log(1 + std::exp(rm)) / r);
            else C0 = as1 * (rm / r);
            break;
        }
        case Power: {
            if (exponent == 0 || exponent == -1 || accel == 0) { invalid = "power needs exponent != 0, != -1 and acceleration != 0"; return false; }
            if (midpoint == 0 && !smooth) break;
            if (midpoint >= motivity && smooth) { invalid = "power: output offset (midpoint) above the smooth cap (motivity)"; return false; }
            if (midpoint / (accel * exponent) > 100) { invalid = "power: midpoint/(acceleration*exponent) > 100"; return false; }
            double ep1 = exponent + 1;
            if (midpoint != 0) {
                offset_x = std::pow(midpoint / ep1, 1 / exponent) / accel;
                power_constant = offset_x * (midpoint * exponent) / ep1;
            }
            if (smooth) {
                cap_y = motivity;
                if (cap_y > 0) cap_x = std::pow(cap_y / ep1, 1 / exponent) / accel;
                gain_constant = std::pow(accel * cap_x, exponent) * cap_x + power_constant - cap_x * cap_y;
            }
            break;
        }
        case Lut: case CustomCurve:
            if (lut.size() <= 1) { invalid = "LUT mode with no table"; return false; }
            if (lut[lut.size() - 1].first == lut[lut.size() - 2].first) { invalid = "LUT: last two x values equal"; return false; }
            for (size_t i = 1; i < lut.size(); i++)
                if (lut[i - 1].first > lut[i].first) { invalid = "LUT x values are not sorted"; return false; }
            break;
        case Motivity: case Current: break;
        default: invalid = "unknown acceleration mode"; return false;
        }
        return true;
    }

    double g(double s) const
    {
        switch (mode) {
        case Linear:
            if (smooth) return 1 + (s < cap_x ? sign * (s * accel) : sign * (gain_constant / s + cap_y));
            return 1 + s * accel;
        case Power: {
            if (s <= offset_x) return midpoint;
            auto core = [&](double x) { return power_constant == 0 ? std::pow(x * accel, exponent)
                                                                    : std::pow(x * accel, exponent) + power_constant / x; };
            if (smooth) {
                if (s < cap_x) return core(s);
                return cap_x == 0 ? cap_y : gain_constant / s + cap_y;
            }
            return core(s);
        }
        case Classic: {
            double a = std::pow(s * accel, exponent - 1);
            if (smooth) return s < cap_x ? sign * a + 1 : sign * (gain_constant / s + cap_y) + 1;
            return a + 1;
        }
        case Motivity:
            return 1 + (accel - 1) / (1 + std::exp(midpoint - s));
        case Synchronous:
            return smooth ? sync_eval(s) : sync_legacy(s);
        case Natural: {
            if (s <= midpoint) return 1;
            double n = midpoint - s, decay = std::exp(aux_accel * n);
            if (smooth) return ((exponent - 1) * (decay / aux_accel - n) + aux_const) / s + 1;
            return (exponent - 1) * (1 - (midpoint - decay * n) / s) + 1;
        }
        case Jump: {
            double ea = r * (midpoint - s), D = std::exp(ea);
            if (smooth) {
                if (r != 0) {
                    double nl = ea > 16 ? ea : std::log(1 + D);
                    return ((accel - 1) * (s + nl / r) - C0) / s + 1;
                }
                if (s <= midpoint) return 1;
                return (accel - 1) * (s - midpoint) / s + 1;
            }
            if (r != 0) return (accel - 1) / (1 + D) + 1;
            return s <= midpoint ? 1 : accel;
        }
        case Lut: case CustomCurve: {
            const auto& L = lut;
            if (s < L[0].first) return L[0].second;
            size_t best = std::lower_bound(L.begin(), L.end(), s, [](const std::pair<double, double>& q, double v) { return q.first < v; }) - L.begin();
            if (best >= L.size()) best = L.size() - 1;
            size_t idx = std::min(best == 0 ? 0 : best - 1, L.size() - 2);
            double t = (s - L[idx].first) / (L[idx + 1].first - L[idx].first);
            return L[idx].second + (L[idx + 1].second - L[idx].second) * t;
        }
        default:
            return 1;
        }
    }

    // accel.c: X multiplier for a report at speed v (counts/ms)
    double mult(double v) const
    {
        double s = v * pre;
        if (in_cap > 0 && s > in_cap) s = in_cap;
        s -= offset;
        double m = (s > 0 ? g(s) : g(0.001)) * sens;   // current_func_at_0 = g(FP64_0_01), whose value is 0.001
        if (out_cap > 0) m = std::min(out_cap, m);
        return m * pre;
    }
};

// ---------------------------------------------------------------- maccel
// driver/accel/{linear,natural,synchronous}.h
struct Maccel {
    int mode = 0;   // 0 linear, 1 natural, 2 synchronous, 3 no accel
    double accel = 0, offset = 0, out_cap = 0, decay = 0.1, limit = 1.5, gamma = 1, smooth = 0.5, motivity = 1.5, sync = 5;

    double f(double s) const
    {
        switch (mode) {
        case 0: {
            if (s <= offset) return 1;
            double x = s - offset, sens = accel * (x * x / s), sign = 1;
            if (out_cap > 0) {
                double cap = out_cap - 1;
                if (cap < 0) { cap = -cap; sign = -1; }
                sens = std::min(sens, cap);
            }
            return 1 + sign * sens;
        }
        case 1: {
            if (s <= offset || limit <= 1 || decay <= 0) return 1;
            double l = limit - 1, a = decay / std::fabs(l), ox = offset - s;
            return (l * (std::exp(a * ox) / a - ox) - l / a) / s + 1;
        }
        case 2: {
            double logm = std::log(motivity), gc = gamma / logm, logs = std::log(sync);
            double sharp = smooth == 0 ? 16 : 0.5 / smooth;
            if (sharp >= 16) {
                double L = gc * (std::log(s) - logs);
                if (L < -1) return 1 / motivity;
                if (L > 1) return motivity;
                return std::exp(L * logm);
            }
            if (s == sync) return 1;
            double d = std::log(s) - logs;
            double e = std::pow(std::tanh(std::pow(gc * std::fabs(d), sharp)), 1 / sharp);
            return std::exp((d < 0 ? -e : e) * logm);
        }
        default:
            return 1;
        }
    }
};

} // namespace ocmodel
