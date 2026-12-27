#include "HaikuTransparentWindow.h"
#include "HaikuXdgSurface.h"
#include "HaikuXdgShell.h"
#include "HaikuXdgToplevel.h"
#include "HaikuXdgPopup.h"
#include "HaikuCompositor.h"
#include "HaikuServerDecoration.h"
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <xdg-shell-protocol.h>

#include "AppKitPtrs.h"
#include <View.h>
#include <Window.h>
#include <Bitmap.h>
#include <Screen.h>

#include <stdio.h>

static void Assert(bool cond) {if (!cond) abort();}


class XdgSurfaceHook: public HaikuSurface::Hook {
private:
	HaikuXdgSurface *fXdgSurface;
public:
	XdgSurfaceHook(HaikuXdgSurface *xdgSurface);
	void HandleCommit() final;
};

XdgSurfaceHook::XdgSurfaceHook(HaikuXdgSurface *xdgSurface):
	fXdgSurface(xdgSurface)
{}

void XdgSurfaceHook::HandleCommit()
{
	// TODO: move to HaikuXdgToplevel/HaikuXdgPopup
	if (fXdgSurface->HasServerDecoration()) {
		// toplevel: window size limits
		if (fXdgSurface->fToplevel != NULL && fXdgSurface->fToplevel->fSizeLimitsDirty) {
			fXdgSurface->Window()->SetSizeLimits(
				fXdgSurface->fToplevel->fMinWidth  == 0 ? 0     : fXdgSurface->fToplevel->fMinWidth  - 1,
				fXdgSurface->fToplevel->fMaxWidth  == 0 ? 32768 : fXdgSurface->fToplevel->fMaxWidth  - 1,
				fXdgSurface->fToplevel->fMinHeight == 0 ? 0     : fXdgSurface->fToplevel->fMinHeight - 1,
				fXdgSurface->fToplevel->fMaxHeight == 0 ? 32768 : fXdgSurface->fToplevel->fMaxHeight - 1
			);
			if (
				fXdgSurface->fToplevel->fMinWidth != 0 && fXdgSurface->fToplevel->fMinWidth == fXdgSurface->fToplevel->fMaxWidth &&
				fXdgSurface->fToplevel->fMinHeight != 0 && fXdgSurface->fToplevel->fMinHeight == fXdgSurface->fToplevel->fMaxHeight
			) {
				fXdgSurface->Window()->SetFlags(fXdgSurface->Window()->Flags() | B_NOT_RESIZABLE);
			} else {
				fXdgSurface->Window()->SetFlags(fXdgSurface->Window()->Flags() & ~B_NOT_RESIZABLE);
			}
			fXdgSurface->fToplevel->fSizeLimitsDirty = false;
		}

		if ((int32_t)fXdgSurface->fToplevel->fResizeSerial - (int32_t)(int32_t)fXdgSurface->fAckSerial > 0) {
		} else if (!fXdgSurface->fGeometry.Equals(fXdgSurface->fPendingGeometry)) {
			BSize oldSize(fXdgSurface->fToplevel->fWidth - 1, fXdgSurface->fToplevel->fHeight - 1);
			BSize newSize = oldSize;

			if (fXdgSurface->Surface()->View() != NULL)
				AppKitPtrs::LockedPtr(fXdgSurface->Surface()->View())->MoveTo(-fXdgSurface->fPendingGeometry.x, -fXdgSurface->fPendingGeometry.y);
			newSize.width = fXdgSurface->fPendingGeometry.width - 1;
			newSize.height = fXdgSurface->fPendingGeometry.height - 1;

			if (oldSize != newSize) {
				fXdgSurface->fToplevel->fSizeChanged = true;
				fXdgSurface->fToplevel->fWidth = (int32_t)newSize.width + 1;
				fXdgSurface->fToplevel->fHeight = (int32_t)newSize.height + 1;

				fXdgSurface->Window()->ResizeTo(newSize.width, newSize.height);
			}
		}
	} else if (fXdgSurface->CropsToGeometry(fXdgSurface->fPendingGeometry)) {
		// A program that draws its own frame (Firefox) makes the surface larger than the window by the margin of its shadow, which
		// is clear. Without a compositor that margin came out as a white frame: the window is only the geometry, and the
		// surface is moved under it, as for a window with a frame of the desktop's own.
		fXdgSurface->UpdateCrop(fXdgSurface->fPendingGeometry);
	} else {
		if (
			fXdgSurface->fPendingGeometry.x != fXdgSurface->fGeometry.x ||
			fXdgSurface->fPendingGeometry.y != fXdgSurface->fGeometry.y
		) {
			fXdgSurface->Window()->MoveBy(
				fXdgSurface->fGeometry.x - fXdgSurface->fPendingGeometry.x,
				fXdgSurface->fGeometry.y - fXdgSurface->fPendingGeometry.y
			);
		}
		if (fXdgSurface->Surface()->Bitmap() != NULL) {
			BSize oldSize = fXdgSurface->Window()->Size();
			BSize newSize = fXdgSurface->Surface()->Size();
			if (oldSize != newSize) {
				fXdgSurface->Window()->ResizeTo(newSize.width, newSize.height);
			}
		}
	}
	fXdgSurface->fGeometry = fXdgSurface->fPendingGeometry;

	// A maximized window stays in its place (a client that draws its own frame is moved by its geometry above).
	HaikuXdgToplevel *maximized = fXdgSurface->fToplevel;
	if (maximized != NULL && maximized->IsMaximizedOnly() && maximized->MaxFrame().IsValid()
		&& !fXdgSurface->HasServerDecoration())
		fXdgSurface->Window()->MoveTo(maximized->MaxFrame().LeftTop());

	// initial window show
	if (!fXdgSurface->fSurfaceInitalized && fXdgSurface->Surface()->Bitmap() != NULL) {
		if (fXdgSurface->Surface()->ServerDecoration() != NULL
			&& (fXdgSurface->fToplevel == NULL || !fXdgSurface->fToplevel->AtPoint())) {
			fXdgSurface->Window()->SetLook(fXdgSurface->Surface()->ServerDecoration()->Look());
		}
		if (fXdgSurface->fToplevel != NULL) {
			if (fXdgSurface->fToplevel->AtPoint())
				fXdgSurface->fToplevel->MoveToPoint();
			else if (fXdgSurface->fToplevel->IsMaximizedOnly()) {
				// (maximized before it was shown: now that it has its look, the room its tab and border take is known)
				const int32_t width = fXdgSurface->fToplevel->fWidth, height = fXdgSurface->fToplevel->fHeight;
				fXdgSurface->fToplevel->ApplyMaximizedFrame();
				if (width != fXdgSurface->fToplevel->fWidth || height != fXdgSurface->fToplevel->fHeight) {
					fXdgSurface->fToplevel->DoSendConfigure();
					fXdgSurface->SendConfigure(fXdgSurface->NextSerial());
				}
			} else
				fXdgSurface->Window()->CenterOnScreen();
		}
		// A menu is not see-through, and the corners and the shadow of its picture are clear: what is on the screen under it is taken before
		// it is shown, and drawn under the picture.
		if (fXdgSurface->fPopup != NULL && !fXdgSurface->HasServerDecoration() && !fXdgSurface->Surface()->HasBackdrop()
			&& HaiwayTransparentWindowFlag() == 0)
			fXdgSurface->TakeBackdrop();
		// (now that the window has its look)
		fXdgSurface->Surface()->UpdateSeeThrough();
		fXdgSurface->Window()->Show();
		fXdgSurface->fSurfaceInitalized = true;
	}

	if (fXdgSurface->fPopup != NULL) {
		BRect wndRect = fXdgSurface->fPopup->fPosition;
		if (fXdgSurface->Geometry().valid && !fXdgSurface->HasServerDecoration() && !fXdgSurface->Cropped())
			wndRect.OffsetBy(-fXdgSurface->Geometry().x, -fXdgSurface->Geometry().y);
		else if (fXdgSurface->Cropped())
			wndRect.OffsetBy(fXdgSurface->fCropRect.left - fXdgSurface->Geometry().x, fXdgSurface->fCropRect.top - fXdgSurface->Geometry().y);
		fXdgSurface->fPopup->fParent->ConvertToScreen(wndRect);
		fXdgSurface->Window()->MoveTo(wndRect.left, wndRect.top);
	}

	// initial configure
	if (!fXdgSurface->fConfigureCalled) {
		if (fXdgSurface->fToplevel != NULL) {
			fXdgSurface->fToplevel->DoSendConfigure();
		}
		if (fXdgSurface->fPopup != NULL) {
			BRect wndRect = fXdgSurface->fPopup->fPosition;
			fXdgSurface->fPopup->SendConfigure(wndRect.left, wndRect.top, (int32_t)wndRect.Width() + 1, (int32_t)wndRect.Height() + 1);
		}
		fXdgSurface->fConfigureCalled = true;
		fXdgSurface->SendConfigure(fXdgSurface->NextSerial());
	}
}


//#pragma mark - HaikuXdgSurface
HaikuXdgSurface::~HaikuXdgSurface()
{
	fSurface->SetHook(NULL);
}


uint32_t HaikuXdgSurface::NextSerial()
{
	return (uint32_t)atomic_add((int32*)&fSerial, 1);
}

BWindow *HaikuXdgSurface::Window()
{
	if (fToplevel != NULL) return fToplevel->Window();
	if (fPopup != NULL) return fPopup->Window();
	return NULL;
}

// A toplevel with a geometry smaller than its surface (the shadow of its own frame is outside it) and nothing of the desktop's own.
// HAIWAY_CROP_TO_GEOMETRY=0 turns it off.
bool HaikuXdgSurface::CropsToGeometry(const GeometryInfo &geometry)
{
	static const bool wanted = getenv("HAIWAY_CROP_TO_GEOMETRY") == NULL || strcmp(getenv("HAIWAY_CROP_TO_GEOMETRY"), "0") != 0;
	return wanted && (fToplevel != NULL || fPopup != NULL) && geometry.valid && geometry.width > 0 && geometry.height > 0
		&& !HasServerDecoration() && fSurface->Subsurface() == NULL;
}

// What is on the screen where the popup's picture will be, before the popup is shown.
void HaikuXdgSurface::TakeBackdrop()
{
	if (fPopup == NULL || !fGeometry.valid && !fPendingGeometry.valid)
		return;
	const GeometryInfo &geometry = fPendingGeometry.valid ? fPendingGeometry : fGeometry;
	BRect wndRect = fPopup->fPosition;
	wndRect.OffsetBy(-geometry.x, -geometry.y);
	fPopup->fParent->ConvertToScreen(wndRect);
	const BSize size = Surface()->Size();
	BRect area(wndRect.left, wndRect.top, wndRect.left + std::max<float>(size.width, geometry.x + geometry.width - 1),
		wndRect.top + std::max<float>(size.height, geometry.y + geometry.height - 1));
	BScreen screen;
	if (!screen.IsValid() || !area.IsValid())
		return;
	BBitmap *backdrop = new(std::nothrow) BBitmap(BRect(0, 0, area.Width(), area.Height()), B_RGB32);
	if (backdrop != NULL && backdrop->IsValid() && screen.ReadBitmap(backdrop, false, &area) == B_OK)
		Surface()->fBackdrop = backdrop;
	else
		delete backdrop;
}

// The window of a program that draws its own frame is cut to the part that shows (see CropsToGeometry); a menu has more to be cut after
// its picture has come, in a commit of its subsurface.
bool HaikuXdgSurface::UpdateCrop(const GeometryInfo &geometry)
{
	const BRect before = fCropRect;
				// the window is the geometry; a menu's is the opaque part of it (Firefox gives the whole picture, with a clear margin around the
		// menu, as the geometry)
		BRect crop(geometry.x, geometry.y, geometry.x + geometry.width - 1, geometry.y + geometry.height - 1);
		BRect opaque;
		if (fPopup != NULL) {
			// The opaque region is not all of a menu: Firefox marks only a band of a menu with round corners, which leaves out its top
			// and bottom rows (or its sides). So what is solid in the picture is kept too.
			const BRect whole = crop;
			BRect marked;
			if (Surface()->OpaqueFrame(opaque)) {
				opaque = opaque & whole;
				if (opaque.IsValid() && opaque.Width() > 8 && opaque.Height() > 8)
					marked = opaque;
			}
			std::vector<std::pair<const BBitmap *, BPoint>> pictures;
			Surface()->CollectPictures(pictures, BPoint(0, 0));
			bool usable = !pictures.empty();
			for (auto &p : pictures)
				if (p.first->ColorSpace() != B_RGBA32)
					usable = false;
			if (usable) {
				auto solid = [&](int x, int y) {
					for (auto &p : pictures) {
						const int px = x - (int)p.second.x, py = y - (int)p.second.y;
						const BBitmap *bmp = p.first;
						if (px < 0 || py < 0 || px > (int)bmp->Bounds().right || py > (int)bmp->Bounds().bottom)
							continue;
						if (((const uint8 *)bmp->Bits())[py * bmp->BytesPerRow() + px * 4 + 3] >= 128)
							return true;
					}
					return false;
				};
				const int x0 = (int)crop.left, y0 = (int)crop.top, x1 = (int)crop.right, y1 = (int)crop.bottom;
				int left = x0, right = x1, top = y0, bottom = y1;
				auto rowHas = [&](int y) {for (int x = x0; x <= x1; x++) if (solid(x, y)) return true; return false;};
				auto columnHas = [&](int x) {for (int y = y0; y <= y1; y++) if (solid(x, y)) return true; return false;};
				while (top < bottom && !rowHas(top)) top++;
				while (bottom > top && !rowHas(bottom)) bottom--;
				while (left < right && !columnHas(left)) left++;
				while (right > left && !columnHas(right)) right--;
				if (right - left > 8 && bottom - top > 8)
					crop = BRect(left, top, right, bottom);
			}
			// (no picture to go by: the marked part alone)
			if (marked.IsValid())
				crop = crop == whole && !usable ? marked : crop | marked;
		}
		const BPoint oldOrigin = fCropRect.IsValid() ? fCropRect.LeftTop() : BPoint(0, 0);
		if (!fCropped) {
			// the window was the whole surface: the part inside the crop stays where it was
			Window()->MoveBy(crop.left, crop.top);
			fCropped = true;
		} else if (crop.left != oldOrigin.x || crop.top != oldOrigin.y) {
			Window()->MoveBy(crop.left - oldOrigin.x, crop.top - oldOrigin.y);
		}
		fCropRect = crop;
		if (Surface()->View() != NULL)
			AppKitPtrs::LockedPtr(Surface()->View())->MoveTo(-crop.left, -crop.top);
		BSize oldSize = Window()->Size();
		BSize newSize(crop.Width(), crop.Height());
		if (oldSize != newSize)
			Window()->ResizeTo(newSize.width, newSize.height);
	return fCropRect != before;
}

void HaikuXdgSurface::PlacePopup()
{
	BRect wndRect = fPopup->fPosition;
	if (Geometry().valid && !HasServerDecoration() && !Cropped())
		wndRect.OffsetBy(-Geometry().x, -Geometry().y);
	else if (Cropped())
		wndRect.OffsetBy(fCropRect.left - Geometry().x, fCropRect.top - Geometry().y);
	fPopup->fParent->ConvertToScreen(wndRect);
	Window()->MoveTo(wndRect.left, wndRect.top);
}

bool HaikuXdgSurface::HasServerDecoration()
{
	return
		Geometry().valid &&
		Surface()->ServerDecoration() != NULL &&
		Surface()->ServerDecoration()->Mode() == OrgKdeKwinServerDecoration::modeServer;
}

void HaikuXdgSurface::ConvertFromScreen(BPoint &pt)
{
	Window()->ConvertFromScreen(&pt);
	if (fGeometry.valid && !fCropped)
		pt -= BPoint(fGeometry.x, fGeometry.y);
}

void HaikuXdgSurface::ConvertToScreen(BPoint &pt)
{
	if (fGeometry.valid && !fCropped)
		pt += BPoint(fGeometry.x, fGeometry.y);

	Window()->ConvertToScreen(&pt);
}

void HaikuXdgSurface::ConvertFromScreen(BRect &rect)
{
	Window()->ConvertFromScreen(&rect);
	if (fGeometry.valid && !HasServerDecoration() && !fCropped)
		rect.OffsetBy(-fGeometry.x, -fGeometry.y);
}

void HaikuXdgSurface::ConvertToScreen(BRect &rect)
{
	if (fGeometry.valid && !HasServerDecoration() && !fCropped)
		rect.OffsetBy(fGeometry.x, fGeometry.y);

	Window()->ConvertToScreen(&rect);
}


void HaikuXdgSurface::HandleGetToplevel(uint32_t id)
{
	fToplevel = HaikuXdgToplevel::Create(this, id);
}

void HaikuXdgSurface::HandleGetPopup(uint32_t id, struct wl_resource *parent, struct wl_resource *positioner)
{
	fPopup = HaikuXdgPopup::Create(this, id, parent, positioner);
}

void HaikuXdgSurface::HandleSetWindowGeometry(int32_t x, int32_t y, int32_t width, int32_t height)
{
	fPendingGeometry = {
		.valid = true,
		.x = x,
		.y = y,
		.width = width,
		.height = height
	};
}

void HaikuXdgSurface::HandleAckConfigure(uint32_t serial)
{
	fAckSerial = serial;
	fConfigurePending = false;
}


HaikuXdgSurface *HaikuXdgSurface::Create(struct HaikuXdgWmBase *client, struct HaikuSurface *surface, uint32_t id)
{
	HaikuXdgSurface *xdgSurface = new(std::nothrow) HaikuXdgSurface();
	if (!xdgSurface) {
		wl_client_post_no_memory(client->Client());
		return NULL;
	}
	if (!xdgSurface->Init(client->Client(), client->Version(), id)) {
		return NULL;
	}
	xdgSurface->fSurface = surface;
	xdgSurface->fRoot = xdgSurface;
	surface->fXdgSurface = xdgSurface;
	surface->SetHook(new XdgSurfaceHook(xdgSurface));

	return xdgSurface;
}
