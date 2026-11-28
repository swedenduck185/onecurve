/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Runs the curve code of other mouse-acceleration drivers (vendored in
 * third_party/) so imports reproduce exactly what those drivers compute. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* YeetMouse (driver/accel_modes.c + accel.c's per-report steps, Q32.32). */
/* Parameters by sysfs name ("Sensitivity", "AccelerationMode", "LutDataBuf", ...),
 * values as the strings the driver would parse. Returns the mode the driver
 * ends up running (0 = it rejected the parameters); msg gets its messages. */
int oc_ym_setup(const char *const *names, const char *const *values, int n, char *msg, int msglen);
double oc_ym_mult(double speed);          /* X multiplier for a 1 ms report at this speed (counts/ms) */
double oc_ym_param(const char *name);     /* a parameter as the driver holds it */
int oc_ym_lut(double *x, double *y, int cap); /* the LUT as the driver parsed it */

/* maccel (driver/accel.h, Q32.32). Parameters as raw Q32.32 integers. */
struct oc_mc_params {
	int64_t sens_mult, yx_ratio, input_dpi, angle_rotation;
	int64_t accel, offset, output_cap, decay_rate, limit, gamma, smooth, motivity, sync_speed;
	int mode;
};
void oc_mc_setup(const struct oc_mc_params *p);
double oc_mc_sens(double speed);          /* sensitivity incl. SENS_MULT at a normalised speed */
int64_t oc_mc_from_double(double v);      /* maccel's own decimal -> Q32.32 (fpt_rconst) */

int oc_fixed_take_fault(void);            /* 1 if the driver code hit a divide error since the last call */

#ifdef __cplusplus
}
#endif
