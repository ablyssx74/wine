/*
 * Vitruvian tray icons: each tray icon of a Windows program becomes an item in the Deskbar's tray
 *
 * Wayland has no system tray. The driver hands the icons to vos-wine-tray (a small Vitruvian program it starts), which
 * puts an item for each into the Deskbar and writes the clicks on them back through a pipe. Without that program, or with
 * WINE_VOS_TRAY=0, the icons are Wine's own business, as before.
 *
 * Made from the Haiku port's systray_haiku.c.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "waylanddrv.h"
#include "shellapi.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(systray);

/* (the same as vos-wine's tray.h and haikutray.h) */
#define VOS_TRAY_SET 1
#define VOS_TRAY_REMOVE 2
#define VOS_TRAY_MAX_SIDE 96

struct vos_tray_request
{
    uint32_t command;
    uint32_t serial;
    int32_t width, height;
    uint32_t tip_length;
};

struct vos_tray_event
{
    uint32_t serial;
    int32_t button;     /* 1 left, 2 right, 3 middle */
    int32_t clicks;
    int32_t x, y;       /* screen */
};

struct tray_icon
{
    struct wl_list link;
    uint32_t serial;
    HWND owner;
    UINT id;
    UINT callback;
    UINT version;
    BOOL hidden;
    uint32_t *pixels;
    int width, height;
    char tip[512];
};

static pthread_mutex_t tray_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct wl_list tray_icons = { &tray_icons, &tray_icons };
static uint32_t tray_serial;
static int tray_pipe[2] = { -1, -1 };     /* clicks, from the program */
static int tray_out = -1;                 /* requests, to the program */

/* The end of the pipe that the event loop waits on; -1 when there is none. */
int wayland_vos_tray_fd(void)
{
    if (tray_pipe[0] == -1)
    {
        if (pipe(tray_pipe) == -1) tray_pipe[0] = tray_pipe[1] = -1;
        else
        {
            fcntl(tray_pipe[0], F_SETFD, FD_CLOEXEC);
            fcntl(tray_pipe[1], F_SETFD, FD_CLOEXEC);
        }
    }
    return tray_pipe[0];
}

/* Starts vos-wine-tray, once. */
static BOOL load_bridge(void)
{
    static int state;   /* 0 not tried, 1 works, -1 does not */
    const char *env = getenv("WINE_VOS_TRAY"), *program = getenv("WINE_VOS_TRAY_PROGRAM");
    const char *item = getenv("WINE_VOS_TRAY_ITEM");
    posix_spawn_file_actions_t actions;
    char *argv[3];
    extern char **environ;
    int requests[2];
    pid_t pid;

    if (state) return state > 0;
    state = -1;
    if (env && !strcmp(env, "0")) return FALSE;
    if (!program) program = "/system/lib/vos-wine/vos-wine-tray";
    if (!item) item = "/system/lib/vos-wine/winetrayitem";
    if (access(program, X_OK) || wayland_vos_tray_fd() == -1 || pipe(requests) == -1) return FALSE;
    fcntl(requests[0], F_SETFD, FD_CLOEXEC);
    fcntl(requests[1], F_SETFD, FD_CLOEXEC);

    argv[0] = (char *)program;
    argv[1] = (char *)item;
    argv[2] = NULL;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, requests[0], 0);
    posix_spawn_file_actions_adddup2(&actions, tray_pipe[1], 1);
    if (!posix_spawn(&pid, program, &actions, NULL, argv, environ)) state = 1;
    else WARN("Failed to start %s\n", program);
    posix_spawn_file_actions_destroy(&actions);
    close(requests[0]);
    if (state > 0) tray_out = requests[1];
    else close(requests[1]);
    return state > 0;
}

static BOOL write_all(const void *data, size_t size)
{
    const char *at = data;

    while (size)
    {
        ssize_t wrote = write(tray_out, at, size);
        if (wrote < 0 && errno == EINTR) continue;
        if (wrote <= 0) return FALSE;
        at += wrote;
        size -= wrote;
    }
    return TRUE;
}

static BOOL send_request(uint32_t command, const struct tray_icon *icon)
{
    struct vos_tray_request request = { command, icon->serial };

    if (command == VOS_TRAY_SET)
    {
        request.tip_length = strlen(icon->tip);
        if (icon->pixels && icon->width <= VOS_TRAY_MAX_SIDE && icon->height <= VOS_TRAY_MAX_SIDE)
        {
            request.width = icon->width;
            request.height = icon->height;
        }
    }
    return write_all(&request, sizeof(request)) && write_all(icon->tip, request.tip_length) &&
           write_all(icon->pixels, (size_t)request.width * request.height * 4);
}

static struct tray_icon *find_icon(HWND owner, UINT id)
{
    struct tray_icon *icon;

    wl_list_for_each(icon, &tray_icons, link)
        if (icon->owner == owner && icon->id == id) return icon;
    return NULL;
}

static void delete_icon(struct tray_icon *icon)
{
    send_request(VOS_TRAY_REMOVE, icon);
    wl_list_remove(&icon->link);
    free(icon->pixels);
    free(icon);
}

/* The picture of an icon's bitmaps as straight (not premultiplied) pixels, to be freed; NULL for an icon without color. */
static uint32_t *icon_pixels(const ICONINFO *info, int *width, int *height)
{
    struct wayland_shm_buffer *buffer;
    uint32_t *pixels = NULL;
    HDC hdc;
    int i;

    if (!info->hbmColor) return NULL;
    hdc = NtGdiCreateCompatibleDC(0);
    buffer = wayland_shm_buffer_from_color_bitmaps(hdc, info->hbmColor, info->hbmMask, TRUE);
    NtGdiDeleteObjectApp(hdc);
    if (!buffer) return NULL;
    if ((pixels = malloc(buffer->width * buffer->height * 4)))
    {
        const uint32_t *from = buffer->map_data;
        for (i = 0; i < buffer->width * buffer->height; i++)
        {
            uint32_t p = from[i], a = p >> 24;
            if (a && a != 255)
            {
                uint32_t r = ((p >> 16) & 0xff) * 255 / a, g = ((p >> 8) & 0xff) * 255 / a, b = (p & 0xff) * 255 / a;
                p = (a << 24) | (min(r, 255) << 16) | (min(g, 255) << 8) | min(b, 255);
            }
            pixels[i] = p;
        }
        *width = buffer->width;
        *height = buffer->height;
    }
    wayland_shm_buffer_unref(buffer);
    return pixels;
}

static void set_icon_image(struct tray_icon *icon, HICON handle)
{
    ICONINFO info;
    uint32_t *pixels;
    int width, height;

    if (!handle || !NtUserGetIconInfo(handle, &info, NULL, NULL, NULL, 0)) return;
    if ((pixels = icon_pixels(&info, &width, &height)))
    {
        free(icon->pixels);
        icon->pixels = pixels;
        icon->width = width;
        icon->height = height;
        TRACE("tray icon picture %d x %d\n", width, height);
    }
    if (info.hbmColor) NtGdiDeleteObjectApp(info.hbmColor);
    if (info.hbmMask) NtGdiDeleteObjectApp(info.hbmMask);
}

static void set_icon_tip(struct tray_icon *icon, const WCHAR *tip, unsigned int max)
{
    DWORD length = 0, size = 0;

    while (length < max && tip[length]) length++;
    RtlUnicodeToUTF8N(icon->tip, sizeof(icon->tip) - 1, &size, tip, length * sizeof(WCHAR));
    icon->tip[min(size, sizeof(icon->tip) - 1)] = 0;
}

/* Applies what a request says to the icon, and shows the result. */
static BOOL update_icon(struct tray_icon *icon, NOTIFYICONDATAW *data)
{
    if (data->uFlags & NIF_STATE)
        if (data->dwStateMask & NIS_HIDDEN) icon->hidden = !!(data->dwState & NIS_HIDDEN);
    if (data->uFlags & NIF_ICON) set_icon_image(icon, data->hIcon);
    if (data->uFlags & NIF_MESSAGE) icon->callback = data->uCallbackMessage;
    if (data->uFlags & NIF_TIP) set_icon_tip(icon, data->szTip, ARRAY_SIZE(data->szTip));

    if (icon->hidden) return send_request(VOS_TRAY_REMOVE, icon);
    if (!(data->uFlags & (NIF_STATE | NIF_ICON | NIF_TIP))) return TRUE;
    return send_request(VOS_TRAY_SET, icon);
}

/***********************************************************************
 *           WAYLAND_NotifyIcon
 */
LRESULT WAYLAND_NotifyIcon(HWND hwnd, UINT msg, NOTIFYICONDATAW *data)
{
    struct tray_icon *icon;
    LRESULT ret = FALSE;

    TRACE("msg %u owner %p id %u flags %#x\n", msg, data->hWnd, data->uID, data->uFlags);

    pthread_mutex_lock(&tray_mutex);
    if (!load_bridge())
    {
        pthread_mutex_unlock(&tray_mutex);
        return -1;     /* Wine handles the icon itself */
    }
    icon = find_icon(data->hWnd, data->uID);
    switch (msg)
    {
    case NIM_ADD:
        if (icon || !(icon = calloc(1, sizeof(*icon)))) break;
        icon->serial = ++tray_serial;
        icon->owner = data->hWnd;
        icon->id = data->uID;
        wl_list_insert(tray_icons.prev, &icon->link);
        if (!(ret = update_icon(icon, data)))
        {
            delete_icon(icon);
            ret = -1;     /* the program is gone: Wine handles it */
        }
        break;
    case NIM_MODIFY:
        if (icon) ret = update_icon(icon, data);
        else ret = -1;
        break;
    case NIM_DELETE:
        if (icon)
        {
            delete_icon(icon);
            ret = TRUE;
        }
        else ret = -1;
        break;
    case NIM_SETVERSION:
        if (icon)
        {
            icon->version = data->uVersion;
            ret = TRUE;
        }
        else ret = -1;
        break;
    default:
        ret = -1;
        break;
    }
    pthread_mutex_unlock(&tray_mutex);
    return ret;
}

/***********************************************************************
 *           WAYLAND_CleanupIcons
 */
void WAYLAND_CleanupIcons(HWND hwnd)
{
    struct tray_icon *icon, *next;

    pthread_mutex_lock(&tray_mutex);
    wl_list_for_each_safe(icon, next, &tray_icons, link)
        if (icon->owner == hwnd) delete_icon(icon);
    pthread_mutex_unlock(&tray_mutex);
}

/* Tells the owner of an icon about the mouse, as the Windows tray does. */
static BOOL notify_owner(const struct tray_icon *icon, UINT msg, int x, int y)
{
    WPARAM wp = icon->id;
    LPARAM lp = msg;

    if (icon->version >= NOTIFYICON_VERSION_4)
    {
        wp = MAKEWPARAM(x, y);
        lp = MAKELPARAM(msg, icon->id);
    }
    TRACE("message %#x to %p, icon %u\n", msg, icon->owner, icon->id);
    return NtUserMessageCall(icon->owner, icon->callback, wp, lp, 0, NtUserSendNotifyMessage, FALSE) ||
           RtlGetLastWin32Error() != ERROR_INVALID_WINDOW_HANDLE;
}

/* A click on an item in the Deskbar: called by the thread that reads the events, when the pipe has something. */
void wayland_vos_tray_dispatch(void)
{
    static const UINT downs[] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN };
    static const UINT ups[] = { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP };
    static const UINT doubles[] = { WM_LBUTTONDBLCLK, WM_RBUTTONDBLCLK, WM_MBUTTONDBLCLK };
    struct vos_tray_event event;
    struct tray_icon *found, copy;
    int button;

    if (read(tray_pipe[0], &event, sizeof(event)) != sizeof(event)) return;
    button = event.button >= 1 && event.button <= 3 ? event.button - 1 : 0;

    pthread_mutex_lock(&tray_mutex);
    copy.serial = 0;
    wl_list_for_each(found, &tray_icons, link)
        if (found->serial == event.serial) copy = *found;
    pthread_mutex_unlock(&tray_mutex);
    if (!copy.serial || !copy.callback) return;

    /* the program opens its menu at the cursor */
    NtUserSetCursorPos(event.x, event.y);

    if (!notify_owner(&copy, event.clicks == 2 ? doubles[button] : downs[button], event.x, event.y) ||
        !notify_owner(&copy, ups[button], event.x, event.y))
    {
        WAYLAND_CleanupIcons(copy.owner);     /* the window is gone */
        return;
    }
    if (copy.version > 0)
    {
        if (button == 0 && event.clicks != 2) notify_owner(&copy, NIN_SELECT, event.x, event.y);
        if (button == 1) notify_owner(&copy, WM_CONTEXTMENU, event.x, event.y);
    }
}
