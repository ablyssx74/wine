#!/bin/sh
# Builds winewayland.so (the unix half of Wine's Wayland driver) from Debian's own Wine source, on Vitruvian,
# so that it can be patched for native title bars. Run as root in a throwaway build machine: it installs packages.
# Needs a "deb-src" line in apt's sources. Only the driver is used; everything else built on the way is thrown away,
# which is why generated files that the driver does not use are left empty.
#
# (Written down from the steps that worked, not yet run from a clean start.)
set -e
W=${1:-/root/winesrc}

apt-get install -y --no-install-recommends bison flex libxkbregistry-dev libxkbcommon-dev libwayland-dev \
	wayland-protocols libegl-dev libfreetype-dev libvulkan-dev khronos-api libxml-libxml-perl autoconf dpkg-dev
mkdir -p "$W/build"
cd "$W"
apt-get source wine
S=$(find "$W" -maxdepth 1 -type d -name 'wine-*' | head -1)

# what debian/rules generates before configuring (the parts that need no further downloads)
cd "$S"
ln -sf /usr/share/misc/config.sub tools
ln -sf /usr/share/misc/config.guess tools
sed -n '/# image files used to generate/,+60p' debian/rules | grep -E '^[[:space:]]*ln -sf' | while read -r line; do
	eval "$line"
done
./tools/make_requests
./tools/make_specfiles
(cd dlls/opengl32 && ./make_opengl)
(cd dlls/winevulkan && ./make_vulkan -x /usr/share/vulkan/registry/vk.xml -X /usr/share/vulkan/registry/video.xml)
autoreconf -f

# configure names the generated sources it misses one at a time: each gets an empty stand-in
cd "$W/build"
i=0
until "$S/configure" --enable-win64 --without-mingw --without-x --without-freetype > configure.log 2>&1; do
	i=$((i + 1))
	f=$(sed -n 's/.*makedep: error: open \(.*\) : No such file or directory/\1/p' configure.log)
	if [ -z "$f" ] || [ $i -gt 200 ]; then
		tail -5 configure.log
		exit 1
	fi
	placed=0
	for mk in $(cd "$S" && grep -lwF "$f" */*/Makefile.in */Makefile.in); do
		p="$S/$(dirname "$mk")/$f"
		[ -e "$p" ] || { : > "$p"; placed=1; }
	done
	[ $placed = 1 ] || { echo "cannot place $f"; exit 1; }
done

# three generated files the build looks for in other places
mkdir -p include/wine
cp "$S/include/wine/server_tmpdir.h" include/wine/
make dlls/ntdll/unix/version.h
cp dlls/ntdll/unix/version.h "$S/dlls/ntdll/unix/"
printf '\n/* stand-in: this library is only built to link the driver, never installed */\nconst unsigned short vertical_orientation_table[4096] = {0};\n' >> "$S/dlls/win32u/font.c"

make -j"$(nproc)" dlls/winewayland.drv/winewayland.so
ls -l "$W/build/dlls/winewayland.drv/winewayland.so"
