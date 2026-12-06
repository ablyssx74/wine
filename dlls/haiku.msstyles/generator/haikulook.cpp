// Renders the parts of Wine's control theme with Haiku's BControlLook.
// usage: haikulook <outdir>   writes <name>.raw : int32 width, int32 height, then BGRA pixels (rows top to bottom)
#include <Application.h>
#include <Bitmap.h>
#include <View.h>
#include <ControlLook.h>
#include <InterfaceDefs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <functional>

typedef std::function<void(BView*, BRect, int)> Drawer;   // draw state number 'state' into rect
static rgb_color gBase;
static std::string gOut;

static rgb_color Tint(rgb_color c, float t) { return tint_color(c, t); }

static void Render(const std::string& name, int w, int stateH, int count, bool alpha, Drawer draw, bool opaqueBase = true, rgb_color under = {0,0,0,0})
{
	BRect bounds(0, 0, w - 1, stateH * count - 1);
	BBitmap bm(bounds, B_BITMAP_ACCEPTS_VIEWS, B_RGBA32);
	BView* v = new BView(bounds, "v", B_FOLLOW_NONE, 0);
	bm.AddChild(v);
	bm.Lock();
	v->SetDrawingMode(B_OP_COPY);
	rgb_color fill = alpha ? (rgb_color){0, 0, 0, 0} : (under.alpha ? under : gBase);
	v->SetHighColor(fill);
	v->FillRect(bounds);
	v->SetDrawingMode(B_OP_ALPHA);
	v->SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
	for (int i = 0; i < count; i++) {
		BRect r(0, i * stateH, w - 1, i * stateH + stateH - 1);
		v->SetLowColor(fill);
		v->SetHighColor(0, 0, 0);
		draw(v, r, i);
	}
	v->Sync();
	bm.Unlock();
	std::string path = gOut + "/" + name + ".raw";
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) { perror(path.c_str()); return; }
	int32 dim[2] = { w, stateH * count };
	fwrite(dim, 4, 2, f);
	const uint8* bits = (const uint8*)bm.Bits();
	for (int y = 0; y < dim[1]; y++) fwrite(bits + y * bm.BytesPerRow(), 4, w, f);
	fclose(f);
	printf("%s %dx%d\n", name.c_str(), dim[0], dim[1]);
}

// states of a button: normal, hot, pressed, disabled, default, default (animating)
static void DrawButtonState(BView* v, BRect r, int s)
{
	uint32 flags = 0;
	rgb_color base = gBase;
	if (s == 1) base = Tint(gBase, 0.94f);
	if (s == 2) flags |= BControlLook::B_ACTIVATED;
	if (s == 3) flags |= BControlLook::B_DISABLED;
	if (s == 4 || s == 5) flags |= BControlLook::B_DEFAULT_BUTTON;
	BRect upd = r;
	be_control_look->DrawButtonBackground(v, r, upd, base, flags);
}

int main(int argc, char** argv)
{
	BApplication app("application/x-vnd.haikulook");
	if (argc < 2) return 1;
	gOut = argv[1];
	gBase = ui_color(B_PANEL_BACKGROUND_COLOR);

	{
		rgb_color t = ui_color(B_CONTROL_TEXT_COLOR), b = ui_color(B_PANEL_BACKGROUND_COLOR);
		rgb_color w = ui_color(B_DOCUMENT_BACKGROUND_COLOR), wt = ui_color(B_DOCUMENT_TEXT_COLOR);
		rgb_color sel = ui_color(B_CONTROL_HIGHLIGHT_COLOR);
		rgb_color sb = ui_color(B_STATUS_BAR_COLOR), mb = ui_color(B_MENU_BACKGROUND_COLOR), mt = ui_color(B_MENU_ITEM_TEXT_COLOR);
		rgb_color ms = ui_color(B_MENU_SELECTED_BACKGROUND_COLOR), mst = ui_color(B_MENU_SELECTED_ITEM_TEXT_COLOR);
		rgb_color ls = ui_color(B_LIST_SELECTED_BACKGROUND_COLOR), lst = ui_color(B_LIST_SELECTED_ITEM_TEXT_COLOR);
		FILE* f = fopen((gOut + "/colors.txt").c_str(), "w");
		fprintf(f, "statusbar %d %d %d\nmenubg %d %d %d\nmenutext %d %d %d\nmenusel %d %d %d\nmenuseltext %d %d %d\nlistsel %d %d %d\nlistseltext %d %d %d\n",
			sb.red, sb.green, sb.blue, mb.red, mb.green, mb.blue, mt.red, mt.green, mt.blue, ms.red, ms.green, ms.blue,
			mst.red, mst.green, mst.blue, ls.red, ls.green, ls.blue, lst.red, lst.green, lst.blue);
		fprintf(f, "text %d %d %d\npanel %d %d %d\ndoc %d %d %d\ndoctext %d %d %d\nsel %d %d %d\n", t.red, t.green, t.blue, b.red, b.green, b.blue, w.red, w.green, w.blue, wt.red, wt.green, wt.blue, sel.red, sel.green, sel.blue);
		fclose(f);
	}
	// push button
	Render("blue_button", 22, 23, 6, true, DrawButtonState);

	// check boxes: 20 states: unchecked N,H,P,D, checked N,H,P,D, mixed ..., implicit..., excluded...
	const int cbSizes[] = {13, 16, 20, 26, 32, 40, 52};
	for (int sz : cbSizes) {
		char name[64]; snprintf(name, sizeof(name), "blue_checkbox_%dpx", sz);
		Render(name, sz, sz, 20, true, [&](BView* v, BRect r, int s) {
			int group = s / 4, st = s % 4;
			uint32 flags = 0;
			rgb_color base = (st == 1) ? Tint(gBase, 0.94f) : gBase;
			if (group == 1) flags |= BControlLook::B_ACTIVATED;
			if (group == 2) flags |= BControlLook::B_PARTIALLY_ACTIVATED;
			if (st == 2) flags |= BControlLook::B_CLICKED;
			if (st == 3) flags |= BControlLook::B_DISABLED;
			BRect upd = r;
			be_control_look->DrawCheckBox(v, r, upd, base, flags);
		});
	}
	// radio buttons: 8 states: unchecked N,H,P,D, checked N,H,P,D
	const int rbSizes[] = {13, 16, 19, 22, 25, 28, 31};
	for (int sz : rbSizes) {
		char name[64]; snprintf(name, sizeof(name), "blue_radiobutton_%dpx", sz);
		Render(name, sz, sz, 8, true, [&](BView* v, BRect r, int s) {
			int group = s / 4, st = s % 4;
			uint32 flags = 0;
			rgb_color base = (st == 1) ? Tint(gBase, 0.94f) : gBase;
			if (group == 1) flags |= BControlLook::B_ACTIVATED;
			if (st == 2) flags |= BControlLook::B_CLICKED;
			if (st == 3) flags |= BControlLook::B_DISABLED;
			BRect upd = r;
			be_control_look->DrawRadioButton(v, r, upd, base, flags);
		});
	}

	// scroll bar: thumb vertical 17x11 x5, horizontal 20x17 x5 (normal, hot, pressed, disabled, hover)
	auto thumb = [&](orientation o) {
		return [o](BView* v, BRect r, int s) {
			uint32 flags = 0;
			rgb_color base = (s == 1 || s == 4) ? Tint(gBase, 0.94f) : gBase;
			if (s == 2) flags |= BControlLook::B_ACTIVATED;
			if (s == 3) flags |= BControlLook::B_DISABLED;
			BRect upd = r;
			be_control_look->DrawScrollBarThumb(v, r, upd, base, flags, o, BControlLook::B_KNOB_NONE);
		};
	};
	Render("blue_scrollbar_thumb_vertical", 17, 11, 5, false, thumb(B_VERTICAL));
	Render("blue_scrollbar_thumb_horizontal", 20, 17, 5, false, thumb(B_HORIZONTAL));

	// tracks: vertical 14 wide x 1 row per state, horizontal 1 wide x 8 rows per state (5 states)
	auto track = [&](orientation o, int w, int h) {
		return [o, w, h](BView* v, BRect r, int s) {
			uint32 flags = (s == 3) ? BControlLook::B_DISABLED : 0;
			rgb_color base = (s == 2) ? Tint(gBase, 1.1f) : gBase;
			// draw a taller piece and keep the middle row(s)
			BRect big(r.left, r.top, r.left + w - 1, r.top + h - 1);
			BRect upd = big;
			be_control_look->DrawScrollBarBackground(v, big, upd, base, flags, o);
		};
	};
	Render("blue_scrollbar_lower_track_vertical", 14, 1, 5, false, track(B_VERTICAL, 14, 1));
	Render("blue_scrollbar_upper_track_vertical", 14, 1, 5, false, track(B_VERTICAL, 14, 1));
	Render("blue_scrollbar_lower_track_horizontal", 1, 8, 5, false, track(B_HORIZONTAL, 1, 8));
	Render("blue_scrollbar_upper_track_horizontal", 1, 8, 5, false, track(B_HORIZONTAL, 1, 8));

	// scroll bar arrow buttons: 17x17 x20 (up, down, left, right: normal, hot, pressed, disabled; then hover x4)
	Render("blue_scrollbar_arrows", 17, 17, 20, false, [&](BView* v, BRect r, int s) {
		int st = s % 4;
		uint32 flags = 0;
		rgb_color base = (st == 1 || s >= 16) ? Tint(gBase, 0.94f) : gBase;
		if (st == 2) flags |= BControlLook::B_ACTIVATED;
		if (st == 3) flags |= BControlLook::B_DISABLED;
		BRect upd = r;
		be_control_look->DrawButtonBackground(v, r, upd, base, flags);
	});

	// text control borders: 5x5 x4 (normal, hot, focused, disabled)
	for (const char* n : {"blue_edit_border_noscroll", "blue_edit_border_hscroll", "blue_edit_border_vscroll", "blue_edit_border_hvscroll", "blue_combobox_border"}) {
		Render(n, 5, 5, 4, false, [&](BView* v, BRect r, int s) {
			uint32 flags = 0;
			if (s == 2) flags |= BControlLook::B_FOCUSED;
			if (s == 3) flags |= BControlLook::B_DISABLED;
			BRect upd = r;
			// the border lies on the outside of the 5x5 piece; the window colour is the inside
			v->SetHighColor(255, 255, 255);
			v->FillRect(r);
			be_control_look->DrawTextControlBorder(v, r, upd, gBase, flags);
		});
	}

	Render("blue_tab_background", 10, 600, 1, false, [&](BView* v, BRect r, int) { v->SetHighColor(gBase); v->FillRect(r); });
	// tab pane (48x48, opaque): the page of a property sheet
	Render("blue_tab_pane_edge", 48, 48, 1, false, [&](BView* v, BRect r, int) {
		BRect upd = r;
		v->SetHighColor(gBase); v->FillRect(r);
		be_control_look->DrawBorder(v, r, upd, gBase, B_FANCY_BORDER, 0);
	});
	// tab items: 5 wide, 19 high, 5 states (normal, hot, selected, disabled, focused); left/right edge variants alike
	for (const char* n : {"blue_tab_item", "blue_tab_item_left", "blue_tab_item_right"}) {
		Render(n, 5, 19, 5, false, [&](BView* v, BRect r, int s) {
			rgb_color face = (s == 2) ? gBase : (s == 1 ? Tint(gBase, 1.12f) : Tint(gBase, 0.88f));
			v->SetHighColor(face); v->FillRect(r);
			rgb_color edge = Tint(gBase, 1.6f);
			v->SetHighColor(edge);
			v->StrokeLine(BPoint(r.left, r.top), BPoint(r.right, r.top));
			v->StrokeLine(BPoint(r.left, r.top), BPoint(r.left, r.bottom));
			v->StrokeLine(BPoint(r.right, r.top), BPoint(r.right, r.bottom));
			if (s != 2) v->StrokeLine(BPoint(r.left, r.bottom), BPoint(r.right, r.bottom));
		});
	}
	// group box frame (22x20, transparent inside)
	Render("blue_groupbox", 22, 20, 1, true, [&](BView* v, BRect r, int) {
		v->SetHighColor(Tint(gBase, 1.5f));
		v->StrokeRect(r);
	});

	// status bar: background strip (3x4) and the panes (3x15, transparent: Haiku draws no frame around them)
	Render("blue_status_background", 3, 4, 1, false, [&](BView* v, BRect r, int) {
		v->SetHighColor(gBase); v->FillRect(r);
		v->SetHighColor(Tint(gBase, B_DARKEN_2_TINT)); v->StrokeLine(BPoint(r.left, r.top), BPoint(r.right, r.top));
	});
	Render("blue_status_pane", 3, 15, 1, true, [&](BView*, BRect, int) {});

	// rebar (the band behind toolbars)
	Render("blue_rebar_background", 3, 25, 1, false, [&](BView* v, BRect r, int) { v->SetHighColor(gBase); v->FillRect(r); });

	// header of a list (3x24 x2: normal, hot)
	Render("blue_header", 3, 24, 2, false, [&](BView* v, BRect r, int s) {
		rgb_color c = s ? Tint(gBase, 0.94f) : gBase;
		v->SetHighColor(c); v->FillRect(r);
		v->SetHighColor(Tint(gBase, B_DARKEN_2_TINT)); v->StrokeLine(BPoint(r.left, r.bottom), BPoint(r.right, r.bottom));
	});
	// header item (6x24 x12): divider on the right; states in groups of three (normal, hot, pressed)
	Render("blue_header_item", 6, 24, 12, true, [&](BView* v, BRect r, int s) {
		int st = s % 3;
		if (st) {
			v->SetHighColor(st == 1 ? Tint(gBase, 0.94f) : Tint(gBase, B_DARKEN_1_TINT));
			v->FillRect(BRect(r.left, r.top, r.right - 1, r.bottom - 1));
		}
		v->SetHighColor(Tint(gBase, B_DARKEN_2_TINT));
		v->StrokeLine(BPoint(r.right, r.top + 2), BPoint(r.right, r.bottom - 3));
		v->StrokeLine(BPoint(r.left, r.bottom), BPoint(r.right, r.bottom));
	});

	// toolbar buttons (7x18 x8: normal, hot, pressed, disabled, checked, hot+checked, near hot, other side hot)
	Render("blue_toolbar_buttons", 7, 18, 8, true, [&](BView* v, BRect r, int s) {
		if (s != 1 && s != 2 && s != 4 && s != 5) return;
		uint32 flags = (s == 2 || s == 4 || s == 5) ? BControlLook::B_ACTIVATED : 0;
		BRect upd = r;
		be_control_look->DrawButtonBackground(v, r, upd, s == 1 ? Tint(gBase, 0.94f) : gBase, flags);
	});

	// menus
	rgb_color menuBg = ui_color(B_MENU_BACKGROUND_COLOR), menuSel = ui_color(B_MENU_SELECTED_BACKGROUND_COLOR);
	rgb_color listSel = ui_color(B_LIST_SELECTED_BACKGROUND_COLOR);
	Render("blue_menu_bar_background", 3, 25, 2, false, [&](BView* v, BRect r, int) { v->SetHighColor(menuBg); v->FillRect(r); });
	// bar item (9x9 x6: normal, hot, pushed, disabled, disabled+hot, disabled+pushed)
	Render("blue_menu_bar_item", 9, 9, 6, true, [&](BView* v, BRect r, int s) {
		if (s == 0 || s == 3) return;
		v->SetHighColor(s >= 3 ? Tint(menuBg, B_DARKEN_1_TINT) : menuSel);
		v->FillRect(r);
	});
	Render("blue_menu_popup_background", 1, 1, 1, false, [&](BView* v, BRect r, int) { v->SetHighColor(menuBg); v->FillRect(r); });
	Render("blue_menu_popup_gutter", 3, 1, 1, false, [&](BView* v, BRect r, int) { v->SetHighColor(menuBg); v->FillRect(r); });
	Render("blue_menu_popup_borders", 3, 3, 1, false, [&](BView* v, BRect r, int) {
		v->SetHighColor(menuBg); v->FillRect(r);
		v->SetHighColor(Tint(menuBg, B_DARKEN_3_TINT)); v->StrokeRect(r);
	});
	Render("blue_menu_popup_separator", 1, 5, 1, true, [&](BView* v, BRect r, int) {
		v->SetHighColor(Tint(menuBg, B_DARKEN_2_TINT)); v->StrokeLine(BPoint(r.left, r.top + 2), BPoint(r.right, r.top + 2));
	});
	// popup item (7x7 x4: normal, hot, disabled, disabled+hot)
	Render("blue_menu_popup_item", 7, 7, 4, true, [&](BView* v, BRect r, int s) {
		if (s == 0 || s == 2) return;
		v->SetHighColor(s == 1 ? menuSel : Tint(menuBg, B_DARKEN_1_TINT)); v->FillRect(r);
	});
	// check mark background (7x7 x3)
	Render("blue_menu_popup_check_background", 7, 7, 3, true, [&](BView* v, BRect r, int s) {
		if (s == 0) return;
		v->SetHighColor(Tint(menuBg, B_DARKEN_2_TINT)); v->StrokeRect(r);
	});

	// explorer style list items (7x7): hot, selected, selected without focus, hot+selected
	auto listItem = [&](rgb_color c, uint8 alpha) {
		return [=](BView* v, BRect r, int) {
			rgb_color col = c;
			col.alpha = alpha;
			v->SetHighColor(col); v->FillRect(r);
		};
	};
	Render("blue_explorer_listview_item_hot", 7, 7, 1, true, listItem(Tint(gBase, 1.2f), 140));
	Render("blue_explorer_listview_item_selected", 7, 7, 1, true, listItem(listSel, 255));
	Render("blue_explorer_listview_item_selected_not_focus", 7, 7, 1, true, listItem(Tint(listSel, 1.25f), 200));
	Render("blue_explorer_listview_item_hot_selected", 7, 7, 1, true, listItem(Tint(listSel, 0.9f), 255));
	return 0;
}
