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

## What remains outside the proof

* Both systems must deliver the same raw counts per report. They do for a
  normal HID mouse (the value in the HID report), but this cannot be checked
  from one OS.
* MXCSR in the Windows kernel is assumed to be the default (RNE, no FTZ/DAZ);
  values in this pipeline never reach the subnormal range anyway.
* Settings written by the Raw Accel GUI instead of `onecurve` (e.g. rotation,
  whose direction vector the GUI computes with the C runtime's `cos`/`sin`) may
  differ in the last bit — `onecurve status` will show a different fingerprint.
