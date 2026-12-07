/* Unit tests and benchmark for include/wine/haiku_sync.h. Build on Haiku: gcc -O2 -I../../include -o hstest test.c -lroot */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <OS.h>
#include "wine/haiku_sync.h"
_Static_assert( HS_B_TIMED_OUT == B_TIMED_OUT && HS_B_INTERRUPTED == B_INTERRUPTED && HS_B_WOULD_BLOCK == B_WOULD_BLOCK && HS_B_RELATIVE_TIMEOUT == B_RELATIVE_TIMEOUT && HS_B_DO_NOT_RESCHEDULE == B_DO_NOT_RESCHEDULE && HS_B_LAZY_LOCK == B_LAZY_LOCK && HS_B_AREA_PROT == (B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA) && HS_PAGE_SIZE == B_PAGE_SIZE && HS_B_INFINITE_TIMEOUT == B_INFINITE_TIMEOUT, "constants" );

static int failures;
#define CHECK(c) do { if (getenv("HSV")) printf("line %d\n", __LINE__); if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static int64_t now_us(void) { return system_time(); }
static int64_t dl(int64_t ms) { return now_us() + ms * 1000; }

static void *setter_thread( void *arg )
{
    int id = *(int *)arg;
    snooze( 50000 );
    hs_event_set( id, NULL );
    return NULL;
}

static void *pulse_waiter( void *arg )
{
    int idx;
    int r = hs_wait( (int *)arg, 1, 0, -1, dl( 2000 ), find_thread( NULL ), &idx );
    if (r != HS_OK) { printf( "FAIL pulse waiter %d\n", r ); failures++; }
    return NULL;
}

static void unit(void)
{
    int idx = -1, prev, ids[4], r;
    unsigned int up;
    int ev_auto = hs_new_event( 0, 1 ), ev_man = hs_new_event( 1, 0 ), sem = hs_new_sem( 2, 3 ), mtx = hs_new_mutex( 0, 0 );
    int alert = hs_new_event( 1, 0 );
    pthread_t th;
    int32_t me = find_thread( NULL ), own; unsigned int cnt;

    /* auto-reset event consumed by one wait */
    CHECK( hs_wait( &ev_auto, 1, 0, -1, 0, me, &idx ) == HS_OK && idx == 0 );
    CHECK( hs_wait( &ev_auto, 1, 0, -1, 0, me, &idx ) == HS_TIMEOUT );
    /* manual event stays signaled */
    hs_event_set( ev_man, &prev ); CHECK( prev == 0 );
    CHECK( hs_wait( &ev_man, 1, 0, -1, 0, me, &idx ) == HS_OK );
    CHECK( hs_wait( &ev_man, 1, 0, -1, 0, me, &idx ) == HS_OK );
    hs_event_reset( ev_man, &prev ); CHECK( prev == 1 );
    CHECK( hs_wait( &ev_man, 1, 0, -1, 0, me, &idx ) == HS_TIMEOUT );
    /* semaphore */
    CHECK( hs_wait( &sem, 1, 0, -1, 0, me, &idx ) == HS_OK );
    CHECK( hs_wait( &sem, 1, 0, -1, 0, me, &idx ) == HS_OK );
    CHECK( hs_wait( &sem, 1, 0, -1, 0, me, &idx ) == HS_TIMEOUT );
    CHECK( hs_sem_release( sem, 2, &up ) == 0 && up == 0 );
    CHECK( hs_sem_release( sem, 2, &up ) == EOVERFLOW );
    hs_sem_read( sem, &up, &cnt ); CHECK( up == 2 && cnt == 3 );
    /* mutex recursion and ownership */
    CHECK( hs_wait( &mtx, 1, 0, -1, 0, me, &idx ) == HS_OK );
    CHECK( hs_wait( &mtx, 1, 0, -1, 0, me, &idx ) == HS_OK );
    CHECK( hs_mutex_unlock( mtx, me, &up ) == 0 && up == 2 );
    CHECK( hs_mutex_unlock( mtx, me + 1, &up ) == EPERM );
    CHECK( hs_mutex_unlock( mtx, me, &up ) == 0 && up == 1 );
    CHECK( hs_mutex_unlock( mtx, me, &up ) == EPERM );
    /* abandoned mutex */
    CHECK( hs_wait( &mtx, 1, 0, -1, 0, 4242, &idx ) == HS_OK );
    hs_mutex_kill( 4242 );
    CHECK( hs_mutex_read( mtx, &own, &cnt ) == EOWNERDEAD );
    CHECK( hs_wait( &mtx, 1, 0, -1, 0, me, &idx ) == HS_ABANDONED && idx == 0 );
    CHECK( hs_mutex_unlock( mtx, me, &up ) == 0 );
    /* wait any order, wait all */
    hs_event_set( ev_man, NULL ); hs_event_set( ev_auto, NULL );
    ids[0] = ev_auto; ids[1] = ev_man;
    CHECK( hs_wait( ids, 2, 0, -1, 0, me, &idx ) == HS_OK && idx == 0 );   /* auto first, consumed */
    CHECK( hs_wait( ids, 2, 1, -1, 0, me, &idx ) == HS_TIMEOUT );          /* auto no longer signaled */
    hs_event_set( ev_auto, NULL );
    CHECK( hs_wait( ids, 2, 1, -1, 0, me, &idx ) == HS_OK );
    CHECK( hs_wait( &ev_auto, 1, 0, -1, 0, me, &idx ) == HS_TIMEOUT );     /* wait-all consumed it */
    hs_event_reset( ev_man, NULL );
    /* alert */
    hs_event_set( alert, NULL );
    CHECK( hs_wait( &ev_man, 1, 0, alert, 0, me, &idx ) == HS_ALERT && idx == 1 );
    hs_event_reset( alert, NULL );
    /* blocking wait woken by another thread, with timeout first */
    r = hs_wait( &ev_man, 1, 0, -1, dl( 30 ), me, &idx ); CHECK( r == HS_TIMEOUT );
    pthread_create( &th, NULL, setter_thread, &ev_man );
    r = hs_wait( &ev_man, 1, 0, -1, HS_INFINITE, me, &idx ); CHECK( r == HS_OK && idx == 0 );
    pthread_join( th, NULL );
    hs_event_reset( ev_man, NULL );
    /* pulse wakes a waiter and leaves the event reset */
    {
        int e = hs_new_event( 1, 0 );
        pthread_create( &th, NULL, pulse_waiter, &e );
        snooze( 50000 );
        hs_event_pulse( e, &prev );
        pthread_join( th, NULL );
        CHECK( hs_wait( &e, 1, 0, -1, 0, me, &idx ) == HS_TIMEOUT );
    }
    printf( "unit tests done, %d failures\n", failures );
}

/* ---- benchmark ---- */

struct pp { int a, b; int n; };

static void *pp_thread( void *arg )
{
    struct pp *p = arg;
    int me = find_thread( NULL ), idx, i;
    for (i = 0; i < p->n; i++)
    {
        hs_wait( &p->a, 1, 0, -1, HS_INFINITE, me, &idx );
        hs_event_set( p->b, NULL );
    }
    return NULL;
}

static void bench_events(int n)
{
    struct pp p = { hs_new_event( 0, 0 ), hs_new_event( 0, 0 ), n };
    pthread_t th;
    int me = find_thread( NULL ), idx, i;
    int64_t t0;

    pthread_create( &th, NULL, pp_thread, &p );
    t0 = now_us();
    for (i = 0; i < n; i++)
    {
        hs_event_set( p.a, NULL );
        hs_wait( &p.b, 1, 0, -1, HS_INFINITE, me, &idx );
    }
    printf( "hs event ping-pong: %d round trips, %.2f us each\n", n, (double)(now_us() - t0) / n );
    pthread_join( th, NULL );
}

static void *pipe_server( void *arg )
{
    int *fds = arg;   /* req read, rep write */
    char c;
    while (read( fds[0], &c, 1 ) == 1) write( fds[1], &c, 1 );
    return NULL;
}

static void bench_pipes(int n)
{
    int req[2], rep[2], fds[2], i;
    pthread_t th;
    char c = 'x';
    int64_t t0;

    pipe( req ); pipe( rep );
    fds[0] = req[0]; fds[1] = rep[1];
    pthread_create( &th, NULL, pipe_server, fds );
    t0 = now_us();
    for (i = 0; i < n; i++) { write( req[1], &c, 1 ); read( rep[0], &c, 1 ); }
    printf( "pipe request/reply (wineserver-like): %d round trips, %.2f us each\n", n, (double)(now_us() - t0) / n );
    close( req[1] );
    pthread_join( th, NULL );
}

static void bench_uncontended(int n)
{
    int e = hs_new_event( 0, 0 ), i, me = find_thread( NULL ), idx;
    int64_t t0 = now_us();
    for (i = 0; i < n; i++) { hs_event_set( e, NULL ); hs_wait( &e, 1, 0, -1, 0, me, &idx ); }
    printf( "uncontended set+wait: %.3f us per pair\n", (double)(now_us() - t0) / n );
}

/* two teams: the child attaches the area by id and answers */
static void bench_teams(int n)
{
    int a = hs_new_event( 0, 0 ), b = hs_new_event( 0, 0 ), i, idx, me = find_thread( NULL );
    pid_t pid = fork();
    int64_t t0;

    if (pid == 0)
    {
        void *old = hs_area_base;
        hs_thread_sem = -1;   /* forked copy of the parent thread semaphore must not be shared */
        (void)old;
        if (hs_attach_area( hs_area_id )) { fprintf( stderr, "attach failed\n" ); _exit( 3 ); }
        fprintf( stderr, "child attached\n" );
        me = find_thread( NULL );
        for (i = 0; i < n; i++)
        {
            hs_wait( &a, 1, 0, -1, HS_INFINITE, me, &idx );
            hs_event_set( b, NULL );
        }
        _exit( 0 );
    }
    snooze( 100000 );
    t0 = now_us();
    for (i = 0; i < n; i++)
    {
        hs_event_set( a, NULL );
        hs_wait( &b, 1, 0, -1, HS_INFINITE, me, &idx );
    }
    printf( "hs event ping-pong across two teams: %.2f us each\n", (double)(now_us() - t0) / n );
    waitpid( pid, NULL, 0 );
}

int main( int argc, char **argv )
{
    area_id id;
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (hs_create_area( &id )) { printf( "create_area failed\n" ); return 1; }
    if (argc > 1) { bench_teams( 2000 ); return 0; }
    unit();
    bench_uncontended( 1000000 );
    bench_events( 100000 );
    bench_pipes( 100000 );
    bench_teams( 50000 );
    return failures != 0;
}
