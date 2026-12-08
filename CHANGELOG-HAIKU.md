# Wine on Haiku: changes

What each release changed, newest first. Setup and known problems are in [README-HAIKU.md](README-HAIKU.md).

## What's new in 11.20-99

32-bit games with several busy threads are much faster on RenkuOS.

- **Unreal Tournament 3 went from 1-5 fps to 110-124 fps** in a match on the RenkuOS test machine. A 32-bit program has the kernel switch the FS base at every call into 64-bit code, and RenkuOS takes one system-wide lock for that kind of call, so threads that met there were put to sleep and woken again. Now the threads of a program take turns before they ask (`ntdll.so`). In a test program with two to four threads this went from about 54,000 switches a second to over a million.
- **Tested** on RenkuOS (hrev60072+2088) with a test build of this code: Steam and Unreal Tournament 3. One of the two test runs stayed at about 5 fps in the game, possibly while shaders were still being compiled. The release package: test programs for events, mutexes, semaphores, waits and thread wake-ups, and the 32-bit switch test. Not tested: other 32-bit programs.
- **Haiku is not affected.** With the `wine_compat` add-on a different path is used, which did not change.
- **Otherwise the same as 11.20-98.**

## What's new in 11.20-98

Games and other programs with many threads spend much less time waiting for `wineserver`, on Haiku and RenkuOS.

- **Events, mutexes, semaphores and waits on them are now handled inside the programs.** Before, each of these asked `wineserver`, which could keep a whole CPU core busy in a game. The objects now live in memory shared by the programs of a prefix, as Wine does on Linux with `ntsync`.
- **Threads wake each other directly.** The wake-ups behind condition variables, SRW locks and critical sections no longer go through `wineserver` either. In a test program, condition variable hand-offs were about four times as fast as in 11.20-97's way, but a heavily contended SRW lock got through only a little over half as many operations.
- **Splitgate: Arena Reloaded** in the practice map on the Haiku test machine went from about 50 fps to 60-70 fps, measured with a test build of this code.
- **To turn it off,** if a program hangs or misbehaves that did not with 11.20-97, close all Wine programs (`wineserver -k`) and start it with `WINE_HAIKU_NOSYNC=1`. The first program of a session decides for `wineserver`, so use the same setting for all programs running together. If turning it off helps, please report it.
- **UT4 Community Launcher:** `ut4-launcher.zip` is no longer part of the release. Use the official launcher in your normal prefix, after installing Microsoft's WebView2 runtime (`wine MicrosoftEdgeWebView2RuntimeInstallerX64.exe /silent /install`). On Haiku keep `wine_int3` installed.
- **Tested** on Haiku (hrev60531). The release package: test programs for events, mutexes, semaphores, waits and thread wake-ups, with the switch above both off and on. Earlier builds of this code: Splitgate, Steam and a number of other Wine programs. Not tested: RenkuOS.
- **Otherwise the same as 11.20-97.**

## What's new in 11.20-97

A game or other program that fills its window with its own picture is easier on `app_server` on Haiku. On RenkuOS nothing changes.

- **Windows that draw a picture without see-through parts no longer make `app_server` redraw the window behind them (`wayland-server-inproc.so`).** On Haiku, every frame of such a program made `app_server` first blend the whole see-through top-level window behind the picture, a full-screen alpha blend. With Splitgate on Haiku that took about 13 ms of every 20 ms frame, and `app_server`'s window thread for the game used 74 percent of a core. Now it uses 22 percent. RenkuOS had this behaviour already, since it has a compositor. It is on by default now on Haiku too; `HAIWAY_OPAQUE_VIEWS=0` in the environment turns it off.
- **The frame rate of Splitgate did not change** (about 42 to 52 fps in the practice map on the test machine). The load moved off `app_server`, but something else limits the game there.
- **Tested** on Haiku (hrev60531) with a package of the same code: Splitgate in the practice map, Telegram and Steam's window showed no flashes or flicker. Not tested: other programs, and RenkuOS with this package. The release package itself has not been installed or run.
- **Otherwise the same as 11.20-96.**

## What's new in 11.20-96

The Haiku theme now draws menus, list items and the progress bar, and Wine File Manager uses your colours.

- **Menus, Explorer-style list items and progress bars in the Haiku theme (`haiku.msstyles`).** The menu bar, the popup menus (background, frame, separators, highlight and check marks), the highlights of file lists in open and save dialogs, and the progress bar (in Haiku's status bar colour) are drawn in the colours of your Haiku theme. As before, these colours are those of the theme the package was made with (a dark one). Still Aero's: list view group headers and buttons, trackbars, scroll bar grippers and arrows.
- **Wine File Manager (`winefile.exe`).** Its file and folder rows were always white with black text, and a white strip showed between its drive bar and the lists. Rows now use the window and highlight colours of the system, and the strip is gone.
- **Tested** on RenkuOS (hrev60072+1826) with these files in a new prefix: Notepad's File menu and Wine File Manager. Not seen: the list item highlights of an open dialog, the progress bar, and the highlighted row of a popup menu.
- **Otherwise the same as 11.20-95.**

## What's new in 11.20-95

Windows programs get the title bar and frame of Haiku, controls drawn the way Haiku draws them, and start light or dark as your Haiku appearance is. All three are on by default.

- **Haiku's title bar and frame (`winewayland.so`, `winecfg.exe`).** A window with a title bar gets Haiku's tab and frame from `app_server`, and Wine draws no caption of its own. Menus, tooltips, tool windows, full-screen windows and programs that draw their own frame (Telegram) get no system frame. It is on unless you turn it off: winecfg, Graphics tab, "Use the system's title bar and frame (Haiku)", for all programs or for one program on the Applications tab (`NativeTitleBar` under `HKCU\Software\Wine\Wayland Driver`, and under `AppDefaults\<program>\Wayland Driver`).
- **A Haiku theme (`haiku.msstyles`).** Buttons, check boxes, radio buttons, tabs, scroll bars, edit and combo borders, group boxes, the status bar, toolbar buttons and list headers are drawn with Haiku's control look, in the colours of the Haiku theme the package was made with (a dark one). The first time a program starts in a prefix that has it, Wine switches to it; what you choose later in winecfg (Desktop Integration, Theme) is kept. `wineboot -u` puts the theme into an existing prefix. Not yet drawn the Haiku way: list view and menu interiors, progress and trackbars, scroll bar grippers and arrows. Programs without a version 6 manifest keep the classic controls.
- **Light or dark as Haiku is (`winewayland.so`, `winecfg.exe`).** When a program starts, Wine sets the light or dark theme of Windows programs from the panel colour of Haiku. winecfg has a third choice for it, "Follow the Haiku appearance", which is the default; choosing Light or Dark there keeps your choice. A program that is already running does not change.
- **Tested** on Haiku (hrev60493) with this package: Notepad (tab, frame, resize, maximize, minimize, close, status bar), winecfg, Wine File Manager, the defaults in a new prefix, Steam's login window, and full-screen. It was also tried on RenkuOS, where it worked as expected (the libraries of this package were built on Haiku). Not tested: Telegram with its own frame, other programs that draw their own frame, a game window, and dragging a frame edge with a real pointer.
- **Otherwise the same as 11.20-92.**

## What's new in 11.20-92

A double click on a Windows title bar minimizes the window, as it does on a Haiku window's tab. On a RenkuOS that supports it, windows dragged by their own title bar wobble like other windows.

- **A double click on a title bar minimizes (`win32u.so`).** It maximized the window, as Windows does. Click the program in the Deskbar or a dock to bring it back; the maximize button works as before. A window without a minimize button keeps the Windows behaviour, and so may a program that handles double clicks on its title bar entirely by itself.
- **Title bar drags are handed to `app_server` (`wayland-server-inproc.so`).** On a composited desktop, a window dragged by a title bar the program draws itself is then moved by `app_server`, wobbly and see-through if those are turned on. This needs a RenkuOS that includes [pull request 761](https://github.com/RenkuOS/Source/pull/761), which is not merged at the time of writing. Without it, on Haiku, and with `WINE_HAIKU_SERVER_MOVE=0`, windows move as before.
- **Tested** with this package on RenkuOS hrev60072+1418, with a test `app_server` that includes the pull request: Telegram wobbled when dragged by its title bar, and a double click minimized it. On Haiku (hrev60493): a double click minimized Telegram, and Telegram and Steam worked as before.
- **Libraries** were built on RenkuOS; everything new that they ask of the system's libraries is in Haiku's too.
- **Otherwise the same as 11.20-91.**

## What's new in 11.20-91

32-bit programs run on current RenkuOS without a kernel add-on, and links open in your default browser.

- **RenkuOS's own 32-bit support (`ntdll.so`, `wow64cpu.dll`).** RenkuOS hrev60072+1383 and newer can run 32-bit code in a 64-bit program. Wine uses that support when the kernel has it, and `wine_compat` is not needed there. On Haiku and older RenkuOS nothing changes: install `wine_compat` as before.
- **Updating RenkuOS with an older Wine installed:** install 11.20-91 first, remove `wine_compat` (commands below), then update the system. 11.20-90 and older do not know the new kernel support, and the `wine_compat` of earlier releases must not be loaded on it.
- **New add-on in `wine_compat-ds-es.zip`:** it declines to load on a kernel with its own 32-bit support. Otherwise it is the previous one. It was tried on RenkuOS (loads on hrev60072+1318, declines on +1418), not yet on Haiku.
- **Web and mail links open in your default programs (`winebrowser.exe`).** A link clicked in a Windows program opened Firefox, whatever the system's default browser was. Wine now asks the system (`/boot/system/bin/open`) first. A `Browsers` or `Mailers` value you set under `HKCU\Software\Wine\WineBrowser` still takes precedence. The 64-bit and 32-bit helpers were checked to call `open`; opening a real link through them was not part of the tests below.
- **`wine_int3` is not needed on current RenkuOS** either: the kernel reports breakpoints and single steps to the program itself.
- **AMD processors:** the 32-bit stack segment is loaded again after a system call, for a crash seen on AMD. No AMD machine was available to test it.
- **Tested** on RenkuOS hrev60072+1418: a new prefix, 64-bit and 32-bit `cmd`, a 32-bit thread test, and a breakpoint and single-step test (32 and 64 bit); Telegram and Steam started. With `wine_compat` on hrev60072+1318: a new prefix, `cmd`, the thread test, Telegram and Steam. On Haiku the same two files passed `cmd` and the thread test from a test copy; this package was not run there. Chromium, WebView2 and the Firefox sandbox were not tried without `wine_int3`, nor were hardware breakpoints.
- **Otherwise the same as 11.20-90.**

## What's new in 11.20-90

A maximized Windows program no longer lies under the Deskbar or under hDesktop's dock, taskbar or shelf.

- **A maximized window fits the free part of the screen (`wayland-server-inproc.so`).** It was made as large as the whole screen, so the Deskbar or a dock covered its edges, with the close and restore buttons among them. It now leaves room for a Deskbar that is shown (not one set to auto-hide), and for what hDesktop says its own bars take (hDesktop 1.4.1 and newer; with an older one, only the Deskbar's room is left).
- **A window that is already maximized keeps its size** when the Deskbar or the dock changes: maximize it again to fit it anew. Full-screen programs still cover the whole screen.
- **Tested** on RenkuOS (hrev60072+1318): maximizing with hDesktop's QNX theme, its dock beside the Deskbar, and the Deskbar alone. The library asks nothing of the core system libraries that Haiku (hrev60493) lacks; this release was not run there.
- **Otherwise the same as 11.20-89.**

## What's new in 11.20-89

A running Windows program can be docked in hDesktop and started again from its icon.

- **A Windows program says how to start it again (`winewayland.so`).** Haiku keeps only the beginning of a running program's command line, and every Windows program runs as Wine. Wine now writes the prefix, the program, its command line and its folder to `~/config/cache/wine-icons/<team>.launch`. hDesktop 1.2.0 and newer need this to dock a Windows program.
- **Tested** on RenkuOS (hrev60072+1318), where the installed package writes these files. The library asks nothing of the core system libraries that Haiku (hrev60493) lacks; this release was not run there.
- **Otherwise the same as 11.20-88.**

## What's new in 11.20-88

On Haiku without a compositor, no more white borders around Telegram and its tray menu.

- **No white frame around a window that draws its own (`wayland-server-inproc.so`).** Such a program (Telegram without "Use system window frame") places see-through strips around its window. Haiku cannot show a window see-through, so they were white, a regression of 11.20-84. They are no longer shown there.
- **Such a window is resized from just inside its edge**, about 5 pixels in (more at the corners), where the pointer turns into a resize arrow. A press there goes to resizing and not to the program.
- **A tray icon's menu has no white margin**: its clear edge gets the menu's own colour.
- **RenkuOS keeps the see-through strips and shadows** and resizes by them as before.
- **Tested** on Haiku (hrev60478): Telegram (resizing, closing to the tray and opening it again, moving, the tray menu). The library was built on Haiku; everything it asks of the system's libraries is also in RenkuOS's (hrev60072+1244), where this release was not run.
- **Not tested:** other programs that draw their own frame.
- **Otherwise the same as 11.20-87.**

## What's new in 11.20-87

Windows programs can share a network port, so device searches such as VLC's find HDHomeRun tuners.

- **A port that a program asks to share is shared (`wineserver`).** Haiku shares a UDP port only between programs that ask for it in its own way, and Wine did not pass the Windows request on that way. VLC's Universal Plug'n'Play search needs port 1900 and found nothing while another program held it. The other program must share it too: HaikuDVR does from 1.0.53.
- **Tested** on RenkuOS (hrev60072+1244): VLC lists the HDHomeRun tuners while the new HaikuDVR server runs; a test program binds the port and hears both tuners.
- **Not tested:** Haiku with this release, and mDNS searches of other programs.
- **Otherwise the same as 11.20-86.**

## What's new in 11.20-86

Steam's tray menu opens where it belongs.

- **Steam's tray menu opens at the icon and closes on a click elsewhere (`winewayland.so`).** The menu is a window with the styles of one with a title bar, drawn without a frame, so it opened in the middle of the screen and stayed open. A frameless, always-on-top tool window that belongs to a window that is not shown is now treated as a menu. Other windows of that kind, such as pop-up notices, are treated the same way.
- **Tested** on RenkuOS (hrev60072+1244): Steam's tray menu (place, closing it by a click elsewhere, its entries) with the same library, and a test program with the same window styles.
- **Not tested:** Haiku with this release, Steam's notices, and menus of this kind in other programs.
- **Otherwise the same as 11.20-85.**

## What's new in 11.20-85

Fixes for windows that draw their own frame (Telegram without "Use system window frame"), which 11.20-84 got wrong after resizing or closing to the tray.

- **Resizing keeps working after the window was hidden (`winewayland.so`).** The thin windows around such a window, by which it is resized, were not made again when the window was shown again.
- **No crash when such a window is hidden (`wayland-server-inproc.so`).** Closing a window that had those thin windows around it could end the program.
- **The shadow stays on the window's edges.** When the window was made narrower, the strip to its right stayed at the old edge. A window shown as part of another one now moves at once, also when it is not drawn again.
- **Tested** on RenkuOS (hrev60072+1244): Telegram (resizing, closing to the tray and opening it again, the shadow) with the same two libraries, and a test program that minimizes, hides, shows and narrows such a window.
- **Not tested:** Haiku with this release, and other programs.
- **Otherwise the same as 11.20-84.**

## What's new in 11.20-84

Tray icons of Windows programs show in the Deskbar, their menus work, and windows that draw their own frame can be resized.

- **Tray icons in the Deskbar (`libwinehaikutray.so`, `winetrayitem`).** Every tray icon of a Windows program becomes an item in the Deskbar's tray (and in docks that show it, such as hDesktop), with the program's picture and tooltip. Clicks are passed to the program, which opens its own menu at the icon. The item goes when the program does. `WINE_HAIKU_TRAY=0` turns it off. Programs keep their own setting for showing a tray icon (Telegram: Settings, Advanced).
- **Menus of tray icons open where they belong and close on a click elsewhere.** A menu whose owner is hidden was never drawn; it now gets a window at the point the program asked for. A click on the desktop, the Deskbar or a dock closes menus, which before stayed open until a click on a window of the program.
- **Windows that draw their own frame can be resized (Telegram without "Use system window frame").** Such programs resize their window from thin windows around it, which were not shown; they are now, they follow the window, and a drag on them resizes it.
- **Programs' own icons.** The program's large icon is read from its file and saved in `~/config/cache/wine-icons`, for docks to show instead of Wine's glass (hDesktop 1.0.96 does). A tray icon that is that icon is drawn from the large one.
- **A larger tray icon from Telegram.** Telegram is told a small icon size of 64, so that its tray icon with the unread count is sharp. The setting is `SmallIconSize` under `HKCU\Software\Wine\AppDefaults\Telegram.exe\Haiku` (16 gives the usual size); other programs can be given one the same way.
- **Tested** on RenkuOS (hrev60072+1244): Telegram (tray icon, menu, closing it, resizing, icons), Steam (works, by hand), and in a new prefix made with this package a test program with a tray icon, Notepad's saved icon and the Telegram setting.
- **Not tested:** Haiku with this release, tray icons of Steam and other programs, and tooltips or splash windows of programs in general, whose windows are handled differently now.
- **Otherwise the same as 11.20-83.**

## What's new in 11.20-83

Only the package's description changed.

- **A short summary and a plain description.** The summary no longer holds the list of changes; the description says what works, what to expect and what the package does not include. The package also gives the address of the source.
- **The program files are those of 11.20-82**, unchanged.
- **Tested:** the file list, sizes and requirements were compared with 11.20-82 (only the package information differs), and an install over 11.20-82 resolved in a dry run. It was not installed.

## What's new in 11.20-82

Wine programs start a little faster on Haiku and RenkuOS: a process no longer searches the whole registry for the time zone.

- **The time zone is first looked for in the zone the prefix already records (`ntdll.so`).** Haiku has no `TZ`, no `/etc/localtime` and no zoneinfo folder, so Wine could never find the zone that way, and in every process that asked for it, it opened each of the 82 zones under `Time Zones` and read about 12 values from each: about 1000 requests to the wineserver. A launch of `cmd /c exit` does this in two processes, about half of its requests. Wine now reads `TimeZoneKeyName` (under `HKLM\System\CurrentControlSet\Control\TimeZoneInformation`, which Wine keeps) and that one zone's data, and uses it only if it matches the system's offset and daylight saving dates. If it does not match, or the value is missing, the registry is searched as before.
- **Measured** on RenkuOS (hrev60072+1244): `wine cmd /c exit` ten times in a fresh prefix, the installed 11.20-81 against 11.20-82, alternating, three rounds: **261-264 ms per launch before, 238-244 ms after** (about 8% less), and **2143 requests to the server per launch before, 1483 after**. It makes starting programs, especially ones that start helper processes, a little faster; it does not change how a running program behaves.
- **Tested:** with the Eastern zone, every process reported "the hint zone matches"; with `TZ=PST8PDT` in the environment the recorded zone did not match, the registry was searched, and the result had the Pacific offset. Telegram started and ran normally on RenkuOS.
- **Not tested:** a Windows program that prints the time zone (checked with Wine's trace instead), zones with other daylight saving rules than Eastern and Pacific, and Haiku with this release.
- **Otherwise the same as 11.20-81.**

## What's new in 11.20-81

Telegram's menus on RenkuOS open where they should and no longer have a white box around them.

- **A popup menu that has no owner opens over the window it belongs to, not in the middle of the screen (`winewayland.so`).** Qt's menus (Telegram's context menu) have no owner window. While such a menu was the active window, Wine treated it as a managed window, a top-level, and Haiku's server puts a top-level in the middle of the screen. The menu opened there and jumped to its place only when the pointer reached it, so the pointer was over the wrong part of the menu and a second popup (Telegram's Formatting submenu) opened by itself. An undecorated popup with no owner is now also placed over the window under its top left corner when that window belongs to the same program, as popups with an owner already were.
- **A borderless window whose surface has an alpha channel is shown through the compositor (`wayland-server-inproc.so`, RenkuOS).** A menu with rounded corners and a shadow has clear pixels around its shape, which showed as a white box. On a composited desktop, such a window with no frame that does not cover the screen now gets `B_TRANSPARENT_WINDOW` when its buffer is committed. `HAIWAY_TRANSPARENT_POPUPS=0` turns it off and `=1` turns it on elsewhere; it is off on Haiku without a compositor.
- **Tested** on RenkuOS (hrev60072+1244): Telegram (the menu opens in place, no white box, the Formatting popup no longer opens by itself) and Steam (menus work). On Haiku (hrev60455): Telegram starts and its menus work, and Steam's menus work.
- **Not tested:** tooltips and menus of other programs, and sound and games with this release.
- **Otherwise the same as 11.20-80.**

## What's new in 11.20-80

On RenkuOS, a Wine window no longer flickers white with no setting needed: `HAIWAY_OPAQUE_VIEWS` from 11.20-78 is now on by default when the desktop is composited.

- **`HAIWAY_OPAQUE_VIEWS` is on by default on a composited desktop (`wayland-server-inproc.so`).** A Wine window is two surfaces: a toplevel whose buffer is mostly white, and a subsurface with the content. With the setting on, a surface whose buffer has no alpha channel no longer makes app_server draw the parent behind it before every frame, which is what flickered under RenkuOS's compositor. When the variable is not set, the library asks whether the desktop is composited (`is_composited_desktop()`, which RenkuOS's libbe has and Haiku's does not): on RenkuOS it is on, on Haiku it stays off.
- **`HAIWAY_OPAQUE_VIEWS=0` turns it off and any other value turns it on, on either system.** (Until 11.20-79, any value, `0` too, turned it on.)
- **Tested** on RenkuOS (hrev60072+1244): Telegram does not flicker with no variable set. The measurements for the setting itself are under 11.20-78.
- **Not tested:** `HAIWAY_OPAQUE_VIEWS=0` with this build, and Wine programs on Haiku with this release (with the setting on, Steam showed no difference on Haiku in 11.20-78). The limits listed under 11.20-78 are the same: a window whose parent has an alpha channel (the Splitgate window) keeps its parent redraw, popups still show a white box, and a window that is enlarged shows white at its new edge for a moment.
- **If you set `HAIWAY_OPAQUE_VIEWS=1` for the flicker on RenkuOS, you can remove it.**
- **Otherwise the same as 11.20-79.**

## What's new in 11.20-79

A native Haiku program that a Wine program starts, such as the browser, no longer crashes because of mimalloc, and programs built on libuv (Node, Bun, Electron's tools) can connect to the network.

- **A receive with a NULL buffer no longer fails with "Bad address" (`ntdll.so`).** libuv does a zero-length receive, with a NULL buffer pointer, on a socket that is still connecting. Haiku's `recvmsg()` answers `EFAULT` to an iovec with a NULL base even when its length is 0 (Linux accepts it); Wine turned that into an access violation and the connection was closed, so the Claude Code program inside Claude for Windows got `ECONNREFUSED` for every request ("request failed"). `try_recv()` now gives such an iovec a pointer to a dummy byte. Tested on RenkuOS with Claude for Windows: the first message gets an answer.

- **Native programs no longer get mimalloc from Wine's environment (`ntdll.so`).** Wine's loader puts mimalloc in `LD_PRELOAD` (and sets `MIMALLOC_ARENA_EAGER_COMMIT`, `MIMALLOC_ARENA_RESERVE` and `WINE_HAIKU_MIMALLOC_DONE`), and those stayed in the environment of everything Wine ran. `__wine_unix_spawnvp()`, which Wine uses to start native programs (`winebrowser`, `xdg-open`, `start /unix`), passed them on. Firefox, started by the sign-in of Claude for Windows, loaded mimalloc as well and crashed in `operator delete()` under `BResources::Unset()` while it loaded a library. The native program now gets a copy of the environment without mimalloc in `LD_PRELOAD` (other entries are kept) and without those three variables. A Wine program started this way sets mimalloc up again by itself.
- **Tested** on RenkuOS (hrev60072+1190): `wine cmd /c start https://example.com/` opens Firefox with the page, without a crash, and the Firefox process has no mimalloc loaded. The Wine programs of the same session (`wine cmd`, the services, `ping`) still load it; the wine server still does not, as before.
- **Not tested:** the `fork()` path of `__wine_unix_spawnvp()` (used when `WINE_HAIKU_FORK_SPAWN` is set), and native programs other than Firefox.
- **If you set `WINE_HAIKU_MIMALLOC=0` only to stop the browser from crashing, you can remove it.**
- **Otherwise the same as 11.20-78.**

## What's new in 11.20-78

A Wine window no longer makes Haiku's Wayland compositor draw its mostly white toplevel behind the content on every frame. It is off by default: set `HAIWAY_OPAQUE_VIEWS=1` to try it.

- **`HAIWAY_OPAQUE_VIEWS=1`: a surface whose buffer has no alpha channel is drawn without the parent behind it (`wayland-server-inproc.so`).** A Wine window is two surfaces: a toplevel whose buffer is mostly white, and a subsurface with the content. Both were views with `B_TRANSPARENT_BACKGROUND`, so every update of the content made app_server draw the whole parent first, and on a composited desktop (RenkuOS) a frame built between the two shows the white. With the variable set, a view whose buffer has no alpha channel (B_RGB32) loses that flag; the alpha formats keep it, so menus and popups (B_RGBA32) still get their parent. When a surface changes its size, its view and the parent are drawn again whole, because nothing else invalidates the new part.
- **Measured on RenkuOS** (Telegram under Wine, screen recordings at 24 frames a second, with app_server's compositor patch in place): parent draws went from about 52 a second (one before every content draw) to 2.6; scrolling gave 0 white chat frames out of 1866; while resizing, the most white in one frame went from 71% of the window to 9%.
- **Tested** with Telegram (scrolling, resizing, menus and popups), Steam and Splitgate: Arena Reloaded on RenkuOS, and a Vulkan frame-time test (60 frames a second, steady, with it on or off). On Haiku without a compositor it makes no difference (checked with Steam).
- **Not changed, and known.** It is off unless the variable is set, because it changes how every Wine window is drawn and only a few programs were tried. A window whose parent has an alpha channel (the Splitgate window) keeps its parent redraw. While a window is made larger the new part can show white, with thin black lines, until the program has drawn into it (smaller than without the variable, but visible). The white box behind some Wine popups (the reactions menu in Telegram) is there with or without the variable. Not tried against RenkuOS's app_server without its compositor patch.
- **Otherwise the same as 11.20-76.** The change for AMD processors that was tested as 11.20-77 is not in this release.

## What's new in 11.20-76

Programs that read the list of audio devices (Telegram) no longer crash on a name that has grown too long.

- **A saved audio device that is not present keeps its name (`mmdevapi.dll`, 64 and 32 bit).** Every Wine process loads the audio devices that earlier sessions saved in the registry (`HKLM\Software\Microsoft\Windows\CurrentVersion\MMDevices`). For a device that is not there any more (a Haiku audio input that came and went) it wrote the properties back with the old friendly name wrapped in `Microphone (` and `)` once more, and since every process does it, the name grew by one level at every start: after a hundred starts a name was 2400 bytes long. Programs that copy a device name into a fixed buffer (the WebRTC code in Telegram Desktop) overflowed it and stopped with a fail-fast exception (`c0000409`) at start-up. A device that is not present now keeps the properties it has. This is the same code as in upstream Wine, but there devices seldom come and go.
- **A prefix that already has the long name needs it repaired once.** In `system.reg` the lines `"{A45C254E-DF1C-4EFD-8020-67D146A850E0},14"=` and `"{026E516E-B814-414B-83CD-856D6FEF4822},2"=` of the stale device (under `MMDevices\Audio\Capture`) hold `Microphone (Microphone (Microphone (...` and can be set to a single `Microphone (<name>)`; or delete the key of the stale device (with Wine stopped). A new prefix has no such name.
- **Tested** on a real machine with Telegram Desktop (installed and portable): it crashed with a copy of the registry that had the long name, and started with the name repaired; with the new `mmdevapi.dll` the name did not grow over several starts, with the old one it grew by 13 characters at every start.
- **Otherwise the same as 11.20-75.**

## What's new in 11.20-75

Programs with several threads that allocate memory at once are much faster: the process heap of 64-bit programs comes from mimalloc.

- **The blocks of the process heap come from mimalloc (`ntdll.dll`, `ntdll.so`).** Wine's heap has one lock for the whole heap, and that lock is slow on Haiku (a thread that finds it taken sleeps, and a sleep and wake-up is slow). `HeapAlloc` and `HeapFree` on the process heap (what `malloc` and `free` of the C libraries and `GlobalAlloc`/`LocalAlloc` end up in) now take their blocks, up to 1 MB, from the mimalloc that the programs of Wine already run with. Measured with a small benchmark (`hdesktop-patches/heapbench` in the repository; 4096 live blocks for every thread, sizes from 16 bytes to 64 KB, all threads on the process heap), in millions of operations a second:

  | threads | 11.20-74 | 11.20-75 |
  |---|---|---|
  | 1 | 9.3 | 11.6 |
  | 4 | 7.9 | 40 |
  | 16 | 2.6 | 68 to 94 |

  Programs whose threads allocate from the process heap gain the most; games that bring their own allocator may not notice. Tested on a real machine with UT4, Splitgate: Arena Reloaded, CS2, UT99, Halo: The Master Chief Collection (about 12 GB in use) and UT2004: all ran well.
- **How a block looks to Windows.** A block has a 32-byte header in front of it that tells Wine's heap functions (`HeapFree`, `HeapSize`, `HeapReAlloc`, `HeapValidate`, the user value and user flags functions of `GlobalAlloc`/`LocalAlloc`) that it is a mimalloc block. The memory manager knows the memory: the first time a block of one of mimalloc's 32 MiB segments goes to a Windows program, the segment is registered as committed, read-write, private memory, so `VirtualQuery`, `ReadProcessMemory`, `WriteProcessMemory` and the checks of server calls such as message pipes see the blocks like any other heap memory. (Without that the RPC of the services failed.)
- **What stays on Wine's heap:** 32-bit programs, every heap other than the process heap, blocks over 1 MB, and heaps that are checked (`HEAP_VALIDATE` and the checking flags). `HeapWalk` does not list the mimalloc blocks.
- **Turning it off:** `WINE_HAIKU_HEAP_MI=0 wine program.exe` uses Wine's heap as before. It is off by itself when mimalloc is not loaded (`WINE_HAIKU_MIMALLOC=0`).
- **Also in this release:** `ntdll.dll` (64 and 32 bit) is built with clang as in 11.20-73 and 11.20-74.
- **Otherwise the same as 11.20-74.**

## What's new in 11.20-74

Debug options such as `WINEDEBUG=+module` no longer crash Wine when it starts.

- **A debug message printed at the very start no longer writes into the memory of mimalloc (`ntdll.so`).** Wine keeps a debug buffer for every thread and finds it with a thread key, which is made a little way into the start-up. Until then the key is 0, and key 0 is the one mimalloc (the allocator the programs of Wine run with) uses for its own thread data. A debug message printed before the key exists, for example the warning `Failed to raise limit` that `WINEDEBUG=+module` switches on, took mimalloc's data for Wine's, and wrote the message into the allocator's memory: the `wine` process crashed in `malloc` before it ran anything (Haiku's Debugger showed the text "Failed to raise limit" in the registers). Until the key exists Wine now uses the initial debug buffer. Found from a user's crash report (`wine --version` with debug options crashed; tested here with `WINEDEBUG=+module` and `err+all,fixme-all,+seh,+module`, a 64-bit and a 32-bit program, a Direct3D 12 test). In 11.20-73 and before, a debug run can start with the allocator off: `WINE_HAIKU_MIMALLOC=0 WINEDEBUG=... wine program.exe`.
- **Otherwise the same as 11.20-73** (the `dxvk-tools.zip` is the one that installs vkd3d-proton, see 11.20-73).

## What's new in 11.20-73

Programs with several threads that allocate memory at once are much faster.

- **The lock of a heap spins before it sleeps (`ntdll.dll`, 64 and 32-bit).** `HeapAlloc` and `HeapFree` (what `malloc` and `free` of the Windows C runtimes end up in) take the lock of the heap, and the lock was created with a spin count of 0: a thread that found it taken went to sleep at once, and a sleep and wake-up is slow on Haiku. Windows heaps spin 4000 times before they sleep; Wine's now spin 40000 times. Measured with a small benchmark (`hdesktop-patches/heapbench` in the repository; 4096 live blocks for every thread, sizes from 16 bytes to 64 KB, all threads on the process heap) on a real machine, in millions of operations a second: 4 threads 1.0 to 7.9, 16 threads 0.8 to 2.6, one thread unchanged (9.4). A heap of its own for every thread does 27 (4 threads) to 35 (16 threads), so the allocator itself is fast and the lock was the limit; the same loop in a native program does 75 and 99 with mimalloc. Programs whose threads each allocate from the process heap gain the most; programs that bring their own allocator (many game engines) may not notice.
- **Not done:** sending the heap calls of Windows programs to mimalloc. Each call would cross from Windows code into the native side of Wine (about 124 ns here), single-threaded programs would get slower, and 32-bit programs cannot use it.
- **`ntdll.dll` is built with clang for this release** (the 32-bit one has the same size as the one of 11.20-72). Tested with `cmd`, with a 32-bit program (`syswow64\cmd.exe`) and with the benchmark.
- **`dxvk-tools.zip` installs vkd3d-proton too (Direct3D 12 with DXVK).** Once DXVK's `dxgi.dll` is in a prefix, Wine's own Direct3D 12 cannot start: it asks the adapter for a Wine-only interface that DXVK's `dxgi` does not have, `D3D12CreateDevice` fails with "no such interface" and games say "Failed to choose a D3D12 Adapter" (Splitgate: Arena Reloaded did not start). `dxvk-install.sh install` and `create` now also put vkd3d-proton's `d3d12.dll` and `d3d12core.dll` (64 and 32 bit, the project's release build, LGPL 2.1, in the new `vkd3d-proton-x64` and `vkd3d-proton-x86` folders) into the prefix and set `d3d12` and `d3d12core` to `native`; a prefix that has vkd3d-proton already keeps its own files; the replaced files are backed up and `uninstall` puts them back. Tried on a real machine in a new prefix with a Direct3D 12 shader test (device made, 40 of 40 pipelines built) and with Splitgate: Arena Reloaded (it starts), and install, run and uninstall were tried too. A prefix that has DXVK from an earlier `dxvk-tools.zip` and no vkd3d-proton needs `install` again, or by hand: `wine reg add "HKCU\Software\Wine\DllOverrides" /v d3d12 /d native /f` (and `d3d12core`) with vkd3d-proton's files in `system32` and `syswow64`.
- **Otherwise the same as 11.20-72.**

## What's new in 11.20-72

Resizing the windows of GTK programs (Ardour) no longer freezes them or leaves them without a frame.

- **A configure that arrives inside another one is applied afterwards (`winewayland.drv`).** GTK on Windows runs its message loop from inside the window procedure that handles a resize, to repaint faster. During a fast drag the next configure was picked up by that nested loop and applied from inside the previous one, and so on, until Wine's limit of 64 nested window procedure calls was reached. After that Wine calls no window procedure any more: nothing is repainted, the thread spins on the same `WM_PAINT` for ever, the title bar and the close button of the window go dead (found by stretching Ardour's *Add Existing Media* dialog and its main window). A configure that arrives while another one is being applied is now held and applied when the outer one has finished.
- **The compositor sends one resize step at a time.** During an interactive resize the Haiku compositor sends the next configure only after the client has answered the last one, and ends the resize with a final configure of the size it reached (it sent one for every pixel of the drag before).
- **Tested in Ardour on a real machine:** the main window and the *Add Existing Media* dialog were resized hard, in and out, with the title bars and the contents staying in place and no freeze.
- **Otherwise the same as 11.20-71.**

## What's new in 11.20-71

MIDI: the keyboards and synths of Haiku are the MIDI ports of Windows programs, so Ardour sees a MIDI keyboard.

- **MIDI through Haiku's MIDI kit (`winehaiku.drv`).** The sound driver had no MIDI: Wine's `winmm` listed no MIDI input or output, and Ardour found none (`No software synthesizer midi port found`). The endpoints of Haiku's MIDI kit are the ports now: a keyboard's endpoint is a MIDI input, a synth's or an interface's endpoint is a MIDI output. When a program opens a port, the driver makes an endpoint of its own in the MIDI kit, named `Wine: <port name>`, connects it to the endpoint of the port and removes it when the port is closed. Input (notes, controllers, program changes, system exclusive in the buffers the program gives) and output (short messages with running status, system exclusive) work, also for 32-bit programs. Modelled on Wine's CoreMIDI driver; the part that talks to the MIDI kit is in the bridge library `libwinehaikushim.so`, which is linked with `libmidi2` now. An endpoint that is a software synth by its name (it has "synth" in it) is reported as one, so that the MIDI mapper finds a synthesizer.
- **The icon of Wine on those endpoints.** Programs that want PatchBay (Haiku's patch bay, in the demos) to show their icon set the `icon` property of their MIDI endpoints to a vector icon (rakarrack, Guitarix and LMMS do). The endpoints of a program in Wine get the icon of Wine the same way.
- **Tested with a Roland UM-ONE on a real machine.** A Windows test program saw it as one input and one output and read the notes played on the keyboard; PatchBay showed `Wine: Roland UM-ONE` with the icon of Wine and its meter moved when notes were played; Ardour listed the Roland and recorded notes from it. **Sending MIDI out was not tested.** The ports are those there are when a program first uses MIDI: a keyboard that is plugged in later needs the program to be started again. Only one program can read an input at a time if the device does (MidiSynth, for one, holds it open).
- **Includes 11.20-70:** the submenus of menus show (below). 11.20-70 was not released on its own.
- **Otherwise the same as 11.20-69.**

## What's new in 11.20-70

The submenus of menus show: Ardour's context menus (Play, Select, Edit, Nudge on a region) and any other program with menus inside menus.

- **A submenu is a subsurface of the window at the bottom of the chain (`winewayland.drv`).** A menu with an owner is not a window of its own: it is a Wayland subsurface of its owner, placed where the program asked for it. The Haiku compositor makes a subsurface a child view of its parent, and a view clips everything that lies outside it. A submenu lies beside its parent menu, so as a subsurface of that menu almost none of it was inside the view: the arrow of the menu item showed, and the submenu never did (found in Ardour's region menu: the trace showed a submenu at x=357 of a menu 359 pixels wide). The submenu is now a subsurface of the first window in the chain that is not a subsurface itself (the window of the program), positioned against that, and it is stacked above its parent menu (which is then its sibling) through a new field, `stack_hwnd`. Menus that are not nested are as before. Tested in Ardour on a real machine: the submenus of the region menu open beside it.
- **Otherwise the same as 11.20-69.**

## What's new in 11.20-69

Ardour (and any Windows program that records) can record what is heard, with the effects of the programs that play, through hrecord's mix input.

- **"What you hear" as a recording device (`winehaiku.drv`).** hrecord 1.15.3 can offer the mix it plays (everything that plays, rakarrack's effects included) to programs that record, as a Media Kit node called `hrecord Mix` (the new option **Offer the mix to programs that record** in the hRecord Mixer window, or `mixhub 1` on its control channel, with `--allaudio`). When that node exists, the sound driver lists one more capture device for it, **Haiku What you hear (hrecord mix)**, beside the inputs of the sound hardware, and a stream on it connects to the node instead of the hardware. The hardware's input selector (Mic in, Line in) is left as it is, and a hub is never started or stopped by the driver (hrecord owns it). When more than one node has that name (a hub that was switched off stays until the program that held it lets go, and a new one is made when it is switched on again) the newest is used. Tested with Ardour, rakarrack and hrecord on a real machine: choosing "What you hear" in Ardour records the guitar with rakarrack's effects, while the hardware inputs give the raw guitar. The mix is a float stereo signal at hrecord's mix rate, which is 48000 Hz unless the first program it taps plays at another rate (the driver only takes 48000 Hz); it includes the sound of Ardour itself, so recording while Ardour plays back material feeds it into the recording.
- **Needs hrecord 1.15.3** (a separate package) for the mix input; without it the list of devices is as in 11.20-68.
- **Otherwise the same as 11.20-68.**

## What's new in 11.20-68

Ardour no longer closes by itself when its audio backend starts.

- **The compositor no longer crashes on a window that is being closed (`wayland-server-inproc.so`).** When a program closes a window, the compositor frees the window's toplevel, clears the pointer to it and posts a quit message to the window. A resize (`FrameResized`) or an activation (`WindowActivated`) that arrived in between read through the cleared pointer (fault address `0x54`) and took the whole program down, with `Exception c0000005 in system thread` and `Segmentation violation` in the terminal and no crash log. Ardour does this when its audio backend starts, because it opens and closes dialogs and popups; it happened on some starts and not others, most often on a cold start of the wine server. Both functions now return early when the toplevel is gone. Tested with Ardour on a real machine: repeated cold starts of the backend without a crash. (The Haiku media server dying with `BTimeSource::RealTimeFor: performance time too large`, seen in the system log in the same tests, is a different, Haiku-side problem; it is not fixed by this.)
- **`WINE_HAIKU_TRACE_SEGV` names the image first (`ntdll`).** The tracing switch prints where a fault happened. The lookup of a PE module for the address could hang in a thread Wine does not know (a thread of Haiku's own, or of the compositor), so the name of the Unix library never came out. The image (the sound driver, the compositor, a Haiku library) and the offset in it are printed and flushed before that lookup now. This is how the crash above was found.
- **Includes 11.20-67:** the folders `Documents`, `Desktop` and `Downloads` of a prefix no longer make GTK file choosers fail (see below). 11.20-67 was not released on its own.
- **Otherwise the same as 11.20-66.**

## What's new in 11.20-67

The file choosers of GTK programs (Ardour, and others that use GLib) no longer fail with "Input/output error" on the Documents, Desktop and Downloads folders of a prefix.

- **A symbolic link to a directory is no longer reported as a reparse point (`ntdll`).** A new prefix has `Documents`, `Desktop` and `Downloads` as links to the folders of the home directory. Wine reported such a link as a reparse point (the Windows name for a link or a junction) in the file attributes, but a handle to it is opened through the link, so asking it for its reparse data (`FSCTL_GET_REPARSE_POINT`) answered "not a reparse point". GLib asks for the data of every reparse point it meets and turned that answer into `Error when getting information for file "C:\users\user\Documents": Input/output error`, shown as two error boxes whenever Ardour's session or file dialog opened. On Haiku the links are plain directories in the attributes now (a program sees `FILE_ATTRIBUTE_DIRECTORY`, as for `Pictures`); what is inside them is as before. Tested with a small Windows program (`Documents` and `Desktop` report the same attributes as `Pictures`) and with Ardour (the dialogs open without the error). A program that wants to tell links from folders no longer can for these; none was seen to.
- **Otherwise the same as 11.20-66.**

## What's new in 11.20-66

Sound recording works together with hrecord's input hub, so a program in Wine (Ardour) can record while rakarrack or Guitarix use the same input.

- **Recording connects to the system's default audio input (`winehaiku.drv`).** The sound hardware has one recording output, and it takes one connection. With the **input hub** of hrecord on ("share inputs"), hrecord holds that connection and hands the input out through a node of its own, **hrecord Input**, which has a free output for every program and takes the place of the system's default audio input. The 11.20-64 driver connected to the hardware itself, found it taken ("already connected") and Ardour's audio backend failed to start. The recorder now connects to the default audio input (the hub when it is on, the hardware when it is not, or when the default is a node that is gone because hrecord was killed) and takes a free output of it. The choice of input (Mic in, Line in, ...) stays on the hardware node. The recorder starts and stops only the hardware itself, never a hub (hrecord owns that), and does not release nodes it did not get. Tested with Ardour in Wine while hrecord's hub was on and rakarrack was connected, and without the hub as before.
- **Limit that stays:** without a hub only one program can record at a time. If a recording program crashes, the hardware can stay "already connected" until the media server is restarted.
- **Otherwise the same as 11.20-65.**

## What's new in 11.20-65

A name that has both IPv6 and IPv4 addresses works on a machine without IPv6: the IPv4 addresses are tried first.

- **Name lookups put IPv4 before IPv6 when there is no IPv6 route (`ws2_32`).** Windows sorts the result of `getaddrinfo` (RFC 6724) so that an address that cannot be reached comes last. Haiku's resolver does not sort: a name with both kinds of address lists the IPv6 ones first (`ciscobinary.openh264.org` has 8 of them and 4 IPv4). On a machine with no IPv6 route, `connect` to each of them fails with `WSAENETUNREACH` (10051), and a program that tries only the first address, or gives up at the first failure, never reaches the server that is there on IPv4. This was seen in TeamSpeak 6, which downloads Cisco's OpenH264 codec (video and screen sharing) over plain HTTP at start-up and logged `Failed to download openh264 binary http code: 0`; Chromium-based programs (Steam's browser) printed the same `connect failed: 10051` over and over. With the change the codec downloads and TeamSpeak writes `openh264.dll`. Whether there is an IPv6 route is found by a UDP `connect`, which sends nothing: with a route the socket gets a source address, without one it keeps `::`. With a route, a list of one kind of address, or a result that carries a canonical name, the order is as it was. Tested with a small Windows program (IPv4 first, all four connect) and with TeamSpeak (the codec downloads). **Not tested:** TeamSpeak's video and screen sharing themselves.
- **Otherwise the same as 11.20-64:** sound recording and the `int n` handling are as described below.

## What's new in 11.20-64

Sound recording works: programs such as Ardour now see the inputs of the sound hardware. Programs that probe their environment with `int n` instructions no longer get a crash from Wine.

- **Sound recording (`winehaiku.drv`).** The driver could only play; it listed no capture device, so recording programs found no inputs. Every input of the sound hardware (the items of the hardware node's input selector: `Mic in`, `Front Mic in`, `Line in`, and the others the hardware offers) is now a capture device of its own, named like `Microphone (Haiku Line in)`; the one chosen in Haiku's Media settings is the default. A capture stream chooses its input on the hardware, records through `BMediaRecorder` (the hardware node sends nothing until it is started, so the driver starts it) and converts to what the program asked for: 8, 16 or 32 bit integer or float, mono or stereo, 48000 Hz (the rate of the hardware; other rates get the 48000 Hz format suggested back). When the stream is closed the input that was chosen before is chosen again. Tested with a Windows `waveIn` program (8 devices listed, each records at 48000 Hz) and with Ardour on a real machine. **Only one program can record at a time**: the hardware node takes one connection. If a recording program crashes, the hardware can stay "already connected" until the media server is restarted.
- **`int n` instructions (`ntdll`).** On Haiku the kernel reports the fault of an `int n` instruction without its error code, so Wine did not know which interrupt it was and answered with an access violation. It reads the instruction at the fault now and handles it as on Windows: `int 0x29` (`__fastfail`) raises the fast-fail exception, `int 0x2c` and `int 0x2d` are handled as debug service calls, and other numbers raise an access violation as before. A publisher's anti-debug probe (an `int 0x80` in the Easy Anti-Cheat launcher, for one) now sees the exception Windows would give, instead of the program being stopped by Wine. This does not make any protected game run: Wine does not emulate or work around anti-cheat or anti-tamper checks.
- **Otherwise the same as 11.20-63.**

## What's new in 11.20-63

A new prefix keeps DXVK out of Steam and out of the programs that run Microsoft's WebView2.

- **Per-program overrides in `wine.inf`.** When DXVK is in a prefix with its DLL overrides set to `native` for every program, the browser engine of Steam and of the WebView2 programs (`msedgewebview2.exe`, the Epic Games Launcher, the UT4 Community Launcher) cannot use it: it needs a composition swap chain that DXVK does not have. `wine.inf` now sets `d3d8`, `d3d9`, `d3d10core`, `d3d11`, `dxgi`, `d3d12` and `d3d12core` to `builtin` under `HKCU\Software\Wine\AppDefaults\PROGRAM\DllOverrides` for `steam.exe`, `steamsysinfo.exe`, `steamwebhelper.exe`, `msedgewebview2.exe`, `EpicGamesLauncher.exe` and `netcodeplus-launcher.exe`. The games these programs start are other programs and still use DXVK. A value the user set is kept, and without DXVK the entries change nothing. Like the font replacements, they are written when a prefix is made or updated; a prefix that was updated before this release may not have them (check with `wine reg query "HKCU\Software\Wine\AppDefaults" /s`).
- **`dxvk-install.sh` in `dxvk-tools.zip` writes the same keys.** `install` and `create` add them to the prefix after the DLL overrides, for each program that has no key of its own; `uninstall` leaves them (they only name Wine's own DLLs). This is how an existing prefix gets them. The README of `dxvk-tools` says how to add another program.
- **Otherwise the same as 11.20-62:** the `RevokeDragDrop` fix and the wine server change described below are in this release as they were in 11.20-62.

## What's new in 11.20-62

The Epic Games Launcher (the new one, with its WebView2 web views) no longer crashes at start-up, and no longer runs the wine server out of open files.

- **The launcher no longer crashes in `ole32`.** The launcher's web view layer revokes the drag-and-drop target of the web view's windows, which belong to another process (`msedgewebview2.exe`). `RevokeDragDrop` read the drop target pointer that process had stored in the window's properties, called through it (an access violation in the launcher) and would have closed that process's handle. `RegisterDragDrop` already refused windows of other processes; `RevokeDragDrop` does now too (it returns `DRAGDROP_E_INVALIDHWND`). It is in the 64-bit and the 32-bit `ole32.dll`.
- **The wine server no longer holds one open file for every memory section.** A Haiku process can have 8192 open files at most. The wine server held an open file for each live anonymous memory section until the section was destroyed, and a web view can make thousands at once (about 4100 sections of 64 KiB were seen in one `msedgewebview2.exe` after clicking Install in the Epic Games Launcher). The server reached the limit, Wine printed `Too many open files`, and the launcher stalled for seconds at a time (its own HTTP client could not even start a thread). The file of an anonymous section is now kept by name until the section is destroyed, and the server keeps the 256 most recently used open and reopens the others when a process maps them. Tested with a program that makes 3000 sections: 489 open files in the server instead of 3204, and every section still held its data after being closed and reopened. After the server was killed, its leftover files were removed by the next one. This was **not yet seen in the Epic Games Launcher itself**: after the change the burst of sections did not happen again in the launcher (a cached installer was reused, and a different game downloaded without it), so the test is the stress program only.
- **Known problem: Battlefield 6 does not install through the Epic Games Launcher.** The game needs the EA app; the launcher starts the EA app installer, and its MSI stops at the custom action `JunoInitializeSession` (error 1603), so the launcher shows an error icon without a message. Not looked into further.
- **`wine_compat`:** the add-on is the same as in 11.20-59 to 11.20-61.

## What's new in 11.20-61

Steam's install dialog no longer shows blank labels and buttons, and 32-bit programs get the same type library cache as 64-bit ones.

- **Steam: the "Install" dialog was missing its text.** The checkboxes, the game's name and the drive list showed, but the labels ("Create desktop shortcut"...), the descriptive text and the **Install** and **Cancel** buttons were blank. Steam's browser (Chromium) draws a dialog's text in a fallback font while its own web font loads, and it asks for `Arial`, `Sans`, `Helvetica` and the generic `sans-serif` for it. Haiku only has its own fonts (Noto Sans and a few more), so those names found no font at all and the text was laid out with zero size. A web font that did not load in time (it happens at start-up, when Steam opens a dozen pages at once) left it that way: the dialog uses the Light weight of Steam's font, the other dialogs the Regular one, which loaded. The font replacement list in `wine.inf` already mapped the common Windows names to Noto Sans; this release adds `Sans` (the first name Chromium's last-resort font chain asks for) and maps `Times New Roman` to Noto Serif instead of Noto Sans. With the list in place every web font of Steam loads and the dialog shows its text.
- **A prefix made before this may not have the list.** A new prefix gets it from `wine.inf`. A prefix that was updated before the list was added can be without it (one was found: no `Replacements` key at all). To check, run `wine reg query "HKCU\Software\Wine\Fonts\Replacements"`; if it prints nothing, add the names by hand, for example `wine reg add "HKCU\Software\Wine\Fonts\Replacements" /v Arial /t REG_SZ /d "Noto Sans"` (the same for `Helvetica`, `Sans`, `Segoe UI`, `Verdana` and `Microsoft Sans Serif`; `Times New Roman` to `Noto Serif` and `Courier New` to `Noto Sans Mono`). Close Wine first.
- **32-bit `oleaut32.dll` with the type library cache.** The 11.20-60 fix for programs that load their own type library again and again (TextMaker's zoom) was only in the 64-bit `oleaut32.dll`. The 32-bit one has it now, and the 32-bit version of the type library test registers a library once and finds it again in the same process, as the 64-bit one does.
- **`wine_compat`:** the add-on is the same as in 11.20-59 and 11.20-60.

## What's new in 11.20-60

Two fixes for programs that show a lot of Chromium or office content: Steam no longer shows a page behind the page you left, and SoftMaker Office's zoom is smooth on pages with many tables.

- **Steam: a page no longer shows behind the page you left.** In Steam, going from **My Profile** to **My Collections** (and some other routes) showed the Collections page behind the Profile page, and it came back only after a resize or after another page had been shown first. Steam's pages are windows of the web helper, which Wine puts onto Steam's window from shared memory, one layer per window. The fix of 11.20-40 skipped the layer of a window that is hidden, but its test compared with the size of a pointer instead of the size of the array (`ARRAY_SIZE` of a function parameter is 1), so it never ran, and the picture of the hidden Profile page was still put over the Library. The test uses the real size now (`dlls/win32u/dce.c`). Tested in Steam: 5 tries of My Profile to My Collections without it getting stuck.
- **SoftMaker Office (TextMaker): the zoom of a page with many tables is no longer slow.** TextMaker loads its own type library (`TextMaker.tlb`) again and again, about 4 times a second while it zooms. Wine registered the whole library, 105 type infos with their registry keys, every time, which is about 40 requests to the Wine server for each of them, 30 microseconds each on Haiku. A zoom step of a big page took seconds and the program seemed to hang. `LoadTypeLib` no longer registers a library that this process has already registered from the same unchanged file (`dlls/oleaut32/typelib.c`); an explicit register request still registers. In TextMaker, a whole session now makes 1 registration where it made about 250. **Only the 64-bit `oleaut32` has the change; 32-bit programs still register every time.** The new `oleaut32.dll` is built with `clang` here, the same source as the rest of Wine.
- **`wine_compat`:** the add-on is the same as in 11.20-59. Its README now has the results of the tests on hrev60437.
- **Known problem seen once:** in one test run, Steam froze when **Content** was clicked under the user menu, and did not recover while the process was watched. It did not happen again in two later tries (with and without this release's change), so the cause is not known.

## What's new in 11.20-59

32-bit programs no longer lose support when the `wine_compat` kernel add-on is loaded far from the kernel call it patches. Wine itself is unchanged from 11.20-58; the fix is in the new `wine_compat-ds-es.zip` of this release, so **update the add-on** (the steps are in the 32-bit section below).

- **The problem.** `wine_compat` patches one call in the kernel, and that call can only reach 2 GB. The kernel loads an add-on at whatever address it picks. On Haiku hrev60419 the add-on was sometimes loaded about 60 GB below the call; it then said "out of reach of the call ... not patching" and Wine disabled all 32-bit programs (Steam: "Failed to start process", error 0x54F). It could be loaded near or far from one load to the next, and it depended on the state of the machine, not only on the Haiku version: on a fresh boot every load was within reach, and after a Wine game had run one in eight was not.
- **The fix.** The unused end of the kernel image's last executable page is always within reach of the call. When the add-on is out of reach, it writes a short absolute jump to itself there (checked to be zero, read back before the call is changed, cleared when the add-on is unloaded) and points the call at it. The syslog then says "the call goes through a jump at ...". You no longer need to remove the add-on and install it again until it patches.
- **Tested** on hrev60419 only: 33 reloads, four of them 61.4 to 62.5 GB out of reach (the add-on went through the jump every time). After 25 of the loads, three of the four far ones among them, a test program made a fault in 32-bit code that was delivered and resumed correctly, and a 32-bit Windows program (`cmd.exe`) ran under Wine. On another Haiku build the add-on may still report that it cannot hook in; the syslog lines with `wine_compat` and `uname -v` say why.
- **How to update.** `wineserver -k`, remove `~/config/non-packaged/add-ons/kernel/drivers/dev/misc/wine_compat` and `.../drivers/bin/wine_compat`, wait about 10 seconds, and install again with the files of the new `wine_compat-ds-es.zip` (`INSTALL.txt` in the zip has the commands).

## What's new in 11.20-58

Menus and other popups no longer open as a black box. Seen first in Steam (its top menus, and the pop-ups of its windows).

- **A popup is not shown with its first empty frame.** A menu is its own small window; its first frame is black until the program has painted it, and the compositor showed that frame, so the menu was a black box for a moment (sometimes until the pointer passed over it again). When the first frame of such a popup has nothing drawn in it yet, Wine now holds it back and shows the popup with the next frame, which is the painted one. In a test with Steam, 12 of 41 popups were empty at their first frame; each was shown with its contents about 3 ms later. Windows with a title bar and layered windows are not touched.
- **Cleanup of the tree.** Nothing else changed; the Nebula that goes with this release is the same as for 11.20-57 (0.0.2-21 or newer).

## What's new in 11.20-57

32-bit OpenGL programs no longer abort on the first buffer they map, and `wine_compat` works again on Haiku hrev60419.

- **A 32-bit OpenGL program no longer stops with "assertion failed: buffer->host_ptr == buffer->vm_ptr".** To give a 32-bit program a pointer into an OpenGL buffer, Wine maps the buffer's Vulkan memory at an address below 4 GB that it reserved (`VK_EXT_map_memory_placed`). The NVK driver of Haiku ignores the address it is given and maps the memory where it likes, so Wine's check failed and the program aborted (Unreal Tournament 3 started through Wine's own Direct3D did). The driver's mapping is an area: Wine now clones it to the address the program reserved (reserving a larger range first when the area is bigger) and takes the clone away when the buffer is unmapped. The same move is already done for the Vulkan memory of a 32-bit program (`win32u`); this was the OpenGL code, which calls the driver directly. With DXVK in the prefix this code is not used by Direct3D games; it is for programs that use OpenGL, or Wine's own Direct3D.
- **`wine_compat` for hrev60419.** After Haiku was updated to hrev60419 the kernel loaded the add-on at addresses that could be too far from the call it patches (it can only reach 2 GB; 64 GB was seen), so the add-on said "out of reach of the call ... not patching" and Wine disabled 32-bit programs (Steam: "Failed to start process for this game", error 0x54F). The add-on in `wine_compat-ds-es.zip` is rebuilt for hrev60419, and the install notes now say what to do: remove it, wait about 10 seconds and install it again until the syslog says "patched the call at ...". The load address changes from load to load, so after a reboot it may be out of reach again. (A stub near the call is in the source behind `-DWINE_COMPAT_TRY_STUB`; it is off, because a first version of it froze a machine while it loaded.)
- **A thing to check if DXVK games suddenly use OpenGL.** In one prefix, the Wine part of the registry (`HKCU\Software\Wine`: the DXVK overrides, per-program overrides for Steam and `ShowSystray`) was empty after 32-bit programs started working again; why is not known. Without the overrides, Wine uses its own Direct3D instead of the DXVK files in the prefix. `wine reg query "HKCU\Software\Wine\DllOverrides"` shows the overrides.

## What's new in 11.20-56

The Vulkan fix of 11.20-55 is finished: a game that makes swap chains again and again now gives back everything it used, and the change no longer depends on code that crashed other programs. It goes with Nebula 0.0.2-21.

- **The driver frees the hook it made for a Vulkan surface.** Nebula 0.0.2-20, which 11.20-55 was made for, had the Vulkan layer delete that object when a surface was destroyed. It was not the layer's to delete: Mesa's Zink (OpenGL on Vulkan, which Firefox uses when its GPU settings are on) has its own hook on the surface, and Haiku's allocator stopped Firefox with "modified chunk-pointer" when the layer freed it. Nebula 0.0.2-20 was withdrawn and 0.0.2-21 frees nothing it did not make. Wine's driver now keeps the hook that its bridge library made for the surface and frees it, together with the last frame it holds, when the layer says the surface is gone, so the picture kept in Haiku's window system for every swap chain is still freed.
- **Test, on the installed packages:** the program that makes and destroys swap chains with a frame shown in each (890 in 40 seconds) stayed at 19 MB the whole time, and the memory of the window system stayed flat. Without the fix it grew by gigabytes in a minute.
- **Which Nebula goes with which Wine.** Nebula 0.0.2-21 with this Wine: nothing is left behind. Nebula 0.0.2-21 with 11.20-55: nothing crashes; the small object and the last frame of each swap chain should stay until the program ends (not measured). Nebula 0.0.2-19 or older with this Wine: as before, nothing is freed early. **Do not use Nebula 0.0.2-20.**
- **The notes of 11.20-55 and the older ones named wrong package files** in the downloads and install sections (they still said `wine11-11.20-51`); they now name the package of this release.

## What's new in 11.20-55

Games that destroy and make their swap chain again and again no longer use more and more memory. DXVK makes a new Vulkan surface for every swap chain it makes (a change of display mode, of full screen, of V-sync, an alt-tab in some engines), and the Wine port kept the pool of frame buffers of every one of them until the program ended, four frames each, in the program and again in Haiku's window system (`app_server`). A test program that made 1,100 swap chains in a minute used 5 GB more in the program and 4 GB more in `app_server`; it now stays where it was. Found with a new test program that makes and destroys swap chains in a loop.

- **The buffers of a surface are freed when the surface is destroyed.** The driver asks the Vulkan layer of Nebula to tell it, and then frees the pool of shared-memory buffers; the surface object itself goes when the compositor has answered its last frame callback. The last picture stays in the window until the next frame, as before.
- **Needs Nebula 0.0.2-21 or later for the whole fix** (0.0.2-20, which this paragraph named before, was withdrawn: see 11.20-56). The layer has to say when a surface goes. With an older Nebula nothing changes (the buffers stay until the program ends, as in 11.20-54).
- **Not affected:** creating and destroying a device (372 times, no growth), resizing a window and its swap chain (the program's own memory stays flat; the memory the system reports in use rises by about 0.7 MB a second while it runs and is returned when the program ends), and creating and destroying textures, buffers and shaders (585,564 rounds in 20 minutes, no growth).

## What's new in 11.20-54

Games that compile their shaders on many threads (nearly all Unreal Engine 5 games) load in a fraction of the time. Tested with Splitgate: Arena Reloaded: the shader compile that used to take several minutes after every start is done in about a minute and a half, and the game reaches about 60 FPS less than a minute after it starts.

- **Wine's programs run with mimalloc.** Haiku's own memory allocator takes one lock for every `malloc` and `free`, and the threads of a program that allocates a lot spend their time waiting for each other. Twelve threads allocating and freeing small blocks at once took 68 seconds with it and 0.3 seconds with mimalloc (one thread: 0.5 and 0.15). The shader compiler of the NVK driver is that kind of program, and with Haiku's allocator its twelve threads in Splitgate ran at a quarter of a core each for minutes (the game's log filled with "Waited for PSO creation"); with mimalloc they use 85% of a core each, and the frames stop waiting for shaders. Wine's loader now puts mimalloc in `LD_PRELOAD` when it starts and starts again (the system reads `LD_PRELOAD` only at the start of a program), so every Wine program gets it with nothing to set up. **The package requires `mimalloc`** (HaikuPorts), so it is installed with Wine; if you installed Wine before, `pkgman install mimalloc` once. If the library is not there, Wine starts as before.
- **Not in the wine server.** A game hung at start-up (a black screen, every thread waiting) with mimalloc in the server too, so Wine takes it out of the environment for the server and puts it back after. The other Wine programs have it. (Cause of that hang not found; the server is left alone.)
- **Memory.** By default mimalloc commits 1 GiB of memory for every process at once, which Haiku's accounting of committed memory does not allow for the many processes of Wine. The loader sets `MIMALLOC_ARENA_EAGER_COMMIT=0` (commit as it goes: about 40 MiB instead) and `MIMALLOC_ARENA_RESERVE=64MiB`, unless you have set them yourself.
- **Switches.** `WINE_HAIKU_MIMALLOC=0` turns it off for a start of Wine. A mimalloc that is already in `LD_PRELOAD` is left as it is, and so are `MIMALLOC_*` options you have set.
- Tested: the loader puts mimalloc into every Wine program and not into the server (checked process by process in a new prefix); Splitgate: Arena Reloaded starts and plays on the new loader, the shader compile ends in about a minute and a half, and the earlier run with the server preloaded by hand is no longer needed.
- Not changed: Haiku's allocator itself, which slows down any program with many threads that allocate (the numbers above are from a small test program). The first run of a game still compiles its shaders; mimalloc makes it faster, not unnecessary.

## What's new in 11.20-53

The mouse of a game that locks the pointer (first-person games) is held again where Wine had mistaken it for a tablet. The view turns the whole way round and the pointer stays in a windowed game.

- **A real mouse taken for a tablet.** A game that hides the cursor and keeps it in the middle of its window (Splitgate: Arena Reloaded, Counter-Strike 2, Unreal Tournament) makes the compositor lock the pointer: it holds the pointer at one point and reports only how far the mouse moved. Some pointing devices, a virtual machine's tablet for one, report positions and put the pointer back by themselves, and for those the compositor does not hold the pointer. It told the two kinds apart by the first positions after it had put the pointer back, and it dated that moment by the event that asked for it. When the game or the machine was busy (a game that is still compiling its shaders is), an event made before the pointer was put back could be handled late and looked like a tablet's; four of them in a row and the compositor stopped holding the pointer for good. The pointer was then free: in a window it left the window, and on the full screen it ran into the edge of the screen, so the view stopped short of a full turn (the problem reported since 11.20-39). The put-back is now dated by the time it was done, so only events made after it count, and a real mouse is no longer taken for a tablet.
- Tested with Splitgate: Arena Reloaded, windowed, a 28-minute session: the pointer stayed in the window, the view turned all the way round, and the trace (`WINE_HAIKU_POINTER_TRACE=1`) shows the pointer held the whole time and no event taken for a tablet's. Before this, the same game took the mouse for a tablet within the first minute. The trace now also says when an event votes for a tablet and when the guess is made. `WINE_HAIKU_ABSOLUTE_POINTER=0` (which was the way around it) still works and is no longer needed.
- Not changed: a game that asks for neither a lock nor a confinement lets the pointer leave its window, as on Windows.

## What's new in 11.20-52

A pointer that a program confines to its window now stays inside the window.

- **Confined pointer.** A program can ask for the pointer to be kept inside its window (`ClipCursor` to the window, with the cursor still showing: menus, strategy games, many windowed games). On Haiku the confinement ended as soon as the pointer crossed the edge of the window, and nothing brought it back, so the pointer slipped out to the desktop: it felt sticky at the border and then left. The compositor now puts the pointer back just inside the edge when it leaves a confined window. It only holds the pointer while that window is the active one, so you can still leave a window you are not working in, and moving between a window and its own parts does not count as leaving. Locks (the hidden cursor that first-person games use) were not affected and work as before; a game that asks for neither a lock nor a confinement still lets the pointer leave the window, as on Windows.
- Tested with a small test program (a window with the different mouse modes games use): the pointer no longer leaves the window while confined, in windowed mode, and the lock modes and full screen behave as before. Not yet tested with a game that was seen losing the pointer (Splitgate: Arena Reloaded in a window).
- Not changed: the view that stops short of a full turn in some games (11.20-39) is not explained by this and was not reproduced with the test program.

## What's new in 11.20-51

Menus that open outside a program's window are drawn, Wine's windows follow your Haiku colours, and programs that talk HTTPS through Windows' own libraries can connect. Tested with this package: Brave's menus, and a change of the Haiku theme colours reaching the programs started afterwards.

- **Menus and submenus that stick out of the window.** Chromium-based browsers (Brave, Edge, Chrome) and other programs draw their menus as separate pop-up windows that Wine places on top of the program's window. On Haiku such a pop-up was a part of the program's own window, so a menu that opened past the window's edge was cut off (the last entries of Brave's main menu were missing) and a submenu opening to the side was not drawn at all. A pop-up that sticks out of its window now gets a small borderless window of its own, placed on the screen where the program asked for it, so the whole menu and its submenus are drawn. The shadow and rounded corners of a menu blend into what is behind it. Pop-ups that fit inside the window are drawn as before.
- **Wine's colours follow your Haiku theme.** The frame that Wine draws around some windows (Brave and Firefox showed a white border of the old Windows 3D frame, even with dark colours chosen in Haiku and in the program) and the colours of Wine's own dialogs, menus and controls come from the system colours of the prefix, which had the light colours of Windows. When a program starts, Wine now reads the colours of your Haiku theme and writes them to the prefix if they differ. You do not need a new prefix or any manual editing. A change of the theme is picked up by the programs started afterwards; programs that are already open keep the colours they started with. Some of Wine's own dialogs keep a light look where Windows' visual styles draw the page. Set `WINE_HAIKU_SYSTEM_COLORS=0` to leave the colours of the prefix alone.
- **Wine now requires the `gnutls` package** (HaikuPorts), so it is installed together with Wine. Without it Wine has no Schannel and a program that connects through WinHTTP or WinINet to an HTTPS server could not (the Brave installer said it could not reach its server). Firefox and other programs with their own TLS library were not affected. If you installed Wine before, install `gnutls` once (`pkgman install gnutls`).

## What's new in 11.20-50

Splitgate: Arena Reloaded starts. Tested with this package: the game starts and runs on Direct3D 12, and an existing game started as before.

- **A crash when a program loads a DLL with a read-only export table.** Haiku gives a program's fault handler no error code, so Wine treats a read fault in a page it has as readable as a write fault (this was the fix for Halo Infinite's first crash). An older Haiku workaround, which re-applies the memory protections that the kernel loses for an image, then asked for write access and skipped every read-only page. When Splitgate: Arena Reloaded loaded AMD's FidelityFX DLL and looked up one of its functions, the read of its export table was an access violation, the game's crash handler then waited two minutes for a crash dump (it looked like a stall at the splash screen) and the game ended. The workaround now asks for the access that the kernel reported, a read, so the page is repaired and the program goes on.
- The game starts with Direct3D 12 (leave its launch options empty). With `-dx11` it reaches its full-screen window and then its render thread hangs. Expect lag on the first run: it builds hundreds of shader pipelines (about 150 in two minutes), and the shader cache makes later runs smoother. The view may not turn a full circle with the mouse (the problem of 11.20-39, cause not found).

## What's new in 11.20-49

The Steam shortcuts on the desktop start their games.

- **`steam://` links open through Wine Launcher.** Steam puts a shortcut such as `Counter-Strike 2.url` on the desktop (a small file with `URL=steam://rungameid/730`). Haiku's URL wrapper looks for a program for the scheme `steam` and found none, so a double-click did nothing. Wine Launcher is now registered for it (a "Steam link" type) and runs `wine start <link>`, which hands the link to Steam's own handler in the prefix. The game starts whether Steam is running or not (if not, Steam starts first). Other `.url` files and the web schemes (http, https, mailto and the rest) keep their normal Haiku handlers. Tested with Counter-Strike 2 and Splitgate; Steam closed normally from its menu. Other schemes that Wine knows could be added the same way.

## What's new in 11.20-48

Games that open many files can look up host names again.

- **Name lookups in programs with more than 1000 files open.** Haiku's resolver (the library that turns `api.epicgames.dev` into an address) stops working when the socket it opens gets a file descriptor number of 1024 or more: it fails before it sends anything and every lookup answers "no address associated with hostname". A game with some 1500 files open (Splitgate) has no number below 1024 left, so the Epic Online Services SDK could not find its servers and the game stayed at its login screen. Wine now keeps a few low numbers in reserve and lets them go for the time of a lookup. Splitgate gets to its login and connects to the Epic backend.
- The `dnsapi` library is built from source again as it was shipped (a fresh build had an empty one because the configure script does not look for Haiku's resolver in libnetwork).

Tested with this package: Splitgate loads and connects to the Epic backend, Unreal Tournament 4 starts and plays.

## What's new in 11.20-47

V-sync for games that use it, a fix for crashes in games that read Wine's write-watched memory, and Wine Launcher moves out of the Applications menu.

- **V-sync for games that use it.** Big (nearly full-screen) game windows are now drawn in step with the display's refresh, which removes the horizontal tear line. It only acts when the game itself uses V-sync (DXVK and vkd3d-proton use the FIFO present mode for it; a game with V-sync off keeps drawing as fast as it can). Nothing waits in the thread that handles the game's frames, so there is no added lag and the mouse look turns a full circle. It is **on by default**; `HAIWAY_VSYNC=off` turns it off and `HAIWAY_VSYNC=all` does it for every window that asks. It needs a display driver with a retrace signal (Nebula 0.0.2-5 or newer); without one Wine prints a note and draws as before. Tested with Unreal Tournament 2004, 3 and 4: draws start right after the refresh instead of at any point of it. For the game to tell Wine which mode it uses, the Vulkan layer of Nebula 0.0.2-16 or newer is needed too; with an older layer every game counts as asking for V-sync. `HAIWAY_VSYNC_STATS=<file>` writes a line every 5 seconds with how soon after the refresh the draws start (for testing).
- **Fewer crashes in games that read memory Wine watches.** Wine marks memory it watches for writes as read-only, and Haiku reports a read of such a page as a fault that Wine then did not handle (Halo Infinite's first crash, among others). A fault in a page that is readable for Wine is now taken as a write, as on macOS.
- **Wine Launcher is in `/system/bin`**, not `/system/apps`, so it no longer shows up in the Deskbar's Applications menu as if it were a program to start by hand. It still opens `.exe`, `.msi`, `.lnk` and `.bat` files with a double-click.
- A crash report from `WINE_HAIKU_TRACE_SEGV=1` now also names the library and the offset of the faulting code.

Known problem: **Halo Infinite does not work yet.** With DirectX 12 (vkd3d-proton) it starts and plays for 10 to 40 minutes, then the GPU reports a memory fault and the game stops; the cause is not found. In the latest test the game does not get that far: its anti-cheat program now starts (it never did before), the game shows a short message that anti-cheat is required, and closes. DirectX 11 is the default for the games that support it (they pick it themselves; a game started with `-dx12` still gets DirectX 12 through vkd3d-proton if it is installed in the prefix).

## What's new in 11.20-46

Programs Wine installs or copies now open with a double-click.

- **No execute bit on files Wine creates.** Haiku treats any file with the execute bit as a program of its own, whatever its type, so Tracker never handed such a `.exe` to Wine Launcher (it showed an "unsupported executable" message). Wine used to mark every `.exe` and `.com` it created, installers' output included, as executable; on Haiku it no longer does. Files that are already executable (from an earlier version, or copied from elsewhere) still need the bit removed, for a whole prefix with `find ~/.wine/drive_c -iname '*.exe' -exec chmod -x {} +`.

## What's new in 11.20-45

Double-click a Windows program to run it with Wine.

- **Wine Launcher.** The package now includes a small background app, Wine Launcher (`/system/apps/WineLauncher`, moved to `/system/bin` in 11.20-47), and registers `.exe`, `.msi`, `.lnk` and `.bat` files so that Tracker opens them with it. A double-click starts the program in its own folder; shortcuts, installers and batch files go through `wine start`. A file with the execute bit set is treated by Haiku as a program of its own and gives an "unsupported executable" message, so remove the bit (`chmod -x file.exe`) if you see it (11.20-46 stops Wine from setting it). To keep using another program for these types, change the preferred application in FileTypes. Haiku reads the new file types when it starts, so restart the computer once after installing.

## What's new in 11.20-44

Steam's window resizes from every corner, and Wine no longer opens a separate tray window.

- **Resizing from every edge and corner.** Haiku's compositor only followed the bottom-right corner (and its top-left code moved the window by a delta that added up), so Steam's window, which draws handles on all four corners, only resized from the bottom-right one. The size now follows the pointer for all eight edges, and the left and top edges also move the window so that the opposite edge stays where it was.
- **No separate tray window.** Wine's explorer showed the tray icons (Steam's, for one) in a window of its own. New prefixes get `HKCU\Software\Wine\Explorer\ShowSystray = 0`; for an existing prefix run `wineboot -u`. Set the value to 1 to get the window back. (The icons of other programs are hidden too.)

Note: clicking the X button of Steam's window does not quit Steam. As on Windows, it minimizes Steam to the tray and keeps it running, with no window; use Steam > Exit to quit it. The overlay problem described in 11.20-43 is still there.

## What's new in 11.20-43

Steam no longer hangs at start-up or locks up when you click its menus, and its menus open where they should.

- **Steam's browser no longer hangs at start-up.** Haiku's `posix_spawn()` with file actions forks and then calls `malloc()` in the child; when another thread of the parent was inside `malloc()` at that moment, the child waited for ever for a lock nobody could release, and the thread that was starting it waited for the child (no update window, one CPU at 100%, menus and games queued behind it). Wine now starts its loader without file actions, which Haiku does not fork for, and the loader does what the actions did (standard input and output, directory, new session) as its first step.
- **Steam's menus do not lock it up.** A flush of a window's picture asked Windows for the window stacking while it held the picture's lock, and `SetParent()` (which a menu click does) holds the other lock and wants the picture's: two threads waited for each other. The stacking is now read first.
- **Menus open under their titles and stay open.** A menu is an undecorated popup that Steam activates; an activated window became a top-level window, which Haiku's compositor places in the middle of the screen while Wine believed it was where it had asked, so the pointer position Wine worked out for the menu was wrong and Steam closed it as the mouse entered it. An undecorated popup with an owner is now drawn inside its owner, where it was asked to be.

Known problem: with the Steam overlay turned on, Steam keeps showing a game it started as running after the game has quit (the game and the overlay process have ended; the cause is in Steam, not found yet). Turn the overlay off in Steam's settings (In Game) as a workaround.

## What's new in 11.20-42

Unreal Tournament 3 comes up full-screen, and games lag much less with Mesa's shader cache on.

- **Unreal Tournament 3 starts at full size.** When it lost activation at start-up (Steam's window or its own splash took the focus) it minimized itself, and the compositor's reply to that, a configure for the old full-screen size, was applied to the minimized window. The window moved back to full size but stayed minimized as far as the game knew, so it never got a real size again and drew into a 160x31 strip. A configure that arrives right after the minimize is now ignored, and the one the compositor sends when you click the window's tab restores it.
- **Mesa's shader cache is much smoother.** Its default stores one file per shader, and on Haiku's file system that made Unreal Tournament 4 lag all the time. The `wine` loader now selects Mesa's single-file cache (`MESA_DISK_CACHE_SINGLE_FILE=true`), which was the smoothest of the three kinds in tests (single file, database `MESA_DISK_CACHE_DATABASE=true`, one file per shader). Set any of those variables yourself to choose another, or `MESA_SHADER_CACHE_DISABLE=true` for no cache at all. A new cache still costs some stutter while it fills during the first hours of play.

## What's new in 11.20-41

Steam starts reliably, 32-bit DirectX games draw again, Unreal Tournament 3 gets past its start-up, and Mesa's shader cache finally stores what the games compile.

- **Steam starts reliably.** About every other start its browser helper hung (no window, "RetryCreateBrowser" in the logs). Cause: Chromium's profiler suspends other threads all the time, and Wine's suspend (a signal) can park a thread inside `dlopen()` while it holds Haiku's runtime-loader lock; the thread that starts the helper processes then waits for that lock for ever. The `wine` loader now blocks the suspend signal while `dlopen()` runs. 8 starts in a row: all 8 up in 12 seconds.
- **Programs that look up host names no longer crash.** Wine's `gethostbyname()` crashed on Haiku (it used a `gethostbyname_r()` that Haiku does not have in that form), so a program that asks again at once looped for ever. Unreal Tournament 3 did this at start-up (about 240 lookups a second, a white window). It now starts, and shows its screens at full size.
- **32-bit DXVK games draw.** NVK on Haiku ignores the address that a 32-bit program's memory mapping asks for, so the game wrote into pages the GPU never saw and every frame was black. The mapping is now moved to the requested address.
- **Mesa's shader cache works.** On Haiku's file system Mesa could not set up its disk cache (`posix_fallocate()` is not supported there and Mesa gives up), so nothing was ever stored and every shader was compiled again at every start, which showed as pauses of seconds. The `wine` loader now provides a `posix_fallocate()` that falls back to `ftruncate()`. A first start of a big game still compiles for a while (UT3: about 10,000 shaders, 31 MB stored); later starts reuse them. The real fix belongs into Nebula's Mesa: `dxvk-tools.zip` has the small patch (`mesa-disk-cache-posix-fallocate.patch`); with it the loader's version does nothing.
- **`wine steam.exe` starts Steam with the switches it needs** (`-cef-disable-gpu -cef-disable-gpu-compositing -no-cef-sandbox`), unless the command line has them or `WINE_HAIKU_STEAM_GPU` / `WINE_HAIKU_STEAM_SANDBOX` is set. A buffer overflow in building that command line, which could crash Steam, is fixed.
- **Restoring a window that was saved maximized** (Steam) gives a window of 3/4 of the work area instead of the whole screen.
- Debug aids: `WINE_HAIKU_FRAME_GAP=<ms>` logs pauses between presented frames, `WINE_HAIKU_VK_DEBUG=1` the first Vulkan calls, and `WINE_HAIKU_GL_DEBUG=1` now also counts the pixels of presented frames.

Wine does not switch the display mode: set the fullscreen resolution of a game to your screen's own in its settings file, or it shows a small picture in a white window. Unreal Tournament 2004: `FullscreenViewportX/Y` in `System/UT2004.ini`. Unreal Tournament 3: `ResX`/`ResY` in the `[SystemSettings]` section of `Documents/My Games/Unreal Tournament 3/UTGame/Config/UTEngine.ini` (the file has Windows line endings).

## What's new in 11.20-40

11.20-39 could not start 32-bit Windows programs (the error was "ShellExecuteEx failed: File not found", or "Missing game executable" in Steam). Install 11.20-40 if you installed 11.20-39.

- **32-bit programs start again.** The new way of starting programs (`posix_spawn()`) asked for a separate 32-bit loader that a WoW64 build does not have, and gave up. It now falls back to the normal loader, as the old code did.
- **Steam's Library page shows.** Steam keeps the page it left in a window that it hides; Wine put the picture of that hidden window over the page that replaced it, so the Library never appeared under the old Store page. Hidden windows are no longer painted.
- **Sockets** receive and send without blocking (`MSG_DONTWAIT`), as the build that ran Steam reliably did.
- **Maximize and restore:** the compositor no longer returns a window to a 1x1 or full-screen-sized frame that it had recorded when a window was created full-screen (Steam opens maximized from its saved settings). This stops a loop of 60 state changes a second, but Steam's own restore still stays at full size, because the size it restores to is the whole screen. Resizing it smaller does not work yet.
- Debug aids: `WINE_HAIKU_WIN_TRACE=1` prints the window state requests and replies of the compositor, and `WINE_HAIKU_DUMP_DIR=<dir>` (then `touch <dir>/trigger`) saves what each window surface has committed.

## What's new in 11.20-39

Steam now starts, signs in and shows the store, the library and your profile. Windows apps get smoother, and several network and font problems that broke Steam and the browsers are fixed.

- **Steam signs in.** The network fixes below remove the "Unexpected Transport Error" and the failing sign-in polling; QR-code sign-in works.
- **Steam draws better, but not perfectly.** Child surfaces are now stacked in the order the application asks for, and a page Steam switched away from no longer shows through behind the current one. The tab layout is still not right in places and some glitches remain.
- **Readable text.** The usual Windows font names (Arial, Tahoma, Segoe UI, Verdana, Times New Roman, Courier New, Consolas and others) fall back to Noto Sans / Noto Sans Mono, so text in Steam and other apps is no longer blank. Existing prefixes get this after `wineboot -u`.
- **Smoother window dragging**, close to a native window.
- **Child processes start without `fork()`.** On Haiku `fork()` copies page data in proportion to the reserved address space, which could use up all the memory of the machine when a program like Steam's browser started its helpers. Wine now uses `posix_spawn()` (`WINE_HAIKU_FORK_SPAWN=1` goes back to `fork()`).
- **Network:** UDP sockets no longer fail every send (this was a runaway kernel memory growth while Steam ran); `netstat` and the TCP connection table list the real connections; a crash in the network driver on interfaces without an address is fixed; a failing `IPV6_V6ONLY` query is answered with success; `getaddrinfo()` calls are serialized.
- **Browsers:** Chromium-based browsers (including Edge) start with `--no-sandbox` and `--disable-gpu`, hardware acceleration is off by default in Firefox and Chromium browsers, `WINE_HAIKU_NO_KQUEUE=1` selects the `poll()` loop in the Wine server, and a crash that read a damaged TEB page in the SIGSEGV handler is fixed.
