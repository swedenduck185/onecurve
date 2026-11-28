/* OneCurve userspace shim: just enough of <linux/...> for the vendored curve code. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#ifndef __cplusplus
#ifndef static_assert
#define static_assert _Static_assert
#endif
#endif
extern int oc_fixed_fault;                       /* set when the driver would hit a divide error */
void oc_fixed_printk(const char *fmt, ...);      /* collects the driver's messages */
#define printk oc_fixed_printk
#define KERN_INFO ""
