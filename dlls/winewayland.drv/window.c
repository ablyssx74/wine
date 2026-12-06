/*
 * Wayland window handling
 *
 * Copyright 2020 Alexandros Frantzis for Collabora Ltd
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

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "ntstatus.h"

#include "waylanddrv.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);


static int wayland_win_data_cmp_rb(const void *key,
                                   const struct rb_entry *entry)
{
    HWND key_hwnd = (HWND)key; /* cast to work around const */
    const struct wayland_win_data *entry_win_data =
        RB_ENTRY_VALUE(entry, const struct wayland_win_data, entry);

    if (key_hwnd < entry_win_data->hwnd) return -1;
    if (key_hwnd > entry_win_data->hwnd) return 1;
    return 0;
}

static pthread_mutex_t win_data_mutex;
static struct rb_tree win_data_rb = { wayland_win_data_cmp_rb };

/***********************************************************************
 *           wayland_win_data_create
 *
 * Create a data window structure for an existing window.
 */
static struct wayland_win_data *wayland_win_data_create(HWND hwnd, const struct window_rects *rects)
{
    struct wayland_win_data *data;
    struct rb_entry *rb_entry;
    HWND parent;

    /* Don't create win data for desktop or HWND_MESSAGE windows. */
    if (!(parent = NtUserGetAncestor(hwnd, GA_PARENT))) return NULL;
    if (parent != NtUserGetDesktopWindow() && !NtUserGetAncestor(parent, GA_PARENT))
        return NULL;

    if (!(data = calloc(1, sizeof(*data)))) return NULL;

    data->hwnd = hwnd;
    data->rects = *rects;

    pthread_mutex_lock(&win_data_mutex);

    /* Check that another thread hasn't already created the wayland_win_data. */
    if ((rb_entry = rb_get(&win_data_rb, hwnd)))
    {
        free(data);
        return RB_ENTRY_VALUE(rb_entry, struct wayland_win_data, entry);
    }

    rb_put(&win_data_rb, hwnd, &data->entry);

    TRACE("hwnd=%p\n", data->hwnd);

    return data;
}

/***********************************************************************
 *           wayland_win_data_destroy
 */
static void wayland_win_data_destroy(struct wayland_win_data *data)
{
    TRACE("hwnd=%p\n", data->hwnd);

    rb_remove(&win_data_rb, &data->entry);

    pthread_mutex_unlock(&win_data_mutex);

    if (data->wayland_surface) wayland_surface_destroy(data->wayland_surface);
    if (data->window_contents) wayland_shm_buffer_unref(data->window_contents);
    free(data);
}

/***********************************************************************
 *           wayland_win_data_get
 *
 * Lock and return the data structure associated with a window.
 */
struct wayland_win_data *wayland_win_data_get(HWND hwnd)
{
    struct rb_entry *entry;

    pthread_mutex_lock(&win_data_mutex);
    if ((entry = rb_get(&win_data_rb, hwnd)))
        return RB_ENTRY_VALUE(entry, struct wayland_win_data, entry);
    pthread_mutex_unlock(&win_data_mutex);

    return NULL;
}

/***********************************************************************
 *           wayland_win_data_release
 *
 * Release the data returned by wayland_win_data_get.
 */
void wayland_win_data_release(struct wayland_win_data *data)
{
    assert(data);
    pthread_mutex_unlock(&win_data_mutex);
}

static unsigned long long monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* A window whose title bar and frame the system draws (NativeTitleBar): a window with a title bar, without a layered surface or
 * the small title bar of a tool window, as the X11 driver decides for its window manager. Only from the styles, since win32u asks
 * before the window has a surface. */
static BOOL is_native_decor_style(UINT style, UINT ex_style)
{
    if (!wayland_native_titlebar || !process_wayland.server_decoration_manager) return FALSE;
    if (ex_style & (WS_EX_TOOLWINDOW | WS_EX_LAYERED)) return FALSE;
    if ((style & (WS_CHILD | WS_POPUP)) == WS_CHILD) return FALSE;
    return (style & WS_CAPTION) == WS_CAPTION;
}

/***********************************************************************
 *           WAYLAND_GetWindowStyleMasks
 *
 * The styles whose non-client area the system draws: win32u leaves it out of the surface, so the surface holds the client
 * area (and the menu bar) that the decorator of the system puts its title bar and frame around.
 */
#ifdef __HAIKU__
/* A program that draws its own frame (Telegram) keeps WS_CAPTION but removes the frame in WM_NCCALCSIZE: the visible area is
 * then the whole window and the system decorator must stay away. */
static BOOL window_wants_native_decor(struct wayland_win_data *data)
{
    UINT style = NtUserGetWindowLongW(data->hwnd, GWL_STYLE);
    UINT ex_style = NtUserGetWindowLongW(data->hwnd, GWL_EXSTYLE);
    return is_native_decor_style(style, ex_style) && !data->is_fullscreen &&
           !EqualRect(&data->rects.visible, &data->rects.window);
}
#endif

BOOL WAYLAND_GetWindowStyleMasks(HWND hwnd, UINT style, UINT ex_style, UINT *style_mask, UINT *ex_style_mask)
{
    *style_mask = *ex_style_mask = 0;
    if (!is_native_decor_style(style, ex_style)) return TRUE;
    if (NtUserGetAncestor(hwnd, GA_PARENT) != NtUserGetDesktopWindow()) return TRUE;
    *style_mask = WS_CAPTION | WS_THICKFRAME;
    *ex_style_mask = WS_EX_DLGMODALFRAME;
    return TRUE;
}

static void wayland_win_data_get_config(struct wayland_win_data *data,
                                        struct wayland_window_config *conf)
{
    enum wayland_surface_config_state window_state = 0;
    DWORD style;

    conf->rect = data->rects.visible;
    style = NtUserGetWindowLongW(data->hwnd, GWL_STYLE);

    TRACE("window=%s style=%#x\n", wine_dbgstr_rect(&conf->rect), style);

    conf->minimized = !!(style & WS_MINIMIZE);

    /* The fullscreen state is implied by the window position and style. */
    if (data->is_fullscreen)
    {
        if ((style & WS_MAXIMIZE) && (style & WS_CAPTION) == WS_CAPTION)
            window_state |= WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
        else if (!(style & WS_MINIMIZE))
            window_state |= WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN;
    }
    else if (style & WS_MAXIMIZE)
    {
        window_state |= WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
    }

    conf->resizeable = data->resizeable;
    conf->state = window_state;
    conf->visible = (style & WS_VISIBLE) == WS_VISIBLE;
    conf->managed = data->managed;
}

static void reapply_cursor_clipping(void)
{
    RECT rect;
    UINT context = NtUserSetThreadDpiAwarenessContext(NTUSER_DPI_PER_MONITOR_AWARE);
    if (NtUserGetClipCursor(&rect)) NtUserClipCursor(&rect);
    NtUserSetThreadDpiAwarenessContext(context);
}

#ifdef __HAIKU__
/* An undecorated popup that is not managed: a menu or a tooltip. */
static BOOL is_unmanaged_popup(struct wayland_win_data *data)
{
    DWORD style = NtUserGetWindowLongW(data->hwnd, GWL_STYLE);

    return !data->managed && !data->is_fullscreen && (style & WS_POPUP) &&
           !(style & (WS_CAPTION|WS_THICKFRAME|WS_SYSMENU));
}

/* A menu in a window of the program's own making, as Steam's tray menu (SDL): it has the styles of a window with a caption
 * and is made active, so it is managed, but it draws no frame, is a topmost tool window and belongs to a window that is
 * not shown. */
static BOOL is_frameless_menu(struct wayland_win_data *data)
{
    DWORD style = NtUserGetWindowLongW(data->hwnd, GWL_STYLE);
    DWORD exstyle = NtUserGetWindowLongW(data->hwnd, GWL_EXSTYLE);
    HWND owner = NtUserGetWindowRelative(data->hwnd, GW_OWNER);

    return !data->is_fullscreen && (style & WS_POPUP) && !(style & (WS_THICKFRAME|WS_MINIMIZE)) &&
           (exstyle & WS_EX_TOOLWINDOW) && (exstyle & WS_EX_TOPMOST) && !(exstyle & WS_EX_APPWINDOW) &&
           EqualRect(&data->rects.client, &data->rects.window) &&
           owner && !(NtUserGetWindowLongW(owner, GWL_STYLE) & WS_VISIBLE);
}

/* A window to show where it asks to be, and to close when the user clicks elsewhere. */
static BOOL is_popup_menu(struct wayland_win_data *data)
{
    return is_unmanaged_popup(data) || is_frameless_menu(data);
}
#endif

static BOOL wayland_win_data_create_wayland_surface(struct wayland_win_data *data, struct wayland_surface *owner_surface)
{
    struct wayland_surface *surface;
    enum wayland_surface_role role;
    BOOL visible;
    DWORD exstyle = NtUserGetWindowLongW(data->hwnd, GWL_EXSTYLE);
    struct wl_region *input_region;

    TRACE("hwnd=%p\n", data->hwnd);

    visible = ((NtUserGetWindowLongW(data->hwnd, GWL_STYLE) & WS_VISIBLE) == WS_VISIBLE) &&
               (!(exstyle & WS_EX_LAYERED) || data->layered_attribs_set);

#ifdef __HAIKU__
    /* The menu of a tray icon belongs to a window that is not shown: as its subsurface it was never drawn. */
    if (owner_surface && owner_surface->role == WAYLAND_SURFACE_ROLE_NONE && is_popup_menu(data))
        owner_surface = NULL;
#endif

    if (!visible) role = WAYLAND_SURFACE_ROLE_NONE;
    else if (owner_surface) role = WAYLAND_SURFACE_ROLE_SUBSURFACE;
    else role = WAYLAND_SURFACE_ROLE_TOPLEVEL;

    /* we can temporarily clear the role of a surface but cannot assign a different one after it's set */
    if ((surface = data->wayland_surface) && role && surface->role && surface->role != role)
    {
        /* Make sure any attached client surface is detached before we destroy the surface.
         * They will be reattached when win32u updates them again after WindowPosChanged.
         */
        data->wayland_surface = NULL;
        update_client_surfaces(data->hwnd);
        wayland_surface_destroy(surface);
    }

    if (!(surface = data->wayland_surface) && !(surface = wayland_surface_create(data->hwnd))) return FALSE;

    /* Pass through mouse events for layered, transparent windows, to match
     * Windows behavior. */
    input_region = ((exstyle & WS_EX_TRANSPARENT) && (exstyle & WS_EX_LAYERED)) ?
                   wl_compositor_create_region(process_wayland.wl_compositor) :
                   NULL;
    wl_surface_set_input_region(surface->wl_surface, input_region);
    if (input_region) wl_region_destroy(input_region);

    /* If the window is a visible toplevel make it a wayland
     * xdg_toplevel. Otherwise keep it role-less to avoid polluting the
     * compositor with empty xdg_toplevels. */
    switch (role)
    {
    case WAYLAND_SURFACE_ROLE_NONE:
        wayland_surface_clear_role(surface);
        break;
    case WAYLAND_SURFACE_ROLE_TOPLEVEL:
        wayland_surface_make_toplevel(surface);
#ifdef __HAIKU__
        /* A top-level is put in the middle of the screen by the compositor; a popup says where it belongs. */
        if (surface->xdg_toplevel && is_popup_menu(data))
        {
            char app_id[64];
            snprintf(app_id, sizeof(app_id), "wine-popup@%d,%d", (int)data->rects.visible.left,
                     (int)data->rects.visible.top);
            xdg_toplevel_set_app_id(surface->xdg_toplevel, app_id);
        }
#endif
        break;
    case WAYLAND_SURFACE_ROLE_SUBSURFACE:
        wayland_surface_make_subsurface(surface, owner_surface);
        break;
    }

    if (role == WAYLAND_SURFACE_ROLE_TOPLEVEL)
    {
        /* a window that covers the screen, or that draws its own frame, has no decorator around it */
        wayland_surface_set_native_decor(surface, window_wants_native_decor(data));
    }

    wayland_win_data_get_config(data, &surface->window);

    /* Size/position changes affect the effective pointer constraint, so update
     * it as needed. */
    if (data->hwnd == NtUserGetForegroundWindow()) reapply_cursor_clipping();

    TRACE("hwnd=%p surface=%p=>%p\n", data->hwnd, data->wayland_surface, surface);
    data->wayland_surface = surface;
    return TRUE;
}

static void wayland_surface_update_state_toplevel(struct wayland_surface *surface)
{
    BOOL processing_config = surface->processing.serial &&
                             !surface->processing.processed;

    TRACE("hwnd=%p window_state=%#x %s->state=%#x\n",
          surface->hwnd, surface->window.state,
          processing_config ? "processing" : "current",
          processing_config ? surface->processing.state : surface->current.state);

    /* If we are not processing a compositor requested config, use the
     * window state to determine and update the Wayland state. */
    if (!processing_config)
    {
        xdg_toplevel_set_min_size(surface->xdg_toplevel, 0, 0);
        xdg_toplevel_set_max_size(surface->xdg_toplevel, 0, 0);

         /* First do all state unsettings, before setting new state. Some
          * Wayland compositors misbehave if the order is reversed. */
        if (!(surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
            (surface->current.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
            !surface->window.minimized)
        {
            xdg_toplevel_unset_maximized(surface->xdg_toplevel);
        }
        if (!(surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
            (surface->current.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
            !surface->window.minimized)
        {
            xdg_toplevel_unset_fullscreen(surface->xdg_toplevel);
        }

        if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
           !(surface->current.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED))
        {
            xdg_toplevel_set_maximized(surface->xdg_toplevel);
        }
        if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
           !(surface->current.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
        {
            xdg_toplevel_set_fullscreen(surface->xdg_toplevel, NULL);
        }
        if (surface->window.minimized)
        {
            if (!surface->minimize_time) surface->minimize_time = monotonic_ms();
            xdg_toplevel_set_minimized(surface->xdg_toplevel);
        }
        else surface->minimize_time = 0;
    }
    else
    {
        surface->processing.processed = TRUE;
    }
}

static void wayland_win_data_update_wayland_state(struct wayland_win_data *data)
{
    struct wayland_surface *surface = data->wayland_surface;

    switch (surface->role)
    {
    case WAYLAND_SURFACE_ROLE_NONE:
        break;
    case WAYLAND_SURFACE_ROLE_TOPLEVEL:
        if (!surface->xdg_surface) break; /* surface role has been cleared */
        wayland_surface_update_state_toplevel(surface);
        break;
    case WAYLAND_SURFACE_ROLE_SUBSURFACE:
        TRACE("hwnd=%p subsurface owner=%p\n", surface->hwnd, surface->owner_hwnd);
        /* Although subsurfaces don't have a dedicated surface config mechanism,
         * we use the config fields to mark them as updated. */
        surface->processing.serial = 1;
        surface->processing.processed = TRUE;
        break;
    }

    wl_display_flush(process_wayland.wl_display);
}

static BOOL is_managed(HWND hwnd)
{
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    BOOL ret = data && data->managed;
    if (data) wayland_win_data_release(data);
    return ret;
}

static HWND *build_hwnd_list(void)
{
    NTSTATUS status;
    HWND *list;
    ULONG count = 128;

    for (;;)
    {
        if (!(list = malloc(count * sizeof(*list)))) return NULL;
        status = NtUserBuildHwndList(0, 0, 0, 0, 0, count, list, &count);
        if (!status) return list;
        free(list);
        if (status != STATUS_BUFFER_TOO_SMALL) return NULL;
    }
}

static BOOL has_owned_popups(HWND hwnd)
{
    HWND *list;
    UINT i;
    BOOL ret = FALSE;

    if (!(list = build_hwnd_list())) return FALSE;

    for (i = 0; list[i] != HWND_BOTTOM; i++)
    {
        if (list[i] == hwnd) break;  /* popups are always above owner */
        if (NtUserGetWindowRelative(list[i], GW_OWNER) != hwnd) continue;
        if ((ret = is_managed(list[i]))) break;
    }

    free(list);
    return ret;
}

static inline HWND get_active_window(void)
{
    GUITHREADINFO info;
    info.cbSize = sizeof(info);
    return NtUserGetGUIThreadInfo(GetCurrentThreadId(), &info) ? info.hwndActive : 0;
}

/***********************************************************************
 *		is_window_managed
 *
 * Check if a given window should be managed
 */
/* Whether a window of this process that has a Wayland surface is the owner hint of a window. */
static BOOL owner_hint_has_surface(HWND owner_hint)
{
    struct wayland_win_data *data;
    BOOL ret = FALSE;

    if (!owner_hint) return FALSE;
    if ((data = wayland_win_data_get(owner_hint)))
    {
        ret = data->wayland_surface != NULL;
        wayland_win_data_release(data);
    }
    return ret;
}

static BOOL is_window_managed(HWND hwnd, UINT swp_flags, BOOL fullscreen, HWND owner_hint)
{
    DWORD style, ex_style;

    /* child windows are not managed */
    style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
    if ((style & (WS_CHILD|WS_POPUP)) == WS_CHILD) return FALSE;
    /* An undecorated popup with an owner (a menu, a tooltip) is not managed even when it is activated: a managed window is a
     * top-level, and the compositor decides where a top-level goes (Haiku's puts it in the middle of the screen) while Wine
     * thinks it is where it asked for it. The pointer position that Wine works out for it is then wrong and Steam's menus
     * closed as the mouse entered them. As a subsurface of its owner it is placed where it was asked to be. */
    if ((style & WS_POPUP) && !(style & (WS_CAPTION|WS_THICKFRAME|WS_SYSMENU)) && !fullscreen &&
        (NtUserGetWindowRelative(hwnd, GW_OWNER) ||
#ifdef __HAIKU__
         /* Qt's menus have no owner: the window under the corner of the menu (the owner hint) is the one it opens from. Active, such
          * a menu was managed, a top-level that the compositor put in the middle of the screen until it was no longer active. */
         owner_hint_has_surface(owner_hint)
#else
         FALSE
#endif
         ) &&
        !(NtUserGetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW)) return FALSE;
    /* activated windows are managed */
    if (!(swp_flags & (SWP_NOACTIVATE|SWP_HIDEWINDOW))) return TRUE;
    if (hwnd == get_active_window()) return TRUE;
    /* windows with caption are managed */
    if ((style & WS_CAPTION) == WS_CAPTION) return TRUE;
    /* windows with thick frame are managed */
    if (style & WS_THICKFRAME) return TRUE;
    if (style & WS_POPUP)
    {
        /* popup with sysmenu == caption are managed */
        if (style & WS_SYSMENU) return TRUE;
        /* full-screen popup windows are managed */
        if (fullscreen) return TRUE;
    }
    /* application windows are managed */
    ex_style = NtUserGetWindowLongW(hwnd, GWL_EXSTYLE);
    if (ex_style & WS_EX_APPWINDOW) return TRUE;
    /* windows that own popups are managed */
    if (has_owned_popups(hwnd)) return TRUE;
    /* default: not managed */
    return FALSE;
}

/***********************************************************************
 *           WAYLAND_DestroyWindow
 */
void WAYLAND_DestroyWindow(HWND hwnd)
{
    struct wayland_win_data *data;

    TRACE("%p\n", hwnd);

    if (!(data = wayland_win_data_get(hwnd))) return;
    wayland_win_data_destroy(data);
}

/***********************************************************************
 *           WAYLAND_WindowPosChanging
 */
BOOL WAYLAND_WindowPosChanging(HWND hwnd, UINT swp_flags, BOOL shaped, const struct window_rects *rects)
{
    struct wayland_win_data *data = wayland_win_data_get(hwnd);

    TRACE("hwnd %p, swp_flags %04x, shaped %u, rects %s\n", hwnd, swp_flags, shaped, debugstr_window_rects(rects));

    if (!data && !(data = wayland_win_data_create(hwnd, rects))) return FALSE;

    wayland_win_data_release(data);

    return TRUE;
}

/***********************************************************************
 *           WAYLAND_WindowPosChanged
 */
void WAYLAND_WindowPosChanged(HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,
                              const struct window_rects *new_rects, struct window_surface *surface)
{
    HWND owner = NtUserGetAncestor(hwnd, GA_ROOT);
    struct wayland_surface *owner_surface;
    struct wayland_win_data *data, *owner_data;
    HWND stack_owner;
    BOOL managed, fullscreen = swp_flags & WINE_SWP_FULLSCREEN;
    LONG had_generation = 0;

    TRACE("hwnd %p new_rects %s after %p flags %08x\n", hwnd, debugstr_window_rects(new_rects), insert_after, swp_flags);

    /* Get the managed state with win_data unlocked, as is_window_managed
     * may need to query win_data information about other HWNDs and thus
     * acquire the lock itself internally. */
    if (!(managed = is_window_managed(hwnd, swp_flags, fullscreen, owner_hint)) && surface) owner = owner_hint;

    if (!(data = wayland_win_data_get(hwnd))) return;
    owner_data = owner && owner != hwnd ? wayland_win_data_get(owner) : NULL;
    stack_owner = owner;
#ifdef __HAIKU__
    /* A menu inside a menu (a submenu lies beside its parent menu): the view of a subsurface clips what lies outside it, so
     * a subsurface of a menu showed nothing of a submenu (Ardour's context menus). The submenu is a subsurface of the
     * window at the bottom of the chain instead, stacked above its parent menu. */
    while (owner_data && owner_data->wayland_surface &&
           owner_data->wayland_surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE &&
           owner_data->wayland_surface->owner_hwnd && owner_data->wayland_surface->owner_hwnd != owner &&
           owner_data->wayland_surface->owner_hwnd != hwnd)
    {
        HWND up = owner_data->wayland_surface->owner_hwnd;
        wayland_win_data_release(owner_data);
        owner = up;
        owner_data = wayland_win_data_get(owner);
    }
#endif
    owner_surface = owner_data ? owner_data->wayland_surface : NULL;

    data->rects = *new_rects;
    data->is_fullscreen = fullscreen;
    data->resizeable = swp_flags & WINE_SWP_RESIZABLE;
    data->managed = managed;

    if (!surface)
    {
        if (data->wayland_surface)
        {
            wayland_surface_destroy(data->wayland_surface);
            data->wayland_surface = NULL;
        }
    }
    else if ((had_generation = data->wayland_surface ? data->wayland_surface->role_generation : 0),
             wayland_win_data_create_wayland_surface(data, owner_surface))
    {
        /* (only a subsurface has the field: it shares its memory with the pointers of a toplevel) */
        if (data->wayland_surface && data->wayland_surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE)
            data->wayland_surface->stack_hwnd = stack_owner != owner ? stack_owner : 0;
        wayland_win_data_update_wayland_state(data);
#ifdef __HAIKU__
        if (data->wayland_surface && data->wayland_surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL)
            wayland_surface_set_native_decor(data->wayland_surface, window_wants_native_decor(data));
        /* A subsurface that is only moved is not drawn again, and its position was only sent with the next drawing: the strip
         * to the right of Telegram's window stayed where it was when the window was made narrower. Send it now. */
        if (data->wayland_surface && data->wayland_surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE &&
            wayland_surface_reconfigure(data->wayland_surface))
        {
            wl_surface_commit(data->wayland_surface->wl_surface);
            wl_display_flush(process_wayland.wl_display);
        }
        /* A window that was drawn before it became a subsurface (of this parent) and is not drawn again would stay empty: the
         * strips around Telegram's window, drawn once with UpdateLayeredWindow, were never shown. Attach what it has again. */
        if (data->wayland_surface && data->wayland_surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE &&
            data->wayland_surface->role_generation != had_generation &&
            data->window_contents && wayland_surface_reconfigure(data->wayland_surface))
        {
            HRGN all = NtGdiCreateRectRgn(0, 0, data->window_contents->width, data->window_contents->height);
            wayland_surface_attach_shm(data->wayland_surface, data->window_contents, all);
            wl_surface_commit(data->wayland_surface->wl_surface);
            NtGdiDeleteObjectApp(all);
        }
#endif
    }

    if (owner_data) wayland_win_data_release(owner_data);
    wayland_win_data_release(data);
}

static void wayland_configure_window(HWND hwnd)
{
    struct wayland_surface *surface;
    INT width, height;
    UINT flags = 0;
    uint32_t state;
    DWORD style;
    BOOL needs_enter_size_move = FALSE;
    BOOL needs_exit_size_move = FALSE;
    BOOL restoring_from_minimize = FALSE;
    struct wayland_win_data *data;
    RECT rect, surface_rect;

    if (!(data = wayland_win_data_get(hwnd))) return;
    if (!(surface = data->wayland_surface))
    {
        wayland_win_data_release(data);
        return;
    }

    if (!wayland_surface_is_toplevel(surface))
    {
        TRACE("missing xdg_toplevel, returning\n");
        wayland_win_data_release(data);
        return;
    }

    if (!surface->requested.serial)
    {
        TRACE("requested configure event already handled, returning\n");
        wayland_win_data_release(data);
        return;
    }

    surface->processing = surface->requested;
    memset(&surface->requested, 0, sizeof(surface->requested));

    state = surface->processing.state;
    /* Ignore size hints if we don't have a state that requires strict
     * size adherence, in order to avoid spurious resizes. */
    if (state || surface->native_decor)   /* (the system's decorator resizes a window without a state to say so) */
    {
        width = surface->processing.rect.right - surface->processing.rect.left;
        height = surface->processing.rect.bottom - surface->processing.rect.top;
    }
    else
    {
        width = height = 0;
    }

    if ((state & WAYLAND_SURFACE_CONFIG_STATE_RESIZING) && !surface->resizing)
    {
        surface->resizing = TRUE;
        needs_enter_size_move = TRUE;
    }

    if (!(state & WAYLAND_SURFACE_CONFIG_STATE_RESIZING) && surface->resizing)
    {
        surface->resizing = FALSE;
        needs_exit_size_move = TRUE;
    }

    /* Transitions between normal/max/fullscreen may entail a frame change. */
    if ((state ^ surface->current.state) &
        (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
         WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
    {
        flags |= SWP_FRAMECHANGED;
    }

    surface_rect = map_rect_to_surface(surface, surface->window.rect);

    /* If the window is already fullscreen and its size is compatible with what
     * the compositor is requesting, don't force a resize, since some applications
     * are very insistent on a particular fullscreen size (which may not match
     * the monitor size). */
    if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
        wayland_surface_config_is_compatible(&surface->processing, surface_rect,
                                             surface->window.state))
    {
        flags |= SWP_NOSIZE;
    }

    /* Detect a restore from an application-initiated minimize: the last
     * requested config placed the window at the offscreen sentinel position
     * with WS_MINIMIZE, and the compositor is now sending a configure. Ack
     * the configure to avoid a protocol violation and send SC_RESTORE so
     * Win32 runs the full restore sequence (clearing WS_MINIMIZE, restoring
     * position/size, sending WM_SIZE, etc.), which triggers a new configure
     * cycle. */
    restoring_from_minimize = surface->window.rect.left <= -32000 &&
                              surface->window.rect.top  <= -32000 &&
                              surface->window.minimized;
    if (restoring_from_minimize)
    {
        TRACE("hwnd=%p restoring from minimize\n", hwnd);
        surface->current = surface->processing;
        memset(&surface->processing, 0, sizeof(surface->processing));
        xdg_surface_ack_configure(surface->xdg_surface,
                                  surface->current.serial);
        wayland_win_data_release(data);
        send_message(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
        return;
    }

    /* A window with WS_MINIMIZE keeps its old visible rectangle (a fullscreen window stays at 0,0 and its full size), so
     * the offscreen sentinel test above does not recognise it. A configure with a size state (fullscreen, maximized) that
     * arrives right after we told the compositor about the minimize is one it sent before it learned of it (e.g. for the
     * deactivation that made the application minimize itself): applying it would move and resize the minimized window
     * back without clearing WS_MINIMIZE, and the application would never see a real size again (UE3 games kept the 160x31
     * viewport of the minimized window). Acknowledge and ignore it. A configure that comes later is the compositor
     * restoring the window (Deskbar click): acknowledge it and send SC_RESTORE so Win32 runs the full restore. */
    if (state && (NtUserGetWindowLongW(hwnd, GWL_STYLE) & WS_MINIMIZE))
    {
        BOOL stale = !surface->minimize_time || monotonic_ms() - surface->minimize_time < 300;
        TRACE("hwnd=%p minimized, %s configure\n", hwnd, stale ? "ignoring" : "restoring on");
        surface->current = surface->processing;
        memset(&surface->processing, 0, sizeof(surface->processing));
        xdg_surface_ack_configure(surface->xdg_surface, surface->current.serial);
        if (!stale) surface->minimize_time = 0;
        wayland_win_data_release(data);
        if (!stale) send_message(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
        return;
    }

    SetRect(&rect, 0, 0, width, height);
    rect = map_rect_from_surface(surface, rect);
    /* The compositor's size is that of the surface: the window is larger by the title bar and frame that the system draws. */
    if (surface->native_decor && width && height)
    {
        rect.right += (data->rects.window.right - data->rects.window.left) - (data->rects.visible.right - data->rects.visible.left);
        rect.bottom += (data->rects.window.bottom - data->rects.window.top) - (data->rects.visible.bottom - data->rects.visible.top);
    }
    OffsetRect(&rect, data->rects.window.left, data->rects.window.top);

    wayland_win_data_release(data);

    TRACE("processing=%dx%d,%#x\n", width, height, state);

    if (needs_enter_size_move) send_message(hwnd, WM_ENTERSIZEMOVE, 0, 0);
    if (needs_exit_size_move) send_message(hwnd, WM_EXITSIZEMOVE, 0, 0);

    flags |= SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOMOVE;
    if (rect.left == rect.right || rect.bottom == rect.top) flags |= SWP_NOSIZE;

    style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
    if (!(state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) != !(style & WS_MAXIMIZE)
        && !(state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
        NtUserSetWindowLong(hwnd, GWL_STYLE, style ^ WS_MAXIMIZE, FALSE);

    /* The Wayland maximized and fullscreen states are very strict about
     * surface size, so don't let the application override it. The tiled state
     * is not as strict, but it indicates a strong size preference, so try to
     * respect it. */
    if (state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
                 WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN |
                 WAYLAND_SURFACE_CONFIG_STATE_TILED))
    {
        flags |= SWP_NOSENDCHANGING;
    }

    NtUserSetRawWindowPos(hwnd, rect, flags, FALSE);
}

static __thread int configure_nesting;
static __thread HWND configure_deferred_hwnd;

#ifdef __HAIKU__
/* The user clicked outside all of the program's windows while a popup was open: what happens on Windows when another
 * window becomes active. Menus end, and so do the popups that close when their program is no longer in front. */
static void wayland_dismiss_popups(HWND hwnd)
{
    GUITHREADINFO info = { .cbSize = sizeof(info) };
    HWND foreground = NtUserGetForegroundWindow();
    DWORD process = 0;

    TRACE("hwnd=%p foreground=%p\n", hwnd, foreground);

    if (NtUserGetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndCapture)
        NtUserMessageCall(info.hwndCapture, WM_CANCELMODE, 0, 0, 0, NtUserSendNotifyMessage, FALSE);
    NtUserMessageCall(hwnd, WM_CANCELMODE, 0, 0, 0, NtUserSendNotifyMessage, FALSE);

    if (foreground && NtUserGetWindowThread(foreground, &process) && process == GetCurrentProcessId())
        NtUserSetForegroundWindow(NtUserGetDesktopWindow());
}
#endif

/**********************************************************************
 *           WAYLAND_WindowMessage
 */
LRESULT WAYLAND_WindowMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_WAYLAND_INIT_DISPLAY_DEVICES:
        NtUserCallNoParam(NtUserCallNoParam_DisplayModeChanged);
        return 0;
    case WM_WAYLAND_CONFIGURE:
        /* Applying a configure resizes the window, and some applications (GTK on Windows: Ardour) run their message
         * loop from inside the window procedure that handles that resize, to repaint faster. The next configure of
         * a fast drag is then picked up by that nested loop and applied from inside the previous one, and so on:
         * the window procedure calls nest until Wine's limit (MAX_WINPROC_RECURSION) is reached, after which no
         * window procedure is called any more (nothing is repainted, the thread spins on the same WM_PAINT for
         * ever). Do not apply a configure from inside another one: remember it and apply it when the outer one
         * has finished. */
        if (configure_nesting)
        {
            TRACE("hwnd=%p configure arrived inside another one, deferring it\n", hwnd);
            if (!configure_deferred_hwnd || configure_deferred_hwnd == hwnd) configure_deferred_hwnd = hwnd;
            else NtUserPostMessage(hwnd, WM_WAYLAND_CONFIGURE, 0, 0);
            return 0;
        }
        configure_nesting++;
        wayland_configure_window(hwnd);
        while (configure_deferred_hwnd)
        {
            HWND deferred = configure_deferred_hwnd;
            configure_deferred_hwnd = NULL;
            wayland_configure_window(deferred);
        }
        configure_nesting--;
        return 0;
    case WM_WAYLAND_SET_FOREGROUND:
        NtUserSetForegroundWindowInternal(hwnd);
        return 0;
#ifdef __HAIKU__
    case WM_WAYLAND_DISMISS_POPUP:
        wayland_dismiss_popups(hwnd);
        return 0;
#endif
    default:
        FIXME("got window msg %x hwnd %p wp %lx lp %lx\n", msg, hwnd, (long)wp, lp);
        return 0;
    }
}

/**********************************************************************
 *           WAYLAND_DesktopWindowProc
 */
LRESULT WAYLAND_DesktopWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return NtUserMessageCall(hwnd, msg, wp, lp, 0, NtUserDefWindowProc, FALSE);
}

/*****************************************************************
 *		WAYLAND_SetLayeredWindowAttributes
 */
void WAYLAND_SetLayeredWindowAttributes(HWND hwnd, COLORREF key, BYTE alpha, DWORD flags)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;

    if (!(data = wayland_win_data_get(hwnd))) return;

    if ((surface = data->wayland_surface))
        wayland_surface_set_opacity(surface, alpha, flags);
    data->layered_attribs_set = TRUE;

    wayland_win_data_release(data);
}

static enum xdg_toplevel_resize_edge hittest_to_resize_edge(WPARAM hittest)
{
    switch (hittest)
    {
    case WMSZ_LEFT:        return XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    case WMSZ_RIGHT:       return XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    case WMSZ_TOP:         return XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    case WMSZ_TOPLEFT:     return XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT;
    case WMSZ_TOPRIGHT:    return XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT;
    case WMSZ_BOTTOM:      return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    case WMSZ_BOTTOMLEFT:  return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT;
    case WMSZ_BOTTOMRIGHT: return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
    default:               return XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    }
}

/*****************************************************************
 *		WAYLAND_SetWindowIcons
 */
void WAYLAND_SetWindowIcons(HWND hwnd, HICON icon, const ICONINFO *ii, HICON icon_small, const ICONINFO *ii_small)
{
    struct wayland_surface *surface;
    struct wayland_win_data *data;

    TRACE("hwnd=%p icon=%p ii=%p icon_small=%p ii_small=%p\n", hwnd, icon, ii, icon_small, ii_small);

#ifdef __HAIKU__
    /* the icon of one of the program's main windows is the program's, for a dock to show */
    if (ii && !NtUserGetWindowRelative(hwnd, GW_OWNER) &&
        ((NtUserGetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION ||
         (NtUserGetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW)))
        wayland_haiku_save_icon(ii);
#endif

    if (process_wayland.xdg_toplevel_icon_manager_v1)
    {
        if ((data = wayland_win_data_get(hwnd)))
        {
            if ((surface = data->wayland_surface))
            {
                wayland_surface_set_icon_buffer(surface, ICON_BIG, ii);
                if (icon_small) wayland_surface_set_icon_buffer(surface, ICON_SMALL, ii_small);
                if (wayland_surface_is_toplevel(surface))
                    wayland_surface_assign_icon(surface);
            }
            wayland_win_data_release(data);
        }
    }
}

/***********************************************************************
 *		WAYLAND_SetWindowStyle
 */
void WAYLAND_SetWindowStyle(HWND hwnd, INT offset, STYLESTRUCT *style)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;
    DWORD changed = style->styleNew ^ style->styleOld;

    if (hwnd == NtUserGetDesktopWindow()) return;
    if (!(data = wayland_win_data_get(hwnd))) return;

    /* Changing WS_EX_LAYERED resets attributes */
    if (offset == GWL_EXSTYLE && (changed & WS_EX_LAYERED))
    {
        if ((surface = data->wayland_surface))
            wayland_surface_set_opacity(surface, 0, 0);
        data->layered_attribs_set = FALSE;
    }

    wayland_win_data_release(data);
}

/*****************************************************************
 *		WAYLAND_SetWindowText
 */
void WAYLAND_SetWindowText(HWND hwnd, LPCWSTR text)
{
    struct wayland_surface *surface;
    struct wayland_win_data *data;

    TRACE("hwnd=%p text=%s\n", hwnd, wine_dbgstr_w(text));

    if ((data = wayland_win_data_get(hwnd)))
    {
        if ((surface = data->wayland_surface) && wayland_surface_is_toplevel(surface))
            wayland_surface_set_title(surface, text);
        wayland_win_data_release(data);
    }
}

/***********************************************************************
 *          WAYLAND_SysCommand
 */
LRESULT WAYLAND_SysCommand(HWND hwnd, WPARAM wparam, LPARAM lparam, const POINT *pos)
{
    LRESULT ret = -1;
    WPARAM command = wparam & 0xfff0;
    uint32_t button_serial;
    HWND focus;
    struct wl_seat *wl_seat;
    struct wayland_surface *surface;
    struct wayland_win_data *data;

    TRACE("cmd=%lx hwnd=%p, %lx, %lx\n",
          (long)command, hwnd, (long)wparam, lparam);

    pthread_mutex_lock(&process_wayland.pointer.mutex);
    focus = process_wayland.pointer.focused_hwnd;
    button_serial = process_wayland.pointer.button_serial;
    pthread_mutex_unlock(&process_wayland.pointer.mutex);
    if (focus != hwnd)
    {
#ifdef __HAIKU__
        /* a program that draws its own frame resizes its window from thin windows around it that it owns (Telegram) */
        if (!focus || NtUserGetWindowRelative(focus, GW_OWNER) != hwnd)
#endif
        button_serial = 0;
    }

    if (command == SC_MOVE || command == SC_SIZE)
    {
        if ((data = wayland_win_data_get(hwnd)))
        {
            pthread_mutex_lock(&process_wayland.seat.mutex);
            wl_seat = process_wayland.seat.wl_seat;
            if (wl_seat && (surface = data->wayland_surface) &&
                wayland_surface_is_toplevel(surface) && button_serial)
            {
                if (command == SC_MOVE)
                {
                    xdg_toplevel_move(surface->xdg_toplevel, wl_seat, button_serial);
                }
                else if (command == SC_SIZE)
                {
                    xdg_toplevel_resize(surface->xdg_toplevel, wl_seat, button_serial,
                                        hittest_to_resize_edge(wparam & 0x0f));
                }
            }
            pthread_mutex_unlock(&process_wayland.seat.mutex);
            wayland_win_data_release(data);
            ret = 0;
        }
    }

    wl_display_flush(process_wayland.wl_display);
    return ret;
}

/***********************************************************************
 *          WAYLAND_UpdateLayeredWindow
 */
void WAYLAND_UpdateLayeredWindow(HWND hwnd, BYTE alpha, UINT flags)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;

    if (!(data = wayland_win_data_get(hwnd))) return;

    if ((surface = data->wayland_surface))
        wayland_surface_set_opacity(surface, alpha, flags);

    wayland_win_data_release(data);
}

void set_client_surface(HWND hwnd, struct wayland_client_surface *new_client)
{
    HWND toplevel = new_client->client.toplevel;
    RECT rect = new_client->client.monitor_rect;
    struct wayland_client_surface *old_client;
    struct wayland_win_data *data;
    BOOL visible = FALSE;

    /* ownership is shared with the callers, the last caller to release
     * its reference will also destroy it and clear our pointer. */
    if(toplevel) visible = NtUserIsWindowVisible(hwnd);
    if (!(data = wayland_win_data_get(hwnd))) return;

    if (new_client != data->client_surface)
    {
        if ((old_client = data->client_surface))
            wayland_client_surface_attach(old_client, NULL, NULL);

        if ((data->client_surface = new_client))
        {
            if (toplevel && visible)
                wayland_client_surface_attach(new_client, toplevel, &rect);
            else
                wayland_client_surface_attach(new_client, NULL, NULL);
        }
    }

    wayland_win_data_release(data);
}

BOOL set_window_surface_contents(HWND hwnd, struct wayland_shm_buffer *shm_buffer, HRGN damage_region)
{
    struct wayland_surface *wayland_surface;
    struct wayland_win_data *data;
    BOOL committed = FALSE;

    if (!(data = wayland_win_data_get(hwnd))) return FALSE;

    if ((wayland_surface = data->wayland_surface))
    {
        if (wayland_surface_reconfigure(wayland_surface))
        {
            wayland_surface_attach_shm(wayland_surface, shm_buffer, damage_region);
            wl_surface_commit(wayland_surface->wl_surface);
            committed = TRUE;
        }
        else
        {
            TRACE("Wayland surface not configured yet, not flushing\n");
        }
    }

    /* Update the latest window buffer for the wayland surface. Note that we
     * only care whether the buffer contains the latest window contents,
     * it's irrelevant if it was actually committed or not. */
    if (data->window_contents)
        wayland_shm_buffer_unref(data->window_contents);
    wayland_shm_buffer_ref((data->window_contents = shm_buffer));

    wayland_win_data_release(data);

    return committed;
}

struct wayland_shm_buffer *get_window_surface_contents(HWND hwnd)
{
    struct wayland_shm_buffer *shm_buffer;
    struct wayland_win_data *data;

    if (!(data = wayland_win_data_get(hwnd))) return NULL;
    if ((shm_buffer = data->window_contents)) wayland_shm_buffer_ref(shm_buffer);
    wayland_win_data_release(data);

    return shm_buffer;
}

void wayland_window_init(void)
{
    pthread_mutexattr_t attr;

    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&win_data_mutex, &attr);
    pthread_mutexattr_destroy(&attr);
}
