// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
/*
 * Fuzz OneCurve's software floating point against real SSE2 instructions.
 * Hardware reference uses inline asm so operand order (which decides NaN
 * propagation) is exactly the instruction's, like in rawaccel.sys.
 *
 *   cc -O2 -I../core soft_fuzz.c ../core/oc_soft.c -o soft_fuzz && ./soft_fuzz 50000000
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>
#include "oc_soft.h"

static inline double d_of(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static inline uint64_t u_of(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static inline float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t uf_of(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

#define HW2(name, insn) \
static uint64_t hw_##name(uint64_t a, uint64_t b) { \
	double x = d_of(a), y = d_of(b); \
	__asm__ volatile(insn " %1, %0" : "+x"(x) : "x"(y)); \
	return u_of(x); }
HW2(add, "addsd")
HW2(sub, "subsd")
HW2(mul, "mulsd")
HW2(div, "divsd")
HW2(max, "maxsd")
HW2(min, "minsd")

static uint64_t hw_sqrt(uint64_t a)
{
	double x = d_of(a), r = 0;
	__asm__ volatile("sqrtsd %1, %0" : "+x"(r) : "x"(x));
	return u_of(r);
}

static uint32_t hw_subss(uint32_t a, uint32_t b)
{
	float x = f_of(a), y = f_of(b);
	__asm__ volatile("subss %1, %0" : "+x"(x) : "x"(y));
	return uf_of(x);
}

static uint32_t hw_addss(uint32_t a, uint32_t b)
{
	float x = f_of(a), y = f_of(b);
	__asm__ volatile("addss %1, %0" : "+x"(x) : "x"(y));
	return uf_of(x);
}

static uint64_t hw_cvtss2sd(uint32_t a)
{
	float x = f_of(a);
	double r;
	__asm__ volatile("cvtss2sd %1, %0" : "=x"(r) : "x"(x));
	return u_of(r);
}

static uint64_t hw_cvtsi2sd(int32_t a)
{
	double r = 0;
	__asm__ volatile("cvtsi2sd %1, %0" : "+x"(r) : "r"(a));
	return u_of(r);
}

static int32_t hw_cvttsd2si(uint64_t a)
{
	double x = d_of(a);
	int32_t r;
	__asm__ volatile("cvttsd2si %1, %0" : "=r"(r) : "x"(x));
	return r;
}

/* comisd a,b then "ja": a > b ordered */
static int hw_gt(uint64_t a, uint64_t b) { return d_of(a) > d_of(b); }
static int hw_ge(uint64_t a, uint64_t b) { return d_of(a) >= d_of(b); }
static int hw_eq(uint64_t a, uint64_t b) { return d_of(a) == d_of(b); }

static uint64_t rng_s[2] = { 0x9E3779B97F4A7C15ULL, 0xD1B54A32D192ED03ULL };
static uint64_t rnd(void)
{
	uint64_t s1 = rng_s[0];
	const uint64_t s0 = rng_s[1];
	rng_s[0] = s0;
	s1 ^= s1 << 23;
	rng_s[1] = s1 ^ s0 ^ (s1 >> 17) ^ (s0 >> 26);
	return rng_s[1] + s0;
}

static const uint64_t specials[] = {
	0, 0x8000000000000000ULL, 0x3FF0000000000000ULL, 0xBFF0000000000000ULL,
	0x7FF0000000000000ULL, 0xFFF0000000000000ULL, 0x7FF8000000000000ULL,
	0x7FF0000000000001ULL, 0xFFF8000000000123ULL, 0x0000000000000001ULL,
	0x000FFFFFFFFFFFFFULL, 0x0010000000000000ULL, 0x7FEFFFFFFFFFFFFFULL,
	0x3FEFFFFFFFFFFFFFULL, 0x4000000000000000ULL, 0x3F50624DD2F1A9FCULL,
	0x408F400000000000ULL, 0x8010000000000000ULL, 0x800FFFFFFFFFFFFFULL,
};

static uint64_t gen64(void)
{
	uint64_t r = rnd();
	switch (r & 15) {
	case 0: return specials[(r >> 8) % (sizeof(specials) / 8)];
	case 1: case 2: /* realistic mouse-ish magnitudes */
		return u_of((double)((int64_t)(rnd() % 4001) - 2000) / (double)(1 + (rnd() % 997)));
	case 3: /* small ints */
		return u_of((double)((int64_t)(rnd() % 513) - 256));
	case 4: /* subnormal */
		return (rnd() & 0x800FFFFFFFFFFFFFULL);
	case 5: /* near overflow */
		return (rnd() & 0x800FFFFFFFFFFFFFULL) | (0x7F0ULL + (rnd() % 15)) << 52;
	case 6: case 7: /* exponents near 1.0 with random mantissa */
		return (rnd() & 0x800FFFFFFFFFFFFFULL) | ((0x3F0ULL + (rnd() % 32)) << 52);
	default:
		return rnd();
	}
}

static uint64_t near(uint64_t a)
{
	/* a value close to a, to stress cancellation and ties */
	int64_t d = (int64_t)(rnd() % 2049) - 1024;
	if (rnd() & 1)
		return a + d;
	return (a ^ (rnd() & 0xFFFFF)) ;
}

static uint32_t gen32(void)
{
	uint32_t r = (uint32_t)rnd();
	switch (r & 7) {
	case 0: return (uint32_t)rnd() & 0x807FFFFF;                       /* subnormal */
	case 1: case 2: return uf_of((float)((double)(rnd() % 1000000) / (double)(1 + rnd() % 1000)));
	case 3: { static const uint32_t s[] = {0,0x80000000,0x3F800000,0x7F800000,0xFF800000,0x7FC00000,0x7F800001,0x7F7FFFFF,0x00800000,1};
		return s[(r >> 8) % 10]; }
	default: return (uint32_t)rnd();
	}
}

static long fails;
static void fail(const char *op, uint64_t a, uint64_t b, uint64_t got, uint64_t want)
{
	if (fails++ < 20)
		fprintf(stderr, "MISMATCH %s(%016llx, %016llx): soft %016llx hw %016llx\n", op,
			(unsigned long long)a, (unsigned long long)b,
			(unsigned long long)got, (unsigned long long)want);
}

int main(int argc, char **argv)
{
	long n = argc > 1 ? atol(argv[1]) : 10000000;
	long i;

	_mm_setcsr(0x1F80); /* RNE, all masked, no FTZ/DAZ: the Windows default */
	for (i = 0; i < n; i++) {
		uint64_t a = gen64();
		uint64_t b = (rnd() & 3) ? gen64() : near(a);
		uint64_t s, h;

		if ((s = oc_add(a, b)) != (h = hw_add(a, b))) fail("add", a, b, s, h);
		if ((s = oc_sub(a, b)) != (h = hw_sub(a, b))) fail("sub", a, b, s, h);
		if ((s = oc_mul(a, b)) != (h = hw_mul(a, b))) fail("mul", a, b, s, h);
		if ((s = oc_div(a, b)) != (h = hw_div(a, b))) fail("div", a, b, s, h);
		if ((s = oc_sqrt(a)) != (h = hw_sqrt(a))) fail("sqrt", a, 0, s, h);
		if ((s = oc_maxsd(a, b)) != (h = hw_max(a, b))) fail("maxsd", a, b, s, h);
		if ((s = oc_minsd(a, b)) != (h = hw_min(a, b))) fail("minsd", a, b, s, h);
		if (oc_gt(a, b) != hw_gt(a, b)) fail("gt", a, b, oc_gt(a, b), hw_gt(a, b));
		if (oc_ge(a, b) != hw_ge(a, b)) fail("ge", a, b, oc_ge(a, b), hw_ge(a, b));
		if (oc_eq(a, b) != hw_eq(a, b)) fail("eq", a, b, oc_eq(a, b), hw_eq(a, b));
		if ((uint32_t)oc_trunc_i32(a) != (uint32_t)hw_cvttsd2si(a))
			fail("cvttsd2si", a, 0, (uint32_t)oc_trunc_i32(a), (uint32_t)hw_cvttsd2si(a));
		{
			int32_t iv = (int32_t)rnd();
			if (rnd() & 1) iv >>= (rnd() % 31);
			if (oc_from_i32(iv) != hw_cvtsi2sd(iv)) fail("cvtsi2sd", (uint32_t)iv, 0, oc_from_i32(iv), hw_cvtsi2sd(iv));
		}
		{
			uint32_t fa = gen32(), fb = (rnd() & 3) ? gen32() : fa + (uint32_t)(rnd() % 64) - 32;
			if (oc_f32_sub(fa, fb) != hw_subss(fa, fb)) fail("subss", fa, fb, oc_f32_sub(fa, fb), hw_subss(fa, fb));
			if (oc_f32_add(fa, fb) != hw_addss(fa, fb)) fail("addss", fa, fb, oc_f32_add(fa, fb), hw_addss(fa, fb));
			if (oc_from_f32(fa) != hw_cvtss2sd(fa)) fail("cvtss2sd", fa, 0, oc_from_f32(fa), hw_cvtss2sd(fa));
		}
	}
	printf("%ld cases x 16 ops: %ld mismatches\n", n, fails);
	return fails != 0;
}
