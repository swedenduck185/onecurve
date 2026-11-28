# OneCurve

**One mouse curve, bit-identical on Windows and Linux.**

If you play on both systems, the same aim should land in the same place on
both. OneCurve makes that true down to the last count: same profile file +
same mouse settings = the same integers reach the game, report for report.
Not "close", not "feels the same".

Bring your curve with you: OneCurve imports from **Raw Accel, YeetMouse,
leetmouse, maccel, Custom Curve Pro / CustomCurve, libinput (Hyprland, sway…)**
and plain point lists.

| | Windows | Linux |
|---|---|---|
| applies the curve | the official, **signed** Raw Accel 1.7.x driver: anti-cheat friendly, no test-signing | `onecurve.ko`, a small kernel module |
| configured by | `onecurve.exe` (talks to the driver directly, no .NET needed) | `onecurve` (through `/dev/onecurve`) |
| profile | `my-curve.ocp` | the very same `my-curve.ocp` |

## Quick start

1. **Pin your mouse settings.** Set the same DPI and polling rate on both
   systems (the mouse's on-board profile is easiest).
2. **Get a profile.** Import your current curve (see below), or start from
   [`profiles/ccp-exact.ocp`](profiles/ccp-exact.ocp) and edit it, or draw one
   in the [editor](editor/onecurve-editor.html) (open it in a browser).
3. **Windows.** Install [Raw Accel 1.7.x](https://github.com/RawAccelOfficial/rawaccel/releases)
   once (run its `installer.exe`; you never need its GUI), then
   `onecurve install my-curve.ocp` in an administrator terminal. A scheduled
   task re-applies it at boot, logon, unlock and when a mouse is plugged in.
4. **Linux.** Install the module and the tool (see [Linux](#linux)), then
   `sudo onecurve apply my-curve.ocp`.
5. **Check.** Run `onecurve status` on both systems. **The fingerprints must
   match.**

```
$ onecurve status
  state       on
  timing      fixed 1 ms per report (1000 Hz lock)
  speed       whole (euclidean), raw counts/ms
  sens        1x
  curve       table, 243 points, sensitivity, x 0..142.393, y 0.197579..0.669392
  fingerprint 9015-16fd-b95b-3d84
```

## Import your curve

```
onecurve import <file> my-curve.ocp
```

The format is detected automatically. On Linux, `onecurve import yeetmouse`
(or `leetmouse`, `maccel`) reads the curve straight from the running driver.

| from | what to give it | result |
|---|---|---|
| **Raw Accel** | `settings.json` (next to `rawaccel.exe`) | lookup tables: **exact**. classic, natural, jump, power, synchronous: compiled with Raw Accel's own formula code |
| **YeetMouse** | exported `.cfg`, `config.h`, or the live driver | every mode; LUT / custom curve: **exact** |
| **leetmouse** | `config.h` or the live driver | linear accel with caps, pre/post scale |
| **maccel** | the live driver, `/var/opt/maccel/resets`, or a `NAME = value` list | linear, natural, synchronous |
| **Custom Curve Pro 3.x** | `p1.dat` (the driver's own table): **exact**; or a `.ccurve` | `.ccurve` rebuilt from its spline, within 0.012% of CCP's own samples |
| **CustomCurve 4.x** | `profiles.json` (`%APPDATA%\CustomCurve`) | same spline model (`--profile NAME` picks one) |
| **libinput** custom accel | a Hyprland/sway config, or any text with `custom <step> <points…>` | **exact** |
| anything else | a CSV / text list of `speed value` pairs | **exact** (`--velocity` if the values are output speeds) |

Every import tells you exactly what happened: which parts are exact, how far a
compiled table is from the original curve (measured at every speed the driver
can actually see), and anything that could not be carried over. Typical
compiled-table deviation is 0.001–0.01%. [docs/IMPORTING.md](docs/IMPORTING.md)
has the details for each tool.

Useful options: `--rate HZ` (your polling rate), `--dpi N`, `--profile NAME`,
`--max-speed V` (focus the table on speeds up to V counts/ms),
`--driver-math` (YeetMouse/maccel: copy the old driver's fixed-point output
instead of its formula — see below).

**Import once, then copy that `.ocp` to the other system.** The file is the
source of truth; don't re-import separately on each OS.

`onecurve compare a.ocp b.ocp` shows how far apart two profiles are, both as a
multiplier and in counts over real strokes.

### Things worth knowing

* **Measured vs fixed timing.** Raw Accel (default), YeetMouse, maccel and
  libinput divide by the *measured* time between reports, which differs
  between operating systems and USB stacks. OneCurve always uses a fixed
  interval (Raw Accel's "constant time interval based on polling rate") on
  both systems — that is part of what makes them identical. At a steady
  polling rate the curve is the same.
* **Old drivers that drift.** YeetMouse and maccel compute their curves in
  fixed point. For some settings that drifts from their own formula (for
  example maccel's synchronous curve falls back to 1.0× above roughly 500
  counts/ms at its default settings, and YeetMouse has a sign bug in its
  smoothness-0 synchronous clamp). OneCurve runs the drivers' own code during
  import, tells you when that happens, and imports the formula unless you
  pass `--driver-math`.
* **Rounding.** YeetMouse and leetmouse round each report to the nearest
  count; Raw Accel and OneCurve truncate. All of them carry the remainder, so
  totals agree to within one count.
* **Turn off the other acceleration.** Set your compositor/desktop
  acceleration to flat with sensitivity 0, uninstall or blacklist YeetMouse /
  leetmouse / maccel, and on Windows keep "Enhance pointer precision" off.

## Why the result is identical

The Windows driver is compiled by MSVC with `/fp:fast`, so its real
arithmetic is *not* what the Raw Accel C++ source says. OneCurve's Linux module
was written from the **driver's machine code** instead: every floating-point
step of `RawaccelCallback` and the lookup routine is reproduced in the same
order with the same rounding, including the two places where `/fp:fast`
changed the math (knot spacing in single precision; `output_dpi * 0.001`
instead of `/ 1000`). The kernel has no FPU, so this runs in exact software
floating point that matches SSE2 bit for bit.

Proof, not promise ([docs/VERIFICATION.md](docs/VERIFICATION.md)):

* the **real signed `rawaccel.sys` machine code** is loaded and run on Linux
  and compared with OneCurve packet by packet: **200,040,147 packets over
  40,000 random configurations, 0 output and 0 carry mismatches**;
* a straight port of the Raw Accel C++ source disagrees with the real driver
  on ~50% of packets;
* the software floating point matches SSE2 hardware on 300,000,000 random
  cases × 16 operations.

Raw Accel features that need `pow`/`exp`/`atan` *inside the driver*
(formula curves, smoothing, angle snapping, directional weights, Lp norms)
can't be bit-identical across two different math libraries. OneCurve
compiles formula curves into a 257-point table at import time instead; the
table then runs identically on both systems. Smoothing and angle snapping are
dropped, with a warning.

## Commands

```
onecurve apply <profile.ocp>      load the curve and verify the driver's read-back
onecurve status                   what the driver is running, plus its fingerprint
onecurve show <profile.ocp>       check a profile and print its fingerprint
onecurve import <file> [out.ocp]  convert another tool's curve
onecurve export [out.ocp]         save what the driver is running as a profile
onecurve compare <a> <b>          how far apart two profiles are
onecurve sim <profile> <dx> <dy> [n]  exact output counts for n identical reports
onecurve off                      pass-through (curve kept, disabled)
onecurve install <profile.ocp>    (Windows) copy to %ProgramData%\OneCurve + scheduled task
onecurve uninstall                (Windows) remove the scheduled task
```

## Profiles (`.ocp`)

Plain text, the same file on both systems:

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

x is speed in counts/ms (in/s with `dpi_normalize`), at most 257 points,
linear between points and past the last one. Optional: `yx_ratio`,
`left_ratio`, `up_ratio`, `rotation`, `speed_min`, `speed_max`, `domain_x/y`,
`range_x/y`, `dpi_normalize`, `points_y:` + `curve_y` for `speed = separate`.
Numbers are parsed exactly (decimal or C99 hex floats), so both systems get
the same bits.

## Windows

* Needs the **official Raw Accel 1.7.x driver**, signed by its authors and
  accepted by common anti-cheats. Install it once with Raw Accel's
  `installer.exe`. Don't run the Raw Accel GUI afterwards — it would overwrite
  the settings (run `onecurve apply` again if you do).
* `onecurve status` also checks the installed `rawaccel.sys` against the exact
  build that was verified (Raw Accel 1.7.1, sha256 `8a62c4de…358d7`).
* Why not a driver of our own? Windows kernel drivers must be signed through
  Microsoft (EV certificate + attestation), and test-signed drivers are
  blocked by anti-cheat. Raw Accel's signed driver is already everywhere, so
  OneCurve makes Linux match *it*.

## Linux

Any distribution, kernel 6.1 or newer, 64-bit.

```
make                                # the tool: build/onecurve
sudo make install                   # -> /usr/local/bin/onecurve
sudo linux/install-dkms.sh          # the module, rebuilt automatically on kernel updates
sudo onecurve apply my-curve.ocp
```

(Without DKMS: `make module && sudo insmod linux/onecurve.ko`.)

The module attaches to every mouse at the head of the input chain, so
everything — libinput, X11, Wayland compositors, games reading evdev or
relative pointer motion — sees the curve. Unload YeetMouse/leetmouse/maccel
first; two curve modules would stack. To apply the profile at boot, run
`onecurve apply` from a systemd unit (see `nix/module.nix` for one).
`/sys/module/onecurve/parameters/{fingerprint,stats}` show the active curve
and counters.

**NixOS** (flake):

```nix
inputs.onecurve.url = "github:swedenduck185/onecurve";
# in your configuration:
imports = [ inputs.onecurve.nixosModules.default ];
services.onecurve = { enable = true; profile = ./my-curve.ocp; };
```

## Building and testing

```
make            # Linux tool          make windows   # onecurve.exe (MinGW cross-compiler)
make module     # kernel module       make test      # importer, fixture and soft-float checks
make test-driver RAWACCEL_SYS=/path/to/rawaccel.sys   # + the real Windows driver vs OneCurve
```

`windows/build.sh` builds the Windows tools with Nix, no other setup needed.

## Licence

GPL-2.0-or-later (kernel module, tool). `core/` is GPL-2.0-or-later OR MIT.
Bundled: Raw Accel's headers (`third_party/rawaccel-common`, MIT, © a1xd);
YeetMouse's curve code (`third_party/yeetmouse`, GPL-2.0, with FixPointCS
fixed-point math, MIT); maccel's curve code (`third_party/maccel`, GPL-2.0,
with fixedptc, BSD-2). OneCurve is not affiliated with any of these projects;
Custom Curve Pro is not open source, and nothing of it is included — its file
formats are read for interoperability.
