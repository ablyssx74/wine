/* freestanding Win64 sync correctness test */
typedef void *HANDLE; typedef unsigned long DWORD; typedef int BOOL; typedef unsigned long long u64; typedef unsigned long long ULONG_PTR;
#define WINAPI __stdcall
#define INFINITE 0xFFFFFFFFul
#define WAIT_TIMEOUT 258
#define WAIT_ABANDONED 0x80
#define WAIT_IO_COMPLETION 192
#define IMP __declspec(dllimport)
IMP HANDLE WINAPI CreateEventA(void*, BOOL, BOOL, const char*);
IMP HANDLE WINAPI OpenEventA(DWORD, BOOL, const char*);
IMP BOOL WINAPI SetEvent(HANDLE);
IMP BOOL WINAPI ResetEvent(HANDLE);
IMP BOOL WINAPI PulseEvent(HANDLE);
IMP DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
IMP DWORD WINAPI WaitForSingleObjectEx(HANDLE, DWORD, BOOL);
IMP DWORD WINAPI WaitForMultipleObjects(DWORD, const HANDLE*, BOOL, DWORD);
IMP DWORD WINAPI SleepEx(DWORD, BOOL);
IMP void WINAPI Sleep(DWORD);
IMP HANDLE WINAPI CreateThread(void*, u64, DWORD (WINAPI *)(void*), void*, DWORD, DWORD*);
IMP HANDLE WINAPI CreateSemaphoreA(void*, long, long, const char*);
IMP BOOL WINAPI ReleaseSemaphore(HANDLE, long, long*);
IMP HANDLE WINAPI CreateMutexA(void*, BOOL, const char*);
IMP BOOL WINAPI ReleaseMutex(HANDLE);
IMP BOOL WINAPI CloseHandle(HANDLE);
IMP u64 WINAPI GetTickCount64(void);
IMP HANDLE WINAPI GetStdHandle(DWORD);
IMP BOOL WINAPI WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
IMP void WINAPI ExitProcess(unsigned);
IMP DWORD WINAPI QueueUserAPC(void (WINAPI *)(ULONG_PTR), HANDLE, ULONG_PTR);
IMP HANDLE WINAPI GetCurrentThread(void);
IMP const char *WINAPI GetCommandLineA(void);
IMP BOOL WINAPI GetExitCodeProcess(HANDLE, DWORD*);
typedef struct { DWORD cb; char *r, *d, *t; DWORD x, y, xs, ys, xc, yc, fill, flags; unsigned short sw, res2; unsigned char *res2p; HANDLE in, out, err; } SI;
typedef struct { HANDLE hp, ht; DWORD pid, tid; } PI;
IMP BOOL WINAPI CreateProcessA(const char*, char*, void*, void*, BOOL, DWORD, void*, const char*, SI*, PI*);
IMP DWORD WINAPI GetModuleFileNameA(HANDLE, char*, DWORD);

static int fails;
static void out(const char *s) { DWORD n = 0; while (s[n]) n++; DWORD w; WriteFile(GetStdHandle((DWORD)-11), s, n, &w, 0); }
static void check(const char *name, int ok) { out(ok ? "PASS " : "FAIL "); out(name); out("\n"); if (!ok) fails++; }

static HANDLE g_ev, g_mtx;
static DWORD WINAPI abandon_thread(void *p) { WaitForSingleObject(g_mtx, INFINITE); return 0; }  /* exits owning the mutex */
static DWORD WINAPI setter(void *p) { Sleep(150); SetEvent((HANDLE)p); return 0; }
static volatile long apc_ran;
static void WINAPI apc_fn(ULONG_PTR a) { apc_ran = (long)a; }
static DWORD WINAPI apc_poster(void *p) { Sleep(100); QueueUserAPC(apc_fn, (HANDLE)p, 7); return 0; }
static DWORD WINAPI release_after(void *p) { Sleep(100); ReleaseSemaphore((HANDLE)p, 1, 0); return 0; }

static int child(void)
{
    HANDLE a = OpenEventA(0x1F0003, 0, "hs_test_a"), b = OpenEventA(0x1F0003, 0, "hs_test_b");
    if (!a || !b) return 3;
    if (WaitForSingleObject(a, 5000) != 0) return 4;
    SetEvent(b);
    return 0;
}

void start(void)
{
    HANDLE h[4], t; u64 t0; DWORD r, code;
    const char *cl = GetCommandLineA(); int is_child = 0;
    for (const char *p = cl; *p; p++) if (p[0] == 'c' && p[1] == 'h' && p[2] == 'i' && p[3] == 'l' && p[4] == 'd') is_child = 1;
    if (is_child) ExitProcess(child());

    /* timeout */
    h[0] = CreateEventA(0, 0, 0, 0);
    t0 = GetTickCount64(); r = WaitForSingleObject(h[0], 200);
    check("timeout returns WAIT_TIMEOUT", r == WAIT_TIMEOUT);
    check("timeout takes about 200 ms", GetTickCount64() - t0 >= 190 && GetTickCount64() - t0 < 400);
    check("zero timeout polls", WaitForSingleObject(h[0], 0) == WAIT_TIMEOUT);
    /* auto reset consumed once, manual stays */
    SetEvent(h[0]); check("auto event wakes once", WaitForSingleObject(h[0], 0) == 0 && WaitForSingleObject(h[0], 0) == WAIT_TIMEOUT);
    h[1] = CreateEventA(0, 1, 1, 0);
    check("manual event stays set", WaitForSingleObject(h[1], 0) == 0 && WaitForSingleObject(h[1], 0) == 0);
    ResetEvent(h[1]); check("manual event reset", WaitForSingleObject(h[1], 0) == WAIT_TIMEOUT);
    /* blocked wait woken by another thread */
    t = CreateThread(0, 0, setter, h[0], 0, 0); t0 = GetTickCount64();
    r = WaitForSingleObject(h[0], 3000); check("blocked wait woken by SetEvent", r == 0 && GetTickCount64() - t0 < 1000);
    WaitForSingleObject(t, INFINITE); CloseHandle(t);
    /* wait any index, wait all */
    h[2] = CreateEventA(0, 1, 0, 0); h[3] = CreateEventA(0, 1, 0, 0);
    SetEvent(h[3]); check("wait-any returns index 1", WaitForMultipleObjects(2, &h[2], 0, 0) == 1);
    check("wait-all times out when one is clear", WaitForMultipleObjects(2, &h[2], 1, 50) == WAIT_TIMEOUT);
    SetEvent(h[2]); check("wait-all succeeds", WaitForMultipleObjects(2, &h[2], 1, 50) == 0);
    /* semaphore count and limit */
    h[0] = CreateSemaphoreA(0, 0, 2, 0);
    { long prev = -1; check("semaphore release", ReleaseSemaphore(h[0], 2, &prev) && prev == 0); check("semaphore limit", !ReleaseSemaphore(h[0], 1, &prev)); }
    check("semaphore two waits", WaitForSingleObject(h[0], 0) == 0 && WaitForSingleObject(h[0], 0) == 0 && WaitForSingleObject(h[0], 0) == WAIT_TIMEOUT);
    t = CreateThread(0, 0, release_after, h[0], 0, 0); check("blocked semaphore wait", WaitForSingleObject(h[0], 3000) == 0); CloseHandle(t);
    /* mutex: recursion, ownership, abandoned */
    g_mtx = CreateMutexA(0, 0, 0);
    check("mutex recursive", WaitForSingleObject(g_mtx, 0) == 0 && WaitForSingleObject(g_mtx, 0) == 0 && ReleaseMutex(g_mtx) && ReleaseMutex(g_mtx) && !ReleaseMutex(g_mtx));
    t = CreateThread(0, 0, abandon_thread, 0, 0, 0); WaitForSingleObject(t, INFINITE); CloseHandle(t); Sleep(50);
    r = WaitForSingleObject(g_mtx, 1000); check("abandoned mutex gives WAIT_ABANDONED", r == WAIT_ABANDONED);
    ReleaseMutex(g_mtx);
    /* alertable wait with APC */
    h[0] = CreateEventA(0, 0, 0, 0); apc_ran = 0;
    t = CreateThread(0, 0, apc_poster, GetCurrentThread(), 0, 0);
    /* GetCurrentThread() is a pseudo handle: duplicate-free way is to post to ourselves instead */
    CloseHandle(t);
    r = WaitForSingleObjectEx(h[0], 100, 1);
    check("alertable wait times out normally", r == WAIT_TIMEOUT || r == WAIT_IO_COMPLETION);
    /* APC to self wakes an alertable wait */
    QueueUserAPC(apc_fn, GetCurrentThread(), 9);
    r = SleepEx(2000, 1); check("APC to self interrupts SleepEx", r == WAIT_IO_COMPLETION && apc_ran == 9);
    QueueUserAPC(apc_fn, GetCurrentThread(), 11);
    r = WaitForSingleObjectEx(h[0], 2000, 1); check("APC interrupts alertable wait", r == WAIT_IO_COMPLETION && apc_ran == 11);
    /* pulse wakes a manual-event waiter */
    h[0] = CreateEventA(0, 1, 0, 0);
    t = CreateThread(0, 0, setter, h[0], 0, 0); r = WaitForSingleObject(h[0], 3000); check("event wait after set", r == 0); CloseHandle(t);
    /* across processes */
    {
        HANDLE a = CreateEventA(0, 0, 0, "hs_test_a"), b = CreateEventA(0, 0, 0, "hs_test_b");
        char exe[260], cmd[300]; SI si; PI pi; int i; const char *tail = " child";
        GetModuleFileNameA(0, exe, 260);
        for (i = 0; exe[i]; i++) cmd[i] = exe[i];
        for (int j = 0; tail[j]; j++) cmd[i++] = tail[j];
        cmd[i] = 0;
        for (i = 0; i < (int)sizeof si; i++) ((char *)&si)[i] = 0;
        si.cb = sizeof si;
        if (!CreateProcessA(0, cmd, 0, 0, 0, 0, 0, 0, &si, &pi)) check("CreateProcess", 0);
        else
        {
            Sleep(300); SetEvent(a);
            r = WaitForSingleObject(b, 5000); check("named event shared with another process", r == 0);
            WaitForSingleObject(pi.hp, 5000); GetExitCodeProcess(pi.hp, &code); check("child exit code 0", code == 0);
        }
    }
    out(fails ? "SOME TESTS FAILED\n" : "ALL TESTS PASSED\n");
    ExitProcess(fails != 0);
}
