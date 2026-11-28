/* SPDX-License-Identifier: GPL-2.0-or-later OR MIT */
/*
 * OneCurve exact software floating point.
 *
 * Bit-exact IEEE-754 binary64/binary32 arithmetic, round-to-nearest-even,
 * no flush-to-zero, with x86 SSE2 semantics for NaN propagation, comisd-style
 * comparisons, maxsd/minsd and cvttsd2si. This is what lets the Linux kernel
 * module reproduce the Windows Raw Accel driver (which runs on SSE2 hardware)
 * bit for bit, from any context, without touching the FPU.
 *
 * Algorithms follow the structure of Berkeley SoftFloat 3e (J. Hauser),
 * reduced to the operations OneCurve needs. Verified against hardware by
 * tests/soft_fuzz.c.
 */
#ifndef OC_SOFT_H
#define OC_SOFT_H

#include "oc_types.h"

#define OC_F64_ONE      0x3FF0000000000000ULL
#define OC_F64_ZERO     0x0000000000000000ULL
#define OC_F64_THOUSAND 0x408F400000000000ULL /* 1000.0 */
#define OC_F64_MILLI    0x3F50624DD2F1A9FCULL /* 0.001 (the driver's /fp:fast constant) */

oc_f64 oc_add(oc_f64 a, oc_f64 b);
oc_f64 oc_sub(oc_f64 a, oc_f64 b);
oc_f64 oc_mul(oc_f64 a, oc_f64 b);
oc_f64 oc_div(oc_f64 a, oc_f64 b);
oc_f64 oc_sqrt(oc_f64 a);
oc_f32 oc_f32_sub(oc_f32 a, oc_f32 b);
oc_f32 oc_f32_add(oc_f32 a, oc_f32 b);

oc_f64 oc_from_i32(oc_i32 v);     /* cvtsi2sd / cvtdq2pd (exact) */
oc_f64 oc_from_f32(oc_f32 v);     /* cvtss2sd / cvtps2pd (exact) */
oc_i32 oc_trunc_i32(oc_f64 v);    /* cvttsd2si r32: 0x80000000 on overflow/NaN */

int oc_isnan(oc_f64 a);
int oc_isfinite(oc_f64 a);
/* Ordered comparisons; any NaN makes them false (comisd/ucomisd + ja/jb). */
int oc_gt(oc_f64 a, oc_f64 b);
int oc_lt(oc_f64 a, oc_f64 b);
int oc_ge(oc_f64 a, oc_f64 b);
int oc_le(oc_f64 a, oc_f64 b);
int oc_eq(oc_f64 a, oc_f64 b);    /* IEEE ==, so -0 == +0 and NaN != NaN */

static inline oc_f64 oc_fabs(oc_f64 a) { return a & 0x7FFFFFFFFFFFFFFFULL; }
/* SSE maxsd/minsd: dst = (dst > src) ? dst : src, NaN in either -> src. */
static inline oc_f64 oc_maxsd(oc_f64 dst, oc_f64 src) { return oc_gt(dst, src) ? dst : src; }
static inline oc_f64 oc_minsd(oc_f64 dst, oc_f64 src) { return oc_lt(dst, src) ? dst : src; }

#endif
