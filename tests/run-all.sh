#!/usr/bin/env bash
# Full verification: softfloat vs SSE2 hardware, then the REAL rawaccel.sys
# machine code vs OneCurve's kernel arithmetic.
#   tests/run-all.sh /path/to/rawaccel.sys [fuzz-cases] [configs] [packets-per-config]
# rawaccel.sys must be the Raw Accel 1.7.1 release driver
# (sha256 8a62c4deef2774b43a7363b352eda79897533a1080c9c26ffeff0559e43358d7).
set -euo pipefail
cd "$(dirname "$0")/.."
SYS=${1:?path to rawaccel.sys}
mkdir -p build
echo "rawaccel.sys sha256: $(sha256sum "$SYS" | cut -c1-64)"
gcc -O2 -Icore tests/soft_fuzz.c core/oc_soft.c -o build/soft_fuzz
build/soft_fuzz "${2:-20000000}"
gcc -O2 -c core/oc_core.c -Icore -o build/h_core.o
gcc -O2 -c core/oc_soft.c -Icore -o build/h_soft.o
g++ -O2 -std=c++20 -fshort-wchar -ffp-contract=off -Wno-changes-meaning -Wno-invalid-offsetof \
    -Icore -Ithird_party/rawaccel-common tests/rawaccel_sys_harness.cpp build/h_core.o build/h_soft.o -o build/harness
build/harness "$SYS" "${3:-2000}" "${4:-5000}"
for p in profiles/*.ocp; do
  g++ -O2 -std=c++20 -ffp-contract=off -Wno-changes-meaning -Icore -Icli -Ithird_party/rawaccel-common \
      cli/main.cpp build/h_core.o build/h_soft.o -o build/onecurve 2>/dev/null
  build/onecurve compile "$p" build/profile.ocb
  echo "profile $p:"
  build/harness "$SYS" 20 100000 build/profile.ocb
done
