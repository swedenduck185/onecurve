/* SPDX-License-Identifier: GPL-2.0-or-later OR MIT */
/* OneCurve: fixed-width types that work in the Linux kernel and in userspace. */
#ifndef OC_TYPES_H
#define OC_TYPES_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
typedef s32 oc_i32;
typedef u32 oc_u32;
typedef u64 oc_u64;
typedef s64 oc_i64;
typedef u16 oc_u16;
typedef u8 oc_u8;
#else
#include <stdint.h>
#include <string.h>
typedef int32_t oc_i32;
typedef uint32_t oc_u32;
typedef uint64_t oc_u64;
typedef int64_t oc_i64;
typedef uint16_t oc_u16;
typedef uint8_t oc_u8;
#endif

/* IEEE-754 values are always carried as raw bit patterns. */
typedef oc_u64 oc_f64;
typedef oc_u32 oc_f32;

#endif
