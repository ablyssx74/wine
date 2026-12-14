# HaiWay on Vitruvian: where things stand (2026-12-14)

Experiment, not released. HaiWay runs as its own server, `haiway-server [program args]`, for Debian's stock Wine 10.0.
Build it with `../Makefile.vitruvian`; start Windows programs with `vos-wine program.exe` (this folder), which gives
each one its own Deskbar entry.

Tried in a VM with 64-bit Notepad and Minesweeper: typing, menus, dragging, save dialog, closing, two at once.
Not tried: 32-bit programs (no wine32 there), and it is not packaged.

## Still to do

1. Native title bars. HaiWay draws one when a client asks for server decoration (`testclient.c` does), but Debian's
   Wine never asks and draws its own. Port from this fork's `winewayland.drv` into Debian's source:
   - `pGetWindowStyleMasks` (window.c, waylanddrv_main.c)
   - binding `org_kde_kwin_server_decoration_manager` (wayland.c)
   - `wayland_surface_set_native_decor` and the configure/resize handling (wayland_surface.c)

   `build-winedrv.sh` builds the unmodified driver (it imports the same symbols as Debian's).
2. Package `vos-wine` and the patched `winewayland.so` as a .deb.
3. Caption glyphs in Wine's own title bars show as "0 1 r" without `fonts-wine` (moot once titles are native).
