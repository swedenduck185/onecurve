/* SPDX-License-Identifier: GPL-2.0-or-later OR MIT */
/*
 * OneCurve core: one mouse curve, identical arithmetic on Windows and Linux.
 *
 * On Windows the signed Raw Accel 1.7.x driver (rawaccel.sys) applies the
 * curve. On Linux the onecurve kernel module runs oc_process(), which is an
 * instruction-for-instruction replica of rawaccel.sys's per-packet path
 * (RawaccelCallback + lookup callback, built by MSVC with /fp:fast), done in
 * exact software floating point. Same counts in -> same counts out.
 *
 * Only the parts of Raw Accel that can be reproduced bit-exactly are
 * supported: lookup-table and no-accel curves, whole (euclidean or max) or
 * per-axis speed, sensitivity/output DPI, Y/X ratio, left/up ratios,
 * rotation, speed clamp, domain/range weights, input DPI normalisation and a
 * fixed (polling-rate locked) report interval. Anything that would need
 * pow/exp/atan/sin inside the driver (classic/natural/jump/power/sync
 * formulas, smoothing, angle snapping, directional range weights, Lp norms)
 * is compiled to a lookup table by the tool instead, so both systems still
 * receive the very same table.
 */
#ifndef OC_CORE_H
#define OC_CORE_H

#include "oc_types.h"
#include "oc_soft.h"

#define OC_MAGIC        0x3176434FU /* "OCv1" */
#define OC_VERSION      1U
#define OC_LUT_CAP      514         /* floats = 257 points, Raw Accel's capacity */

#define OC_MODE_NOACCEL 0U
#define OC_MODE_LUT     1U

#define OC_DIST_WHOLE    0U         /* Raw Accel whole, lp_norm 2 (euclidean) */
#define OC_DIST_SEPARATE 1U         /* Raw Accel "by component" */
#define OC_DIST_MAX      2U         /* Raw Accel whole, lp_norm >= 16 (max) */

#define OC_POLL_MIN 125
#define OC_POLL_MAX 8000

struct oc_accel_cfg {
	oc_u32 mode;               /* OC_MODE_* */
	oc_u32 velocity;           /* 1: LUT y is output velocity (Raw Accel "gain") */
	oc_u32 length;             /* floats used in data[] (2 per point) */
	oc_u32 data[OC_LUT_CAP];   /* binary32 bits: x0,y0,x1,y1,... */
	oc_u32 reserved;
};

/* Wire format (little-endian, no implicit padding) shared by the CLI, the
 * kernel module (/dev/onecurve) and the fingerprint. */
struct oc_config {
	oc_u32 magic;
	oc_u32 version;
	oc_u32 enabled;
	oc_i32 dpi;                /* Raw Accel device DPI (input normalisation), 0 = raw counts */
	oc_i32 polling_rate;       /* fixed report interval = 1000/polling_rate ms */
	oc_u32 dist_mode;          /* OC_DIST_* */
	oc_f64 output_dpi;         /* 1000 = 1.0x */
	oc_f64 yx_ratio;
	oc_f64 lr_ratio;           /* applied when output x < 0 */
	oc_f64 ud_ratio;           /* applied when output y < 0 */
	oc_f64 rotation_deg;       /* decides whether rotation is applied (!= 0) */
	oc_f64 rot_x, rot_y;       /* cos/sin of rotation (oc_direction()) */
	oc_f64 speed_min, speed_max;
	oc_f64 domain_x, domain_y;
	oc_f64 range_x, range_y;
	struct oc_accel_cfg x, y;
};

struct oc_params {
	struct oc_config cfg;
	oc_f64 dpi_factor;         /* devExt->input_dpi_normalization_factor */
	oc_f64 time;               /* devExt->clamp.min (= max) with poll_time_lock */
	oc_f64 ips;                /* dpi_factor / time */
	oc_f64 out_factor;         /* modifier.output_dpi_adjustment_factor = output_dpi * 0.001 */
	oc_f64 dpi_adj;            /* out_factor * dpi_factor */
	oc_f64 dpi_adj_y;          /* dpi_adj * yx_ratio */
	int apply_rotate, clamp_speed, dir_mul_x, dir_mul_y;
};

struct oc_state {
	oc_f64 carry_x, carry_y;
};

/* Returns NULL if valid, else a static error string. */
const char *oc_validate(const struct oc_config *cfg);
void oc_prepare(const struct oc_config *cfg, struct oc_params *p);
/* Applies the curve to one report. Returns 1 if the counts were replaced. */
int oc_process(const struct oc_params *p, struct oc_state *s, oc_i32 *x, oc_i32 *y);

/* Deterministic direction for a rotation in degrees (same bits everywhere). */
void oc_direction(oc_f64 degrees, oc_f64 *cos_out, oc_f64 *sin_out);
/* Canonicalises fields the driver ignores, so equal behaviour = equal bytes. */
void oc_canonicalize(struct oc_config *cfg);
/* 64-bit FNV-1a over the canonical config. */
oc_u64 oc_fingerprint(const struct oc_config *cfg);
void oc_default_config(struct oc_config *cfg);

#endif
