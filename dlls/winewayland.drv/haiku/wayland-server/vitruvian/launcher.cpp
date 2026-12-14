// Wine Launcher: opens Windows programs, installers, shortcuts and batch files with vos-wine when they are double-clicked.
//   WineLauncher [file...]      (the file types themselves are set up by add-launcher.sh)
#include <Alert.h>
#include <Application.h>
#include <Entry.h>
#include <Message.h>
#include <Path.h>
#include <Roster.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char *kSignature = "application/x-vnd.Wine-Launcher";
static const char *kVosWine = "/usr/bin/vos-wine";

static void Launch(const char *path)
{
	const char *slash = strrchr(path, '/');
	const char *dot = strrchr(path, '.');
	// programs run directly; shortcuts, installers and scripts go through "start"
	bool program = dot != NULL && (strcasecmp(dot, ".exe") == 0 || strcasecmp(dot, ".com") == 0);

	if (access(kVosWine, X_OK) != 0) {
		(new BAlert("Wine Launcher", "Wine is not installed (vos-wine package).", "OK"))->Go();
		return;
	}
	pid_t child = fork();
	if (child == 0) {
		setsid();
		// HaiWay's socket is made there, and a program started by Tracker may not have been told where that is
		char runtime[64];
		snprintf(runtime, sizeof(runtime), "/run/user/%d", (int)getuid());
		setenv("XDG_RUNTIME_DIR", runtime, 0);
		if (slash != NULL && slash != path) {
			char folder[B_PATH_NAME_LENGTH];
			snprintf(folder, sizeof(folder), "%.*s", (int)(slash - path), path);
			chdir(folder);
		}
		if (program)
			execl(kVosWine, "vos-wine", path, (char*)NULL);
		else
			execl(kVosWine, "vos-wine", "start", "/wait", "/unix", path, (char*)NULL);
		_exit(127);
	}
	if (child < 0)
		(new BAlert("Wine Launcher", "Could not start Wine.", "OK"))->Go();
}

class LauncherApp : public BApplication {
public:
	LauncherApp() : BApplication(kSignature) {}

	void ReadyToRun() override { PostMessage(B_QUIT_REQUESTED); }

	// (both arrive before ReadyToRun)
	void RefsReceived(BMessage *message) override
	{
		entry_ref ref;
		for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++) {
			BEntry entry(&ref, true);
			BPath path;
			if (entry.GetPath(&path) == B_OK)
				Launch(path.Path());
		}
	}

	void ArgvReceived(int32 argc, char **argv) override
	{
		for (int32 i = 1; i < argc; i++) {
			char resolved[B_PATH_NAME_LENGTH];
			Launch(realpath(argv[i], resolved) != NULL ? resolved : argv[i]);
		}
	}
};

int main()
{
	LauncherApp app;
	app.Run();
	return 0;
}
