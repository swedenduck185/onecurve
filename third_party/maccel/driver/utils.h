#ifndef _UTILS_H_
#define _UTILS_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

#include "dbg.h"
extern int oc_fixed_fault;

static inline int64_t div128_s64_s64_s64(int64_t high, int64_t low,
                                         int64_t divisor) {
  /* OneCurve: maccel divides with idivq, which traps when the quotient
   * overflows; same quotient otherwise, fault flagged instead of crashing. */
  __int128 n = (__int128)(((unsigned __int128)(uint64_t)high << 64) | (uint64_t)low);
  __int128 q;
  if (divisor == 0) { oc_fixed_fault = 1; return 0; }
  q = n / divisor;
  if (q > INT64_MAX || q < INT64_MIN) { oc_fixed_fault = 1; return 0; }
  return (int64_t)q;
}

static inline int is_digit(char c) { return '0' <= c && c <= '9'; }

#endif
