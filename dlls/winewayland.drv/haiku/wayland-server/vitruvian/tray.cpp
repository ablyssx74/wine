/* vos-wine-tray: puts the tray icons of Windows programs into the Deskbar's tray, one item for each (../../trayitem.cpp,
 * the item of the Haiku port), and passes the clicks on them back to Wine.
 *
 * The Haiku port does this inside Wine, with a library of its own. Wine's process here has no application object and is
 * better off without Vitruvian's libraries, so this is a small program that Wine's driver starts (systray_vitruvian.c).
 * It reads what to show from its input, writes the clicks to its output, and takes its items out of the tray when Wine
 * closes its end.
 */
#include <Application.h>
#include <Deskbar.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <Mime.h>
#include <OS.h>
#include <View.h>

#include <map>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unistd.h>
#include <vector>

#include "../../haikutray.h"
#include "../../trayregister.h"
#include "tray.h"
#include "traysharp.h"

namespace {

struct Icon {
	std::vector<uint32_t> pixels;
	int width = 0, height = 0;
	std::string tip;
	BMessenger item;	// set once the item in the Deskbar has said hello
};

/* The item as it is handed to the Deskbar: the Deskbar archives it and makes the real one from the add-on. */
class Stub : public BView {
public:
	Stub(const char *name, float size, uint32_t serial, const BMessenger &target, const Icon &icon)
		: BView(BRect(0, 0, size - 1, size - 1), name, B_FOLLOW_NONE, B_WILL_DRAW), fSerial(serial), fTarget(target),
		fIcon(icon) {}

	status_t Archive(BMessage *archive, bool deep) const override
	{
		status_t status = BView::Archive(archive, deep);
		if (status != B_OK)
			return status;
		archive->RemoveName("class");
		archive->AddString("class", WINE_TRAY_ITEM_CLASS);
		archive->AddString("add_on", WINE_TRAY_ITEM_SIGNATURE);
		archive->AddInt32("wine:serial", fSerial);
		archive->AddMessenger("wine:target", fTarget);
		archive->AddInt32("wine:width", fIcon.width);
		archive->AddInt32("wine:height", fIcon.height);
		if (!fIcon.pixels.empty())
			archive->AddData("wine:pixels", B_RAW_TYPE, fIcon.pixels.data(), fIcon.pixels.size() * 4);
		return archive->AddString("wine:tip", fIcon.tip.c_str());
	}

private:
	uint32_t fSerial;
	BMessenger fTarget;
	const Icon &fIcon;
};

static std::string ItemName(uint32_t serial)
{
	char name[64];
	snprintf(name, sizeof(name), "WineTray-%d-%u", (int)getpid(), (unsigned)serial);
	return name;
}

static void SendIcon(const Icon &icon)
{
	BMessage update(WINE_TRAY_MSG_UPDATE);
	update.AddInt32("width", icon.width);
	update.AddInt32("height", icon.height);
	if (!icon.pixels.empty())
		update.AddData("pixels", B_RAW_TYPE, icon.pixels.data(), icon.pixels.size() * 4);
	update.AddString("tip", icon.tip.c_str());
	icon.item.SendMessage(&update, (BHandler *)NULL, 500000);
}

class Bridge : public BLooper {
public:
	Bridge() : BLooper("wine tray bridge") {}

	std::map<uint32_t, Icon> fIcons;	// under the looper's lock

	void MessageReceived(BMessage *message) override
	{
		const uint32_t serial = message->GetInt32("serial", 0);
		std::map<uint32_t, Icon>::iterator found = fIcons.find(serial);

		switch (message->what) {
			case WINE_TRAY_MSG_HELLO:
				if (found != fIcons.end() && message->FindMessenger("item", &found->second.item) == B_OK)
					SendIcon(found->second);	// it may have changed since it was added
				break;
			case WINE_TRAY_MSG_CLICK: {
				BPoint where;
				if (found == fIcons.end() || message->FindPoint("where", &where) != B_OK)
					break;
				wine_tray_event event;
				event.serial = serial;
				event.button = message->GetInt32("button", 1);
				event.clicks = message->GetInt32("clicks", 1);
				event.x = (int32_t)where.x;
				event.y = (int32_t)where.y;
				if (write(STDOUT_FILENO, &event, sizeof(event)) != sizeof(event))
					fprintf(stderr, "wine tray: a click was lost\n");
				break;
			}
			default:
				BLooper::MessageReceived(message);
		}
	}

	void Set(uint32_t serial, std::vector<uint32_t> &pixels, int width, int height, const std::string &tip)
	{
		Icon &icon = fIcons[serial];
		if (!pixels.empty()) {
			icon.pixels.swap(pixels);
			icon.width = width;
			icon.height = height;
		}
		icon.tip = tip;

		BDeskbar deskbar;
		const std::string name = ItemName(serial);
		if (!deskbar.HasItem(name.c_str())) {
			icon.item = BMessenger();
			float size = deskbar.MaxItemHeight();
			if (size < 16)
				size = 16;
			Stub stub(name.c_str(), size, serial, BMessenger(this), icon);
			const status_t status = deskbar.AddItem(&stub);
			if (status != B_OK)
				fprintf(stderr, "wine tray: the Deskbar did not take the item: %s\n", strerror(status));
		} else if (icon.item.IsValid())
			SendIcon(icon);
	}

	void Remove(uint32_t serial)
	{
		fIcons.erase(serial);
		BDeskbar deskbar;
		const std::string name = ItemName(serial);
		if (deskbar.HasItem(name.c_str()))
			deskbar.RemoveItem(name.c_str());
	}
};

static bool ReadAll(void *data, size_t size)
{
	char *at = (char *)data;
	while (size > 0) {
		const ssize_t got = read(STDIN_FILENO, at, size);
		if (got <= 0)
			return false;
		at += got;
		size -= got;
	}
	return true;
}

/* Takes Wine's requests until it closes its end (the program has ended), then empties the tray and leaves. */
static int32 ReadRequests(void *data)
{
	Bridge *bridge = (Bridge *)data;
	vos_tray_request request;
	while (ReadAll(&request, sizeof(request))) {
		if (request.width < 0 || request.height < 0 || request.width > VOS_TRAY_MAX_SIDE
			|| request.height > VOS_TRAY_MAX_SIDE || request.tip_length > VOS_TRAY_MAX_TIP)
			break;
		std::string tip(request.tip_length, '\0');
		std::vector<uint32_t> pixels((size_t)request.width * request.height);
		if ((!tip.empty() && !ReadAll(&tip[0], tip.size()))
			|| (!pixels.empty() && !ReadAll(pixels.data(), pixels.size() * 4)))
			break;
		int width = request.width, height = request.height;
		traysharp::Sharpen(pixels, width, height);
		if (!bridge->Lock())
			break;
		if (request.command == VOS_TRAY_SET)
			bridge->Set(request.serial, pixels, width, height, tip);
		else if (request.command == VOS_TRAY_REMOVE)
			bridge->Remove(request.serial);
		bridge->Unlock();
	}
	if (bridge->Lock()) {
		while (!bridge->fIcons.empty())
			bridge->Remove(bridge->fIcons.begin()->first);
		bridge->Unlock();
	}
	be_app->PostMessage(B_QUIT_REQUESTED);
	return 0;
}

}	// namespace


int main(int argc, char **argv)
{
	BApplication app("application/x-vnd.vos-wine-tray");
	// the Deskbar finds an item's code by its signature, so the system has to know the file
	if (argc > 1)
		wine_tray_register(argv[1]);
	Bridge *bridge = new Bridge();
	if (bridge->Run() < B_OK)
		return 1;
	resume_thread(spawn_thread(ReadRequests, "requests", B_NORMAL_PRIORITY, bridge));
	app.Run();
	return 0;
}
