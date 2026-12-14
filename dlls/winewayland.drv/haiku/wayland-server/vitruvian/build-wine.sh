#!/bin/sh
# Builds the wine-mimalloc recipe (the Arch/CachyOS package's PKGBUILD) on Vitruvian, installed to /usr/lib/vos-wine
# so that it can sit beside Debian's Wine.
#   sh build-wine.sh <folder with wine-11.23.tar.xz, mimalloc-2.2.4.tar.gz and wine-11.23-linux.patch>
set -e
W=$(cd "${1:-.}" && pwd)
prefix=/usr/lib/vos-wine
pkgver=11.23
mi=2.2.4
flags="-O2 -march=x86-64-v2 -mtune=generic"   # runs on processors without AVX too
jobs=$(nproc)
cd "$W"

[ -d "wine-$pkgver" ] || { tar -xf "wine-$pkgver.tar.xz"; patch -d "wine-$pkgver" -Np1 -i "$W/wine-11.23-linux.patch"; }
[ -d "mimalloc-$mi" ] || tar -xf "mimalloc-$mi.tar.gz"

# MI_OVERRIDE=OFF: only Wine's Windows heap uses it; MI_LOCAL_DYNAMIC_TLS: ntdll.so loads it with dlopen
CFLAGS="$flags" cmake -S "mimalloc-$mi" -B build-mimalloc -DCMAKE_BUILD_TYPE=Release -DMI_OVERRIDE=OFF \
	-DMI_LOCAL_DYNAMIC_TLS=ON -DMI_OPT_ARCH=OFF -DMI_BUILD_TESTS=OFF -DMI_BUILD_STATIC=OFF -DMI_BUILD_OBJECT=OFF
cmake --build build-mimalloc -j "$jobs"

mkdir -p build-wine
cd build-wine
# no X server there: HaiWay is the only display
[ -f Makefile ] || "../wine-$pkgver/configure" --prefix="$prefix" --with-wayland --without-x \
	--enable-archs=x86_64,i386 --disable-tests CFLAGS="$flags"
make -j "$jobs"
