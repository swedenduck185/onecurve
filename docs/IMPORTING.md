# Importing curves

```
onecurve import <file|directory|driver> [out.ocp] [options]
```

The format is detected from the content; `--from FORMAT` forces one
(`rawaccel`, `yeetmouse`, `leetmouse`, `maccel`, `ccurve`, `p1dat`,
`customcurve4`, `libinput`, `points`).

| option | meaning |
|---|---|
| `--rate HZ` | your mouse's polling rate. OneCurve uses a fixed report interval of 1000/HZ ms on both systems. Defaults to the file's value, else 1000. |
| `--dpi N` | your mouse's DPI (recorded in the profile as a reminder). |
| `--profile NAME` | pick a profile from a file that holds several (Raw Accel, CustomCurve 4). |
| `--max-speed V` | fit compiled tables up to V counts/ms (default 1000). Lower it to spend all 257 points on the speeds you actually reach. |
| `--velocity` | point lists: the second column is output speed, not a multiplier. |
| `--driver-math` | YeetMouse / maccel: copy what the old driver's fixed-point code computes instead of its formula. |

## What "exact" and "compiled" mean

Raw Accel's driver — and OneCurve's Linux module, which reproduces it — read a
curve from a **lookup table** of up to 257 points: linear between points,
linear past the last point, the first value below the first point.

* **Exact**: the source already is such a table (Raw Accel LUT, YeetMouse
  LUT/custom curve, Custom Curve Pro's `p1.dat`, libinput custom, point
  lists). The points are copied; the only change is single-precision
  storage, which Raw Accel uses too. Points that lie exactly on straight
  segments are dropped when a table has more than 257.
* **Compiled**: the source is a formula or a smooth spline. OneCurve evaluates
  it and builds the best 257-point table it can. With a fixed report interval
  the driver only ever looks up the speeds `|(dx, dy)| × rate/1000` for
  integer counts, so the fit is measured at exactly those speeds up to 256
  counts per report, and on a fine grid (plus a search inside every segment)
  above that. The deviation printed is the worst case over all of them —
  typically 0.001–0.01%.

Either way, the table is what both systems run, so Windows and Linux agree
with each other exactly. **Import once and copy the `.ocp`**: compiled tables
depend on the platform's math library in the last bit.

Below the first table point and past the fit range the table holds or
extrapolates as described above; the import tells you when that differs from
the original curve (for example "past that it extrapolates (3.6% off by speed
4000)").

## Raw Accel

`settings.json` lives next to `rawaccel.exe`. Lookup tables (`lut` mode) are
exact. `classic`, `natural`, `jump`, `power` and `synchronous` (gain or
legacy) are compiled with Raw Accel's own formula code
(`third_party/rawaccel-common`). Output DPI, Y/X, left/up ratios, rotation,
input speed cap, domain and range weights, per-axis ("by component") or
max-norm speed, DPI normalisation and polling rate are carried over exactly.

Dropped, with a warning: angle snapping, smoothing, Lp norms other than 2 and
∞, different X/Y range weights in whole mode. Per-device entries are ignored
(the default device config is used).

## YeetMouse

Accepted: the GUI's exported `.cfg` (`sens=…`, `accelMode=…`), the
`config.h` export (`#define …`), or the live driver
(`onecurve import yeetmouse`, which reads `/sys/module/yeetmouse/parameters`).
All modes: linear, power, classic, motivity, synchronous, natural, jump, LUT
and custom curve; with or without smoothing; sensitivity, Y/X ratio,
pre-scale, offset, input and output caps, rotation.

The parameters are parsed and validated by **YeetMouse's own driver code**
(vendored in `third_party/yeetmouse`), so a config the driver rejects is
imported as what the driver then runs (no acceleration) and you are told why.
The curve itself is YeetMouse's formula evaluated exactly. During import
OneCurve also runs the driver's fixed-point version and warns if the two
differ by more than 0.5% anywhere up to 1000 counts/ms; `--driver-math`
imports the fixed-point version instead.

Known driver quirks the import reports: the synchronous mode with
smoothness 0 compares `L < 1` / `L > -1` instead of `-1` / `+1` (a step instead
of the clamp the GUI draws); power mode with an exponent near 0.05 makes the
driver divide by zero. LUT/custom-curve tables are exact when pre-scale,
offset and caps are neutral; otherwise the whole pipeline is compiled.

Angle snapping is dropped. With both an output cap and a Y/X ratio,
YeetMouse caps each axis separately; OneCurve caps X and scales Y.

## leetmouse

`config.h` (`#define SENSITIVITY 0.85f` …) or the live driver
(`onecurve import leetmouse`). Linear acceleration with sensitivity cap,
offset, speed cap (which also limits output speed, as in leetmouse), pre- and
post-scale (anisotropic pre-scale becomes Raw Accel domain weights).
leetmouse measures time in whole milliseconds; the import reproduces that for
your `--rate`.

## maccel

The live driver (`onecurve import maccel`), its saved values
(`onecurve import /var/opt/maccel/resets`), or a text file of
`NAME = value` lines with decimal values (as shown by the maccel TUI):
`MODE`, `SENS_MULT`, `YX_RATIO`, `INPUT_DPI`, `ANGLE_ROTATION`, `ACCEL`,
`OFFSET`, `OUTPUT_CAP`, `DECAY_RATE`, `LIMIT`, `GAMMA`, `SMOOTH`, `MOTIVITY`,
`SYNC_SPEED`. Linear, natural and synchronous; `INPUT_DPI` maps to Raw Accel's
DPI normalisation, which scales speed and output the same way maccel does.

As with YeetMouse, the formula is imported and maccel's own fixed-point code
(`third_party/maccel`) is used to warn about drift; `--driver-math` copies the
fixed-point output. Example: at maccel's default synchronous settings its
driver falls back to 1.0× above roughly 500 normalised counts/ms, while the
formula stays at the 1.5× limit.

## Custom Curve Pro / CustomCurve

* **`p1.dat` (Custom Curve Pro 3.x): exact.** This is CCP's own driver table
  for profile 1 (`p2.dat` for profile 2, …), found in a `profiles` folder of
  its installation. It holds the curve sampled at 502 evenly spaced speeds,
  which the driver interpolates linearly; OneCurve copies those samples,
  dropping only points that lie exactly on straight segments.
* **`.ccurve` (Custom Curve Pro 3.x).** The editor points are the control
  polygon of a uniform cubic B-spline; corner points are tripled so the curve
  passes through them. OneCurve rebuilds the curve from that and samples it
  the way CCP does. Checked against a real `p1.dat` of the same curve: within
  0.012% everywhere (2 counts in a 19,000-count stroke).
* **`profiles.json` (CustomCurve 4.x, `%APPDATA%\CustomCurve`).** Same point
  editor and spline model (`x|y|tension|e`, where `e` marks a corner);
  left/right slope modes, euclidean/max speed and rotation are read. Only
  verified against 3.x output so far; tension other than 0.5 is not modelled
  (you are warned).

x is counts/ms and y the sensitivity multiplier, as in Custom Curve. Custom
Curve's other settings (smoothing, hand acceleration, bias, angle snapping,
inversion) are reported and dropped.

## libinput (Hyprland, sway, …)

Any text containing `custom <step> <v0> <v1> …` — a Hyprland
`accel_profile = custom 2.5 0 1.5 3.75 …` line, a sway config, a note. libinput
treats the values as output speeds at input speeds 0, step, 2·step, … in raw
device units per millisecond, interpolates linearly and extrapolates the last
segment; that is exactly a Raw Accel velocity table, so the import is exact.
libinput measured report timing and did not round; OneCurve uses the fixed
interval and carries remainders.

After switching, set the compositor's own profile to flat with sensitivity 0.

## Point lists

Two numbers per line (comma, semicolon, tab or space separated; a header line
and `#` / `//` comments are ignored): speed in counts/ms, then the
sensitivity multiplier — or the output speed with `--velocity`.
