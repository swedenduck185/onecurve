/* SPDX-License-Identifier: GPL-2.0-or-later */
/* maccel's own sensitivity code (driver/accel.h). */
#include "driver_eval.h"
#include "driver/accel.h"

static struct accel_args oc_mc_args;

void oc_mc_setup(const struct oc_mc_params *p)
{
	struct accel_args a = { 0 };
	a.sens_mult = p->sens_mult;
	a.yx_ratio = p->yx_ratio;
	a.input_dpi = p->input_dpi;
	a.angle_rotation_deg = p->angle_rotation;
	a.tag = (enum accel_mode)p->mode;
	switch (a.tag) {
	case linear:
		a.args.linear.accel = p->accel; a.args.linear.offset = p->offset; a.args.linear.output_cap = p->output_cap;
		break;
	case natural:
		a.args.natural.decay_rate = p->decay_rate; a.args.natural.offset = p->offset; a.args.natural.limit = p->limit;
		break;
	case synchronous:
		a.args.synchronous.gamma = p->gamma; a.args.synchronous.smooth = p->smooth;
		a.args.synchronous.motivity = p->motivity; a.args.synchronous.sync_speed = p->sync_speed;
		break;
	default:
		break;
	}
	oc_mc_args = a;
}

double oc_mc_sens(double speed)
{
	struct vector s = sensitivity(fpt_rconst(speed), oc_mc_args);
	return fpt_todouble(s.x);
}

int64_t oc_mc_from_double(double v) { return fpt_rconst(v); }
