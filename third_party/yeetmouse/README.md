# YeetMouse curve code (vendored)

From https://github.com/AndyFilter/YeetMouse at commit
`78dcd0d573bedd5dd7b9e29e9162b28c9eb2fd7b` (GPL-2.0, see LICENSE; the fixed-point
library in `driver/FixedMath` is FixPointCS, MIT).

Used by `onecurve import` to parse and validate YeetMouse settings exactly as
the driver does and to measure where the driver's fixed-point math departs
from its formulas (`cli/drivers/yeetmouse_eval.c`). Nothing here runs in
OneCurve's kernel module.

Files: `driver/accel_modes.c`, `driver/accel_modes.h`, `driver/FixedMath/*`,
`shared_definitions.h` — unmodified except one function:

* `Div128_64` in `driver/FixedMath/Fixed64.h`: the x86 `idivq` inline assembly
  is replaced by the same signed 128/64 division in C, which returns the same
  quotient and sets a flag instead of trapping when the quotient overflows
  (in the kernel that trap is a crash). This also makes it build on non-x86.

`shim/linux/*.h` are minimal userspace stand-ins for the kernel headers.
