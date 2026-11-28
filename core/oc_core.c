// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
/*
 * OneCurve core. oc_process() replicates rawaccel.sys 1.7.1
 * (sha256 8a62c4de...358d7) RawaccelCallback at RVA 0x1a40 and the lookup
 * callback at RVA 0x1690 operation by operation. Comments give the
 * instruction each step mirrors. Every floating-point step goes through
 * oc_soft, which is bit-exact with SSE2.
 */
#include "oc_core.h"

#define ONE OC_F64_ONE

static int f64_ok(oc_f64 v, oc_f64 limit)
{
	return oc_isfinite(v) && oc_le(oc_fabs(v), limit);
}

#define LIM_1E9 0x41CDCD6500000000ULL /* 1e9 */
#define LIM_1E6 0x412E848000000000ULL /* 1e6 */

static const char *validate_accel(const struct oc_accel_cfg *a)
{
	oc_u32 i, n;

	if (a->mode == OC_MODE_NOACCEL)
		return a->length == 0 ? NULL : "no-accel curve must have no points";
	if (a->mode != OC_MODE_LUT)
		return "unknown curve mode";
	if (a->velocity > 1)
		return "bad velocity flag";
	if (a->length < 4 || a->length > OC_LUT_CAP || (a->length & 1))
		return "curve needs 2..257 points";
	n = a->length / 2;
	for (i = 0; i < n; i++) {
		oc_f64 x = oc_from_f32(a->data[2 * i]);
		oc_f64 y = oc_from_f32(a->data[2 * i + 1]);

		if (!f64_ok(x, LIM_1E6) || !f64_ok(y, LIM_1E6))
			return "curve point out of range (|v| <= 1e6, finite)";
		if (oc_lt(x, 0))
			return "curve x must be >= 0";
		if (i && !oc_gt(x, oc_from_f32(a->data[2 * i - 2])))
			return "curve x must be strictly increasing";
	}
	for (i = a->length; i < OC_LUT_CAP; i++)
		if (a->data[i])
			return "unused curve slots must be zero";
	return NULL;
}

const char *oc_validate(const struct oc_config *c)
{
	const oc_f64 *f;
	const char *err;

	if (c->magic != OC_MAGIC)
		return "bad magic (not a OneCurve config)";
	if (c->version != OC_VERSION)
		return "unsupported config version";
	if (c->enabled > 1)
		return "bad enabled flag";
	if (c->dpi < 0 || c->dpi > 100000)
		return "dpi normalisation must be 0..100000";
	if (c->polling_rate < OC_POLL_MIN || c->polling_rate > OC_POLL_MAX)
		return "polling rate must be 125..8000";
	if (c->dist_mode > OC_DIST_MAX)
		return "bad speed mode";
	for (f = &c->output_dpi; f <= &c->range_y; f++)
		if (!f64_ok(*f, LIM_1E9))
			return "number out of range (finite, |v| <= 1e9)";
	if (!oc_gt(c->output_dpi, 0))
		return "sensitivity must be > 0";
	if (!oc_gt(c->yx_ratio, 0) || !oc_gt(c->lr_ratio, 0) || !oc_gt(c->ud_ratio, 0))
		return "ratios must be > 0";
	if (oc_gt(oc_fabs(c->rot_x), ONE) || oc_gt(oc_fabs(c->rot_y), ONE))
		return "bad rotation vector";
	if (oc_lt(c->speed_min, 0) || oc_lt(c->speed_max, 0))
		return "speed clamp must be >= 0";
	if (!oc_gt(c->domain_x, 0) || !oc_gt(c->domain_y, 0))
		return "domain weights must be > 0";
	if (oc_lt(c->range_x, 0) || oc_lt(c->range_y, 0))
		return "range weights must be >= 0";
	/* whole mode with range_x != range_y needs atan() in the driver */
	if (c->dist_mode != OC_DIST_SEPARATE && !oc_eq(c->range_x, c->range_y))
		return "different X/Y range weights need per-axis (separate) mode";
	err = validate_accel(&c->x);
	if (!err)
		err = validate_accel(&c->y);
	if (!err && c->x.reserved)
		err = "reserved field set";
	return err;
}

void oc_prepare(const struct oc_config *c, struct oc_params *p)
{
	p->cfg = *c;
	/* DeviceSetup / set_ext_from_cfg (RVA 0x17f0) */
	p->dpi_factor = c->dpi > 0 ? oc_div(OC_F64_THOUSAND, oc_from_i32(c->dpi)) : ONE;
	p->time = oc_div(OC_F64_THOUSAND, oc_from_i32(c->polling_rate));
	/* RawaccelCallback: divsd xmm14(dpi factor), xmm12(time) */
	p->ips = oc_div(p->dpi_factor, p->time);
	/* modifier ctor (/fp:fast): mulsd output_dpi, 0.001 */
	p->out_factor = oc_mul(c->output_dpi, OC_F64_MILLI);
	/* mulsd xmm8(dpi factor), out_factor ; mulsd xmm8, yx */
	p->dpi_adj = oc_mul(p->dpi_factor, p->out_factor);
	p->dpi_adj_y = oc_mul(p->dpi_adj, c->yx_ratio);
	/* modifier_flags (written by the settings tool) */
	p->apply_rotate = !oc_eq(c->rotation_deg, 0);
	p->clamp_speed = oc_gt(c->speed_max, 0) && oc_le(c->speed_min, c->speed_max);
	p->dir_mul_x = !oc_eq(c->lr_ratio, ONE);
	p->dir_mul_y = !oc_eq(c->ud_ratio, ONE);
}

/* lookup::operator() as compiled at RVA 0x1690, then callback_template. */
static oc_f64 accel_cb(const struct oc_accel_cfg *a, oc_f64 x, oc_f64 w)
{
	const oc_u32 *pt = a->data;
	oc_f64 y = 0;
	int size, lo = 0, hi;

	if (a->mode != OC_MODE_LUT)
		return ONE;                          /* noaccel callback: movsd xmm0, 1.0 */

	size = (int)(a->length / 2);
	hi = size - 2;
	if (!oc_gt(x, 0))                            /* comisd x,0 ; jbe -> y = 0 */
		goto out;
	if ((unsigned int)hi > 0xff)                 /* cmp r8d,0xff ; ja */
		goto first;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		oc_f64 px = oc_from_f32(pt[2 * mid]);

		if (oc_ge(x, px)) {                  /* comisd x,p.x ; jae */
			if (oc_le(x, px)) {          /* exact hit */
				y = oc_from_f32(pt[2 * mid + 1]);
				if (a->velocity)
					y = oc_div(y, x);
				goto out;
			}
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	if (lo <= 0)
		goto first;
	{
		oc_u32 ax = pt[2 * lo - 2], ay = pt[2 * lo - 1];
		oc_u32 bx = pt[2 * lo], by = pt[2 * lo + 1];
		/* subss b.x, a.x (single precision!) ; t = (x - a.x) / dx */
		oc_f64 dx = oc_from_f32(oc_f32_sub(bx, ax));
		oc_f64 t = oc_div(oc_sub(x, oc_from_f32(ax)), dx);
		oc_f64 fay = oc_from_f32(ay), fby = oc_from_f32(by);
		/* r = (b.y - a.y) * t + a.y */
		oc_f64 r = oc_add(oc_mul(oc_sub(fby, fay), t), fay);

		if (oc_gt(t, ONE) == oc_gt(fby, fay))  /* seta bl ; seta al ; cmp */
			r = oc_maxsd(r, fby);
		else
			r = oc_minsd(r, fby);
		if (a->velocity)
			r = oc_div(r, x);
		y = r;
		goto out;
	}
first:
	y = oc_from_f32(pt[1]);
	if (a->velocity)
		y = oc_div(y, oc_from_f32(pt[0]));
out:
	/* (y - 1) * weight + 1 */
	return oc_add(oc_mul(oc_sub(y, ONE), w), ONE);
}

int oc_process(const struct oc_params *p, struct oc_state *s, oc_i32 *px, oc_i32 *py)
{
	const struct oc_config *c = &p->cfg;
	oc_f64 x, y, awx, awy, cx, cy, rx, ry;
	oc_i32 ox, oy;

	if (!c->enabled || (!*px && !*py))
		return 0;

	x = oc_from_i32(*px);                        /* cvtdq2pd */
	y = oc_from_i32(*py);

	if (p->apply_rotate) {
		oc_f64 nx = oc_sub(oc_mul(x, c->rot_x), oc_mul(c->rot_y, y));
		oc_f64 ny = oc_add(oc_mul(c->rot_y, x), oc_mul(c->rot_x, y));

		x = nx;
		y = ny;
	}

	if (p->clamp_speed) {
		oc_f64 speed = oc_mul(oc_sqrt(oc_add(oc_mul(y, y), oc_mul(x, x))), p->ips);
		oc_f64 ratio = oc_div(oc_minsd(oc_maxsd(speed, c->speed_min), c->speed_max), speed);

		x = oc_mul(x, ratio);
		y = oc_mul(y, ratio);
	}

	awx = oc_fabs(oc_mul(oc_mul(x, p->ips), c->domain_x));
	awy = oc_fabs(oc_mul(oc_mul(y, p->ips), c->domain_y));

	if (c->dist_mode == OC_DIST_SEPARATE) {
		oc_f64 sx = accel_cb(&c->x, awx, c->range_x);
		oc_f64 sy = accel_cb(&c->y, awy, c->range_y);

		x = oc_mul(x, sx);
		y = oc_mul(y, sy);
	} else {
		oc_f64 speed, scale;

		if (c->dist_mode == OC_DIST_MAX)
			speed = oc_maxsd(awx, awy);
		else
			speed = oc_sqrt(oc_add(oc_mul(awx, awx), oc_mul(awy, awy)));
		scale = accel_cb(&c->x, speed, c->range_x);
		x = oc_mul(x, scale);
		y = oc_mul(y, scale);
	}

	x = oc_mul(x, p->dpi_adj);
	y = oc_mul(p->dpi_adj_y, y);
	if (p->dir_mul_x && oc_gt(0, x))
		x = oc_mul(x, c->lr_ratio);
	if (p->dir_mul_y && oc_gt(0, y))
		y = oc_mul(y, c->ud_ratio);

	cx = oc_add(x, s->carry_x);
	cy = oc_add(y, s->carry_y);
	ox = oc_trunc_i32(cx);                       /* cvttsd2si */
	oy = oc_trunc_i32(cy);
	rx = oc_sub(cx, oc_from_i32(ox));
	ry = oc_sub(cy, oc_from_i32(oy));
	/* ValidCarry: comisd 1.0, |carry| ; jbe skip */
	if (!oc_gt(ONE, oc_fabs(rx)) || !oc_gt(ONE, oc_fabs(ry)))
		return 0;
	s->carry_x = rx;
	s->carry_y = ry;
	*px = ox;
	*py = oy;
	return 1;
}

/* ---------------------------------------------------------------- helpers */

/* sin/cos by Taylor series in exact soft floats: identical on every system. */
static oc_f64 f64_lit_ratio(oc_i32 num, oc_i32 den)
{
	return oc_div(oc_from_i32(num), oc_from_i32(den));
}

static void sincos_small(oc_f64 r, oc_f64 *s_out, oc_f64 *c_out)
{
	oc_f64 r2 = oc_mul(r, r), term_s = r, term_c = ONE, s = r, c = ONE;
	int k;

	for (k = 1; k <= 12; k++) {
		term_s = oc_div(oc_mul(term_s, r2), oc_from_i32((2 * k) * (2 * k + 1)));
		term_c = oc_div(oc_mul(term_c, r2), oc_from_i32((2 * k - 1) * (2 * k)));
		if (k & 1) {
			s = oc_sub(s, term_s);
			c = oc_sub(c, term_c);
		} else {
			s = oc_add(s, term_s);
			c = oc_add(c, term_c);
		}
	}
	*s_out = s;
	*c_out = c;
}

void oc_direction(oc_f64 degrees, oc_f64 *cos_out, oc_f64 *sin_out)
{
	/* pi/180 as the nearest double */
	const oc_f64 deg2rad = 0x3F91DF46A2529D39ULL;
	oc_f64 d = degrees, s, c, t;
	oc_i32 quadrant;
	int neg = 0;

	(void)f64_lit_ratio;
	if (!oc_isfinite(d)) {
		*cos_out = ONE;
		*sin_out = 0;
		return;
	}
	if (oc_lt(d, 0)) {
		neg = 1;
		d = oc_fabs(d);
	}
	/* reduce to [0, 360): repeated exact subtraction of multiples of 360 */
	while (oc_ge(d, 0x4076800000000000ULL /* 360 */)) {
		oc_f64 q = oc_from_i32(oc_trunc_i32(oc_div(d, 0x4076800000000000ULL)));

		if (oc_eq(q, 0))
			q = ONE;
		d = oc_sub(d, oc_mul(q, 0x4076800000000000ULL));
		if (oc_lt(d, 0))
			d = oc_add(d, 0x4076800000000000ULL);
	}
	/* quadrant and remainder in [-45, 45) */
	t = oc_add(d, 0x4046800000000000ULL /* 45 */);
	quadrant = oc_trunc_i32(oc_div(t, 0x4056800000000000ULL /* 90 */));
	d = oc_sub(d, oc_mul(oc_from_i32(quadrant), 0x4056800000000000ULL));
	sincos_small(oc_mul(d, deg2rad), &s, &c);
	switch (quadrant & 3) {
	case 0: *cos_out = c; *sin_out = s; break;
	case 1: *cos_out = s ^ 0x8000000000000000ULL; *sin_out = c; break;
	case 2: *cos_out = c ^ 0x8000000000000000ULL; *sin_out = s ^ 0x8000000000000000ULL; break;
	default: *cos_out = s; *sin_out = c ^ 0x8000000000000000ULL; break;
	}
	if (oc_eq(*cos_out, 0))
		*cos_out = 0;
	if (oc_eq(*sin_out, 0))
		*sin_out = 0;
	if (neg && !oc_eq(*sin_out, 0))
		*sin_out ^= 0x8000000000000000ULL;
}

void oc_canonicalize(struct oc_config *c)
{
	if (oc_eq(c->rotation_deg, 0)) {
		c->rotation_deg = 0;
		c->rot_x = ONE;
		c->rot_y = 0;
	}
	if (c->dist_mode != OC_DIST_SEPARATE)
		c->y = c->x;            /* driver ignores the Y curve in whole modes */
	c->x.reserved = 0;
	c->y.reserved = 0;
}

oc_u64 oc_fingerprint(const struct oc_config *c)
{
	const oc_u8 *b = (const oc_u8 *)c;
	oc_u64 h = 0xcbf29ce484222325ULL;
	unsigned long i;

	for (i = 0; i < sizeof(*c); i++) {
		h ^= b[i];
		h *= 0x100000001b3ULL;
	}
	return h;
}

void oc_default_config(struct oc_config *c)
{
	memset(c, 0, sizeof(*c));
	c->magic = OC_MAGIC;
	c->version = OC_VERSION;
	c->enabled = 1;
	c->dpi = 0;
	c->polling_rate = 1000;
	c->dist_mode = OC_DIST_WHOLE;
	c->output_dpi = OC_F64_THOUSAND;
	c->yx_ratio = ONE;
	c->lr_ratio = ONE;
	c->ud_ratio = ONE;
	c->rot_x = ONE;
	c->domain_x = ONE;
	c->domain_y = ONE;
	c->range_x = ONE;
	c->range_y = ONE;
}
