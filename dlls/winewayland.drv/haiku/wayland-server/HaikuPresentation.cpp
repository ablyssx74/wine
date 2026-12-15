#include "HaikuPresentation.h"
#include "HaikuCompositor.h"
#include "PresentationTime.h"

#include <AutoDeleter.h>
#include <new>
#include <time.h>
#include <wayland-server-core.h>


enum {
	PRESENTATION_VERSION = 1,
};


class HaikuPresentationFeedback: public WpPresentationFeedback {
protected:
	virtual ~HaikuPresentationFeedback() = default;

public:
	void ResourceGone() final
	{
		wl_list_remove(wl_resource_get_link(ToResource()));
		delete this;
	}
};


class HaikuPresentation: public WpPresentation {
protected:
	virtual ~HaikuPresentation() = default;

public:
	void HandleFeedback(struct wl_resource *surfaceResource, uint32_t id) final
	{
		HaikuSurface *surface = HaikuSurface::FromResource(surfaceResource);
		HaikuPresentationFeedback *feedback = new(std::nothrow) HaikuPresentationFeedback();
		if (feedback == NULL) {
			wl_client_post_no_memory(Client());
			return;
		}
		if (!feedback->Init(Client(), Version(), id))
			return;
		if (surface == NULL) {
			wl_list_init(wl_resource_get_link(feedback->ToResource()));
			feedback->SendDiscarded();
			feedback->Destroy();
			return;
		}
		surface->AddFeedback(feedback->ToResource());
	}
};


HaikuPresentationGlobal *HaikuPresentationGlobal::Create(struct wl_display *display)
{
	ObjectDeleter<HaikuPresentationGlobal> global(new(std::nothrow) HaikuPresentationGlobal());
	if (!global.IsSet()) return NULL;
	if (!global->Init(display, &wp_presentation_interface, PRESENTATION_VERSION)) return NULL;
	return global.Detach();
}


void HaikuPresentationGlobal::Bind(struct wl_client *wl_client, uint32_t version, uint32_t id)
{
	HaikuPresentation *presentation = new(std::nothrow) HaikuPresentation();
	if (presentation == NULL) {
		wl_client_post_no_memory(wl_client);
		return;
	}
	if (!presentation->Init(wl_client, version, id))
		return;
	presentation->SendClockId(CLOCK_MONOTONIC);
}


void HaikuSendPresentationFeedback(struct wl_list *list, bool presented)
{
	if (wl_list_empty(list))
		return;

	struct timespec now = {};
	clock_gettime(CLOCK_MONOTONIC, &now);

	while (!wl_list_empty(list)) {
		struct wl_resource *resource = wl_resource_from_link(list->next);
		HaikuPresentationFeedback *feedback = (HaikuPresentationFeedback*)WlResource::FromResource(resource);
		// the time the frame was taken over, the nearest to "shown" that app_server tells; refresh rate and counter unknown (0)
		if (presented) {
			feedback->SendPresented((uint64_t)now.tv_sec >> 32, (uint32_t)now.tv_sec, now.tv_nsec, 0, 0, 0, 0);
		} else
			feedback->SendDiscarded();
		feedback->Destroy();
	}
}
