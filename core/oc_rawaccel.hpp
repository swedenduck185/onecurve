// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
// OneCurve <-> Raw Accel 1.7.x settings, built on Raw Accel's own headers so
// the bytes handed to rawaccel.sys have exactly the official layout.
// Used by the Windows tool and by the rawaccel.sys test harness.
#pragma once

#ifndef _MSC_VER
#  ifndef __forceinline
#    define __forceinline inline __attribute__((always_inline))
#  endif
#  include <math.h>
#  define _copysign copysign
#endif

#include "rawaccel.hpp"

extern "C" {
#include "oc_core.h"
}

#include <cstring>
#include <string>

namespace ra = rawaccel;

static_assert(sizeof(wchar_t) != 2 || sizeof(ra::modifier_settings) == 5184, "Raw Accel 1.7.x modifier_settings layout");
static_assert(sizeof(wchar_t) != 2 || sizeof(ra::device_settings) == 1456, "Raw Accel 1.7.x device_settings layout");
static_assert(sizeof(oc_config) == 4272, "OneCurve wire format");

inline double oc_d(oc_f64 v) { double d; std::memcpy(&d, &v, 8); return d; }
inline oc_f64 oc_u(double d) { oc_f64 v; std::memcpy(&v, &d, 8); return v; }

inline void oc_accel_to_ra(const oc_accel_cfg& a, ra::accel_args& r)
{
    r = {};
    if (a.mode == OC_MODE_LUT) {
        r.mode = ra::accel_mode::lookup;
        r.gain = a.velocity != 0;
        r.length = int(a.length);
        std::memcpy(r.data, a.data, sizeof(float) * a.length);
    } else {
        r.mode = ra::accel_mode::noaccel;
        r.gain = false;
        r.length = 0;
    }
}

// Fills the device config and profile Raw Accel needs for this OneCurve config.
inline void oc_to_rawaccel(const oc_config& c, ra::device_config& dev, ra::modifier_settings& ms,
                           const wchar_t* name = L"OneCurve")
{
    dev = {};
    dev.disable = !c.enabled;
    dev.set_extra_info = false;
    dev.poll_time_lock = true;      // fixed interval, same as the Linux module
    dev.dpi = c.dpi;
    dev.polling_rate = c.polling_rate;

    ms = {};
    auto& p = ms.prof;
    std::memset(p.name, 0, sizeof(p.name));
    for (size_t i = 0; name[i] && i < ra::MAX_NAME_LEN - 1; i++) p.name[i] = name[i];
    p.domain_weights = { oc_d(c.domain_x), oc_d(c.domain_y) };
    p.range_weights = { oc_d(c.range_x), oc_d(c.range_y) };
    oc_accel_to_ra(c.x, p.accel_x);
    oc_accel_to_ra(c.y, p.accel_y);
    p.speed_processor_args = {};
    p.speed_processor_args.whole = c.dist_mode != OC_DIST_SEPARATE;
    p.speed_processor_args.lp_norm = c.dist_mode == OC_DIST_MAX ? ra::MAX_NORM : 2;
    p.output_dpi = oc_d(c.output_dpi);
    p.yx_output_dpi_ratio = oc_d(c.yx_ratio);
    p.lr_output_dpi_ratio = oc_d(c.lr_ratio);
    p.ud_output_dpi_ratio = oc_d(c.ud_ratio);
    p.degrees_rotation = oc_d(c.rotation_deg);
    p.degrees_snap = 0;
    p.speed_min = oc_d(c.speed_min);
    p.speed_max = oc_d(c.speed_max);

    ra::init_data(ms);
    // Our own deterministic direction, so Windows and Linux use identical bits.
    ms.data.rot_direction = { oc_d(c.rot_x), oc_d(c.rot_y) };
}

// Reads what the driver holds back into a OneCurve config. Returns "" if the
// driver state is something OneCurve reproduces exactly, else the reason.
inline std::string rawaccel_to_oc(const ra::device_config& dev, const ra::modifier_settings& ms, oc_config& c)
{
    oc_default_config(&c);
    const auto& p = ms.prof;
    const auto& sp = p.speed_processor_args;

    c.enabled = !dev.disable;
    c.dpi = dev.dpi;
    c.polling_rate = dev.polling_rate;
    if (!dev.poll_time_lock || dev.polling_rate <= 0)
        return "polling-rate lock is off (Windows measures report timing; Linux uses a fixed interval)";
    if (dev.set_extra_info)
        return "extra-info debugging is on";

    if (!sp.whole) c.dist_mode = OC_DIST_SEPARATE;
    else if (sp.lp_norm >= ra::MAX_NORM || sp.lp_norm <= 0) c.dist_mode = OC_DIST_MAX;
    else if (sp.lp_norm == 2) c.dist_mode = OC_DIST_WHOLE;
    else return "Lp-norm speed (needs pow)";
    if (sp.input_speed_smooth_halflife > 0 || sp.scale_smooth_halflife > 0 || sp.output_speed_smooth_halflife > 0)
        return "smoothing is on (needs pow)";
    if (p.degrees_snap != 0) return "angle snapping is on (needs atan)";

    c.output_dpi = oc_u(p.output_dpi);
    c.yx_ratio = oc_u(p.yx_output_dpi_ratio);
    c.lr_ratio = oc_u(p.lr_output_dpi_ratio);
    c.ud_ratio = oc_u(p.ud_output_dpi_ratio);
    c.rotation_deg = oc_u(p.degrees_rotation);
    c.rot_x = oc_u(ms.data.rot_direction.x);
    c.rot_y = oc_u(ms.data.rot_direction.y);
    c.speed_min = oc_u(p.speed_min);
    c.speed_max = oc_u(p.speed_max);
    c.domain_x = oc_u(p.domain_weights.x);
    c.domain_y = oc_u(p.domain_weights.y);
    c.range_x = oc_u(p.range_weights.x);
    c.range_y = oc_u(p.range_weights.y);

    auto take = [](const ra::accel_args& a, const ra::accel_union& u, oc_accel_cfg& o) -> std::string {
        std::memset(&o, 0, sizeof(o));
        if (a.mode == ra::accel_mode::noaccel) { o.mode = OC_MODE_NOACCEL; return ""; }
        if (a.mode != ra::accel_mode::lookup)
            return "a formula curve is active (classic/natural/jump/power/sync need pow/exp)";
        if (a.length < 0 || a.length > OC_LUT_CAP) return "bad table length";
        if (u.lut.size != a.length / 2 || u.lut.velocity != a.gain)
            return "driver table header disagrees with the settings";
        o.mode = OC_MODE_LUT;
        o.velocity = a.gain ? 1 : 0;
        o.length = oc_u32(a.length);
        std::memcpy(o.data, a.data, sizeof(float) * a.length);
        return "";
    };
    std::string why = take(p.accel_x, ms.data.accel_x, c.x);
    if (why.empty()) why = take(p.accel_y, ms.data.accel_y, c.y);
    if (!why.empty()) return why;

    // Flags the driver acts on must be the ones OneCurve would derive.
    const auto& f = ms.data.flags;
    oc_params prm;
    oc_canonicalize(&c);
    oc_prepare(&c, &prm);
    if (f.apply_snap || f.apply_directional_weight || f.compute_ref_angle)
        return "angle-dependent flags are set";
    if (f.apply_rotate != bool(prm.apply_rotate) || f.clamp_speed != bool(prm.clamp_speed) ||
        f.apply_dir_mul_x != bool(prm.dir_mul_x) || f.apply_dir_mul_y != bool(prm.dir_mul_y))
        return "driver flags disagree with the settings";
    if (const char* e = oc_validate(&c)) return std::string("settings outside OneCurve's exact range: ") + e;
    return "";
}
