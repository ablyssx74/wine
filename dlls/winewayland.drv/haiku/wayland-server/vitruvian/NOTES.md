# HaiWay and Wine on Vitruvian: where things stand (2026-12-14)

The wine-mimalloc recipe (Wine 11.23, the CachyOS package) built for Vitruvian, with HaiWay as a server of its own.
Released as `vos-wine` 11.23-4 (tag `vitruvian-11.23-4`).

## Building the package (in a throwaway build machine)

1. Put `wine-11.23.tar.xz`, `mimalloc-2.2.4.tar.gz` and `wine-11.23-linux.patch` (from the Arch package's folder) in one
   folder, and run `sh build-wine.sh <folder>`.
2. `patch -d <folder>/wine-11.23 -Np1 < wine-11.23-native-titlebar.patch`, then the same with
   `wine-11.23-tray.patch` and `wine-11.23-steam.patch`, copy `systray_vitruvian.c` to `<folder>/wine-11.23/dlls/winewayland.drv/`, and `make` in
   `<folder>/build-wine`.
3. Build the server with `../Makefile.vitruvian`.
4. `sh package-wine.sh <folder> <haiway-server> <dxvk-tools.zip> <dxvk-LICENSE>`


## Steam (11.23-7)

`wine-11.23-steam.patch`:
- the Haiku port's surfaces for windows of another process (`win32u`: `dce.c`, `cursoricon.c`), without which Steam's
  windows stay black: its GPU process draws into the window of another;
- `create_remote_surface()` no longer takes the lock its caller already holds. Haiku lets that pass, Linux stops the
  thread for ever (the Haiku tree has the same line);
- `ntdll` gives `steam.exe` `-cef-disable-gpu -cef-disable-gpu-compositing -no-cef-sandbox`; `WINE_STEAM_GPU=1` leaves
  them out.

In the server: the seat no longer keeps the data device of a client that has gone (it crashed at the next click), and the
server does not leave while a program without a window is still connected (Steam restarting itself).

## Program icons (11.23-2)

`programicon.cpp`: before the server registers, it takes the icon out of the `.exe` named on the command line and gives it
to its own copy (the Deskbar's icon), and saves it at full size as `~/config/cache/wine-icons/<team>.wicn` (hDesktop's).
A program started some other way (a `.lnk`, a `.bat`) or whose `.exe` has no icon keeps Wine's.

## Tray icons and menus (11.23-3)

The tray icon of a Windows program is an item in the Deskbar's tray (and so in hDesktop's dock). `systray_vitruvian.c`,
in Wine's driver, starts `vos-wine-tray` (`tray.cpp`) and talks to it through pipes: no Vitruvian library is loaded into
Wine. The item itself is the Haiku port's `../../trayitem.cpp`. `WINE_VOS_TRAY=0` turns it off. `traytest.c` is a small
program to try it with.

The same patch has the Haiku port's popup handling, which this build did not have: menus and tooltips go where the
program asks, also away from its windows (a tray menu), and such a menu closes on a click elsewhere. A menu that lies
inside its program's window stays open on a click outside the program, as before.

## Sharp tray icons (11.23-4)

A program's tray picture is 16 x 16. `traysharp.h` (in `vos-wine-tray`) compares it with the large program icons that
`programicon.cpp` saved (`~/config/cache/wine-icons/*.wicn`); on a match the large one is shown, with whatever the program
drew on top (a badge) kept from the small picture. A tray picture that is not the program's icon stays as it is.
Tried with Telegram's own icon, and with a red badge drawn on it.

11.23-3 showed the thin windows around a self-drawn frame (Telegram) as a white border; fixed in the tray patch.

## Games on NVIDIA's driver (11.23-8)

- `HaikuDmabuf.cpp`: linux-dmabuf version 4. NVIDIA's Vulkan has no way to hand frames over in main memory, so the server
  imports each buffer with EGL and reads it back into the window's bitmap. Offered with NVIDIA's driver only
  (`HAIWAY_DMABUF=1`: any card, `HAIWAY_NO_DMABUF=1`: never). On nouveau a small test ran several times faster with it
  than through main memory; no game has been tried that way.
- `HaikuPresentation.cpp`: wp_presentation. Without it NVIDIA 550.163.01 crashed destroying a swapchain whose presents
  carried an ID (Splitgate).
- The pointer lock is Vitruvian's own grab (`BWindow::AcquirePointerGrab`), with the mouse's raw movement; a device that
  reports positions only (a VM's tablet) is locked the old way. `WINE_HAIKU_POINTER_LOCK=warp` for the old way always,
  `WINE_HAIKU_MOUSE_SPEED=<factor>` to scale the movement.
- Relative motion is followed by `wl_pointer.frame`: Wine keeps the movement until it comes.
- Building needs `libegl-dev libgbm-dev libgles-dev`.

Tried on an RTX 2060 SUPER (550.163.01, open modules) with Splitgate, and on nouveau. Firefox can freeze the machine on
NVIDIA's driver; that is not this server and is not fixed.

## Tried in a VM (software graphics)

64-bit and 32-bit Notepad with Vitruvian's title bar: typing, zoom, restore, save dialog, close, Deskbar entry.
DXVK creates devices (64 and 32 bit) and `d3dpaint.c` draws into a window.
`traytest.exe` in the Deskbar and in hDesktop: left click, right-click menu, Quit, the icon gone afterwards.

## Not tried

A real graphics card (`vos-wine` sets `MESA_VK_WSI_DEBUG=sw` so that frames come through main memory), OpenGL, sound,
video, games. No menu entry or file association yet: programs are started with `vos-wine program.exe`.

## Executable programs and graphics cards (11.23-12)

- A program marked executable was run by the kernel and failed. `/usr/lib/binfmt.d/vos-wine.conf` hands files that begin
  with `MZ` to `binfmt-run`. Only those: a `.bat` given back to the kernel starts Wine without end.
- DXVK without a Vulkan driver made Telegram close at once, and `WINEDXVK=0` did not help a folder that already had it.
  `vos-wine` asks `vos-wine-gpu` (`gpucheck.c`) and sets the Direct3D DLLs to builtin when there is no Vulkan 1.3 card
  (a software device does not count).

## Compositing desktop (11.23-13)

With the vos-compositor package, menus and frameless windows with see-through parts are real transparent windows. HaiWay asks
`/usr/lib/vos-composite/vos_composite_shim.so` whether the running app_server composites; without it nothing changes.
The view of a see-through window has no `B_TRANSPARENT_BACKGROUND` (app_server would paint the window's white ground behind it)
and copies its picture; views inside it compose their alpha.
