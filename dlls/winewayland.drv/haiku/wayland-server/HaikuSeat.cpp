#include "HaikuSeat.h"
#include "HaikuPointerExtras.h"
#include "HaikuCompositor.h"
#include "HaikuXdgSurface.h"
#include "HaikuXdgToplevel.h"
#include "HaikuDataDeviceManager.h"
#include "HaikuTransparentWindow.h"
#include "WaylandKeycodes.h"
#include "XkbKeymap.h"
#include <SupportDefs.h>
#include <AppMisc.h>
#include <AppServerLink.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <InterfaceDefs.h>
#include <Application.h>
#include <Window.h>
#include <MessageQueue.h>
#include <View.h>
#include <Cursor.h>
#include <Autolock.h>
#include "AppKitPtrs.h"

#include <stdio.h>
#include <algorithm>

// The buttons the seat has seen pressed in a window of the program, and how many pointer locks and confinements exist, kept where a
// window's thread can read them without the server lock (see HaikuSeatIsFrameDrag).
volatile int32 gHaikuMouseButtons = 0;
extern volatile int32 gHaikuConstraints;

extern const struct wl_interface wl_seat_interface;


enum {
	SEAT_VERSION = 8,
};

static HaikuSeatGlobal *sHaikuSeat = NULL;

uint32_t FromHaikuKeyCode(uint32 haikuKey)
{
	uint32_t wlKey;
	switch (haikuKey) {
		case 0x01: wlKey = KEY_ESC; break;
		case 0x02: wlKey = KEY_F1; break;
		case 0x03: wlKey = KEY_F2; break;
		case 0x04: wlKey = KEY_F3; break;
		case 0x05: wlKey = KEY_F4; break;
		case 0x06: wlKey = KEY_F5; break;
		case 0x07: wlKey = KEY_F6; break;
		case 0x08: wlKey = KEY_F7; break;
		case 0x09: wlKey = KEY_F8; break;
		case 0x0a: wlKey = KEY_F9; break;
		case 0x0b: wlKey = KEY_F10; break;
		case 0x0c: wlKey = KEY_F11; break;
		case 0x0d: wlKey = KEY_F12; break;
		case 0x0e: wlKey = KEY_SYSRQ; break;
		case 0x0f: wlKey = KEY_SCROLLLOCK; break;
		case 0x10: wlKey = KEY_PAUSE; break;
		case 0x11: wlKey = KEY_GRAVE; break;
		case 0x12: wlKey = KEY_1; break;
		case 0x13: wlKey = KEY_2; break;
		case 0x14: wlKey = KEY_3; break;
		case 0x15: wlKey = KEY_4; break;
		case 0x16: wlKey = KEY_5; break;
		case 0x17: wlKey = KEY_6; break;
		case 0x18: wlKey = KEY_7; break;
		case 0x19: wlKey = KEY_8; break;
		case 0x1a: wlKey = KEY_9; break;
		case 0x1b: wlKey = KEY_0; break;
		case 0x1c: wlKey = KEY_MINUS; break;
		case 0x1d: wlKey = KEY_EQUAL; break;
		case 0x1e: wlKey = KEY_BACKSPACE; break;
		case 0x1f: wlKey = KEY_INSERT; break;
		case 0x20: wlKey = KEY_HOME; break;
		case 0x21: wlKey = KEY_PAGEUP; break;
		case 0x22: wlKey = KEY_NUMLOCK; break;
		case 0x23: wlKey = KEY_KPSLASH; break;
		case 0x24: wlKey = KEY_KPASTERISK; break;
		case 0x25: wlKey = KEY_KPMINUS; break;
		case 0x26: wlKey = KEY_TAB; break;
		case 0x27: wlKey = KEY_Q; break;
		case 0x28: wlKey = KEY_W; break;
		case 0x29: wlKey = KEY_E; break;
		case 0x2a: wlKey = KEY_R; break;
		case 0x2b: wlKey = KEY_T; break;
		case 0x2c: wlKey = KEY_Y; break;
		case 0x2d: wlKey = KEY_U; break;
		case 0x2e: wlKey = KEY_I; break;
		case 0x2f: wlKey = KEY_O; break;
		case 0x30: wlKey = KEY_P; break;
		case 0x31: wlKey = KEY_LEFTBRACE; break;
		case 0x32: wlKey = KEY_RIGHTBRACE; break;
		case 0x33: wlKey = KEY_BACKSLASH; break;
		case 0x34: wlKey = KEY_DELETE; break;
		case 0x35: wlKey = KEY_END; break;
		case 0x36: wlKey = KEY_PAGEDOWN; break;
		case 0x37: wlKey = KEY_KP7; break;
		case 0x38: wlKey = KEY_KP8; break;
		case 0x39: wlKey = KEY_KP9; break;
		case 0x3a: wlKey = KEY_KPPLUS; break;
		case 0x3b: wlKey = KEY_CAPSLOCK; break;
		case 0x3c: wlKey = KEY_A; break;
		case 0x3d: wlKey = KEY_S; break;
		case 0x3e: wlKey = KEY_D; break;
		case 0x3f: wlKey = KEY_F; break;
		case 0x40: wlKey = KEY_G; break;
		case 0x41: wlKey = KEY_H; break;
		case 0x42: wlKey = KEY_J; break;
		case 0x43: wlKey = KEY_K; break;
		case 0x44: wlKey = KEY_L; break;
		case 0x45: wlKey = KEY_SEMICOLON; break;
		case 0x46: wlKey = KEY_APOSTROPHE; break;
		case 0x47: wlKey = KEY_ENTER; break;
		case 0x48: wlKey = KEY_KP4; break;
		case 0x49: wlKey = KEY_KP5; break;
		case 0x4a: wlKey = KEY_KP6; break;
		case 0x4b: wlKey = KEY_LEFTSHIFT; break;
		case 0x4c: wlKey = KEY_Z; break;
		case 0x4d: wlKey = KEY_X; break;
		case 0x4e: wlKey = KEY_C; break;
		case 0x4f: wlKey = KEY_V; break;
		case 0x50: wlKey = KEY_B; break;
		case 0x51: wlKey = KEY_N; break;
		case 0x52: wlKey = KEY_M; break;
		case 0x53: wlKey = KEY_COMMA; break;
		case 0x54: wlKey = KEY_DOT; break;
		case 0x55: wlKey = KEY_SLASH; break;
		case 0x56: wlKey = KEY_RIGHTSHIFT; break;
		case 0x57: wlKey = KEY_UP; break;
		case 0x58: wlKey = KEY_KP1; break;
		case 0x59: wlKey = KEY_KP2; break;
		case 0x5a: wlKey = KEY_KP3; break;
		case 0x5b: wlKey = KEY_KPENTER; break;
		case 0x5c: wlKey = KEY_LEFTCTRL; break;
		case 0x5d: wlKey = KEY_LEFTALT; break;
		case 0x5e: wlKey = KEY_SPACE; break;
		case 0x5f: wlKey = KEY_RIGHTALT; break;
		case 0x60: wlKey = KEY_RIGHTCTRL; break;
		case 0x61: wlKey = KEY_LEFT; break;
		case 0x62: wlKey = KEY_DOWN; break;
		case 0x63: wlKey = KEY_RIGHT; break;
		case 0x64: wlKey = KEY_KP0; break;
		case 0x65: wlKey = KEY_KPDOT; break;
		case 0x66: wlKey = KEY_LEFTMETA; break;
		case 0x67: wlKey = KEY_RIGHTMETA; break;
		case 0x68: wlKey = KEY_COMPOSE; break;
		case 0x69: wlKey = KEY_102ND; break;
		case 0x6a: wlKey = KEY_YEN; break;
		case 0x6b: wlKey = KEY_RO; break;

		default:
			//fprintf(stderr, "[!] unknown key: %#x\n", haikuKey);
			wlKey = 0;
	}
	return wlKey;
}

static uint32_t FromHaikuMouseBtnCode(uint32 haikuBtn)
{
	uint32_t wlBtn;
	switch (haikuBtn) {
		case 0: wlBtn = BTN_LEFT; break;
		case 1: wlBtn = BTN_RIGHT; break;
		case 2: wlBtn = BTN_MIDDLE; break;
		case 3: wlBtn = BTN_FORWARD; break;
		case 4: wlBtn = BTN_BACK; break;
		default: wlBtn = 0;
	}
	return wlBtn;
}

static uint32_t FromHaikuModifiers(uint32 haikuModifiers)
{
	uint32_t wlModifiers = 0;
	if (B_SHIFT_KEY   & haikuModifiers) wlModifiers |= (1 << 0);
	if (B_CAPS_LOCK   & haikuModifiers) wlModifiers |= (1 << 1);
	if (B_COMMAND_KEY & haikuModifiers) wlModifiers |= (1 << 2);
	if (B_CONTROL_KEY & haikuModifiers) wlModifiers |= (1 << 3) | (1 << 18);
	if (B_NUM_LOCK    & haikuModifiers) wlModifiers |= (1 << 4);
	if (B_OPTION_KEY  & haikuModifiers) wlModifiers |= (1 << 7);
	return wlModifiers;
}

static bool IsModifierKey(uint32 haikuKey)
{
	switch (FromHaikuKeyCode(haikuKey)) {
		case KEY_SCROLLLOCK:
		case KEY_NUMLOCK:
		case KEY_CAPSLOCK:
		case KEY_LEFTSHIFT:
		case KEY_RIGHTSHIFT:
		case KEY_LEFTCTRL:
		case KEY_RIGHTCTRL:
		case KEY_LEFTALT:
		case KEY_RIGHTALT:
		case KEY_LEFTMETA:
		case KEY_RIGHTMETA:
		case KEY_COMPOSE:
			return true;
		default:
			break;
	}
	return false;
}

static BCursor *sClientCursor = NULL;	// the cursor the program set last, to go back to after one of ours
static bool sEdgeCursor = false;		// the pointer shows a resize cursor of ours

// Without a compositor, the see-through strips that a program with its own frame is resized by are not shown (see
// HaikuSurface::NeedsOwnWindow()): the window is resized by a press just inside its edge. The edge at `where` (in
// `surface`'s coordinates) of such a window, and the window's surface; resizeEdgeNone elsewhere.
static uint32_t FrameEdgeAt(HaikuSurface *surface, BPoint where, HaikuSurface *&window)
{
	const int32 kEdge = 5, kCorner = 14;
	window = surface;
	if (HaiwayTransparentWindowFlag() != 0 || surface == NULL) return 0;
	if (surface->Subsurface() != NULL) {
		int32_t x = 0, y = 0;
		surface->Subsurface()->GetOffset(x, y);
		where += BPoint(x, y);
		window = surface->Subsurface()->Root();
	}
	if (window == NULL || window->XdgSurface() == NULL || window->XdgSurface()->Toplevel() == NULL
		|| !window->XdgSurface()->Toplevel()->Resizable() || !window->HasFrameStrips()) {
		return 0;
	}
	const BSize size = window->Size();
	const float x = where.x, y = where.y, w = size.width, h = size.height;
	if (x < 0 || y < 0 || x > w || y > h) return 0;
	bool top = y < kEdge, bottom = y > h - kEdge, left = x < kEdge, right = x > w - kEdge;
	if (top || bottom) {
		left = x < kCorner;
		right = x > w - kCorner;
	} else if (left || right) {
		top = y < kCorner;
		bottom = y > h - kCorner;
	}
	// (the bits of xdg_toplevel's resize_edge)
	return (top ? 1 : 0) | (bottom ? 2 : 0) | (left ? 4 : 0) | (right ? 8 : 0);
}

static void ShowEdgeCursor(uint32_t edge)
{
	if (edge == 0) {
		if (sEdgeCursor) {
			sEdgeCursor = false;
			be_app->SetCursor(sClientCursor != NULL ? sClientCursor : B_CURSOR_SYSTEM_DEFAULT, true);
		}
		return;
	}
	BCursorID id = B_CURSOR_ID_RESIZE_NORTH;
	switch (edge) {
		case 2: id = B_CURSOR_ID_RESIZE_SOUTH; break;
		case 4: id = B_CURSOR_ID_RESIZE_WEST; break;
		case 8: id = B_CURSOR_ID_RESIZE_EAST; break;
		case 5: id = B_CURSOR_ID_RESIZE_NORTH_WEST; break;
		case 9: id = B_CURSOR_ID_RESIZE_NORTH_EAST; break;
		case 6: id = B_CURSOR_ID_RESIZE_SOUTH_WEST; break;
		case 10: id = B_CURSOR_ID_RESIZE_SOUTH_EAST; break;
	}
	sEdgeCursor = true;
	BCursor cursor(id);
	be_app->SetCursor(&cursor, true);
}

class SurfaceCursorHook: public HaikuSurface::Hook {
private:
	BCursor *fCursor = NULL;

public:
	BPoint fHotspot;
	virtual ~SurfaceCursorHook() { if (sClientCursor == fCursor) sClientCursor = NULL; delete fCursor; }
	void HandleCommit() final;
};

void SurfaceCursorHook::HandleCommit()
{
	if (sClientCursor == fCursor) sClientCursor = NULL;
	delete fCursor;
	fCursor = NULL;
	BBitmap *bitmap = Base()->Bitmap();
	if (bitmap != NULL) {
		fCursor = new(std::nothrow) BCursor(bitmap, fHotspot);
		if (fCursor != NULL) {
			sClientCursor = fCursor;
			if (!sEdgeCursor) AppKitPtrs::LockedPtr(be_app)->SetCursor(fCursor);
		}
	} else {
		// a cursor surface without a picture is how a client hides the cursor
		BCursor noCursor(B_CURSOR_ID_NO_CURSOR);
		be_app->SetCursor(&noCursor, true);
	}
}


//#pragma mark - HaikuPointer

HaikuPointer::~HaikuPointer()
{
	fGlobal->fPointerIfaces.Remove(this);
}

void HaikuPointer::HandleSetCursor(uint32_t serial, struct wl_resource *_surface, int32_t hotspot_x, int32_t hotspot_y)
{
	HaikuSurface *surface = HaikuSurface::FromResource(_surface);
	if (surface != NULL) {
		SurfaceCursorHook *hook = new SurfaceCursorHook();
		hook->fHotspot = BPoint(hotspot_x, hotspot_y);
		surface->SetHook(hook);
		hook->HandleCommit();
	} else {
		// no surface: the client wants the cursor hidden
		BCursor noCursor(B_CURSOR_ID_NO_CURSOR);
		be_app->SetCursor(&noCursor, true);
	}
}

HaikuKeyboard::~HaikuKeyboard()
{
	fGlobal->fKeyboardIfaces.Remove(this);
}


//#pragma mark - HaikuSeat

HaikuSeatGlobal *HaikuSeatGlobal::Create(struct wl_display *display)
{
	ObjectDeleter<HaikuSeatGlobal> global(new(std::nothrow) HaikuSeatGlobal());
	if (!global.IsSet()) return NULL;
	if (!global->Init(display, &wl_seat_interface, SEAT_VERSION)) return NULL;
	sHaikuSeat = global.Get();
	return global.Detach();
}

void HaikuSeatGlobal::Bind(struct wl_client *wl_client, uint32_t version, uint32_t id)
{
	HaikuSeat *seat = new(std::nothrow) HaikuSeat(this);
	if (seat == NULL) {
		wl_client_post_no_memory(wl_client);
		return;
	}
	if (!seat->Init(wl_client, version, id)) {
		return;
	}
	seat->SendCapabilities(WlSeat::capabilityPointer | WlSeat::capabilityKeyboard);
}


uint32_t HaikuSeatGlobal::NextSerial()
{
	return (uint32_t)atomic_add((int32*)&fSerial, 1);
}

void HaikuSeatGlobal::SetPointerFocus(HaikuSurface *surface, const BMessage &msg, TrackId trackId)
{
	if (surface == NULL) trackId = trackNone;
	if (fPointerFocus == surface && fTrack.id == trackId) {
		return;
	}
	HaikuSurface *previousFocus = fPointerFocus;
	if (fPointerFocus != NULL) {
		switch (fTrack.id) {
		case trackClient:
			for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
				if (pointer->Client() != fPointerFocus->Client()) continue;
				pointer->SendLeave(NextSerial(), fPointerFocus->ToResource());
				pointer->SendFrame();
			}
			break;
		case trackDrag:
			if (fDataDevice != NULL) {
				fDataDevice->SendLeave();
			}
			break;
		}
	}
	if (surface == NULL) {
		fTrack.captured = false;
		fTrack.inside = false;
	}
	if (fPointerFocus != surface) {
		if (surface == NULL || msg.FindInt32("buttons", (int32*)&fOldMouseBtns) < B_OK) fOldMouseBtns = 0;
		gHaikuMouseButtons = fOldMouseBtns;
	}
	fPointerFocus = surface;
	fTrack.id = trackId;
	HaikuPointerFocusChanged(previousFocus, fPointerFocus);
	if (fPointerFocus != NULL) {
		BPoint where;
		if (msg.WasDropped()) {
			where = msg.DropPoint();
			AppKitPtrs::LockedPtr(fPointerFocus->View())->ConvertFromScreen(&where);
		} else if (msg.FindPoint("be:view_where", &where) < B_OK) where = B_ORIGIN;
		switch (fTrack.id) {
		case trackClient:
			for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
				if (pointer->Client() != surface->Client()) continue;
				pointer->SendEnter(NextSerial(), surface->ToResource(), wl_fixed_from_double(where.x), wl_fixed_from_double(where.y));
				pointer->SendFrame();
			}
			break;
		case trackDrag: {
			if (fDataDevice != NULL) {
				BMessage data;
				msg.FindMessage("be:drag_message", &data);
				HaikuDataOffer *dataOffer = HaikuDataOffer::Create(fDataDevice, data);
				if (dataOffer != NULL) {
					fDataDevice->SendEnter(NextSerial(), fPointerFocus->ToResource(), wl_fixed_from_double(where.x), wl_fixed_from_double(where.y), dataOffer->ToResource());
				}
			}
			break;
		}
		}
	}
}

void HaikuSeatGlobal::SetPointerFocus(HaikuSurface *surface, bool setFocus, const BMessage &msg, TrackId trackId)
{
	if (setFocus) {
		SetPointerFocus(surface, msg, trackId);
	} else if (fPointerFocus == surface) {
		SetPointerFocus(NULL, msg, trackId);
	}
}

void HaikuSeatGlobal::SetKeyboardFocus(HaikuSurface *surface, bool setFocus)
{
	if (setFocus) {
		if (fKeyboardFocus != surface) {
			if (fKeyboardFocus != NULL) {
				if (fTextInput != NULL) {
					fTextInput->Leave(fKeyboardFocus);
				}
				for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
					if (keyboard->Client() != fKeyboardFocus->Client()) continue;
					keyboard->SendLeave(NextSerial(), fKeyboardFocus->ToResource());
				}
			}
			fKeyboardFocus = surface;
			struct wl_array keys{};
			for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
				if (keyboard->Client() != surface->Client()) continue;
				keyboard->SendEnter(NextSerial(), surface->ToResource(), &keys);
			}
			if (fTextInput != NULL) {
				fTextInput->Enter(surface);
			}
		}
	} else if (fKeyboardFocus == surface) {
		if (fTextInput != NULL) {
			fTextInput->Leave(surface);
		}
		for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
			if (keyboard->Client() != surface->Client()) continue;
			keyboard->SendLeave(NextSerial(), surface->ToResource());
		}
		fKeyboardFocus = NULL;
	}
}

// A click outside a popup of the client (HaikuPopupWatch.cpp): a "leave" with serial 0, which only Wine's driver reads so.
void HaikuSeatGlobal::DismissPopup(HaikuSurface *surface)
{
	for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
		if (keyboard->Client() != surface->Client()) continue;
		keyboard->SendLeave(0, surface->ToResource());
	}
}

// RenkuOS, and V\OS with vos-compositor: app_server can take over the drag of a window that has a title bar of its own, so that it moves like one dragged
// by its tab (wobbly and see-through, where that is set). Where it can't (Haiku, a server without the request), the window
// is moved here, as it is with WINE_HAIKU_SERVER_MOVE=0.
static bool BeginServerMove(BWindow *window)
{
	static const int32 kBeginWindowDrag = 'RSwd';	// AS_BEGIN_WINDOW_DRAG
	const char *setting = getenv("WINE_HAIKU_SERVER_MOVE");
	if ((setting != NULL && strcmp(setting, "0") == 0) || !HaiwayDesktopComposited())
		return false;

	BPrivate::AppServerLink link;
	link.StartMessage(kBeginWindowDrag);
	link.Attach<int32>(_get_object_token_(window));
	int32 status = B_ERROR;
	return link.FlushWithReply(status) == B_OK && status == B_OK;
}

void HaikuSeatGlobal::DoTrack(TrackId id, const TrackInfo &info, HaikuSurface *target)
{
	if (fTrack.id != trackClient || fOldMouseBtns == 0 || fPointerFocus == NULL) return;
	if (target == NULL)
		target = fPointerFocus;
	if (target->View() == NULL || target->XdgSurface() == NULL || target->Client() != fPointerFocus->Client()) return;
	fTrack.target = target;
	SetPointerFocus(fPointerFocus, BMessage(), id);
	fTrack.info = info;
	switch (id) {
		case trackMove: {
			fTrack.moveStartScreen = fTrack.lastScreen;
			fTrack.moveStartWin = fTrack.target->View()->Window()->Frame().LeftTop();
			fTrack.statEvents = fTrack.statSkipped = 0;
			fTrack.statMoveUs = 0;
			fTrack.statStart = system_time();
			fTrack.lastMoveEnd = 0;
			fTrack.lastMoveTo = fTrack.moveStartWin;
			fTrack.serverMove = BeginServerMove(fTrack.target->View()->Window());
			break;
		}
		case trackResize: {
			auto geometry = fTrack.target->XdgSurface()->Geometry();
			fTrack.wndWidth = geometry.width;
			fTrack.wndHeight = geometry.height;
			// the resize works from where the pointer is on the screen, and from the window as it was when it began
			fTrack.moveStartScreen = fTrack.lastScreen;
			fTrack.moveStartWin = fTrack.target->View()->Window()->Frame().LeftTop();
			fTrack.lastMoveTo = fTrack.moveStartWin;
			fTrack.lastResizeW = fTrack.wndWidth;
			fTrack.lastResizeH = fTrack.wndHeight;
			fTrack.target->XdgSurface()->ClearConfigurePending();
			break;
		}
	}
}

bool HaikuSeatGlobal::MessageReceived(HaikuSurface *surface, BMessage *msg)
{
	if (msg->WasDropped()) {
		bool isDrag = msg->HasMessage("be:drag_message") || fTrack.id == trackDrag;
		if (isDrag) {
			if (fDataDevice != NULL) {
				fDataDevice->SendDrop();
				fDataDevice->SetDropPending(true);
			}
			fTrack.captured = false;
			SetPointerFocus(surface, true, *msg, trackClient);
		}
		return true;
	}

	// A locked pointer is held by Vitruvian: the views still report it leaving and entering them (the lock was then given up and taken again
	// all the time, and clicks and movement in between were lost), and its events may come to another view of the program's windows.
	HaikuSurface *held = HaikuPointerHeld();
	if (held != NULL && (msg->what == B_MOUSE_MOVED || msg->what == B_MOUSE_DOWN || msg->what == B_MOUSE_UP
			|| msg->what == B_MOUSE_WHEEL_CHANGED) && held->Client() == surface->Client()) {
		surface = held;
		fTrack.inside = true;
	}

	// A button is down that was not pressed in a window of the program: the window is being moved or resized by its frame (the
	// pointer then trails the window and runs over the page: it got hundreds of motion and enter/leave events a second, repainted for
	// each, and the extra drawing made the move lag more). The program is not told.
	if (msg->what == B_MOUSE_MOVED && surface != held && fOldMouseBtns == 0 && fTrack.id != trackDrag
			&& !msg->HasMessage("be:drag_message")) {
		int32 heldButtons = 0;
		msg->FindInt32("buttons", &heldButtons);
		if (heldButtons != 0)
			return true;
	}

	if (msg->what == B_MOUSE_MOVED && surface != held) {
		int32 transit;
		msg->FindInt32("be:transit", &transit);
		bool isDrag = msg->HasMessage("be:drag_message");

		if (isDrag) {
			if (fTrack.id != trackDrag) {
				fTrack.captured = true;
				SetPointerFocus(surface, true, *msg, trackDrag);
			}
		} else if (!fTrack.captured) {
			switch (transit) {
				case B_ENTERED_VIEW:
				case B_INSIDE_VIEW: {
					BPoint where;
					msg->FindPoint("be:view_where", &where);
					SetPointerFocus(surface, true, *msg, trackClient);
					break;
				}
				case B_EXITED_VIEW:
					// a pointer that is confined to the window is put back inside it: leaving would end the confinement
					if (HaikuPointerConfineExit(surface, *msg)) break;
					SetPointerFocus(surface, false, BMessage());
					break;
			}
		}

		if (fPointerFocus == surface) {
			switch (transit) {
				case B_ENTERED_VIEW:
				case B_INSIDE_VIEW:
					fTrack.inside = true;
					break;
				case B_EXITED_VIEW:
				case B_OUTSIDE_VIEW:
					fTrack.inside = false;
					if (fTrack.id == trackDrag) {
						fTrack.captured = false;
						SetPointerFocus(surface, false, BMessage());
					}
					break;
			}
		}
	}

	switch (msg->what) {
		case B_KEY_DOWN:
		case B_KEY_UP:
		case B_UNMAPPED_KEY_DOWN:
		case B_UNMAPPED_KEY_UP: {
			if (fKeyboardFocus != surface) return false;
			int32 key;
			msg->FindInt32("key", &key);
			if ((msg->what == B_UNMAPPED_KEY_UP || msg->what == B_UNMAPPED_KEY_DOWN) && !IsModifierKey(key)) return false;
			uint32_t state = (msg->what == B_KEY_UP || msg->what == B_UNMAPPED_KEY_UP) ? WlKeyboard::keyStateReleased : WlKeyboard::keyStatePressed;

			uint32_t wlKey = FromHaikuKeyCode(key);
			for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
				if (keyboard->Client() != fKeyboardFocus->Client()) continue;
				keyboard->SendKey(NextSerial(), system_time()/1000, wlKey, state);
			}
			return true;
		}
		case B_MODIFIERS_CHANGED: {
			if (fKeyboardFocus != surface) return false;
			uint32 modifiers;
			if (msg->FindInt32("modifiers", (int32*)&modifiers) < B_OK) modifiers = 0;
			for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
				if (keyboard->Client() != fKeyboardFocus->Client()) continue;
				keyboard->SendModifiers(NextSerial(), FromHaikuModifiers(modifiers), 0, 0, 0);
			}
			return true;
		}
		case B_MOUSE_WHEEL_CHANGED: {
			if (fPointerFocus != surface) return false;
			bigtime_t when;
			float dx, dy;
			if (msg->FindInt64("when", &when) < B_OK) when = system_time();
			if (msg->FindFloat("be:wheel_delta_x", &dx) < B_OK) dx = 0;
			if (msg->FindFloat("be:wheel_delta_y", &dy) < B_OK) dy = 0;
			if (dx != 0) {
				for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
					if (pointer->Client() != fPointerFocus->Client()) continue;
					pointer->SendAxisSource(WlPointer::axisSourceWheel);
					// the size of the step: since version 8 in 120ths of a notch, and the old event must not be sent
					if (wl_resource_get_version(pointer->ToResource()) >= 8)
						pointer->SendAxisValue120(WlPointer::axisHorizontalScroll, (int32_t)(dx*120));
					else
						pointer->SendAxisDiscrete(WlPointer::axisHorizontalScroll, (int32_t)dx);
					pointer->SendAxis(when/1000, WlPointer::axisHorizontalScroll, wl_fixed_from_double(dx*10.0));
				}
			}
			if (dy != 0) {
				for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
					if (pointer->Client() != fPointerFocus->Client()) continue;
					pointer->SendAxisSource(WlPointer::axisSourceWheel);
					// the size of the step: since version 8 in 120ths of a notch, and the old event must not be sent
					if (wl_resource_get_version(pointer->ToResource()) >= 8)
						pointer->SendAxisValue120(WlPointer::axisVerticalScroll, (int32_t)(dy*120));
					else
						pointer->SendAxisDiscrete(WlPointer::axisVerticalScroll, (int32_t)dy);
					pointer->SendAxis(when/1000, WlPointer::axisVerticalScroll, wl_fixed_from_double(dy*10.0));
				}
			}
			for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
				if (pointer->Client() != fPointerFocus->Client()) continue;
				pointer->SendFrame();
			}
			return true;
		}
		case B_MOUSE_DOWN: {
			if (fPointerFocus != surface) return false;
			bigtime_t when;
			BPoint where;
			uint32 btns;
			msg->FindInt64("when", &when);
			msg->FindPoint("be:view_where", &where);
			msg->FindInt32("buttons", (int32*)&btns);
			uint32 oldBtns = fOldMouseBtns;
			if (oldBtns == 0 && btns != 0) {
				fTrack.captured = true;
				fTrack.origin = where;
				AppKitPtrs::LockedPtr(surface->View())->SetMouseEventMask(B_POINTER_EVENTS);
			}
			fOldMouseBtns = btns;
			gHaikuMouseButtons = fOldMouseBtns;
			if (oldBtns == 0 && (btns & B_PRIMARY_MOUSE_BUTTON) != 0 && fTrack.id == trackClient && surface != held) {
				HaikuSurface *window;
				const uint32_t edge = FrameEdgeAt(surface, where, window);
				if (edge != 0) {
					BPoint screenPoint = where;
					AppKitPtrs::LockedPtr(surface->View())->ConvertToScreen(&screenPoint);
					fTrack.lastScreen = screenPoint;
					fTrack.haveScreen = true;
					DoTrack(trackResize, {.resizeEdge = (XdgToplevel::ResizeEdge)edge}, window);
					return true;
				}
			}
			switch (fTrack.id) {
				case trackNone:
				case trackClient: {
					uint32 btnsDown = btns & (~oldBtns);
					for (uint32 i = 0; i < 32; i++) {
						if (((1 << i) & btnsDown) != 0) {
							for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
								if (pointer->Client() != fPointerFocus->Client()) continue;
								pointer->SendButton(NextSerial(), when/1000, FromHaikuMouseBtnCode(i), WlPointer::buttonStatePressed);
							}
						}
					}
					for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
						if (pointer->Client() != fPointerFocus->Client()) continue;
						pointer->SendFrame();
					}
					break;
				}
			}
			return true;
		}
		case B_MOUSE_UP: {
			if (fDataDevice != NULL && fDataDevice->HasDataSource()) {
				if (!fDataDevice->IsDropPending() && fTrack.id != trackDrag) {
					fDataDevice->FinishDrag();
				}
			}

			if (fPointerFocus != surface) return false;

			bigtime_t when;
			uint32 btns;
			msg->FindInt64("when", &when);
			msg->FindInt32("buttons", (int32*)&btns);
			uint32 oldBtns = fOldMouseBtns;
			if (fTrack.id == trackMove && fTrack.haveScreen && !fTrack.serverMove) {
				BPoint target(fTrack.moveStartWin.x + (fTrack.lastScreen.x - fTrack.moveStartScreen.x),
					fTrack.moveStartWin.y + (fTrack.lastScreen.y - fTrack.moveStartScreen.y));
				if (target != fTrack.lastMoveTo) fTrack.target->View()->Window()->MoveTo(target);
			}
			if (fTrack.id == trackMove && getenv("WINE_HAIKU_MOVE_STATS") != NULL) {
				fprintf(stderr, "wayland move: %u events, %u coalesced, %u MoveTo avg %lld us, drag %lld ms\n",
					fTrack.statEvents, fTrack.statSkipped, fTrack.statEvents - fTrack.statSkipped,
					(long long)(fTrack.statMoveUs / std::max<uint32_t>(1, fTrack.statEvents - fTrack.statSkipped)),
					(long long)((system_time() - fTrack.statStart) / 1000));
			}
			if (fTrack.id == trackResize && fTrack.haveScreen) {
				// the interactive resize ends: the client is told with a configure that no longer says "resizing"
				HaikuXdgSurface *xdgSurface = fTrack.target->XdgSurface();
				if (xdgSurface != NULL && xdgSurface->Toplevel() != NULL)
					xdgSurface->Toplevel()->EndInteractiveResize(fTrack.lastResizeW, fTrack.lastResizeH);
			}
			switch (fTrack.id) {
				case trackNone:
				case trackClient: {
					uint32 btnsUp = oldBtns & (~btns);
					for (uint32 i = 0; i < 32; i++) {
						if (((1 << i) & btnsUp) != 0) {
							for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
								if (pointer->Client() != fPointerFocus->Client()) continue;
								pointer->SendButton(NextSerial(), when/1000, FromHaikuMouseBtnCode(i), WlPointer::buttonStateReleased);
							}
						}
					}
					for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
						if (pointer->Client() != fPointerFocus->Client()) continue;
						pointer->SendFrame();
					}
					break;
				}
			}
			if (oldBtns != 0 && btns == 0 && fTrack.id != trackDrag) {
				fTrack.captured = false;
			}
			if (!fTrack.captured) {
				SetPointerFocus(surface, fTrack.inside, *msg);
			}
			fOldMouseBtns = btns;
			gHaikuMouseButtons = fOldMouseBtns;
			return true;
		}
		case B_MOUSE_MOVED: {
			if (fPointerFocus != surface) return false;
			bigtime_t when;
			BPoint where;
			uint32 btns;
			msg->FindInt64("when", &when);
			msg->FindPoint("be:view_where", &where);
			{
				BPoint sw;
				fTrack.haveScreen = msg->FindPoint("screen_where", &sw) == B_OK;
				if (fTrack.haveScreen) fTrack.lastScreen = sw;
			}
			switch (fTrack.id) {
				case trackNone:
				case trackClient: {
					if (fOldMouseBtns == 0 && surface != held) {
						HaikuSurface *window;
						const uint32_t edge = FrameEdgeAt(fPointerFocus, where, window);
						ShowEdgeCursor(edge);
						if (edge != 0) break;
					}
					// relative motion, a lock (nothing is reported as a position) and a confinement
					if (HaikuPointerMotion(fPointerFocus, where, when, *msg)) {
						// relative motion belongs to the pointer's frame too: Wine keeps the movement until the frame comes, and
						// without it the game got it in lumps
						for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
							if (pointer->Client() == fPointerFocus->Client()) pointer->SendFrame();
						}
						break;
					}
					for (HaikuPointer *pointer = fPointerIfaces.First(); pointer != NULL; pointer = fPointerIfaces.GetNext(pointer)) {
						if (pointer->Client() != fPointerFocus->Client()) continue;
						pointer->SendMotion(when / 1000, wl_fixed_from_double(where.x), wl_fixed_from_double(where.y));
						pointer->SendFrame();
					}
					break;
				}
				case trackDrag: {
					if (fDataDevice != NULL)
						fDataDevice->SendMotion(when / 1000, wl_fixed_from_double(where.x), wl_fixed_from_double(where.y));
					break;
				}
				case trackMove: {
					if (fTrack.serverMove)
						break;
					BWindow *window = fTrack.target->View()->Window();
					fTrack.statEvents++;
					if (fTrack.haveScreen) {
						// Newer pointer events already queued: the window only needs to
						// follow the latest one (the position is absolute).
						if (window->MessageQueue()->FindMessage(B_MOUSE_MOVED, 0) != NULL) {
							fTrack.statSkipped++;
							break;
						}
						BPoint target(fTrack.moveStartWin.x + (fTrack.lastScreen.x - fTrack.moveStartScreen.x),
							fTrack.moveStartWin.y + (fTrack.lastScreen.y - fTrack.moveStartScreen.y));
						bigtime_t t0 = system_time();
						// at most about one move per 6 ms (the last position is applied on button release)
						if (target == fTrack.lastMoveTo || t0 - fTrack.lastMoveEnd < 6000) {
							fTrack.statSkipped++;
							break;
						}
						window->MoveTo(target);
						fTrack.lastMoveTo = target;
						fTrack.lastMoveEnd = system_time();
						fTrack.statMoveUs += fTrack.lastMoveEnd - t0;
					} else {
						window->MoveBy(where.x - fTrack.origin.x, where.y - fTrack.origin.y);
					}
					break;
				}
				case trackResize: {
					if (fTrack.haveScreen) {
						// Every edge and corner: the size follows the pointer (as far as the screen position tells) and for the left and
						// top edges the window also moves, so that the opposite edge stays where it was.
						HaikuXdgSurface *xdgSurface = fTrack.target->XdgSurface();
						XdgToplevel::ResizeEdge edge = fTrack.info.resizeEdge;
						bool left = edge == XdgToplevel::resizeEdgeLeft || edge == XdgToplevel::resizeEdgeTopLeft || edge == XdgToplevel::resizeEdgeBottomLeft;
						bool right = edge == XdgToplevel::resizeEdgeRight || edge == XdgToplevel::resizeEdgeTopRight || edge == XdgToplevel::resizeEdgeBottomRight;
						bool top = edge == XdgToplevel::resizeEdgeTop || edge == XdgToplevel::resizeEdgeTopLeft || edge == XdgToplevel::resizeEdgeTopRight;
						bool bottom = edge == XdgToplevel::resizeEdgeBottom || edge == XdgToplevel::resizeEdgeBottomLeft || edge == XdgToplevel::resizeEdgeBottomRight;
						if (!(left || right || top || bottom)) break;
						// One configure at a time: the next one waits until the client has answered the one before (ack_configure). Every
						// move of the pointer used to send one, the client could not keep up (Ardour's file dialog is a big GTK window),
						// and after a few seconds of dragging it was stuck in a busy loop of WM_PAINT. The size of the latest move is sent
						// with the next move, and with the end of the drag (EndInteractiveResize).
						if (xdgSurface->ConfigurePending()) break;

						int32_t minWidth, minHeight, maxWidth, maxHeight;
						xdgSurface->Toplevel()->MinSize(minWidth, minHeight);
						xdgSurface->Toplevel()->MaxSize(maxWidth, maxHeight);
						if (minWidth < 1) minWidth = 1;
						if (minHeight < 1) minHeight = 1;
						if (maxWidth == 0) maxWidth = INT32_MAX;
						if (maxHeight == 0) maxHeight = INT32_MAX;

						int32_t dx = (int32_t)(fTrack.lastScreen.x - fTrack.moveStartScreen.x);
						int32_t dy = (int32_t)(fTrack.lastScreen.y - fTrack.moveStartScreen.y);
						int32_t newWidth = fTrack.wndWidth + (right ? dx : (left ? -dx : 0));
						int32_t newHeight = fTrack.wndHeight + (bottom ? dy : (top ? -dy : 0));
						newWidth = std::min<int32_t>(std::max<int32_t>(newWidth, minWidth), maxWidth);
						newHeight = std::min<int32_t>(std::max<int32_t>(newHeight, minHeight), maxHeight);

						if (left || top) {
							BPoint target(fTrack.moveStartWin.x + (left ? fTrack.wndWidth - newWidth : 0),
								fTrack.moveStartWin.y + (top ? fTrack.wndHeight - newHeight : 0));
							if (target != fTrack.lastMoveTo) {
								fTrack.target->View()->Window()->MoveTo(target);
								fTrack.lastMoveTo = target;
							}
						}
						if (newWidth != fTrack.lastResizeW || newHeight != fTrack.lastResizeH) {
							uint32_t arrayData[] = {XdgToplevel::stateResizing};
							struct wl_array array {
								.size = sizeof(arrayData),
								.alloc = sizeof(arrayData),
								.data = &arrayData
							};
							xdgSurface->SetConfigurePending();	// (until the client answers it)
							xdgSurface->Toplevel()->SendConfigure(newWidth, newHeight, &array);
							xdgSurface->SendConfigure(xdgSurface->NextSerial());
							fTrack.lastResizeW = newWidth;
							fTrack.lastResizeH = newHeight;
						}
						break;
					}
					switch (fTrack.info.resizeEdge) {
						case XdgToplevel::resizeEdgeTopLeft: {
							HaikuXdgSurface *xdgSurface = fTrack.target->XdgSurface();
							HaikuXdgSurface::GeometryInfo oldGeometry = xdgSurface->Geometry();
							if (!xdgSurface->SetConfigurePending()) true;

							fTrack.target->View()->Window()->MoveBy(where.x - fTrack.origin.x, where.y - fTrack.origin.y);

							uint32_t arrayData[] = {XdgToplevel::stateResizing};
							struct wl_array array {
								.size = sizeof(arrayData),
								.alloc = sizeof(arrayData),
								.data = &arrayData
							};

							xdgSurface->Toplevel()->SendConfigure(fTrack.wndWidth - (where.x - fTrack.origin.x), fTrack.wndHeight - (where.y - fTrack.origin.y), &array);
							fTrack.wndWidth -= where.x - fTrack.origin.x;
							fTrack.wndHeight -= where.y - fTrack.origin.y;
							xdgSurface->SendConfigure(xdgSurface->NextSerial());
							break;
						}
						case XdgToplevel::resizeEdgeBottomRight: {
							HaikuXdgSurface *xdgSurface = fTrack.target->XdgSurface();
							HaikuXdgSurface::GeometryInfo oldGeometry = xdgSurface->Geometry();
							if (!xdgSurface->SetConfigurePending()) true;

							int32_t minWidth, minHeight;
							int32_t maxWidth, maxHeight;
							xdgSurface->Toplevel()->MinSize(minWidth, minHeight);
							xdgSurface->Toplevel()->MaxSize(maxWidth, maxHeight);
							if (maxWidth == 0) maxWidth = INT32_MAX;
							if (maxHeight == 0) maxHeight = INT32_MAX;
							int32_t newWidth = std::min<int32_t>(std::max<int32_t>(fTrack.wndWidth + (where.x - fTrack.origin.x), minWidth), maxWidth);
							int32_t newHeight = std::min<int32_t>(std::max<int32_t>(fTrack.wndHeight + (where.y - fTrack.origin.y), minHeight), maxHeight);

							uint32_t arrayData[] = {XdgToplevel::stateResizing};
							struct wl_array array {
								.size = sizeof(arrayData),
								.alloc = sizeof(arrayData),
								.data = &arrayData
							};

							xdgSurface->Toplevel()->SendConfigure(newWidth, newHeight, &array);
							xdgSurface->SendConfigure(xdgSurface->NextSerial());
						}
					}
					break;
				}
			}
			return true;
		}
	}
	if (fTextInput != NULL && fTextInput->MessageReceived(surface, msg)) {
		return true;
	}
	return false;
}

void HaikuSeatGlobal::UpdateKeymap()
{
	int fd;
	if (ProduceXkbKeymap(fd) < B_OK) {
		fprintf(stderr, "[!] ProduceXkbKeymap failed\n");
		return;
	}
	FileDescriptorCloser fdCloser(fd);
	struct stat st{};
	fstat(fd, &st);

	for (HaikuKeyboard *keyboard = fKeyboardIfaces.First(); keyboard != NULL; keyboard = fKeyboardIfaces.GetNext(keyboard)) {
		keyboard->SendKeymap(WlKeyboard::keymapFormatXkbV1, fd, st.st_size);

		uint32_t currentModifiers = FromHaikuModifiers(modifiers());
		keyboard->SendModifiers(NextSerial(), currentModifiers, 0, 0, 0);
	}
}


void HaikuSeat::HandleGetPointer(uint32_t id)
{
	HaikuPointer *pointer = new(std::nothrow) HaikuPointer(fGlobal);
	if (pointer == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!pointer->Init(Client(), Version(), id)) {
		return;
	}
	fGlobal->fPointerIfaces.Insert(pointer);
}

void HaikuSeat::HandleGetKeyboard(uint32_t id)
{
	HaikuKeyboard *keyboard = new(std::nothrow) HaikuKeyboard(fGlobal);
	if (keyboard == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!keyboard->Init(Client(), Version(), id)) {
		return;
	}
	fGlobal->fKeyboardIfaces.Insert(keyboard);

	fGlobal->UpdateKeymap();

	uint32_t currentModifiers = FromHaikuModifiers(modifiers());
	keyboard->SendModifiers(fGlobal->NextSerial(), currentModifiers, 0, 0, 0);
}

void HaikuSeat::HandleGetTouch(uint32_t id)
{
	abort();
}



// Mouse movement with a button down that was not pressed in a window of the program: the window is being moved or resized by its frame.
// Called by the window's own thread before it takes the server lock: app_server waits for every window to accept a mouse event, so
// events that are thrown away anyway must not queue behind the lock (the window then took the events slowly, and the mouse of the
// whole desktop stuttered while a Wayland window was dragged).
bool HaikuSeatIsFrameDrag(const BMessage *msg)
{
	if (msg->what != B_MOUSE_MOVED || gHaikuMouseButtons != 0 || gHaikuConstraints != 0 || msg->HasMessage("be:drag_message"))
		return false;
	int32 buttons = 0;
	msg->FindInt32("buttons", &buttons);
	return buttons != 0;
}

HaikuSeatGlobal *HaikuGetSeat(struct wl_client *wl_client)
{
	return sHaikuSeat;
}
