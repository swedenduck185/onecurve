// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
/*
 * OneCurve exact software floating point (see oc_soft.h).
 * Structure follows Berkeley SoftFloat 3e, round-to-nearest-even only,
 * with x86 SSE NaN rules. Requires a compiler with unsigned __int128
 * (any 64-bit gcc/clang target).
 */
#include "oc_soft.h"

typedef unsigned __int128 oc_u128;

#define SIGN64(a) ((int)((a) >> 63))
#define EXP64(a)  ((int)(((a) >> 52) & 0x7FF))
#define FRAC64(a) ((a) & 0x000FFFFFFFFFFFFFULL)
#define PACK64(s, e, sig) (((oc_u64)(s) << 63) + ((oc_u64)(e) << 52) + (sig))

#define SIGN32(a) ((int)((a) >> 31))
#define EXP32(a)  ((int)(((a) >> 23) & 0xFF))
#define FRAC32(a) ((a) & 0x007FFFFFU)
#define PACK32(s, e, sig) (((oc_u32)(s) << 31) + ((oc_u32)(e) << 23) + (sig))

#define DEFAULT_NAN64 0xFFF8000000000000ULL /* x86 "QNaN floating-point indefinite" */
#define DEFAULT_NAN32 0xFFC00000U

static inline int clz64(oc_u64 a) { return a ? __builtin_clzll(a) : 64; }
static inline int clz32(oc_u32 a) { return a ? __builtin_clz(a) : 32; }

static inline int isnan64(oc_u64 a) { return EXP64(a) == 0x7FF && FRAC64(a); }
static inline int isnan32(oc_u32 a) { return EXP32(a) == 0xFF && FRAC32(a); }

/* SSE: if the first operand is a NaN return it quieted, else the second, quieted. */
static oc_u64 propagate_nan64(oc_u64 a, oc_u64 b)
{
	if (isnan64(a))
		return a | 0x0008000000000000ULL;
	return b | 0x0008000000000000ULL;
}

static oc_u32 propagate_nan32(oc_u32 a, oc_u32 b)
{
	if (isnan32(a))
		return a | 0x00400000U;
	return b | 0x00400000U;
}

static inline oc_u64 shift_right_jam64(oc_u64 a, int dist)
{
	return (dist < 63) ? (a >> dist) | ((oc_u64)(a << (-dist & 63)) != 0) : (a != 0);
}

static inline oc_u32 shift_right_jam32(oc_u32 a, int dist)
{
	return (dist < 31) ? (a >> dist) | ((oc_u32)(a << (-dist & 31)) != 0) : (a != 0);
}

/* ---------------------------------------------------------------- binary64 */

/* sig has its leading bit at bit 62; exp is the biased exponent minus one. */
static oc_u64 round_pack64(int sign, int exp, oc_u64 sig)
{
	const oc_u64 inc = 0x200;
	oc_u64 round_bits = sig & 0x3FF;

	if (0x7FD <= (unsigned int)exp) {
		if (exp < 0) {
			sig = shift_right_jam64(sig, -exp);
			exp = 0;
			round_bits = sig & 0x3FF;
		} else if (0x7FD < exp || 0x8000000000000000ULL <= sig + inc) {
			return PACK64(sign, 0x7FF, 0);
		}
	}
	sig = (sig + inc) >> 10;
	sig &= ((round_bits ^ 0x200) == 0) ? ~1ULL : ~0ULL; /* ties to even */
	if (!sig)
		exp = 0;
	return PACK64(sign, exp, sig);
}

static oc_u64 norm_round_pack64(int sign, int exp, oc_u64 sig)
{
	int shift = clz64(sig) - 1;

	exp -= shift;
	if (10 <= shift && (unsigned int)exp < 0x7FD)
		return PACK64(sign, sig ? exp : 0, sig << (shift - 10));
	return round_pack64(sign, exp, sig << shift);
}

static void norm_subnormal64(oc_u64 sig, int *exp, oc_u64 *out)
{
	int shift = clz64(sig) - 11;

	*exp = 1 - shift;
	*out = sig << shift;
}

static oc_u64 add_mags64(oc_u64 ua, oc_u64 ub, int sign)
{
	int ea = EXP64(ua), eb = EXP64(ub), ez;
	oc_u64 sa = FRAC64(ua), sb = FRAC64(ub), sz;
	int diff = ea - eb;

	if (!diff) {
		if (!ea)
			return ua + sb;
		if (ea == 0x7FF) {
			if (sa | sb)
				return propagate_nan64(ua, ub);
			return ua;
		}
		ez = ea;
		sz = (0x0020000000000000ULL + sa + sb) << 9;
	} else {
		sa <<= 9;
		sb <<= 9;
		if (diff < 0) {
			if (eb == 0x7FF) {
				if (sb)
					return propagate_nan64(ua, ub);
				return PACK64(sign, 0x7FF, 0);
			}
			ez = eb;
			if (ea)
				sa += 0x2000000000000000ULL;
			else
				sa <<= 1;
			sa = shift_right_jam64(sa, -diff);
		} else {
			if (ea == 0x7FF) {
				if (sa)
					return propagate_nan64(ua, ub);
				return ua;
			}
			ez = ea;
			if (eb)
				sb += 0x2000000000000000ULL;
			else
				sb <<= 1;
			sb = shift_right_jam64(sb, diff);
		}
		sz = 0x2000000000000000ULL + sa + sb;
		if (sz < 0x4000000000000000ULL) {
			--ez;
			sz <<= 1;
		}
	}
	return round_pack64(sign, ez, sz);
}

static oc_u64 sub_mags64(oc_u64 ua, oc_u64 ub, int sign)
{
	int ea = EXP64(ua), eb = EXP64(ub), ez;
	oc_u64 sa = FRAC64(ua), sb = FRAC64(ub), sz;
	int diff = ea - eb;

	if (!diff) {
		oc_i64 sd;
		int shift;

		if (ea == 0x7FF) {
			if (sa | sb)
				return propagate_nan64(ua, ub);
			return DEFAULT_NAN64;
		}
		sd = (oc_i64)(sa - sb);
		if (!sd)
			return PACK64(0, 0, 0);
		if (ea)
			--ea;
		if (sd < 0) {
			sign = !sign;
			sd = -sd;
		}
		shift = clz64((oc_u64)sd) - 11;
		ez = ea - shift;
		if (ez < 0) {
			shift = ea;
			ez = 0;
		}
		return PACK64(sign, ez, (oc_u64)sd << shift);
	}
	sa <<= 10;
	sb <<= 10;
	if (diff < 0) {
		sign = !sign;
		if (eb == 0x7FF) {
			if (sb)
				return propagate_nan64(ua, ub);
			return PACK64(sign, 0x7FF, 0);
		}
		sa += ea ? 0x4000000000000000ULL : sa;
		sa = shift_right_jam64(sa, -diff);
		sb |= 0x4000000000000000ULL;
		ez = eb;
		sz = sb - sa;
	} else {
		if (ea == 0x7FF) {
			if (sa)
				return propagate_nan64(ua, ub);
			return ua;
		}
		sb += eb ? 0x4000000000000000ULL : sb;
		sb = shift_right_jam64(sb, diff);
		sa |= 0x4000000000000000ULL;
		ez = ea;
		sz = sa - sb;
	}
	return norm_round_pack64(sign, ez - 1, sz);
}

oc_f64 oc_add(oc_f64 a, oc_f64 b)
{
	int sa = SIGN64(a);

	if (sa == SIGN64(b))
		return add_mags64(a, b, sa);
	return sub_mags64(a, b, sa);
}

oc_f64 oc_sub(oc_f64 a, oc_f64 b)
{
	int sa = SIGN64(a);

	if (sa == SIGN64(b))
		return sub_mags64(a, b, sa);
	return add_mags64(a, b, sa);
}

oc_f64 oc_mul(oc_f64 a, oc_f64 b)
{
	int ea = EXP64(a), eb = EXP64(b), ez;
	oc_u64 sa = FRAC64(a), sb = FRAC64(b), sz;
	int sign = SIGN64(a) ^ SIGN64(b);
	oc_u128 p;

	if (ea == 0x7FF) {
		if (sa || (eb == 0x7FF && sb))
			return propagate_nan64(a, b);
		if (!(eb | sb))
			return DEFAULT_NAN64;
		return PACK64(sign, 0x7FF, 0);
	}
	if (eb == 0x7FF) {
		if (sb)
			return propagate_nan64(a, b);
		if (!(ea | sa))
			return DEFAULT_NAN64;
		return PACK64(sign, 0x7FF, 0);
	}
	if (!ea) {
		if (!sa)
			return PACK64(sign, 0, 0);
		norm_subnormal64(sa, &ea, &sa);
	}
	if (!eb) {
		if (!sb)
			return PACK64(sign, 0, 0);
		norm_subnormal64(sb, &eb, &sb);
	}
	ez = ea + eb - 0x3FF;
	sa = (sa | 0x0010000000000000ULL) << 10;
	sb = (sb | 0x0010000000000000ULL) << 11;
	p = (oc_u128)sa * sb;
	sz = (oc_u64)(p >> 64) | ((oc_u64)p != 0);
	if (sz < 0x4000000000000000ULL) {
		--ez;
		sz <<= 1;
	}
	return round_pack64(sign, ez, sz);
}

oc_f64 oc_div(oc_f64 a, oc_f64 b)
{
	int ea = EXP64(a), eb = EXP64(b), ez, i;
	oc_u64 sa = FRAC64(a), sb = FRAC64(b), q = 0;
	int sign = SIGN64(a) ^ SIGN64(b);

	if (ea == 0x7FF) {
		if (sa)
			return propagate_nan64(a, b);
		if (eb == 0x7FF) {
			if (sb)
				return propagate_nan64(a, b);
			return DEFAULT_NAN64;
		}
		return PACK64(sign, 0x7FF, 0);
	}
	if (eb == 0x7FF) {
		if (sb)
			return propagate_nan64(a, b);
		return PACK64(sign, 0, 0);
	}
	if (!eb) {
		if (!sb) {
			if (!(ea | sa))
				return DEFAULT_NAN64;
			return PACK64(sign, 0x7FF, 0);
		}
		norm_subnormal64(sb, &eb, &sb);
	}
	if (!ea) {
		if (!sa)
			return PACK64(sign, 0, 0);
		norm_subnormal64(sa, &ea, &sa);
	}
	ez = ea - eb + 0x3FE;
	sa |= 0x0010000000000000ULL;
	sb |= 0x0010000000000000ULL;
	if (sa < sb) {
		sa <<= 1;
		--ez;
	}
	/* sa/sb is in [1,2): 63 quotient bits, leading bit lands on bit 62. */
	for (i = 0; i < 63; i++) {
		q <<= 1;
		if (sa >= sb) {
			sa -= sb;
			q |= 1;
		}
		sa <<= 1;
	}
	q |= (sa != 0);
	return round_pack64(sign, ez, q);
}

/* floor(sqrt(n)) and whether it was exact, for n < 2^126. */
static oc_u64 isqrt128(oc_u128 n, int *inexact)
{
	oc_u128 res = 0, bit = (oc_u128)1 << 126;

	while (bit > n)
		bit >>= 2;
	while (bit) {
		if (n >= res + bit) {
			n -= res + bit;
			res = (res >> 1) + bit;
		} else {
			res >>= 1;
		}
		bit >>= 2;
	}
	*inexact = (n != 0);
	return (oc_u64)res;
}

oc_f64 oc_sqrt(oc_f64 a)
{
	int ea = EXP64(a), e, inexact;
	oc_u64 sa = FRAC64(a), r;
	int sign = SIGN64(a);

	if (ea == 0x7FF) {
		if (sa)
			return propagate_nan64(a, a);
		if (!sign)
			return a;
		return DEFAULT_NAN64;
	}
	if (sign) {
		if (!(ea | sa))
			return a;
		return DEFAULT_NAN64;
	}
	if (!ea) {
		if (!sa)
			return a;
		norm_subnormal64(sa, &ea, &sa);
	}
	/* value = m * 2^(e-52), m in [2^52, 2^53) */
	e = ea - 0x3FF;
	sa |= 0x0010000000000000ULL;
	if (e & 1) {
		sa <<= 1;
		e -= 1;
	}
	/* sqrt(m * 2^72) has its leading bit at bit 62 */
	r = isqrt128((oc_u128)sa << 72, &inexact);
	return round_pack64(0, e / 2 + 0x3FE, r | (oc_u64)inexact);
}

/* ---------------------------------------------------------------- binary32 */

static oc_u32 round_pack32(int sign, int exp, oc_u32 sig)
{
	const oc_u32 inc = 0x40;
	oc_u32 round_bits = sig & 0x7F;

	if (0xFD <= (unsigned int)exp) {
		if (exp < 0) {
			sig = shift_right_jam32(sig, -exp);
			exp = 0;
			round_bits = sig & 0x7F;
		} else if (0xFD < exp || 0x80000000U <= sig + inc) {
			return PACK32(sign, 0xFF, 0);
		}
	}
	sig = (sig + inc) >> 7;
	sig &= ((round_bits ^ 0x40) == 0) ? ~1U : ~0U; /* ties to even */
	if (!sig)
		exp = 0;
	return PACK32(sign, exp, sig);
}

static oc_u32 norm_round_pack32(int sign, int exp, oc_u32 sig)
{
	int shift = clz32(sig) - 1;

	exp -= shift;
	if (7 <= shift && (unsigned int)exp < 0xFD)
		return PACK32(sign, sig ? exp : 0, sig << (shift - 7));
	return round_pack32(sign, exp, sig << shift);
}

static oc_u32 add_mags32(oc_u32 ua, oc_u32 ub, int sign)
{
	int ea = EXP32(ua), eb = EXP32(ub), ez;
	oc_u32 sa = FRAC32(ua), sb = FRAC32(ub), sz;
	int diff = ea - eb;

	if (!diff) {
		if (!ea)
			return ua + sb;
		if (ea == 0xFF) {
			if (sa | sb)
				return propagate_nan32(ua, ub);
			return ua;
		}
		ez = ea;
		sz = 0x01000000U + sa + sb;
		if (!(sz & 1) && ez < 0xFE)
			return PACK32(sign, ez, sz >> 1);
		sz <<= 6;
	} else {
		sa <<= 6;
		sb <<= 6;
		if (diff < 0) {
			if (eb == 0xFF) {
				if (sb)
					return propagate_nan32(ua, ub);
				return PACK32(sign, 0xFF, 0);
			}
			ez = eb;
			sa += ea ? 0x20000000U : sa;
			sa = shift_right_jam32(sa, -diff);
		} else {
			if (ea == 0xFF) {
				if (sa)
					return propagate_nan32(ua, ub);
				return ua;
			}
			ez = ea;
			sb += eb ? 0x20000000U : sb;
			sb = shift_right_jam32(sb, diff);
		}
		sz = 0x20000000U + sa + sb;
		if (sz < 0x40000000U) {
			--ez;
			sz <<= 1;
		}
	}
	return round_pack32(sign, ez, sz);
}

static oc_u32 sub_mags32(oc_u32 ua, oc_u32 ub, int sign)
{
	int ea = EXP32(ua), eb = EXP32(ub), ez;
	oc_u32 sa = FRAC32(ua), sb = FRAC32(ub), sx, sy;
	int diff = ea - eb;

	if (!diff) {
		oc_i32 sd;
		int shift;

		if (ea == 0xFF) {
			if (sa | sb)
				return propagate_nan32(ua, ub);
			return DEFAULT_NAN32;
		}
		sd = (oc_i32)(sa - sb);
		if (!sd)
			return PACK32(0, 0, 0);
		if (ea)
			--ea;
		if (sd < 0) {
			sign = !sign;
			sd = -sd;
		}
		shift = clz32((oc_u32)sd) - 8;
		ez = ea - shift;
		if (ez < 0) {
			shift = ea;
			ez = 0;
		}
		return PACK32(sign, ez, (oc_u32)sd << shift);
	}
	sa <<= 7;
	sb <<= 7;
	if (diff < 0) {
		sign = !sign;
		if (eb == 0xFF) {
			if (sb)
				return propagate_nan32(ua, ub);
			return PACK32(sign, 0xFF, 0);
		}
		ez = eb - 1;
		sx = sb | 0x40000000U;
		sy = sa + (ea ? 0x40000000U : sa);
		diff = -diff;
	} else {
		if (ea == 0xFF) {
			if (sa)
				return propagate_nan32(ua, ub);
			return ua;
		}
		ez = ea - 1;
		sx = sa | 0x40000000U;
		sy = sb + (eb ? 0x40000000U : sb);
	}
	return norm_round_pack32(sign, ez, sx - shift_right_jam32(sy, diff));
}

oc_f32 oc_f32_add(oc_f32 a, oc_f32 b)
{
	int sa = SIGN32(a);

	if (sa == SIGN32(b))
		return add_mags32(a, b, sa);
	return sub_mags32(a, b, sa);
}

oc_f32 oc_f32_sub(oc_f32 a, oc_f32 b)
{
	int sa = SIGN32(a);

	if (sa == SIGN32(b))
		return sub_mags32(a, b, sa);
	return add_mags32(a, b, sa);
}

/* ------------------------------------------------------------ conversions */

oc_f64 oc_from_i32(oc_i32 v)
{
	int sign = v < 0, p;
	oc_u64 mag = sign ? (oc_u64)(-(oc_i64)v) : (oc_u64)v;

	if (!mag)
		return 0;
	p = 63 - clz64(mag);
	return PACK64(sign, 0x3FF + p, (mag << (52 - p)) & 0x000FFFFFFFFFFFFFULL);
}

oc_f64 oc_from_f32(oc_f32 v)
{
	int sign = SIGN32(v), e = EXP32(v);
	oc_u32 f = FRAC32(v);

	if (e == 0xFF) {
		if (f) /* cvtss2sd quiets the NaN and keeps the payload */
			return PACK64(sign, 0x7FF, ((oc_u64)f << 29) | 0x0008000000000000ULL);
		return PACK64(sign, 0x7FF, 0);
	}
	if (!e) {
		int shift;

		if (!f)
			return PACK64(sign, 0, 0);
		shift = clz32(f) - 8;          /* bring the leading bit to bit 23 */
		f = (f << shift) & 0x007FFFFFU;
		e = 1 - shift;
	}
	return PACK64(sign, e - 0x7F + 0x3FF, (oc_u64)f << 29);
}

oc_i32 oc_trunc_i32(oc_f64 v)
{
	int sign = SIGN64(v), e = EXP64(v) - 0x3FF;
	oc_u64 mag;

	if (EXP64(v) == 0x7FF || e >= 31)
		return (oc_i32)0x80000000U; /* indefinite; also exactly INT_MIN */
	if (e < 0)
		return 0;
	mag = (FRAC64(v) | 0x0010000000000000ULL) >> (52 - e);
	return sign ? (oc_i32)(-(oc_i64)mag) : (oc_i32)mag;
}

/* ------------------------------------------------------------ comparisons */

int oc_isnan(oc_f64 a) { return isnan64(a); }
int oc_isfinite(oc_f64 a) { return EXP64(a) != 0x7FF; }

/* Map to an integer order: negative values reversed, -0 == +0. */
static inline oc_i64 order_key(oc_f64 a)
{
	oc_i64 mag = (oc_i64)(a & 0x7FFFFFFFFFFFFFFFULL);

	return (a >> 63) ? -mag : mag;
}

int oc_gt(oc_f64 a, oc_f64 b)
{
	if (isnan64(a) || isnan64(b))
		return 0;
	return order_key(a) > order_key(b);
}

int oc_lt(oc_f64 a, oc_f64 b) { return oc_gt(b, a); }

int oc_ge(oc_f64 a, oc_f64 b)
{
	if (isnan64(a) || isnan64(b))
		return 0;
	return order_key(a) >= order_key(b);
}

int oc_le(oc_f64 a, oc_f64 b) { return oc_ge(b, a); }

int oc_eq(oc_f64 a, oc_f64 b)
{
	if (isnan64(a) || isnan64(b))
		return 0;
	return order_key(a) == order_key(b);
}
