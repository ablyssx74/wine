#pragma once

#include "WlGlobal.h"

struct wl_list;


// wp_presentation: a client asks to be told when a frame was shown. NVIDIA's Vulkan driver needs it: for a present that carries an ID it
// waits for the answer on an event queue that it only sets up when this global is there, and crashed destroying the swapchain without it.
class HaikuPresentationGlobal: public WlGlocal {
public:
	static HaikuPresentationGlobal *Create(struct wl_display *display);
	virtual ~HaikuPresentationGlobal() = default;
	void Bind(struct wl_client *wl_client, uint32_t version, uint32_t id) override;
};


// Answers every feedback in the list (a surface's, linked with wl_resource_get_link()): presented or discarded, and destroys it.
void HaikuSendPresentationFeedback(struct wl_list *list, bool presented);
