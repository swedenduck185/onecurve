#!/usr/bin/env bash
# Imports every fixture and checks the result.
#   exact formats: the fingerprint must not change
#   fitted formats: the reported deviation from the original curve must stay small
# (fitted tables depend on the platform's libm in the last bit, so their
# fingerprints are not pinned; import once and use that .ocp everywhere.)
set -uo pipefail
OC=$(realpath "${1:-build/onecurve}")
cd "$(dirname "$0")"
fail=0
exact() {   # file fingerprint
    out=$("$OC" import "$1" 2>&1 >/dev/null) || { echo "FAIL $1: $out"; fail=1; return; }
    fp=$(sed -n 's/^fingerprint //p' <<<"$out")
    if [ "$fp" = "$2" ]; then echo "ok   $1 (exact, $fp)"; else echo "FAIL $1: fingerprint $fp, expected $2"; fail=1; fi
}
fitted() {  # file max-percent
    out=$("$OC" import "$1" 2>&1 >/dev/null) || { echo "FAIL $1: $out"; fail=1; return; }
    dev=$(grep -o 'max deviation [0-9.]*%' <<<"$out" | grep -o '[0-9.]*' | sort -g | tail -1)
    if [ -n "$dev" ] && awk -v d="$dev" -v m="$2" 'BEGIN{exit !(d <= m)}'; then echo "ok   $1 (fitted, max deviation $dev%)";
    else echo "FAIL $1: deviation '$dev' (limit $2%)"; fail=1; fi
}
exact  ccp/p1.dat                    14ed-4643-9dec-82a4
exact  yeetmouse-lut.cfg             2beb-9611-cd23-825c
exact  rawaccel-lut.json             4bde-0e0a-2d9a-3b88
exact  hyprland-custom.conf          966e-9883-2324-6284
exact  points.csv                    a1fe-d256-b3bf-1c04
fitted ccp/main-curve.ccurve         0.01
fitted customcurve4-profiles.json    0.01
fitted leetmouse-config.h            0.001
fitted maccel.txt                    0.01
fitted maccel-resets                 0.01
fitted rawaccel-natural.json         0.01
fitted yeetmouse-classic.cfg         0.01
fitted yeetmouse-config.h            0.01
# CCP: the spline model against CCP's own samples of the same curve
"$OC" import ccp/p1.dat /tmp/oc_fx_p1.ocp >/dev/null 2>&1
"$OC" import ccp/main-curve.ccurve /tmp/oc_fx_cc.ocp >/dev/null 2>&1
if "$OC" compare /tmp/oc_fx_p1.ocp /tmp/oc_fx_cc.ocp --max 0.0002 >/dev/null; then
    echo "ok   .ccurve spline model vs the p1.dat samples of the same curve: within 0.02%"
else echo "FAIL .ccurve vs p1.dat:"; "$OC" compare /tmp/oc_fx_p1.ocp /tmp/oc_fx_cc.ocp; fail=1; fi
exit $fail
