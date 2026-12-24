#!/bin/sh
# Packages what build-wine.sh built, with HaiWay, as vos-wine_<version>_amd64.deb.
#   sh package-wine.sh <build folder> <haiway-server> <dxvk-tools.zip> <dxvk-LICENSE>
# The build folder is build-wine.sh's, after the title bar patch (wine-11.23-native-titlebar.patch), the tray patch
# (wine-11.23-tray.patch, with systray_vitruvian.c copied into dlls/winewayland.drv), then another make.
set -e
here=$(cd "$(dirname "$0")" && pwd)
W=$(cd "$1" && pwd)
server=$(realpath "$2"); dxvk=$(realpath "$3"); dxvk_license=$(realpath "$4")
ver=11.23-13
vos=$(dpkg-query -W -f='${Version}' vos)
root=$(mktemp -d)
tmp=$(mktemp -d)
trap 'rm -rf "$root" "$tmp"' EXIT
chmod 755 "$root"
P=/usr/lib/vos-wine

make -C "$W/build-wine" -j"$(nproc)" DESTDIR="$root" install >/dev/null
install -m755 "$(readlink -f "$W/build-mimalloc/libmimalloc.so")" "$root$P/lib/wine/x86_64-unix/libmimalloc-wine.so"
# (headers and import libraries are only for building other programs with Wine)
rm -rf "$root$P/include" "$root$P/share/man"
find "$root$P" -name '*.a' -delete

# DXVK and vkd3d-proton: wineboot copies them into every new prefix (see the patch; WINEDXVK=0 leaves them out)
unzip -q "$dxvk" -d "$tmp"
for arch in x64:x64 x32:x86; do
	install -Dm644 -t "$root$P/share/wine/dxvk/${arch%:*}" "$tmp"/dxvk-tools/dxvk-"${arch#*:}"/*.dll \
		"$tmp"/dxvk-tools/vkd3d-proton-"${arch#*:}"/*.dll
done

strip --strip-unneeded "$root$P"/lib/wine/x86_64-unix/*.so
for f in "$root$P"/bin/*; do
	if head -c4 "$f" | grep -q ELF; then strip --strip-unneeded "$f"; fi
done
x86_64-w64-mingw32-strip --strip-unneeded "$root$P"/lib/wine/x86_64-windows/*.dll "$root$P"/lib/wine/x86_64-windows/*.exe \
	"$root$P"/share/wine/dxvk/x64/*.dll
i686-w64-mingw32-strip --strip-unneeded "$root$P"/lib/wine/i386-windows/*.dll "$root$P"/lib/wine/i386-windows/*.exe \
	"$root$P"/share/wine/dxvk/x32/*.dll

install -Dm755 "$server" "$root/system/lib/vos-wine/haiway-server"
install -Dm755 "$here/vos-wine" "$root/usr/bin/vos-wine"
# asked by vos-wine whether there is a graphics card DXVK can use
mkdir -p "$root/usr/lib/vos-wine"
gcc -O2 -s "$here/gpucheck.c" -o "$root$P/vos-wine-gpu" -ldl
# the tray icons of Windows programs: the program Wine's driver starts, and the item it puts into the Deskbar
sh "$here/build-tray.sh" "$tmp/tray"
install -m755 "$tmp/tray/vos-wine-tray" "$tmp/tray/winetrayitem" "$root/system/lib/vos-wine/"
d="$root/usr/share/doc/vos-wine"
install -Dm644 "$W/wine-11.23/COPYING.LIB" "$d/COPYING.LIB"
install -Dm644 "$W/mimalloc-2.2.4/LICENSE" "$d/mimalloc-LICENSE"
install -Dm644 "$dxvk_license" "$d/dxvk-LICENSE"
install -Dm644 "$tmp/dxvk-tools/vkd3d-proton-x64/COPYING" "$d/vkd3d-proton-COPYING"

mkdir -p "$root/DEBIAN"
cat > "$root/DEBIAN/postinst" <<'END'
#!/bin/sh
# a .deb carries no file attributes, and icons and signatures are looked up in them: copied from the resources
for f in haiway-server vos-wine-tray winetrayitem; do
	resattr -O -o /system/lib/vos-wine/$f /system/lib/vos-wine/$f || true
done
END
chmod 755 "$root/DEBIAN/postinst"
# double-click: Wine Launcher and the Windows file types
sh "$here/add-launcher.sh" "$root"
cat > "$root/DEBIAN/control" <<EOC
Package: vos-wine
Version: $ver
Architecture: amd64
Maintainer: ablyssx74
Section: otherosfs
Priority: optional
Installed-Size: $(du -sk "$root" | cut -f1)
Depends: vos (>= 0.7.0+git250), vos (<< 0.8~), libc6, libfreetype6, libfontconfig1, libwayland-client0, libxkbcommon0, libxkbregistry0, libegl1, libgl1, libgles2, libgbm1, libvulkan1, libunwind8, libudev1, libdbus-1-3, libpulse0, libasound2t64, libgnutls30t64, libsdl2-2.0-0, libpcap0.8t64, libgstreamer1.0-0, libgstreamer-plugins-base1.0-0, libpng16-16t64
Recommends: mesa-vulkan-drivers, gstreamer1.0-plugins-good
Description: Windows programs on Vitruvian (Wine 11.23 with HaiWay)
 Wine 11.23 with mimalloc, DXVK and fixes from the Haiku port, showing its windows as Vitruvian's own through the
 HaiWay Wayland server. Run a program with: vos-wine program.exe
 DXVK is used when a graphics card has a Vulkan 1.3 driver, Wine's own Direct3D otherwise.
EOC
dpkg-deb --root-owner-group -Zxz --build "$root" "vos-wine_${ver}_amd64.deb"
