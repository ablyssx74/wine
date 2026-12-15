#include <stdlib.h>
#include <stdio.h>
#include "HaikuXdgToplevel.h"
#include "HaikuPointerExtras.h"
#include "HaikuXdgShell.h"
#include "HaikuXdgSurface.h"
#include "HaikuCompositor.h"
#include "HaikuSeat.h"
#include "HaikuServerDecoration.h"
#include "HaikuPopupWatch.h"
#include "WaylandEnv.h"
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <xdg-shell-protocol.h>

#include "AppKitPtrs.h"

#include <Window.h>
#include <Screen.h>
#include <Deskbar.h>
#include <Messenger.h>

#include <cmath>
#include <algorithm>

static void Assert(bool cond) {if (!cond) abort();}


class WaylandWindow: public BWindow {
private:
	friend class HaikuXdgToplevel;
	HaikuXdgToplevel *fToplevel;

	void UpdateRefreshRate();

public:
	WaylandWindow(HaikuXdgToplevel *toplevel, BRect frame, const char* title, window_look look, window_feel feel, uint32 flags, uint32 workspace = B_CURRENT_WORKSPACE);
	virtual ~WaylandWindow() = default;

	HaikuXdgToplevel *Toplevel() {return fToplevel;}

	bool QuitRequested() final;
	void WindowActivated(bool isActive) final;
	void Minimize(bool minimize) override;
	void WorkspacesChanged(uint32 oldWorkspace, uint32 newWorkspace) final;
	void FrameResized(float newWidth, float newHeight) final;
	void FrameMoved(BPoint newPosition) final;
	void DispatchMessage(BMessage *msg, BHandler *target) final;
};

WaylandWindow::WaylandWindow(HaikuXdgToplevel *toplevel, BRect frame, const char* title, window_look look, window_feel feel, uint32 flags, uint32 workspace):
	BWindow(frame, title, look, feel, flags, workspace),
	fToplevel(toplevel)
{
}

bool WaylandWindow::QuitRequested()
{
	WaylandEnv vlEnv(this);
	if (fToplevel == NULL)
		return true;
	fToplevel->SendClose();
	return false;
}

void WaylandWindow::WindowActivated(bool isActive)
{
	WaylandEnv vlEnv(this);
	// (the toplevel is gone, and the window only waits for its quit message: a resize or an activation in between used to crash
	// the compositor, seen in Ardour when a dialog was closed)
	HaikuPointerWindowActivated(isActive);
	if (fToplevel == NULL) {
		if (isActive)
			UpdateRefreshRate();
		return;
	}
	if (isActive != fToplevel->fState.activated) {
		fToplevel->fState.activated = !fToplevel->fState.activated;
		// A configure for a minimized window tells the client that the compositor restored it (Wine then runs its restore
		// sequence), and a window that is being minimized is deactivated first: leave it to Minimize(false).
		if (!IsMinimized()) {
			fToplevel->DoSendConfigure();
			fToplevel->XdgSurface()->SendConfigure(fToplevel->XdgSurface()->NextSerial());
		}
	}

	if (isActive)
		UpdateRefreshRate();
}

void WaylandWindow::Minimize(bool minimize)
{
	// (the toplevel is gone and the window is quitting: BWindow::Quit() hides it, which can end up here with the window locked
	// several times, and WaylandEnv aborts then. Seen when a program hid a window that had windows of its own around it, the
	// resize strips of Telegram. There is nobody to tell anyway.)
	if (fToplevel == NULL) {
		BWindow::Minimize(minimize);
		return;
	}
	WaylandEnv vlEnv(this);
	bool wasMinimized = IsMinimized();

	BWindow::Minimize(minimize);

	// The compositor restored the window (the user chose it in the Deskbar): tell the client with a configure, which is how a
	// Wayland client learns that it is no longer minimized.
	if (!minimize && wasMinimized && fToplevel != NULL) {
		fToplevel->DoSendConfigure();
		fToplevel->XdgSurface()->SendConfigure(fToplevel->XdgSurface()->NextSerial());
	}
}

void WaylandWindow::WorkspacesChanged(uint32 oldWorkspace, uint32 newWorkspace)
{
	UpdateRefreshRate();
}

void WaylandWindow::FrameMoved(BPoint newPosition)
{
	WaylandEnv vlEnv(this);

	if (fToplevel == NULL)	// (see WindowActivated)
		return;
	fToplevel->XdgSurface()->Surface()->FollowRoot();
}

void WaylandWindow::FrameResized(float newWidth, float newHeight)
{
	WaylandEnv vlEnv(this);

	if (fToplevel == NULL)	// (see WindowActivated)
		return;

	if (fToplevel->fSizeChanged) {
		fToplevel->fSizeChanged = false;
		return;
	}

	if(!fToplevel->XdgSurface()->HasServerDecoration())
		return;

	if ((int32_t)newWidth + 1 == fToplevel->fWidth && (int32_t)newHeight + 1 == fToplevel->fHeight)
		return;

	fToplevel->fWidth = (int32_t)newWidth + 1;
	fToplevel->fHeight = (int32_t)newHeight + 1;

	fToplevel->fResizeSerial = fToplevel->XdgSurface()->NextSerial();

	fToplevel->DoSendConfigure();
	fToplevel->XdgSurface()->SendConfigure(fToplevel->fResizeSerial);
}

void WaylandWindow::DispatchMessage(BMessage *msg, BHandler *target)
{
	switch (msg->what) {
	case B_KEY_UP:
	case B_UNMAPPED_KEY_UP:
	case B_KEY_DOWN:
	case B_UNMAPPED_KEY_DOWN:
		{
			int32 key;
			uint32 modifiers;
			if (msg->FindInt32("key", &key) == B_OK) {
				msg->FindInt32("modifiers", (int32*)&modifiers);
				if (key == 0x0e) { // Print Screen
					BWindow::DispatchMessage(msg, target);
					return;
				}
				if (modifiers & B_CONTROL_KEY) {
					switch (key) {
						case 0x26: // Command + Tab
							BWindow::DispatchMessage(msg, target);
							return;
					}
				}
			}
			target->MessageReceived(msg);
			return;
		}
	}
	BWindow::DispatchMessage(msg, target);
}

void WaylandWindow::UpdateRefreshRate()
{
	float rate = 60.0;

	BScreen scr(B_MAIN_SCREEN_ID);
	display_mode mode;
	if (scr.GetMode(&mode) == B_OK)	{
		float screenrate = rint(10 * float(mode.timing.pixel_clock * 1000)
						/ float(mode.timing.h_total * mode.timing.v_total)) / 10.0;
		if (!std::isnan(screenrate))
			rate = std::clamp(screenrate, 25.0f, 144.0f);
	}

	SetPulseRate(1000000 / rate);
}


//#pragma mark - HaikuXdgToplevel


// Debug aid: WINE_HAIKU_WIN_TRACE=1 prints the window state requests and the configures sent back.
static bool WinTrace()
{
	static int on = -1;
	if (on < 0) on = getenv("WINE_HAIKU_WIN_TRACE") != NULL;
	return on;
}
#define WTRACE(...) do { if (WinTrace()) { fprintf(stderr, "wintrace: " __VA_ARGS__); fputc('\n', stderr); } } while (0)

void HaikuXdgToplevel::DoSendConfigure()
{
	uint32_t stateArray[3];
	struct wl_array state {
		.size = 0,
		.alloc = sizeof(stateArray),
		.data = &stateArray[0]
	};
	uint32_t *p = (uint32_t*)state.data;

	if (fState.maximized ) {*p++ = XdgToplevel::stateMaximized;}
	if (fState.fullscreen) {*p++ = XdgToplevel::stateFullscreen;}
	if (fState.activated ) {*p++ = XdgToplevel::stateActivated;}

	state.size = (uint8_t*)p - (uint8_t*)state.data;
	WTRACE("configure %dx%d max=%d full=%d act=%d", (int)fWidth, (int)fHeight, (int)fState.maximized, (int)fState.fullscreen, (int)fState.activated);
	SendConfigure(fWidth, fHeight, &state);
}

// The interactive resize is over (the button was let go): a configure without the "resizing" state, at the size it ended on. Wine
// is in its size/move loop (WM_ENTERSIZEMOVE) from the first configure that says "resizing" and leaves it (WM_EXITSIZEMOVE) with the
// first that does not; without this one it stayed in it, and a GTK program (Ardour's Add Existing Media dialog) that pauses its drawing
// while the loop is on kept being asked to paint and never did: a busy loop of WM_PAINT, the program frozen.
void HaikuXdgToplevel::EndInteractiveResize(int32_t width, int32_t height)
{
	fWidth = width;
	fHeight = height;
	XdgSurface()->ClearConfigurePending();
	DoSendConfigure();
	XdgSurface()->SendConfigure(XdgSurface()->NextSerial());
}

void HaikuXdgToplevel::HandleSetParent(struct wl_resource *_parent)
{
	// TODO: update root window when parent window is closed
	HaikuXdgToplevel *parent = HaikuXdgToplevel::FromResource(_parent);
	if (parent == NULL) {
		if (XdgSurface()->fRoot != XdgSurface()) {
			fWindow->RemoveFromSubset(XdgSurface()->fRoot->Window());
			fWindow->SetFeel(B_NORMAL_WINDOW_FEEL);
			XdgSurface()->fRoot = XdgSurface();
		}
	} else {
		XdgSurface()->fRoot = parent->XdgSurface()->fRoot;
		fWindow->SetFeel(B_FLOATING_SUBSET_WINDOW_FEEL);
		fWindow->AddToSubset(parent->XdgSurface()->fRoot->Window());
	}
}

void HaikuXdgToplevel::HandleSetTitle(const char *title)
{
	fWindow->SetTitle(title);
}

void HaikuXdgToplevel::HandleSetAppId(const char *app_id)
{
	int x, y;
	if (app_id == NULL || sscanf(app_id, "wine-popup@%d,%d", &x, &y) != 2)
		return;
	fPoint.Set(x, y);
	if (!fAtPoint) {
		fAtPoint = true;
		// a menu: above the other windows (the dock and the Deskbar too), no frame, and the focus stays where it is
		fWindow->SetLook(B_NO_BORDER_WINDOW_LOOK);
		fWindow->SetFeel(B_FLOATING_ALL_WINDOW_FEEL);
		fWindow->SetFlags(fWindow->Flags() | B_AVOID_FOCUS | B_NOT_RESIZABLE | B_NOT_ZOOMABLE);
		if (fWindow->Lock()) {
			HaikuWatchPopup(fWindow, XdgSurface()->Surface());
			fWindow->Unlock();
		}
	}
	if (!fWindow->IsHidden())
		MoveToPoint();
}

// Moves the window to the point Wine asked for, kept inside the screen.
void HaikuXdgToplevel::MoveToPoint()
{
	BRect screen = BScreen(fWindow).Frame();
	BPoint where = fPoint;
	where.x = std::max(screen.left, std::min(where.x, screen.right - fWindow->Frame().Width()));
	where.y = std::max(screen.top, std::min(where.y, screen.bottom - fWindow->Frame().Height()));
	fWindow->MoveTo(where);
}

void HaikuXdgToplevel::HandleShowWindowMenu(struct wl_resource *seat, uint32_t serial, int32_t x, int32_t y)
{
}

void HaikuXdgToplevel::HandleMove(struct wl_resource *_seat, uint32_t serial)
{
	HaikuSeat *seat = HaikuSeat::FromResource(_seat);
	seat->GetGlobal()->DoTrack(HaikuSeatGlobal::trackMove, {}, XdgSurface()->Surface());
}

void HaikuXdgToplevel::HandleResize(struct wl_resource *_seat, uint32_t serial, uint32_t edges)
{
	HaikuSeat *seat = HaikuSeat::FromResource(_seat);
	seat->GetGlobal()->DoTrack(HaikuSeatGlobal::trackResize, {.resizeEdge = (XdgToplevel::ResizeEdge)edges},
		XdgSurface()->Surface());
}

void HaikuXdgToplevel::HandleSetMaxSize(int32_t width, int32_t height)
{
	fSizeLimitsDirty = true;
	fMaxWidth = width;
	fMaxHeight = height;
}

void HaikuXdgToplevel::HandleSetMinSize(int32_t width, int32_t height)
{
	fSizeLimitsDirty = true;
	fMinWidth = width;
	fMinHeight = height;
}

// A frame worth going back to when a window leaves the maximized or fullscreen state. The frame of a window that was created
// full-screen (Steam starts maximized, from its saved settings) is the 1x1 frame of the new BWindow, and going back to that
// made a 2x2 window that Wine put back to full screen at once, forever (about 60 times a second).
static bool UsableFrame(const BRect &frame, const BRect &screen)
{
	// (a frame as large as the screen is not one to go back to: the client would take it for a full-screen window again)
	return frame.IsValid() && frame.Width() >= 63 && frame.Height() >= 63 &&
		(frame.Width() < screen.Width() - 8 || frame.Height() < screen.Height() - 8);
}

// The part of the screen a maximized window gets: all of it but the Deskbar (while it is there to be seen: not hidden) and
// what hDesktop keeps for its dock, taskbar or shelf, which it is asked for. A window cannot be made smaller afterwards: the
// client puts the size of the maximized state back.
BRect HaikuXdgToplevel::MaximizedFrame()
{
	const BRect screen = BScreen(fWindow).Frame();
	BRect area = screen;

	BDeskbar deskbar;
	if (deskbar.IsRunning() && !deskbar.IsAutoHide()) {
		const BRect bar = deskbar.Frame();
		if (bar.IsValid() && bar.Intersects(screen)) {
			bool expanded = false;
			switch (deskbar.Location(&expanded)) {
				case B_DESKBAR_TOP:
					area.top = bar.bottom + 2;
					break;
				case B_DESKBAR_BOTTOM:
				case B_DESKBAR_LEFT_BOTTOM:
				case B_DESKBAR_RIGHT_BOTTOM:
					area.bottom = bar.top - 2;
					break;
				// in a corner: the whole side while it lists the programs, else only its own height at the top
				case B_DESKBAR_LEFT_TOP:
					if (expanded)
						area.left = bar.right + 2;
					else
						area.top = bar.bottom + 2;
					break;
				default:
					if (expanded)
						area.right = bar.left - 2;
					else
						area.top = bar.bottom + 2;
					break;
			}
		}
	}

	BMessenger dock("application/x-vnd.hdesktop");
	if (dock.IsValid()) {
		BMessage ask('hdwa'), answer;
		BRect free;
		if (dock.SendMessage(&ask, &answer, 200000, 200000) == B_OK && answer.FindRect("area", &free) == B_OK)
			area = area & free;
	}

	// (nothing sensible left: the whole screen, as before)
	if (!area.IsValid() || area.Width() < screen.Width() / 2 || area.Height() < screen.Height() / 2)
		area = screen;

	// room for the window's title tab and border, when the system draws them
	const BRect decorator = fWindow->DecoratorFrame(), frame = fWindow->Frame();
	if (decorator.IsValid()) {
		area.left += std::max(0.0f, frame.left - decorator.left);
		area.top += std::max(0.0f, frame.top - decorator.top);
		area.right -= std::max(0.0f, decorator.right - frame.right);
		area.bottom -= std::max(0.0f, decorator.bottom - frame.bottom);
	}
	return area;
}

// Gives a maximized window its place and size (the configure that tells the client is the caller's to send).
void HaikuXdgToplevel::ApplyMaximizedFrame()
{
	fMaxFrame = MaximizedFrame();
	fWindow->MoveTo(fMaxFrame.LeftTop());
	fWindow->ResizeTo(fMaxFrame.Width(), fMaxFrame.Height());
	fWidth = (int32_t)fMaxFrame.Width() + 1;
	fHeight = (int32_t)fMaxFrame.Height() + 1;
}

void HaikuXdgToplevel::HandleSetMaximized()
{
	WTRACE("request set_maximized (max=%d full=%d)", (int)fState.maximized, (int)fState.fullscreen);
	if (fState.maximized) return;
	fState.maximized = true;
	fSizeChanged = true;
	if (!fState.fullscreen && UsableFrame(fWindow->Frame(), BScreen(fWindow).Frame())) fSavedPos = fWindow->Frame();	// (not the frame a fullscreen window took over)
	if (fState.fullscreen) {
		// (it stays as large as the fullscreen state wants)
	} else
		ApplyMaximizedFrame();
	DoSendConfigure();
	XdgSurface()->SendConfigure(XdgSurface()->NextSerial());
}

void HaikuXdgToplevel::HandleUnsetMaximized()
{
	WTRACE("request unset_maximized (max=%d full=%d)", (int)fState.maximized, (int)fState.fullscreen);
	if (!fState.maximized) return;
	fState.maximized = false;
	if (fState.fullscreen) return;	// the window stays as large as the fullscreen state wants
	fSizeChanged = true;
	if (UsableFrame(fSavedPos, BScreen(fWindow).Frame())) {
		fWindow->MoveTo(fSavedPos.LeftTop());
		fWindow->ResizeTo(fSavedPos.Width(), fSavedPos.Height());
		fWidth = (int32_t)fSavedPos.Width() + 1;
		fHeight = (int32_t)fSavedPos.Height() + 1;
	} else {
		// the window was maximized before it was ever shown: no size to go back to, the client chooses its own
		fWidth = 0;
		fHeight = 0;
	}
	DoSendConfigure();
	XdgSurface()->SendConfigure(XdgSurface()->NextSerial());
}

void HaikuXdgToplevel::HandleSetFullscreen(struct wl_resource *output)
{
	WTRACE("request set_fullscreen (max=%d full=%d)", (int)fState.maximized, (int)fState.fullscreen);
	if (fState.fullscreen) return;
	fState.fullscreen = true;
	fSizeChanged = true;
	// (a maximized window keeps the frame it had before: the frame it has now is the screen)
	if (!fState.maximized && UsableFrame(fWindow->Frame(), BScreen(fWindow).Frame())) fSavedPos = fWindow->Frame();
	BRect screenFrame = BScreen(fWindow).Frame();
	fWindow->MoveTo(screenFrame.LeftTop());
	fWindow->ResizeTo(screenFrame.Width(), screenFrame.Height());
	fWidth = (int32_t)screenFrame.Width() + 1;
	fHeight = (int32_t)screenFrame.Height() + 1;
	DoSendConfigure();
	XdgSurface()->SendConfigure(XdgSurface()->NextSerial());
}

void HaikuXdgToplevel::HandleUnsetFullscreen()
{
	WTRACE("request unset_fullscreen (max=%d full=%d)", (int)fState.maximized, (int)fState.fullscreen);
	if (!fState.fullscreen) return;
	fState.fullscreen = false;
	fSizeChanged = true;
	if (fState.maximized) {
		ApplyMaximizedFrame();
	} else if (UsableFrame(fSavedPos, BScreen(fWindow).Frame())) {
		fWindow->MoveTo(fSavedPos.LeftTop());
		fWindow->ResizeTo(fSavedPos.Width(), fSavedPos.Height());
		fWidth = (int32_t)fSavedPos.Width() + 1;
		fHeight = (int32_t)fSavedPos.Height() + 1;
	} else {
		fWidth = 0;		// no frame to go back to: the client chooses its own size
		fHeight = 0;
	}
	DoSendConfigure();
	XdgSurface()->SendConfigure(XdgSurface()->NextSerial());
}

void HaikuXdgToplevel::HandleSetMinimized()
{
	// BWindow::Minimize() has to run in the window's own thread (called from here it never returned and froze the compositor
	// thread): ask the window to do it, the way the system does when the user minimizes it.
	BMessage msg(B_MINIMIZE);
	msg.AddBool("minimize", true);
	fWindow->PostMessage(&msg);
}


HaikuXdgToplevel *HaikuXdgToplevel::Create(HaikuXdgSurface *xdgSurface, uint32_t id)
{
	HaikuXdgToplevel *xdgToplevel = new(std::nothrow) HaikuXdgToplevel();
	if (!xdgToplevel) {
		wl_client_post_no_memory(xdgSurface->Client());
		return NULL;
	}
	if (!xdgToplevel->Init(xdgSurface->Client(), xdgSurface->Version(), id)) {
		return NULL;
	}

	xdgToplevel->fXdgSurface = xdgSurface;
	xdgToplevel->fWindow = new WaylandWindow(xdgToplevel, BRect(), "", B_NO_BORDER_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL, 0);
	xdgSurface->fSurface->AttachWindow(xdgToplevel->fWindow);

	return xdgToplevel;
}

HaikuXdgToplevel::~HaikuXdgToplevel()
{
	if (fAtPoint)
		HaikuForgetPopup(fWindow);
	fXdgSurface->Surface()->Detach();

	if (fWindow != NULL) {
		fWindow->fToplevel = NULL;
		fWindow->PostMessage(B_QUIT_REQUESTED);
		//fWindow->Lock();
		//fWindow->Quit();
		fWindow = NULL;
	}
}
