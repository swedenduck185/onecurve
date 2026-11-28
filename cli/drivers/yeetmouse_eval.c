/* SPDX-License-Identifier: GPL-2.0-or-later */
/* YeetMouse's own curve code, driven the way its accel.c drives it. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver_eval.h"

int oc_fixed_fault;
static char *msg_buf;
static int msg_len;

void oc_fixed_printk(const char *fmt, ...)
{
	va_list ap;
	size_t used;
	if (!msg_buf || msg_len <= 0) return;
	used = strlen(msg_buf);
	if ((int)used >= msg_len - 1) return;
	va_start(ap, fmt);
	vsnprintf(msg_buf + used, msg_len - used, fmt, ap);
	va_end(ap);
}

int oc_fixed_take_fault(void)
{
	int f = oc_fixed_fault;
	oc_fixed_fault = 0;
	return f;
}

#include "driver/accel_modes.c"

#define OC_YM_LUT_MAX 1024
FP_LONG g_Sensitivity, g_RatioYX, g_OutputCap, g_InputCap, g_Offset, g_PreScale, g_Acceleration, g_Exponent,
	g_Midpoint, g_Motivity, g_RotationAngle, g_AngleSnap_Angle, g_AngleSnap_Threshold,
	g_LutData_x[OC_YM_LUT_MAX], g_LutData_y[OC_YM_LUT_MAX];
char g_AccelerationMode, g_UseSmoothing;
unsigned long g_LutSize;
struct ModesConstants modesConst;

static FP_LONG parse(const char *s, double def)
{
	FP_LONG v;
	if (!s) return FP64_FromDouble(def);
	FP64_FromString(s, &v);
	return v;
}

static const char *find(const char *const *names, const char *const *values, int n, const char *key)
{
	int i;
	for (i = 0; i < n; i++)
		if (!strcmp(names[i], key)) return values[i];
	return NULL;
}

int oc_ym_setup(const char *const *names, const char *const *values, int n, char *msg, int msglen)
{
	const char *lut;
	unsigned long want = 0;
	int i = 0;

	msg_buf = msg; msg_len = msglen;
	if (msg && msglen) msg[0] = 0;
	/* defaults.h */
	g_Sensitivity = parse(find(names, values, n, "Sensitivity"), 1);
	g_RatioYX = parse(find(names, values, n, "RatioYX"), 1);
	g_OutputCap = parse(find(names, values, n, "OutputCap"), 0);
	g_InputCap = parse(find(names, values, n, "InputCap"), 0);
	g_Offset = parse(find(names, values, n, "Offset"), 0);
	g_PreScale = parse(find(names, values, n, "PreScale"), 1);
	g_Acceleration = parse(find(names, values, n, "Acceleration"), 0.1);
	g_Exponent = parse(find(names, values, n, "Exponent"), 1.8);
	g_Midpoint = parse(find(names, values, n, "Midpoint"), 1.3);
	g_Motivity = parse(find(names, values, n, "Motivity"), 1.5);
	g_RotationAngle = parse(find(names, values, n, "RotationAngle"), 0);
	g_AngleSnap_Threshold = parse(find(names, values, n, "AngleSnap_Threshold"), 0);
	g_AngleSnap_Angle = parse(find(names, values, n, "AngleSnap_Angle"), 0);
	{
		const char *s = find(names, values, n, "UseSmoothing");
		g_UseSmoothing = s ? (char)atoi(s) : 1;
		s = find(names, values, n, "AccelerationMode");
		g_AccelerationMode = s ? (char)atoi(s) : AccelMode_Linear;
		s = find(names, values, n, "LutSize");
		want = s ? strtoul(s, NULL, 10) : 0;
	}
	/* accel.c update_params (array limit raised: imports keep every point) */
	if (want > OC_YM_LUT_MAX) want = OC_YM_LUT_MAX;
	g_LutSize = want;
	lut = find(names, values, n, "LutDataBuf");
	if (lut) {
		const char *p = lut;
		for (; i < (int)g_LutSize * 2 && *p; i++) {
			FP_LONG val;
			p += FP64_FromString(p, &val) + 1;
			((i % 2 == 0) ? g_LutData_x : g_LutData_y)[i / 2] = val;
		}
	}
	if (i % 2 == 1) g_LutSize = 0;
	if ((unsigned long)i / 2 < g_LutSize) g_LutSize = i / 2;
	if (g_LutSize <= 1 && (g_AccelerationMode == AccelMode_Lut || g_AccelerationMode == AccelMode_CustomCurve))
		g_AccelerationMode = AccelMode_Current;
	if ((g_AccelerationMode == AccelMode_Lut || g_AccelerationMode == AccelMode_CustomCurve) && g_LutSize >= 2 &&
	    g_LutData_x[g_LutSize - 1] == g_LutData_x[g_LutSize - 2] && g_LutData_y[g_LutSize - 1] == g_LutData_y[g_LutSize - 2])
		g_AccelerationMode = AccelMode_Current;
	if (g_AngleSnap_Threshold >= FP64_PI || g_AngleSnap_Threshold < 0)
		g_AngleSnap_Threshold = 0;
	update_constants();
	return g_AccelerationMode;
}

double oc_ym_mult(double v)
{
	FP_LONG speed = FP64_FromDouble(v), m;

	if (g_PreScale != FP64_1) speed = FP64_Mul(speed, g_PreScale);
	if (g_InputCap > 0 && FP64_Sub(speed, g_InputCap) > 0) speed = g_InputCap;
	speed = FP64_Sub(speed, g_Offset);
	if (speed > 0) {
		switch (g_AccelerationMode) {
		case AccelMode_Linear: m = accel_linear(speed); break;
		case AccelMode_Power: m = accel_power(speed); break;
		case AccelMode_Classic: m = accel_classic(speed); break;
		case AccelMode_Motivity: m = accel_motivity(speed); break;
		case AccelMode_Synchronous: m = accel_synchronous(speed); break;
		case AccelMode_Natural: m = accel_natural(speed); break;
		case AccelMode_Jump: m = accel_jump(speed); break;
		case AccelMode_Lut: case AccelMode_CustomCurve: m = accel_lut(speed); break;
		default: m = FP64_1; break;
		}
	} else {
		m = modesConst.current_func_at_0;
	}
	/* X axis: both of accel.c's branches give min(cap, m * sens) */
	m = FP64_Mul(m, g_Sensitivity);
	if (g_OutputCap > 0) m = FP64_Min(g_OutputCap, m);
	return (double)m / 4294967296.0 * ((double)g_PreScale / 4294967296.0);
}

double oc_ym_param(const char *name)
{
	FP_LONG v = 0;
	if (!strcmp(name, "Sensitivity")) v = g_Sensitivity;
	else if (!strcmp(name, "RatioYX")) v = g_RatioYX;
	else if (!strcmp(name, "OutputCap")) v = g_OutputCap;
	else if (!strcmp(name, "InputCap")) v = g_InputCap;
	else if (!strcmp(name, "Offset")) v = g_Offset;
	else if (!strcmp(name, "PreScale")) v = g_PreScale;
	else if (!strcmp(name, "Acceleration")) v = g_Acceleration;
	else if (!strcmp(name, "Exponent")) v = g_Exponent;
	else if (!strcmp(name, "Midpoint")) v = g_Midpoint;
	else if (!strcmp(name, "Motivity")) v = g_Motivity;
	else if (!strcmp(name, "RotationAngle")) v = g_RotationAngle;
	else if (!strcmp(name, "AngleSnap_Threshold")) v = g_AngleSnap_Threshold;
	else if (!strcmp(name, "UseSmoothing")) return g_UseSmoothing;
	else if (!strcmp(name, "AccelerationMode")) return g_AccelerationMode;
	else if (!strcmp(name, "SyncGammaConst")) v = modesConst.gammaConst;
	else if (!strcmp(name, "SyncLogSync")) v = modesConst.logSync;
	else if (!strcmp(name, "SyncUseClamp")) return modesConst.useClamp;
	else if (!strcmp(name, "JumpR")) v = modesConst.r;
	return (double)v / 4294967296.0;
}

int oc_ym_lut(double *x, double *y, int cap)
{
	int i, n = (int)g_LutSize < cap ? (int)g_LutSize : cap;
	for (i = 0; i < n; i++) { x[i] = g_LutData_x[i] / 4294967296.0; y[i] = g_LutData_y[i] / 4294967296.0; }
	return n;
}
