// HaiWay as a Wayland server of its own on Vitruvian:  haiway-server [program [arguments...]]
//
// On Haiku HaiWay lives inside its one client (WaylandServer.cpp). Here it listens on a socket like any compositor.
// Everything that touches libwayland holds the lock of gWaylandLooper: the dispatch loop below, the BLooper's own
// messages, and window threads through WaylandEnv.
#include <ctype.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <new>

#include <Application.h>
#include <Looper.h>
#include <String.h>

#include <wayland-server-core.h>

#include "WaylandServer.h"
#include "WaylandEnv.h"
#include "HaikuShm.h"
#include "HaikuCompositor.h"
#include "HaikuSubcompositor.h"
#include "HaikuViewporter.h"
#include "HaikuPointerExtras.h"
#include "HaikuXdgShell.h"
#include "HaikuOutput.h"
#include "HaikuDataDeviceManager.h"
#include "HaikuSeat.h"
#include "HaikuTextInput.h"
#include "HaikuServerDecoration.h"
#include "programicon.h"

struct wl_display *gDisplay;
ServerHandler gServerHandler;
BMessenger gServerMessenger;
BLooper *gWaylandLooper;


ServerHandler::ServerHandler(): BHandler("server")
{}

void ServerHandler::MessageReceived(BMessage *msg)
{
	BHandler::MessageReceived(msg);
}


class Application: public BApplication {
public:
	Application(const char *signature): BApplication(signature) {}

	// in a thread of its own: the main thread is the Wayland loop
	thread_id Run() override {return BLooper::Run();}

	void MessageReceived(BMessage *msg) override
	{
		if (msg->what == B_KEY_MAP_LOADED) {
			WaylandEnv env(this);
			HaikuSeatGlobal *seat = HaikuGetSeat(NULL);
			if (seat != NULL)
				seat->UpdateKeymap();
			return;
		}
		BApplication::MessageReceived(msg);
	}
};


// libwayland destroys what a client that went away leaves in the order it was made: surfaces before the windows on
// them. HaiWay expects a client's own order, so those objects go first.
struct Found {
	const char *interface;
	struct wl_resource *resource;
};

static enum wl_iterator_result Find(struct wl_resource *resource, void *data)
{
	Found *found = (Found*)data;
	if (strcmp(wl_resource_get_class(resource), found->interface) == 0)
		found->resource = resource;		// the newest wins: popups on popups go first
	return WL_ITERATOR_CONTINUE;
}

static void ClientGone(struct wl_listener *listener, void *data)
{
	static const char *const kOrder[] = {"xdg_popup", "xdg_toplevel", "wl_subsurface", "xdg_surface", "wl_surface"};
	for (const char *interface : kOrder) {
		for (;;) {
			Found found = {interface, NULL};
			wl_client_for_each_resource((struct wl_client*)data, Find, &found);
			if (found.resource == NULL)
				break;
			wl_resource_destroy(found.resource);
		}
	}
	delete listener;
}

static void ClientCreated(struct wl_listener *, void *data)
{
	struct wl_listener *listener = new wl_listener;
	listener->notify = ClientGone;
	wl_client_add_destroy_listener((struct wl_client*)data, listener);
}

static void CreateGlobals()
{
	HaikuSeatGlobal *seat = NULL;
	bool ok = HaikuShmGlobal::Create(gDisplay) != NULL
		&& HaikuCompositorGlobal::Create(gDisplay) != NULL
		&& HaikuSubcompositorGlobal::Create(gDisplay) != NULL
		&& HaikuViewporterGlobal::Create(gDisplay) != NULL
		&& HaikuOutputGlobal::Create(gDisplay) != NULL
		&& HaikuDataDeviceManagerGlobal::Create(gDisplay) != NULL
		&& (seat = HaikuSeatGlobal::Create(gDisplay)) != NULL
		&& HaikuTextInputGlobal::Create(gDisplay, seat) != NULL
		&& HaikuRelativePointerManagerGlobal::Create(gDisplay) != NULL
		&& HaikuPointerConstraintsGlobal::Create(gDisplay) != NULL
		&& HaikuPointerWarpGlobal::Create(gDisplay) != NULL
		&& HaikuXdgShell::Create(gDisplay) != NULL
		&& HaikuServerDecorationManagerGlobal::Create(gDisplay) != NULL;
	if (!ok) {
		fprintf(stderr, "haiway-server: cannot create the Wayland globals\n");
		exit(1);
	}
}


// The Deskbar lists an application by its program file, so vos-wine runs a copy of this one named after the Windows
// program; each name gets a signature of its own.
static BString Signature(const char *path)
{
	const char *slash = strrchr(path, '/');
	BString name(slash != NULL ? slash + 1 : path);
	name.ToLower();
	for (int32 i = 0; i < name.Length(); i++) {
		if (!isalnum((unsigned char)name[i]))
			name.SetByteAt(i, '_');
	}
	BString signature("application/x-vnd.haiway-");
	signature << name;
	return signature;
}

static enum wl_iterator_result CountToplevels(struct wl_resource *resource, void *count)
{
	if (strcmp(wl_resource_get_class(resource), "xdg_toplevel") == 0)
		++*(int*)count;
	return WL_ITERATOR_CONTINUE;
}

static int Toplevels()
{
	int count = 0;
	struct wl_client *client;
	wl_client_for_each(client, wl_display_get_client_list(gDisplay))
		wl_client_for_each_resource(client, CountToplevels, &count);
	return count;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	UseProgramIcon(argc, argv);
	new Application(Signature(argv[0]).String());

	gWaylandLooper = new BLooper("wayland", B_DISPLAY_PRIORITY);
	gWaylandLooper->AddHandler(&gServerHandler);
	gServerMessenger.SetTo(&gServerHandler);
	gWaylandLooper->Run();

	gDisplay = wl_display_create();
	const char *socket = wl_display_add_socket_auto(gDisplay);
	if (socket == NULL) {
		fprintf(stderr, "haiway-server: no socket (is XDG_RUNTIME_DIR set?)\n");
		return 1;
	}
	gServerHandler.LockLooper();
	CreateGlobals();
	static struct wl_listener clientCreated;
	clientCreated.notify = ClientCreated;
	wl_display_add_client_created_listener(gDisplay, &clientCreated);
	gServerHandler.UnlockLooper();
	be_app->Run();
	printf("haiway-server: WAYLAND_DISPLAY=%s\n", socket);
	fflush(stdout);

	pid_t program = argc > 1 ? fork() : -1;
	if (program == 0) {
		setenv("WAYLAND_DISPLAY", socket, 1);
		execvp(argv[1], argv + 1);
		perror(argv[1]);
		_exit(127);
	}

	struct wl_event_loop *loop = wl_display_get_event_loop(gDisplay);
	struct pollfd fd = {wl_event_loop_get_fd(loop), POLLIN, 0};
	// Started with a program, this server is that program's: it leaves once the program has ended and no window has
	// been left for a while (a Windows program may hand over to another process).
	bigtime_t lastBusy = system_time();
	for (;;) {
		// the timeout sends what was queued outside this loop
		poll(&fd, 1, 8);
		gServerHandler.LockLooper();
		wl_event_loop_dispatch(loop, 0);
		wl_display_flush_clients(gDisplay);
		bool windows = program > 0 || argc <= 1 || Toplevels() > 0;
		gServerHandler.UnlockLooper();
		for (pid_t ended; (ended = waitpid(-1, NULL, WNOHANG)) > 0;) {
			if (ended == program)
				program = -1;
		}
		if (windows)
			lastBusy = system_time();
		else if (system_time() - lastBusy > 5000000)
			return 0;
	}
}
