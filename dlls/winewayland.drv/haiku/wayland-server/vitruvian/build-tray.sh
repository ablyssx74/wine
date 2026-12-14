#!/bin/sh
# Builds vos-wine-tray and the item it puts into the Deskbar, in the folder given (or out-vitruvian).
# The item is the Haiku port's (../../trayitem.cpp), as a library: the Deskbar here loads no program as an add-on.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/../out-vitruvian}
mkdir -p "$out"
# (stripped as they are linked: stripping afterwards would take the resources off again)
flags="-O2 -s -w $(pkg-config --cflags vos)"
g++ $flags -o "$out/vos-wine-tray" "$here/tray.cpp" -lbe -lroot
rc -o "$out/tray.rsrc" "$here/tray.rdef"
xres -o "$out/vos-wine-tray" "$out/tray.rsrc"
g++ $flags -fPIC -shared -o "$out/winetrayitem" "$here/../../trayitem.cpp" -lbe -lroot
rc -o "$out/trayitem.rsrc" "$here/../../trayitem.rdef"
xres -o "$out/winetrayitem" "$out/trayitem.rsrc"
