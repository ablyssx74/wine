// A small client to try haiway-server with: one window (four colored quarters), prints the input it gets.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "server-decoration-client-protocol.h"

static struct org_kde_kwin_server_decoration_manager *decorations;

enum { W = 320, H = 200 };
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct xdg_wm_base *wm;
static struct wl_surface *surface;
static struct wl_buffer *buffer;

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version)
{
	printf("global %s %u\n", iface, version);
	if (!strcmp(iface, "wl_compositor"))
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, "wl_shm"))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "wl_seat"))
		seat = wl_registry_bind(r, name, &wl_seat_interface, version < 5 ? version : 5);
	else if (!strcmp(iface, "org_kde_kwin_server_decoration_manager"))
		decorations = wl_registry_bind(r, name, &org_kde_kwin_server_decoration_manager_interface, 1);
	else if (!strcmp(iface, "xdg_wm_base"))
		wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {global, global_remove};

static void ping(void *d, struct xdg_wm_base *b, uint32_t serial) {xdg_wm_base_pong(b, serial);}
static const struct xdg_wm_base_listener wm_listener = {ping};

static void surface_configure(void *d, struct xdg_surface *s, uint32_t serial)
{
	printf("configure\n");
	xdg_surface_ack_configure(s, serial);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage(surface, 0, 0, W, H);
	wl_surface_commit(surface);
}
static const struct xdg_surface_listener surface_listener = {surface_configure};

static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {}
static void top_close(void *d, struct xdg_toplevel *t) {printf("close\n"); exit(0);}
static const struct xdg_toplevel_listener top_listener = {top_configure, top_close};

static void p_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {printf("pointer enter\n");}
static void p_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {}
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {}
static void p_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {printf("button %u %u\n", button, state);}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t value) {}
static void p_frame(void *d, struct wl_pointer *p) {}
static void p_source(void *d, struct wl_pointer *p, uint32_t source) {}
static void p_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis) {}
static void p_discrete(void *d, struct wl_pointer *p, uint32_t axis, int32_t discrete) {}
static const struct wl_pointer_listener pointer_listener = {p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_source,
	p_stop, p_discrete};

static void k_keymap(void *d, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size) {printf("keymap %u bytes\n", size); close(fd);}
static void k_enter(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {printf("keyboard enter\n");}
static void k_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {}
static void k_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state) {printf("key %u %u\n", key, state);}
static void k_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {}
static void k_modifiers(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t a, uint32_t b, uint32_t c, uint32_t g) {}
static const struct wl_keyboard_listener keyboard_listener = {k_keymap, k_enter, k_leave, k_key, k_modifiers, k_repeat};

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		printf("cannot connect\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !wm || !seat)
		return 1;
	xdg_wm_base_add_listener(wm, &wm_listener, NULL);
	wl_pointer_add_listener(wl_seat_get_pointer(seat), &pointer_listener, NULL);
	wl_keyboard_add_listener(wl_seat_get_keyboard(seat), &keyboard_listener, NULL);

	int fd = memfd_create("shm", 0);
	ftruncate(fd, W * H * 4);
	uint32_t *pixels = mmap(NULL, W * H * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			pixels[y * W + x] = y < H / 2 ? (x < W / 2 ? 0xffcc3333 : 0xff33aa33) : (x < W / 2 ? 0xff3355cc : 0xffdddddd);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, W * H * 4);
	buffer = wl_shm_pool_create_buffer(pool, 0, W, H, W * 4, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);

	surface = wl_compositor_create_surface(compositor);
	if (decorations)
		org_kde_kwin_server_decoration_request_mode(
			org_kde_kwin_server_decoration_manager_create(decorations, surface), ORG_KDE_KWIN_SERVER_DECORATION_MODE_SERVER);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, surface);
	xdg_surface_add_listener(xs, &surface_listener, NULL);
	struct xdg_toplevel *top = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(top, &top_listener, NULL);
	xdg_toplevel_set_title(top, "HaiWay test");
	wl_surface_commit(surface);
	while (wl_display_dispatch(display) != -1) {}
	printf("disconnected\n");
	return 0;
}
