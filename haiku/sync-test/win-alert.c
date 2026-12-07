/* freestanding Win64: thread-alert waits and what is built on them (SRW locks, condition variables, WaitOnAddress) */
typedef void *HANDLE; typedef unsigned long DWORD; typedef int BOOL; typedef unsigned long long u64; typedef long NTSTATUS; typedef long long ll;
#define WINAPI __stdcall
#define IMP __declspec(dllimport)
typedef struct { void *p; } SRW; typedef struct { void *p; } CV;
IMP HANDLE WINAPI CreateThread(void*, u64, DWORD (WINAPI *)(void*), void*, DWORD, DWORD*);
IMP DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
IMP BOOL WINAPI TerminateThread(HANDLE, DWORD);
IMP DWORD WINAPI GetCurrentThreadId(void);
IMP void WINAPI Sleep(DWORD);
IMP u64 WINAPI GetTickCount64(void);
IMP HANDLE WINAPI GetStdHandle(DWORD);
IMP BOOL WINAPI WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
IMP void WINAPI ExitProcess(unsigned);
IMP void WINAPI AcquireSRWLockExclusive(SRW*);
IMP void WINAPI ReleaseSRWLockExclusive(SRW*);
IMP BOOL WINAPI SleepConditionVariableSRW(CV*, SRW*, DWORD, DWORD);
IMP void WINAPI WakeConditionVariable(CV*);
IMP NTSTATUS WINAPI NtAlertThreadByThreadId(HANDLE);
IMP NTSTATUS WINAPI NtWaitForAlertByThreadId(const void*, const ll*);
IMP NTSTATUS WINAPI RtlWaitOnAddress(const void*, const void*, u64, const ll*);
IMP void WINAPI RtlWakeAddressSingle(const void*);

static void out(const char *s) { DWORD n = 0; while (s[n]) n++; DWORD w; WriteFile(GetStdHandle((DWORD)-11), s, n, &w, 0); }
static void num(u64 v) { char b[24]; int i = 23; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); out(b + i); }
static int fails;
static void check(const char *name, int ok) { out(ok ? "PASS " : "FAIL "); out(name); out("\n"); if (!ok) fails++; }
static HANDLE me(void) { return (HANDLE)(u64)GetCurrentThreadId(); }
static void bench(const char *name, u64 ops, u64 t0) { u64 ms = GetTickCount64() - t0; out(name); out(": "); num(ops * 1000 / (ms ? ms : 1)); out(" ops/s\n"); }

static DWORD WINAPI alerter(void *p) { Sleep(100); NtAlertThreadByThreadId((HANDLE)p); return 0; }
static DWORD WINAPI forever(void *p) { int v = 0; RtlWaitOnAddress(&v, &v, 4, 0); return 0; }

static SRW lock; static CV cv; static volatile int turn, counter;
#define ROUNDS 50000
static DWORD WINAPI pong(void *p)
{
    int i;
    for (i = 0; i < ROUNDS; i++)
    {
        AcquireSRWLockExclusive(&lock);
        while (turn != 1) SleepConditionVariableSRW(&cv, &lock, 0xFFFFFFFFul, 0);
        turn = 0;
        WakeConditionVariable(&cv);
        ReleaseSRWLockExclusive(&lock);
    }
    return 0;
}
static DWORD WINAPI adder(void *p)
{
    int i;
    for (i = 0; i < 100000; i++) { AcquireSRWLockExclusive(&lock); counter++; ReleaseSRWLockExclusive(&lock); }
    return 0;
}

void start(void)
{
    HANDLE t[8]; ll rel; NTSTATUS st; u64 t0; int i;

    rel = 0; NtWaitForAlertByThreadId(0, &rel);   /* drop an alert left over from process start-up */
    rel = -2000000; t0 = GetTickCount64(); st = NtWaitForAlertByThreadId(0, &rel);
    out("status "); num(st); out(" after "); num(GetTickCount64() - t0); out(" ms\n");
    check("alert wait times out after 200 ms", st == 0x102 && GetTickCount64() - t0 >= 190 && GetTickCount64() - t0 < 400);
    rel = 0; check("zero timeout polls", NtWaitForAlertByThreadId(0, &rel) == 0x102);
    NtAlertThreadByThreadId(me()); NtAlertThreadByThreadId(me());
    rel = -10000000; check("alert before the wait is kept", NtWaitForAlertByThreadId(0, &rel) == 0x101);
    rel = -1000000; check("two alerts count once", NtWaitForAlertByThreadId(0, &rel) == 0x102);
    t[0] = CreateThread(0, 0, alerter, me(), 0, 0); t0 = GetTickCount64(); rel = -30000000;
    st = NtWaitForAlertByThreadId(0, &rel);
    check("sleeping thread is woken", st == 0x101 && GetTickCount64() - t0 < 1000);
    WaitForSingleObject(t[0], 5000);

    for (i = 0; i < 20; i++) { t[0] = CreateThread(0, 0, forever, 0, 0, 0); Sleep(10); TerminateThread(t[0], 1); WaitForSingleObject(t[0], 5000); }
    rel = -1000000; check("waits still work after terminating sleepers", NtWaitForAlertByThreadId(0, &rel) == 0x102);

    t0 = GetTickCount64();
    t[0] = CreateThread(0, 0, pong, 0, 0, 0);
    for (i = 0; i < ROUNDS; i++)
    {
        AcquireSRWLockExclusive(&lock);
        turn = 1;
        WakeConditionVariable(&cv);
        while (turn != 0) SleepConditionVariableSRW(&cv, &lock, 0xFFFFFFFFul, 0);
        ReleaseSRWLockExclusive(&lock);
    }
    check("condition variable ping-pong finishes", WaitForSingleObject(t[0], 10000) == 0);
    bench("condition variable round trips", ROUNDS, t0);

    t0 = GetTickCount64();
    for (i = 0; i < 8; i++) t[i] = CreateThread(0, 0, adder, 0, 0, 0);
    for (i = 0; i < 8; i++) WaitForSingleObject(t[i], 60000);
    check("contended SRW lock counts correctly", counter == 800000);
    bench("contended SRW lock", 800000, t0);

    out(fails ? "FAILED\n" : "ALL TESTS PASSED\n");
    ExitProcess(fails != 0);
}
