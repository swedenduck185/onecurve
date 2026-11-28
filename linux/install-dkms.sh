#!/bin/sh
# Install onecurve.ko through DKMS (rebuilt automatically on kernel updates).
#   sudo linux/install-dkms.sh            install / update
#   sudo linux/install-dkms.sh remove     uninstall
# The sources in linux/ are links into core/; DKMS needs real files, so they
# are copied (dereferenced) to /usr/src/onecurve-<version>.
set -eu
cd "$(dirname "$0")"
VER=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' dkms.conf)
DST=/usr/src/onecurve-$VER
[ "$(id -u)" = 0 ] || { echo "run as root (sudo $0)"; exit 1; }
command -v dkms >/dev/null || { echo "dkms is not installed (install your distribution's dkms package)"; exit 1; }
if dkms status -m onecurve -v "$VER" 2>/dev/null | grep -q onecurve; then
    dkms remove -m onecurve -v "$VER" --all || true
fi
rm -rf "$DST"
[ "${1:-}" = remove ] && { echo "removed onecurve $VER"; exit 0; }
mkdir -p "$DST"
for f in Kbuild Makefile dkms.conf onecurve_main.c oc_core.c oc_core.h oc_soft.c oc_soft.h oc_types.h; do
    cp -L "$f" "$DST/$f"
done
dkms add -m onecurve -v "$VER"
dkms build -m onecurve -v "$VER"
dkms install -m onecurve -v "$VER"
modprobe onecurve
echo "onecurve $VER installed; now: sudo onecurve apply <profile.ocp>"
