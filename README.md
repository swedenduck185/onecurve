# OneCurve

**One mouse curve, bit-identical on Windows and Linux.**

Same profile file + same mouse (DPI, polling rate) = the same output counts on
both systems, count for count. Not "close", not "feels the same": the same
integers reach the game.

| | Windows | Linux |
|---|---|---|
| What applies the curve | the official, **signed** Raw Accel 1.7.x driver (`rawaccel.sys`) — anti-cheat friendly, no test-signing | `onecurve.ko`, a small kernel module |
| How it's configured | `onecurve.exe` writes the driver directly (no .NET needed) | `onecurve` writes `/dev/onecurve` |
| Profile | `my-curve.ocp` | the very same `my-curve.ocp` |

## Why the result is identical

The Windows driver is compiled by MSVC with `/fp:fast`, so its real arithmetic
is *not* what the Raw Accel C++ source says. OneCurve's Linux module was written
from the **driver's machine code** instead of the source: every floating-point
step of `RawaccelCallback` and the lookup-table routine is reproduced in the
same order, with the same rounding, including the two places where `/fp:fast`
changed the math:

* interpolation computes the knot spacing `b.x - a.x` in **single** precision
  (`subss`), not double;
* the output scale is `output_dpi * 0.001`, not `output_dpi / 1000`.

The Linux side does this in exact software floating point (no FPU in the
kernel), bit-exact with the SSE2 instructions Windows executes.

Proof, not promise — see [docs/VERIFICATION.md](docs/VERIFICATION.md):

* the **real signed `rawaccel.sys` machine code** is loaded and executed on
  Linux and compared with OneCurve packet by packet: **200,040,147 packets over
  40,000 random configurations, 0 output and 0 carry mismatches**;
* a straight port of the Raw Accel C++ source disagrees with the real driver on
  ~50% of packets (the `/fp:fast` effects cascade through the sub-pixel carry);
* the software floating point matches SSE2 hardware on 300,000,000 random
  cases × 16 operations;
* negative controls: undo either `/fp:fast` quirk and the harness reports
  thousands of mismatches.

Both systems also use a **fixed report interval** (Raw Accel's "constant time
interval based on polling rate"): measured USB timing differs between operating
systems, a fixed interval does not.

## Quick start

1. Set the mouse to the same DPI and polling rate on both systems (on-board
   profile is easiest).
2. Make a profile — import one (`onecurve import settings.json my.ocp`,
   `onecurve import yeetmouse.cfg my.ocp`) or edit
   [profiles/ccp-exact.ocp](profiles/ccp-exact.ocp).
3. **Windows**: install Raw Accel 1.7.x once (its `installer.exe`; you don't need
   its GUI), then drag `my.ocp` onto `apply-profile.cmd` (or run
   `onecurve install my.ocp` as administrator). A scheduled task re-applies it
   at boot, logon, unlock and mouse plug-in.
4. **Linux**: build and load the module, then `sudo onecurve apply my.ocp`.
   NixOS: see below.
5. Run `onecurve status` on both: the **fingerprints must match**.

```
$ onecurve status
  state       on
  timing      fixed 1 ms per report (1000 Hz lock)
  speed       whole (euclidean), raw counts/ms
  sens        1x
  curve       table, 243 points, sensitivity, x 0..142.393, y 0.197579..0.669392
  fingerprint 9015-16fd-b95b-3d84
```

## Commands

```
onecurve apply <profile.ocp>      load the curve into the driver and verify the read-back
onecurve status                   what the driver is running, plus its fingerprint
onecurve show <profile.ocp>       check a profile and print its fingerprint (offline)
onecurve export [out.ocp]         save what the driver is running as a profile
onecurve import <file> [out.ocp]  YeetMouse/leetmouse .cfg or Raw Accel settings.json
onecurve sim <profile> <dx> <dy> [n]  exact output counts for n identical reports
onecurve off                      pass-through (curve kept, disabled)
onecurve install <profile.ocp>    (Windows) copy to %ProgramData%\OneCurve + scheduled task
onecurve uninstall                (Windows) remove the scheduled task
```

## Profiles (`.ocp`)

Plain text, same file on both systems:

```
name = my curve
mouse_dpi = 1600          # advisory: set the mouse to this
polling_rate = 1000       # fixed 1000/rate ms per report on both systems
speed = whole             # whole | separate (per axis) | max
sens = 1                  # Raw Accel output DPI = 1000 * sens
curve = table             # table | none
table_output = sensitivity   # sensitivity (y = multiplier) | velocity (y = output speed)
points:
  0 0.2
  20 0.2
  40 0.45
  90 0.67
end
```

Optional: `yx_ratio`, `left_ratio`, `up_ratio`, `rotation`, `speed_min`,
`speed_max` (input speed clamp), `domain_x/y`, `range_x/y`, `dpi_normalize`
(Raw Accel's device DPI), `points_y:` + `curve_y` for `speed = separate`.
x is speed in counts/ms (in/s with `dpi_normalize`), up to 257 points; numbers
are parsed exactly (decimal or C99 hex floats), so both systems get the same bits.

### What is (and isn't) reproduced exactly

Exact: lookup tables (sensitivity or velocity), no-accel, sensitivity / output
DPI, Y/X ratio, left/up ratios, rotation, input speed clamp, domain and range
weights, whole (euclidean or max) or per-axis speed, DPI normalisation, fixed
report interval.

Raw Accel features that need `pow`/`exp`/`atan`/`sin` *inside the driver*
(classic/natural/jump/power/synchronous formulas, smoothing, angle snapping,
directional range weights, Lp norms) cannot be made bit-identical because the
two systems' math libraries differ in the last bit. OneCurve handles formulas by
**compiling them into a 257-point table** with Raw Accel's own formula code at
import time — the table, not the formula, then runs on both systems, so they
still agree with each other exactly (the import reports how far the table is
from the formula, typically < 0.1%). Smoothing and snapping are dropped with a
warning.

## Linux

Any distro (kernel ≥ 6.11.7):

```
cd linux && make && sudo insmod onecurve.ko      # or: dkms add . (dkms.conf included)
sudo onecurve apply my.ocp
```

Unload YeetMouse/leetmouse first — two curve modules would stack.
`/sys/module/onecurve/parameters/{fingerprint,stats}` show the active curve and
counters. The module attaches to every mouse at the head of the input chain, so
everything (libinput, games via evdev or relative pointer) sees the curve. Set
the compositor's own acceleration to flat.

NixOS (flake):

```nix
inputs.onecurve.url = "github:<you>/onecurve";   # or git+file:///path/to/onecurve
# in your modules:
imports = [ inputs.onecurve.nixosModules.default ];
services.onecurve = { enable = true; profile = ./my-curve.ocp; };
```

## Windows

* Needs the **official Raw Accel 1.7.x driver** (signed by its authors and
  accepted by common anti-cheats). Install it once with Raw Accel's
  `installer.exe`. Do **not** run the Raw Accel GUI afterwards — it would
  overwrite the settings (re-run `onecurve apply` if you do).
* `onecurve status` also checks the installed `rawaccel.sys` against the exact
  build that was verified (sha256 `8a62c4de…358d7`, Raw Accel 1.7.1).
* Build from Linux with `windows/build.sh` (MinGW, static, no runtime DLLs).

Why not a new driver of our own? A Windows kernel driver must be signed through
Microsoft (EV certificate + attestation); test-signed drivers are blocked by
anti-cheat. Raw Accel's signed driver is already everywhere, so OneCurve makes
Linux match *it*.

## Tests

```
tests/run-all.sh /path/to/rawaccel.sys
```

## Licence

GPL-2.0-or-later (kernel module, tool). `core/` is GPL-2.0-or-later OR MIT.
Raw Accel's headers in `third_party/rawaccel-common` are MIT (© a1xd).
