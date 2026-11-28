#!/usr/bin/env bash
# Cross-compile the Windows tool from Linux (needs Nix). Output in build/.
#   windows/build.sh [profile-to-embed.ocp]
# The optional profile is compiled into onecurve-silent-embedded.exe as a
# fallback for when the profile file next to it cannot be read.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
gcc_w=$(nix build --no-link --print-out-paths nixpkgs#pkgsCross.mingwW64.buildPackages.gcc | grep -v -- -man$)
mcfg=$(nix build --no-link --print-out-paths nixpkgs#pkgsCross.mingwW64.windows.mcfgthreads)
mcfg_dev=$(nix build --no-link --print-out-paths nixpkgs#pkgsCross.mingwW64.windows.mcfgthreads.dev)
export PATH=$gcc_w/bin:$PATH
W=x86_64-w64-mingw32
CF=(-O2 -ffp-contract=off -D_USE_MATH_DEFINES -D__USE_MINGW_ANSI_STDIO=1
    -Icore -Icli -Icli/win-shim -Ithird_party/rawaccel-common -I"$mcfg_dev/include")
LF=(-static -s -L"$mcfg/lib" -lole32 -lshell32 -luuid)
DF=(-Icli/drivers -Ithird_party/yeetmouse -Ithird_party/yeetmouse/driver -Ithird_party/maccel -Ithird_party/yeetmouse/shim -Wno-unused-function)
$W-gcc "${CF[@]}" -c core/oc_core.c -o build/w_core.o
$W-gcc "${CF[@]}" -c core/oc_soft.c -o build/w_soft.o
$W-gcc -O2 "${DF[@]}" -c cli/drivers/yeetmouse_eval.c -o build/w_ym.o
$W-gcc -O2 "${DF[@]}" -c cli/drivers/maccel_eval.c -o build/w_mc.o
OBJ=(build/w_core.o build/w_soft.o build/w_ym.o build/w_mc.o)
$W-g++ "${CF[@]}" -std=c++20 -Wno-changes-meaning cli/main.cpp "${OBJ[@]}" -o build/onecurve.exe "${LF[@]}"
$W-g++ "${CF[@]}" -std=c++20 -Wno-changes-meaning -mwindows cli/main.cpp "${OBJ[@]}" -o build/onecurve-silent.exe "${LF[@]}"
if [ $# -ge 1 ]; then
  python3 - "$1" > build/embedded_profile.h <<'PY'
import sys
src = open(sys.argv[1]).read()
out, cur = [], ''
for ch in src:
    cur += ch if 32 <= ord(ch) <= 126 and ch not in '"\\?' else '\\%03o' % ord(ch)
    if ch == '\n':
        out.append('"' + cur + '"'); cur = ''
if cur: out.append('"' + cur + '"')
print('static const char OC_EMBEDDED_PROFILE[] =\n' + '\n'.join(out) + ';')
PY
  $W-g++ "${CF[@]}" -std=c++20 -Wno-changes-meaning -mwindows -DOC_EMBED -Ibuild cli/main.cpp "${OBJ[@]}" -o build/onecurve-silent-embedded.exe "${LF[@]}"
fi
ls -la build/*.exe
