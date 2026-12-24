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

#include <atomic>
#include <new>
#include <string>
#include <vector>

#include <Application.h>
#include <Looper.h>
#include <MessageFilter.h>
#include <String.h>

#include <wayland-server-core.h>

#include "WaylandServer.h"
#include "WaylandEnv.h"
#include "HaikuDmabuf.h"
#include "HaikuPresentation.h"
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
		&& HaikuPresentationGlobal::Create(gDisplay) != NULL
		&& HaikuOutputGlobal::Create(gDisplay) != NULL
		&& HaikuDataDeviceManagerGlobal::Create(gDisplay) != NULL
		&& (getenv("HAIWAY_NO_DMABUF") != NULL || HaikuDmabufGlobal::Create(gDisplay) != NULL)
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

// Shutdown and reboot, for Windows programs (other programs: EndProgram() below). The registrar asks every application to quit: a "no", or no answer in 3 seconds, stops it (or gets the
// server killed, and unsaved work with it). Windows programs are asked the way Windows asks them, so that they can save and
// close; the answer is yes only if all of them agreed in time. A program that shows a question of its own stays, with the
// question, and the shutdown is called off.
static std::atomic<bool> gProgramRunning(false);
static std::atomic<pid_t> gEnder(-1);
static std::atomic<int> gEnderStatus(0);
static std::atomic<pid_t> gProgram(-1);
static bool gIsFirefox = false;
static bool gIsWine = false;
static BString gWine;	// the folder of Wine's programs, with its slash

static bool EndSession()
{
	// (one that is still waiting for an answer from the last time is waited for again)
	if (gEnder < 0) {
		pid_t child = fork();
		if (child == 0) {
			// Once all windows have agreed, the Wine server is stopped in its orderly way, which writes the registry.
			// (not "wineboot --kill": the server crashes then, and what was set since its last save is lost)
			BString wineboot(gWine), wineserver(gWine);
			wineboot << "wineboot";
			wineserver << "wineserver";
			execl("/bin/sh", "sh", "-c", "\"$0\" --end-session --shutdown || exit 1; \"$1\" -k2; exit 0",
				wineboot.String(), wineserver.String(), (char*)NULL);
			_exit(127);
		}
		if (child < 0)
			return false;
		gEnder = child;
	}
	for (bigtime_t until = system_time() + 2500000; gEnder >= 0 && system_time() < until;)
		snooze(10000);
	return gEnder < 0 && WIFEXITED(gEnderStatus) && WEXITSTATUS(gEnderStatus) == 0;
}

// Any other program. Its windows cannot answer at once (a close is only a request to a Wayland program), so the plain
// quit of this application always said no, and that called the shutdown off. Firefox is told to quit the way the system
// tells it (SIGTERM), which keeps all its windows and tabs for the next start. Other programs get their windows' close
// button pressed, so that they can ask about unsaved work. The answer is yes once nothing is left to lose.
static void CloseToplevel(struct wl_resource *resource)
{
	wl_resource_post_event(resource, 1);	// xdg_toplevel.close
}

static enum wl_iterator_result CloseIfToplevel(struct wl_resource *resource, void *)
{
	if (strcmp(wl_resource_get_class(resource), "xdg_toplevel") == 0)
		CloseToplevel(resource);
	return WL_ITERATOR_CONTINUE;
}

static bool EndProgram()
{
	const pid_t program = gProgramRunning ? (pid_t)gProgram : -1;
	if (gIsFirefox && program > 0)
		kill(program, SIGTERM);
	else {
		gServerHandler.LockLooper();
		struct wl_client *client;
		wl_client_for_each(client, wl_display_get_client_list(gDisplay))
			wl_client_for_each_resource(client, CloseIfToplevel, NULL);
		wl_display_flush_clients(gDisplay);
		gServerHandler.UnlockLooper();
	}

	bool windows = true;
	for (bigtime_t until = system_time() + 2500000; system_time() < until; snooze(10000)) {
		gServerHandler.LockLooper();
		windows = Toplevels() > 0;
		gServerHandler.UnlockLooper();
		// (Firefox is waited for to the end: it is still writing after its windows are gone)
		if (!windows && !(gIsFirefox && gProgramRunning))
			return true;
	}
	return !windows;
}

static filter_result ShutdownRequest(BMessage *message, BHandler **, BMessageFilter *)
{
	bool shutdown = false;
	if (message->FindBool("_shutdown_", &shutdown) != B_OK || !shutdown)
		return B_DISPATCH_MESSAGE;

	gServerHandler.LockLooper();
	// (asked after another program's server has ended the session: a second wineboot would only start Wine again)
	bool gone = !gProgramRunning && Toplevels() == 0;
	gServerHandler.UnlockLooper();
	bool agreed = gone || (gIsWine ? EndSession() : EndProgram());

	BMessage reply(B_REPLY);
	reply.AddBool("result", agreed);
	reply.AddInt32("thread", be_app->Thread());
	message->SendReply(&reply);
	// (a program still writing keeps its display until it has ended)
	if (agreed && (gIsWine || !gProgramRunning))
		_exit(0);
	return B_SKIP_MESSAGE;
}

// "/usr/lib/vos-wine/bin/wine" -> "/usr/lib/vos-wine/bin/", "wine" -> "" from the PATH, which sh takes as well
static void FindWine(const char *wine)
{
	const char *slash = strrchr(wine, '/');
	const char *name = slash != NULL ? slash + 1 : wine;
	if (strcmp(name, "wine") == 0) {
		gWine.SetTo(wine, name - wine);
		gIsWine = true;
	}
}

// What this server was started for is kept beside it (<server>.run: the folder, then vos-wine's arguments, each ended by a
// 0). A server started with nothing to run, from the dock or from the Deskbar's recent programs, is the copy named after a
// program: it runs that program again, through vos-wine, which sets up what the program needs.
static void RememberProgram(const char *server, int count, char **args)
{
	char folder[B_PATH_NAME_LENGTH];
	FILE *file = getcwd(folder, sizeof(folder)) != NULL ? fopen((BString(server) << ".run").String(), "w") : NULL;
	if (file == NULL)
		return;
	fwrite(folder, 1, strlen(folder) + 1, file);
	for (int i = 0; i < count; i++)
		fwrite(args[i], 1, strlen(args[i]) + 1, file);
	fclose(file);
}

static void RunAgain(const char *server)
{
	FILE *file = fopen((BString(server) << ".run").String(), "r");
	if (file == NULL)
		return;
	std::vector<std::string> saved;
	std::string one;
	for (int c; (c = fgetc(file)) != EOF;) {
		if (c != 0) {
			one += (char)c;
			continue;
		}
		saved.push_back(one);
		one.clear();
	}
	fclose(file);
	if (saved.size() < 2)
		return;
	std::vector<char*> args = {(char*)"vos-wine"};
	for (size_t i = 1; i < saved.size(); i++)
		args.push_back((char*)saved[i].c_str());
	args.push_back(NULL);
	if (chdir(saved[0].c_str()) != 0)
		chdir("/");
	// (the same process goes on as the server again, so whoever started it still knows it)
	execv("/usr/bin/vos-wine", args.data());
}

// Whether a client is connected that is not one of Wine's own background processes (the desktop and services it starts
// by itself stay as long as any Windows program does, another server's included).
static bool ProgramConnected()
{
	struct wl_client *client;
	wl_client_for_each(client, wl_display_get_client_list(gDisplay)) {
		pid_t pid = 0;
		wl_client_get_credentials(client, &pid, NULL, NULL);
		char path[64], command[64] = {};
		snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);
		FILE *file = fopen(path, "r");
		if (file == NULL)
			continue;
		const size_t length = fread(command, 1, sizeof(command) - 1, file);
		fclose(file);
		if (length > 0 && strncasecmp(command, "C:\\windows\\system32\\", 20) != 0)
			return true;
	}
	return false;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (argc == 1)
		RunAgain(argv[0]);
	UseProgramIcon(argc, argv);
	new Application(Signature(argv[0]).String());
	if (argc > 1) {
		FindWine(argv[1]);
		const char *name = strrchr(argv[1], '/');
		gIsFirefox = strncmp(name != NULL ? name + 1 : argv[1], "firefox", 7) == 0;
	}
	if (gIsWine && argc > 2)
		RememberProgram(argv[0], argc - 2, argv + 2);
	be_app->AddCommonFilter(new BMessageFilter(B_QUIT_REQUESTED, ShutdownRequest));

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

	setenv("WAYLAND_DISPLAY", socket, 1);
	pid_t program = argc > 1 ? fork() : -1;
	gProgram = program;
	gProgramRunning = program > 0;
	if (program == 0) {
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
		int status;
		for (pid_t ended; (ended = waitpid(-1, &status, WNOHANG)) > 0;) {
			if (ended == program) {
				program = -1;
				gProgramRunning = false;
			} else if (ended == gEnder) {
				gEnderStatus = status;
				gEnder = -1;
			}
		}
		if (windows)
			lastBusy = system_time();
		else if (system_time() - lastBusy > 5000000) {
			// A program may still be there with no window up: Steam starts itself anew and takes longer than this to
			// show one, and leaving then ended it.
			gServerHandler.LockLooper();
			const bool connected = ProgramConnected();
			gServerHandler.UnlockLooper();
			if (!connected)
				return 0;
			lastBusy = system_time();
		}
	}
}
