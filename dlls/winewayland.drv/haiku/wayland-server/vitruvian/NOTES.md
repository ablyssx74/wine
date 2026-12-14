# HaiWay and Wine on Vitruvian: where things stand (2026-12-14)

The wine-mimalloc recipe (Wine 11.23, the CachyOS package) built for Vitruvian, with HaiWay as a server of its own.
Released as `vos-wine` 11.23-1 (tag `vitruvian-11.23-1`).

## Building the package (in a throwaway build machine)

1. Put `wine-11.23.tar.xz`, `mimalloc-2.2.4.tar.gz` and `wine-11.23-linux.patch` (from the Arch package's folder) in one
   folder, and run `sh build-wine.sh <folder>`.
2. `patch -d <folder>/wine-11.23 -Np1 < wine-11.23-native-titlebar.patch`, then `make` in `<folder>/build-wine`.
3. Build the server with `../Makefile.vitruvian`.
4. `sh package-wine.sh <folder> <haiway-server> <dxvk-tools.zip> <dxvk-LICENSE>`


## Tried in a VM (software graphics)

64-bit and 32-bit Notepad with Vitruvian's title bar: typing, zoom, restore, save dialog, close, Deskbar entry.
DXVK creates devices (64 and 32 bit) and `d3dpaint.c` draws into a window.

## Not tried

A real graphics card (`vos-wine` sets `MESA_VK_WSI_DEBUG=sw` so that frames come through main memory), OpenGL, sound,
video, games. No menu entry or file association yet: programs are started with `vos-wine program.exe`.
