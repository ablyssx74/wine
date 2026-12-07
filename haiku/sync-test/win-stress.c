/* freestanding Win64: suspend threads while they use sync objects; terminate a waiting thread */
typedef void *HANDLE; typedef unsigned long DWORD; typedef int BOOL; typedef unsigned long long u64;
#define WINAPI __stdcall
#define IMP __declspec(dllimport)
IMP HANDLE WINAPI CreateEventA(void*, BOOL, BOOL, const char*);
IMP BOOL WINAPI SetEvent(HANDLE);
IMP BOOL WINAPI ResetEvent(HANDLE);
IMP DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
IMP void WINAPI Sleep(DWORD);
IMP HANDLE WINAPI CreateThread(void*, u64, DWORD (WINAPI *)(void*), void*, DWORD, DWORD*);
IMP DWORD WINAPI SuspendThread(HANDLE);
IMP DWORD WINAPI ResumeThread(HANDLE);
IMP BOOL WINAPI TerminateThread(HANDLE, DWORD);
IMP u64 WINAPI GetTickCount64(void);
IMP HANDLE WINAPI GetStdHandle(DWORD);
IMP BOOL WINAPI WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
IMP void WINAPI ExitProcess(unsigned);
static void out(const char *s) { DWORD n = 0; while (s[n]) n++; DWORD w; WriteFile(GetStdHandle((DWORD)-11), s, n, &w, 0); }

static volatile int stop;
static volatile long loops[8];
static DWORD WINAPI spinner(void *p)
{
    HANDLE ev = CreateEventA(0, 0, 0, 0);
    long i = (long)(u64)p;
    while (!stop) { SetEvent(ev); WaitForSingleObject(ev, 1000); loops[i]++; }
    return 0;
}
static DWORD WINAPI waiter(void *p) { WaitForSingleObject((HANDLE)p, 0xFFFFFFFFul); return 0; }

void start(void)
{
    HANDLE th[8], ev, shared, t; int i, n, fails = 0;
    u64 t0 = GetTickCount64();

    for (i = 0; i < 8; i++) th[i] = CreateThread(0, 0, spinner, (void*)(u64)i, 0, 0);
    shared = CreateEventA(0, 0, 0, 0);
    for (n = 0; n < 1000; n++)
        for (i = 0; i < 8; i++)
        {
            SuspendThread(th[i]);
            SetEvent(shared); ResetEvent(shared);   /* needs the sync lock while the other thread is stopped */
            ResumeThread(th[i]);
        }
    stop = 1;
    for (i = 0; i < 8; i++) if (WaitForSingleObject(th[i], 5000) != 0 || !loops[i]) fails++;
    out(fails ? "FAIL suspend storm\n" : "PASS suspend storm\n");

    ev = CreateEventA(0, 0, 0, 0);
    for (n = 0; n < 50; n++)
    {
        t = CreateThread(0, 0, waiter, ev, 0, 0);
        Sleep(20);
        TerminateThread(t, 1);
        WaitForSingleObject(t, 5000);
        SetEvent(ev);
        if (WaitForSingleObject(ev, 100) != 0) break;
    }
    out(n < 50 ? "FAIL terminated waiter swallowed a signal\n" : "PASS terminated waiter leaves the event alone\n");
    if (n < 50) fails++;
    out(fails ? "FAILED\n" : "ALL TESTS PASSED\n");
    ExitProcess(fails != 0);
}
