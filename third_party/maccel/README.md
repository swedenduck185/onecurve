# maccel curve code (vendored)

From https://github.com/Gnarus-G/maccel at commit
`e398002eb6df8c7dcf0fe3fad66d0d05d6dcf1e2` (GPL-2.0, see LICENSE; `fixedptc.h`
is BSD-2-Clause, © Ivan Voras, Tim Hartrick).

Used by `onecurve import` (`cli/drivers/maccel_eval.c`) to measure where
maccel's fixed-point math departs from its formulas, and for `--driver-math`.
Nothing here runs in OneCurve's kernel module.

Files from `driver/`, unmodified except `div128_s64_s64_s64` in `utils.h`: the
x86 `idivq` inline assembly is replaced by the same signed 128/64 division in
C, which returns the same quotient and sets a flag instead of trapping on
overflow.
