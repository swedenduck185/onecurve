#!/usr/bin/env bash
# Full verification: softfloat vs SSE2 hardware, then the REAL rawaccel.sys
# machine code vs OneCurve's kernel arithmetic (random configs + every shipped profile).
#   tests/run-all.sh /path/to/rawaccel.sys [fuzz-cases] [configs] [packets-per-config]
# rawaccel.sys must be the Raw Accel 1.7.1 release driver
# (sha256 8a62c4deef2774b43a7363b352eda79897533a1080c9c26ffeff0559e43358d7).
set -euo pipefail
cd "$(dirname "$0")/.."
SYS=${1:?path to rawaccel.sys}
echo "rawaccel.sys sha256: $(sha256sum "$SYS" | cut -c1-64)"
make -s build/onecurve build/soft_fuzz build/harness
build/soft_fuzz "${2:-20000000}"
build/harness "$SYS" "${3:-2000}" "${4:-5000}"
for p in profiles/*.ocp; do
  build/onecurve compile "$p" build/profile.ocb
  echo "profile $p:"
  build/harness "$SYS" 20 100000 build/profile.ocb
done
# every importer's output through the real driver code too
for f in tests/fixtures/*.* tests/fixtures/ccp/* tests/fixtures/maccel-resets; do
  case "$f" in *.sh) continue;; esac
  build/onecurve import "$f" build/fixture.ocp >/dev/null 2>&1
  build/onecurve compile build/fixture.ocp build/profile.ocb
  printf '%-40s' "import $(basename "$f"):"
  build/harness "$SYS" 10 50000 build/profile.ocb | grep "OneCurve kernel"
done
