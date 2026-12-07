# Wine on Haiku

This is Wine 11.20 with a Haiku port: windows are drawn through Haiku's Wayland compositor, sound plays through `BSoundPlayer` and records through `BMediaRecorder`, OpenGL through `BGLView`, and Vulkan (DXVK) through the NVK driver of Nebula. Both 64-bit and 32-bit (WoW64) programs run.

What changed in each release: [CHANGELOG-HAIKU.md](CHANGELOG-HAIKU.md). Downloads: [releases](https://github.com/ablyssx74/wine/releases).

## Downloads

| file | what it is |
|---|---|
| `wine11-<version>-x86_64.hpkg` | Wine, install for the whole system |
| `wine_compat-ds-es.zip` | kernel add-on for 32-bit programs, for Haiku and older RenkuOS (not for current RenkuOS) |
| `wine_int3.zip` | kernel add-on for programs that execute `int3` (Chromium, WebView2, the Firefox sandbox), for Haiku and older RenkuOS |
| `dxvk-tools.zip` | DXVK 3.1.1 and vkd3d-proton (64 and 32 bit), the install script, `vkprobe`, test programs, the optional VideoStreams layer build and the optional Mesa/layer patches (now with the shader cache fix) |

## Requirements

- Haiku x86_64, a recent nightly (hrev60299 up to hrev60419 were tested with earlier releases), or RenkuOS x86_64.
- For 3D: an NVIDIA GPU with the **Nebula** driver package installed. It brings the NVK Vulkan driver and Zink OpenGL. Without it, 64-bit programs still run and OpenGL uses Haiku's software renderer; DXVK needs Nebula.
- The `gnutls` package (HaikuPorts, installed together with Wine): Wine's secure connections (Schannel) for programs that use WinHTTP or WinINet.
- For 32-bit programs: nothing extra on RenkuOS hrev60072+1383 or newer; the `wine_compat` kernel add-on on Haiku and older RenkuOS (see below).
- Optional, on Haiku and older RenkuOS: the `wine_int3` kernel add-on, for programs that execute `int3` (Chromium, WebView2, the Firefox sandbox; see below).

## Install

Install `wine11-<version>-x86_64.hpkg` for the whole system, then make a prefix:

    wineboot -u
    wineserver -w

`wineboot` returns before it has finished; `wineserver -w` waits until the prefix is complete. Do this once, and before any 32-bit program. On Haiku and older RenkuOS, install the `wine_compat` add-on (below) **before** you make the prefix: without it the 32-bit part of the prefix (`syswow64`) is not created, and 32-bit programs, Steam among them, do not start.

### 32-bit programs (`wine_compat`)

**On RenkuOS hrev60072+1383 or newer, skip this section:** do not install `wine_compat`. If you installed it earlier, remove it before updating the system:

    wineserver -k
    rm ~/config/non-packaged/add-ons/kernel/drivers/dev/misc/wine_compat
    rm ~/config/non-packaged/add-ons/kernel/drivers/bin/wine_compat

Haiku cannot run 32-bit code in a 64-bit process on a stock kernel. `wine_compat` is a small kernel add-on that makes it possible. It is **not part of the package**: download `wine_compat-ds-es.zip` from the release, unzip it, and in a Terminal in that folder:

    wineserver -k
    mkdir -p ~/config/non-packaged/add-ons/kernel/drivers/bin
    mkdir -p ~/config/non-packaged/add-ons/kernel/drivers/dev/misc
    cp wine_compat ~/config/non-packaged/add-ons/kernel/drivers/bin/wine_compat
    ln -sf ~/config/non-packaged/add-ons/kernel/drivers/bin/wine_compat ~/config/non-packaged/add-ons/kernel/drivers/dev/misc/wine_compat

Check that it is active (the device can take a few seconds to appear, no reboot is needed):

    ls /dev/misc/wine_compat
    grep wine_compat /var/log/syslog | tail -5

"patched the call at ..." means it is active. To update an older `wine_compat`, or to remove it, run `wineserver -k`, remove `~/config/non-packaged/add-ons/kernel/drivers/dev/misc/wine_compat` and `.../drivers/bin/wine_compat`, wait about 10 seconds, and install again (`INSTALL.txt` in the zip has the exact commands). Since 11.20-59 you do not have to repeat this until it patches: a load out of reach of the kernel call goes through a jump instead. Without the add-on a 32-bit program stops with a message and 64-bit programs are not affected.

### `int3` and `DebugBreak()` (`wine_int3`)

Current RenkuOS (tested on hrev60072+1418) does this itself; `wine_int3` is for Haiku and older RenkuOS.

Haiku's kernel does not turn an `int3` into `SIGTRAP`, so Chromium, WebView2 and the Firefox sandbox die when they execute one. `wine_int3` is a second small kernel add-on, only for Wine processes. Download `wine_int3.zip` from the release and install it the same way as `wine_compat` (its `INSTALL.txt` has the commands). It is optional: without it a program that executes `int3` is killed.

### UT4 Community Launcher

Use the official launcher. Install Microsoft's WebView2 runtime (the x64 "Evergreen Standalone Installer" from Microsoft's WebView2 page)
in your normal prefix, then run the launcher:

    wine MicrosoftEdgeWebView2RuntimeInstallerX64.exe /silent /install
    wine netcodeplus-launcher.exe

On Haiku, keep the `wine_int3` add-on (above) installed.

## Graphics

| Direct3D / OpenGL | what Wine uses on Haiku |
|---|---|
| OpenGL | Haiku's `BGLView` (Nebula: Zink on NVK) |
| Direct3D 8/9/10/11 | Wine's own translation to OpenGL, or **DXVK** (Vulkan) if you install it in the prefix |
| Vulkan programs | the Vulkan loader with Nebula's NVK driver and the VideoStreams WSI layer |

### Checking that Vulkan works

`vkprobe` and `vkclear.exe` are in the `tests` folder of `dxvk-tools.zip`. `vkprobe` lists the devices and whether DXVK's needs are met; `vkclear.exe` opens a window with a red/blue picture, a moving white bar and the frame rate (`wine vkclear.exe -t 0` runs until you close it). If `vkCreateInstance` fails with `-9`, the Vulkan loader found no driver: install Nebula.

### DXVK

DXVK is opt-in, per prefix. It comes in its own download, `dxvk-tools.zip` (DXVK 3.1.1 and vkd3d-proton for 64 and 32 bits, the install script, the test programs and a README). Unzip it, open a Terminal in its folder, and:

    ./dxvk-install.sh create mygame            # a new prefix ~/.wine_mygame with DXVK in it
    ./dxvk-install.sh run -p ~/.wine_mygame game.exe

    ./dxvk-install.sh install -p ~/.wine     # or put it in an existing prefix (close its programs first)
    ./dxvk-install.sh uninstall -p ~/.wine   # takes it out again
    ./dxvk-install.sh status -p ~/.wine

Install also sets two variables in the prefix: `DXVK_CONFIG = dxvk.enableDescriptorBuffer = False; dxvk.numCompilerThreads = 0` (NVK's descriptor buffer path fails for Unreal Engine 4) and `MESA_SHADER_CACHE_MAX_SIZE = 100G` (a stopgap for a Mesa shader cache bug on Haiku that makes games hang at exit and in their first frames).

Only Direct3D 9 and 11 programs use DXVK; an OpenGL renderer does not.

### Environment switches

| variable | effect |
|---|---|
| `HAIWAY_VSYNC=off` | do not draw big game windows in step with the display refresh (on by default, for games that use V-sync; see 11.20-47 in [CHANGELOG-HAIKU.md](CHANGELOG-HAIKU.md)) |
| `WINE_HAIKU_VK_VSYNC=0` | do not pace Vulkan frames to the display whatever the game asks (for benchmarks); `=1` always paces them |
| `WINE_HAIKU_VK=wayland` | the Vulkan driver's own Wayland surface (does not work on Haiku yet) |
| `WINE_HAIKU_NOSYNC=1` | handle events, mutexes, semaphores and thread wake-ups in `wineserver` as before 11.20-98 (set it for all programs running together) |
| `WINE_HAIKU_SYSTEM_WAYLAND=1` | use the system Wayland server instead of Wine's own copy |
| `WINE_HAIKU_GL_DEBUG=1` | print timing and diagnostics of the OpenGL and Vulkan bridge |

## Firefox

The standard Firefox install and the portable one both render pages, with Firefox's own sandbox on (a Haiku kernel bug that left the sandboxed content processes with unreadable code was worked around in Wine, so `MOZ_DISABLE_CONTENT_SANDBOX=1` is no longer needed). New prefixes get a policy that turns hardware acceleration off; for an existing prefix run `wineboot -u`.

To use the GPU for rendering anyway, put this in the profile's `user.js`:

    user_pref("gfx.webrender.all", true);
    user_pref("gfx.webrender.software", false);
    user_pref("gfx.webrender.compositor", false);
    user_pref("layers.acceleration.force-enabled", true);
    user_pref("layers.gpu-process.enabled", false);

Video with DRM does not play, and `about:support` crashed an earlier build (not rechecked).

## Known problems

- On one test PC the whole system sometimes froze for good, usually during Steam or game activity. The kernel log of several of these freezes ends with `NVRM: Assertion failed: _rmGpuAllocLockIsOwner()` from Nebula's kernel driver; the cause has not been found.
- V-sync needs Nebula 0.0.2-5 or newer (a retrace signal from the display driver); older drivers tear on full-screen games. Wine's own frame pacing otherwise follows the compositor, not the display.
- Wine does not change the display mode (see 11.20-41 in [CHANGELOG-HAIKU.md](CHANGELOG-HAIKU.md)).
- A first start of a big game compiles its shaders and can take minutes with a white or black window; Mesa's cache then keeps them.
- Steam runs with its GPU path turned off (`-cef-disable-gpu -cef-disable-gpu-compositing`) and some pages still draw with small glitches while they load. Steam streaming has not been fully tested yet.
- Programs that need Wine's sandbox features (Firefox's content and DRM processes) do not start.
- **A 64-bit game is silent,** while other programs have sound: an existing prefix may have lost its 64-bit DirectX sound registration (seen with Halo 4 in the Master Chief Collection, which was silent in missions but not in the menus). Close the game, run `wine regsvr32 xaudio2_7.dll` (with `WINEPREFIX` set if the game is not in `~/.wine`), and start it again. A new prefix has the registration.
- On Haiku and older RenkuOS, 32-bit programs need the `wine_compat` add-on. It depends on kernel internals and was tested on hrev60299, hrev60382 and hrev60419 (`wine_int3` on hrev60377; the jump added in 11.20-59 on hrev60419 only); on another build it reports that it could not install its hook and Wine disables 32-bit programs instead of crashing.
