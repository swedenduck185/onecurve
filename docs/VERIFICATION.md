# Verification

All numbers below were measured on 2026-11-28 on an i9-9900KF (x86-64, SSE2,
MXCSR = 0x1F80: round-to-nearest-even, no FTZ/DAZ — the Windows default).

## 1. What Windows actually computes

Driver: `rawaccel.sys` from the Raw Accel 1.7.1 release,
sha256 `8a62c4deef2774b43a7363b352eda79897533a1080c9c26ffeff0559e43358d7`
(identical to the copy installed on the test machine).

`driver.vcxproj` builds with `<FloatingPointModel>Fast</FloatingPointModel>`.
Disassembly (`objdump -d -M intel`) of the per-packet path:

| RVA | function | notes |
|---|---|---|
| `0x1a40` | `RawaccelCallback` (with `modifier::modify` inlined) | SSE2 scalar, no FMA, no x87 |
| `0x1690` | `callback_template<lookup>` | **`subss`**: knot spacing in single precision |
| `0x1680` | `callback_template<accel_noaccel>` | returns constant 1.0 |
| `0x20f0` | `speed_processor::calc_speed_whole` | `x*x + y*y`, `sqrtpd` |
| `0x17f0` | device setup (`set_ext_from_cfg`) | `1000.0/dpi`, `1000.0/polling_rate` |
| `0xc238` | modifier constructor | **`output_dpi * 0.001`** (not `/ 1000`) |

`core/oc_core.c` follows this machine code; each step is commented with the
instruction it mirrors.

## 2. Software floating point vs hardware

`tests/soft_fuzz.c` compares `oc_add/sub/mul/div/sqrt`, `subss`/`addss`,
`cvtss2sd`, `cvtsi2sd`, `cvttsd2si`, `maxsd`, `minsd` and ordered compares with
the real instructions (inline asm, fixed operand order), including NaN
payloads, infinities, subnormals, ties and cancellation:

```
300000000 cases x 16 ops: 0 mismatches
```

## 3. The real driver code vs OneCurve

`tests/rawaccel_sys_harness.cpp` maps the signed PE image at its preferred base,
stubs the two WDF calls and the class-service callback `RawaccelCallback`
makes, builds a `DEVICE_EXTENSION` exactly as the driver lays it out (offsets
checked against the machine code with `static_assert`), and runs the driver's
own callback on batches of `MOUSE_INPUT_DATA` packets. The same packets go
through `oc_process()` (the Linux kernel arithmetic). Outputs and the sub-count
carry are compared bit for bit after every batch.

Random configurations cover: table sizes 2..257, sensitivity and velocity
tables, no-accel, whole/max/per-axis speed, polling rates 125..8000, DPI
normalisation, output DPI, Y/X, left/up ratios, rotation, speed clamp,
domain and range weights; inputs from 0 to full `INT32` range.

```
rawaccel.sys vs OneCurve: 40000 configs, 200040147 packets
  OneCurve kernel arithmetic: 0 output mismatches, 0 carry mismatches (607675 packets passed through by both)
  plain port of the Raw Accel C++ source: 101465451 mismatches (50.7225%)
```

With the shipped profile `profiles/ccp-exact.ocp`:

```
rawaccel.sys vs OneCurve: 200 configs, 20000198 packets
  OneCurve kernel arithmetic: 0 output mismatches, 0 carry mismatches
```

### Negative controls

The harness must fail when the replica is wrong:

| deliberate change in `oc_core.c` | result (500 configs, 1M packets) |
|---|---|
| knot spacing in double (as the source reads) | 5,433 output / 108,687 carry mismatches |
| `output_dpi / 1000` instead of `* 0.001` | 204 output / 44,050 carry mismatches |

## 4. Live Linux kernel path

Module loaded on the running 6.18.60 kernel, profile applied, 53 synthetic
reports (straight, reversed, diagonal, vertical) injected through a uinput
mouse; the cursor moved by exactly the predicted counts for all 53
(`frames=53 changed=53 rejected=0`).

### Other kernels (NixOS VM tests, `nix build .#checks.x86_64-linux.vm-<kernel>`)

`tests/vm/test.nix` boots a VM on a given kernel, loads `onecurve.ko`, applies
`profiles/ccp-exact.ocp`, creates a uinput mouse and sends straight, reversed,
diagonal, vertical, slow and fast reports; the totals read back from its evdev
node must equal `onecurve sim` exactly:

| kernel | cases | result |
|---|---|---|
| 6.1.192 | 6 (410 reports) | all exact, no frames lost |
| 6.6.162 | 6 | all exact |
| 6.12 | 6 | all exact |
| latest (nixpkgs) | 6 | all exact |

Kernels before 6.11 pass a const frame to input handlers; OneCurve edits it in
place there (as YeetMouse/leetmouse do) and cannot add an axis to a frame, so
a rotation that moves a single-axis report onto the other axis is counted in
`stats` as `dropped_axis` on those kernels.

## 5. Windows tool

* Built with MinGW (static). `static_assert`s pin Raw Accel's struct sizes
  (`modifier_settings` 5184, `device_settings` 1456) to the 1.7.x layout.
* The conversion `oc_config -> Raw Accel structs` is the same code the harness
  feeds to the real driver code above.
* Under Wine: `show` prints the same fingerprint as Linux, `import` produces
  byte-identical profile text, `simseq` produces identical counts.
* Not yet observed on real Windows at the time of writing: the driver write and
  read-back (`onecurve apply` verifies the read-back itself and prints the
  fingerprint), and `onecurve install`'s scheduled task.

## 6. Importers

`tests/import_check.cpp` (`make test`) imports random settings of every
supported tool the way `onecurve import` does and compares the per-report
multiplier OneCurve will apply (table × output scale × DPI factor) with the
original tool's, at every speed a report of up to 256 counts can have at the
profile's polling rate (500 – 8000 Hz) plus a fine grid up to 1000 counts/ms.
References are the tools' own code where it can run here (Raw Accel's formula
code; YeetMouse's and maccel's formulas, cross-checked with their vendored
fixed-point driver code), and leetmouse's / libinput's arithmetic written out.

```
importer                  sets  worst error  old driver drifted from its formula (>0.5%)
Linear                      60  7.301e-06
Power                       60  4.081e-05
Classic                     60  4.415e-04
Motivity                    60  2.685e-05
Synchronous                 60  6.140e-05  19 of 60 sets
Natural                     60  1.560e-05
Jump                        60  3.213e-05
Lut                         60  1.660e-06
maccel linear               60  9.238e-06
maccel natural              60  1.487e-05  38 of 60 sets
maccel synchronous          60  4.685e-05  48 of 60 sets
Raw Accel classic           60  6.939e-05
Raw Accel jump              60  1.983e-05
Raw Accel natural           60  2.065e-05
Raw Accel synchronous       60  5.628e-05
Raw Accel power             60  2.614e-05
leetmouse                   60  3.062e-05
libinput custom             60  2.940e-05
all importers within tolerance
```

(The first eight rows are YeetMouse modes. "Drifted" counts random settings
for which the tool's own fixed-point driver code departs from its formula by
more than 0.5% somewhere up to 1000 counts/ms; the importer warns about those.)

Custom Curve Pro: the B-spline model rebuilt from a real `.ccurve` matches the
502 samples CCP's driver uses for the same curve (`p1.dat`) to within 4e-5,
at most 0.012% of the sensitivity; over 1000-report strokes of 1..200 counts
the two tables differ by at most 2 counts in 19,054. `p1.dat` itself imports
exactly; against the hand-made 243-point table of the same curve
(`profiles/ccp-exact.ocp`) the difference is 0.00001% and 0 counts.

Every fixture's imported profile was also run through the real `rawaccel.sys`
code (section 3): 12 profiles × 500,000 packets, 0 output and 0 carry
mismatches — compiled tables, velocity tables and DPI-normalised profiles
behave on Windows exactly as on Linux (`tests/run-all.sh` repeats this).

`tests/fixtures/check.sh` imports one real-format file per tool and pins the
fingerprints of the exact imports. The Windows build run under Wine produces
byte-identical profiles for 11 of the 12 fixtures; the twelfth (a compiled
spline) differs by 0.00001% (0 counts on every stroke) because the two C
runtimes' `pow` differ in the last bit — hence "import once, copy the .ocp".

## What remains outside the proof

* Both systems must deliver the same raw counts per report. They do for a
  normal HID mouse (the value in the HID report), but this cannot be checked
  from one OS.
* MXCSR in the Windows kernel is assumed to be the default (RNE, no FTZ/DAZ);
  values in this pipeline never reach the subnormal range anyway.
* Settings written by the Raw Accel GUI instead of `onecurve` (e.g. rotation,
  whose direction vector the GUI computes with the C runtime's `cos`/`sin`) may
  differ in the last bit — `onecurve status` will show a different fingerprint.
