#pragma once
/* zwp_linux_dmabuf_v1 on Vitruvian. NVIDIA's Vulkan and EGL draw on a Wayland surface only through buffers on the card
 * (dmabufs); Vitruvian's windows are drawn from main memory. So the server imports each buffer with EGL and reads it back
 * into the BBitmap the rest of HaiWay draws, as it copies a wl_shm buffer. */
#include "HaikuShm.h"

struct wl_display;

class HaikuDmabufGlobal: public WlGlocal {
public:
	static HaikuDmabufGlobal *Create(struct wl_display *display);
	void Bind(struct wl_client *wl_client, uint32_t version, uint32_t id) final;
};
