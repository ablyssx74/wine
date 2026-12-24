#pragma once
#include <vector>

#include <wayland-server-core.h>
#include "Wayland.h"
#include "WlGlobal.h"
#include "HaikuSubcompositor.h"
#include "HaikuShm.h"
#include <AutoDeleter.h>
#include <Point.h>
#include <Region.h>

#include <optional>

class HaikuXdgSurface;
class HaikuServerDecoration;
class WaylandView;
class BBitmap;
class BWindow;
class BView;


class HaikuCompositorGlobal: public WlGlocal {
public:
	static HaikuCompositorGlobal *Create(struct wl_display *display);
	virtual ~HaikuCompositorGlobal() = default;
	void Bind(struct wl_client *wl_client, uint32_t version, uint32_t id) override;
};


class HaikuSurface: public WlSurface {
public:
	class Hook {
	private:
		friend class HaikuSurface;
		HaikuSurface *fBase{};
	public:
		virtual ~Hook() = default;
		HaikuSurface *Base() {return fBase;}
		virtual void HandleCommit() = 0;
	};

private:
	friend class HaikuXdgSurface;
	friend class HaikuXdgToplevel;
	friend class HaikuServerDecoration;
	friend class HaikuSubsurface;
	friend class WaylandView;

	class FrameCallback: public WlCallback {
	private:
		DoublyLinkedListLink<FrameCallback> fLink;

	public:
		typedef DoublyLinkedList<FrameCallback, DoublyLinkedListMemberGetLink<FrameCallback, &FrameCallback::fLink>> List;

		static FrameCallback *Create(struct wl_client *client, uint32_t version, uint32_t id);
		virtual ~FrameCallback() = default;
	};

	enum StateField {
			fieldBuffer,
			fieldOffset,
			fieldTransform,
			fieldScale,
			fieldOpaqueRgn,
			fieldInputRgn,
			fieldFrameCallbacks,
			fieldViewport
	};

	struct ViewportSrc {
			float x = -1, y = -1, width = -1, height = -1;

			inline bool IsValid() const
			{
				return x != -1 && y != -1 && width != -1 && height != -1;
			}
	};

	struct ViewportDst {
			int32_t width = -1, height = -1;

			inline bool IsValid() const
			{
				return width != -1 && height != -1;
			}
	};

	struct State {
		BReference<HaikuShmBuffer> buffer;
		int32_t dx, dy;
		int32_t transform = WlOutput::transformNormal;
		int32_t scale = 1;
		std::optional<BRegion> opaqueRgn;
		std::optional<BRegion> inputRgn;
		FrameCallback::List frameCallbacks;
		ViewportSrc viewportSrc;
		ViewportDst viewportDst;
	};

	ObjectDeleter<Hook> fHook;

	State fState{};
	State fPendingState{};
	uint32 fPendingFields{};
	BRegion fDirty;
	WaylandView *fView{};
	BSize fLastCommitSize{-1, -1};   // size at the last commit, to see a resize (HAIWAY_OPAQUE_VIEWS, see HandleCommit())
	volatile bool fVSyncActive{};   // drawn in step with the vertical retrace (see Invalidate()): its frame callbacks come after the draw
	volatile bigtime_t fLastDrawTime{};
	HaikuXdgSurface *fXdgSurface{};
	HaikuServerDecoration *fServerDecoration{};
	HaikuSubsurface *fSubsurface{};
	BWindow *fSubWindow{};   // a subsurface that sticks out of its root window (a menu, a submenu) is shown in a window of its own
	BBitmap *fBackdrop{};    // what was on the screen under that window (a window is not transparent: the shadow and the rounded corners of a menu show it)

	HaikuSubsurface::SurfaceList fSurfaceList;

#ifdef __VOS__
	// wp_presentation feedbacks asked for since the last commit (see HaikuPresentation)
	struct wl_list fFeedbacks{&fFeedbacks, &fFeedbacks};
#endif

	bool NeedsOwnWindow();
	void MoveToOwnWindow();
	void PlaceOwnWindow();

public:
	static HaikuSurface *Create(struct wl_client *client, uint32_t version, uint32_t id);
	static HaikuSurface *FromResource(struct wl_resource *resource) {return (HaikuSurface*)WlResource::FromResource(resource);}
	virtual ~HaikuSurface();

	BView *View() const {return (BView*)fView;}
	void UpdateSeeThrough();   // make the surface's window see-through, on a composited desktop
	bool IsFrameStrip();     // a see-through strip beside the window, of a program that draws its own frame
	bool HasFrameStrips();
	BBitmap *Bitmap() const {return fState.buffer == NULL ? NULL : &fState.buffer->Bitmap();}
	bool HasBackdrop() const {return fBackdrop != NULL;}
	bool OpaqueFrame(BRect &frame) const {if (!fState.opaqueRgn.has_value()) return false; frame = fState.opaqueRgn->Frame(); return true;}
	// the picture of this surface, or of the first subsurface that has one (with where it lies in this surface)
	void CollectPictures(std::vector<std::pair<const BBitmap *, BPoint>> &pictures, BPoint offset);
	bool InputRgnContains(BPoint p) {return !fState.inputRgn ? true : fState.inputRgn->Contains(p);}
	void GetOffset(int32_t &x, int32_t &y) const {x = fState.dx; y = fState.dy;}
	BSize Size() const;
	HaikuXdgSurface *XdgSurface() {return fXdgSurface;}
	HaikuSubsurface *Subsurface() {return fSubsurface;}
	HaikuServerDecoration *ServerDecoration() {return fServerDecoration;}
	HaikuSubsurface::SurfaceList &SurfaceList() {return fSurfaceList;}
	void FollowRoot();
	void AttachWindow(BWindow *window);
	void AttachView(BView *view);
	void AttachViewsToEarlierSubsurfaces();
	void Detach();
	void Invalidate();
	void InvalidateNow();
	bool VSyncActive() const {return fVSyncActive;}
	void NoteDrawn() {fLastDrawTime = system_time();}
	// a window that shows nothing (hidden, minimized) is never drawn: the pulse then answers for it, or its client would wait for ever
	bool VSyncIdle() const {return system_time() - fLastDrawTime > 50000;}
	void CallFrameCallbacks();
#ifdef __VOS__
	void AddFeedback(struct wl_resource *feedback) {wl_list_insert(fFeedbacks.prev, wl_resource_get_link(feedback));}
#endif

	void SetHook(Hook *hook);

	void SetViewportSrc(float x, float y, float width, float height);
	void SetViewportDst(int32_t width, int32_t height);

	void HandleAttach(struct wl_resource *buffer_resource, int32_t dx, int32_t dy) override;
	void HandleDamage(int32_t x, int32_t y, int32_t width, int32_t height) override;
	void HandleFrame(uint32_t callback) override;
	void HandleSetOpaqueRegion(struct wl_resource *region_resource) override;
	void HandleSetInputRegion(struct wl_resource *region_resource) override;
	void HandleCommit() override;
	void HandleSetBufferTransform(int32_t transform) override;
	void HandleSetBufferScale(int32_t scale) override;
	void HandleDamageBuffer(int32_t x, int32_t y, int32_t width, int32_t height) override;
	void HandleOffset(int32_t x, int32_t y) override;
};
