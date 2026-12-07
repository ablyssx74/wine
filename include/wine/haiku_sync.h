/*
 * In-process synchronization objects for Wine on Haiku (user-space replacement for /dev/ntsync)
 *
 * All state lives in one shared area. The wait logic follows the Linux ntsync driver: a wait is linked into the waiter list of
 * every object it waits on, whoever changes an object completes the waits that can now succeed and wakes the waiting thread
 * through its own Haiku semaphore. See haiku/SYNC_DESIGN.md.
 *
 * Header only; included by the server (create/signal) and by ntdll (operate/wait).
 */

#ifndef __WINE_HAIKU_SYNC_H
#define __WINE_HAIKU_SYNC_H

#ifdef __HAIKU__

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The few Haiku kernel calls used are declared here instead of including <OS.h>, which clashes with Wine's server and ntdll
 * headers (kill_thread, resume_thread, ...). The prototypes are the ones of OS.h; the constants are checked by sync-test. */
typedef int32_t sem_id;
typedef int32_t area_id;
typedef int32_t thread_id;
typedef int64_t bigtime_t;
typedef int32_t status_t;

extern area_id create_area( const char *name, void **address, uint32_t spec, size_t size, uint32_t lock, uint32_t protection );
extern area_id clone_area( const char *name, void **address, uint32_t spec, uint32_t protection, area_id source );
extern status_t delete_area( area_id id );
extern sem_id create_sem( int32_t count, const char *name );
extern status_t delete_sem( sem_id id );
extern status_t acquire_sem_etc( sem_id id, int32_t count, uint32_t flags, bigtime_t timeout );
extern status_t release_sem_etc( sem_id id, int32_t count, uint32_t flags );
extern bigtime_t system_time( void );
extern status_t snooze( bigtime_t microseconds );
extern bigtime_t real_time_clock_usecs( void );
extern thread_id find_thread( const char *name );
extern int send_signal( thread_id id, unsigned int signal );

#define HS_B_OK                0
#define HS_B_TIMED_OUT         ((int32_t)0x80000009)
#define HS_B_INTERRUPTED       ((int32_t)0x8000000A)
#define HS_B_WOULD_BLOCK       ((int32_t)0x8000000B)
#define HS_B_RELATIVE_TIMEOUT  0x8
#define HS_B_DO_NOT_RESCHEDULE 0x2
#define HS_B_INFINITE_TIMEOUT  0x7FFFFFFFFFFFFFFFLL
#define HS_B_ANY_ADDRESS       0
#define HS_B_LAZY_LOCK         1
#define HS_B_AREA_PROT         (1 | 2 | 0x100)   /* read, write, cloneable */
#define HS_B_AREA_CLONE_PROT   (1 | 2)
#define HS_PAGE_SIZE           4096

#define HS_MAX_OBJS       131072   /* a running game holds well over 10000 */
#define HS_MAX_WAITS      4096
#define HS_MAX_WAIT_OBJS  65       /* 64 objects + the alert */
#define HS_MAGIC          0x48535931
#define HS_INFINITE       INT64_MAX

enum { HS_FREE = 0, HS_EVENT = 1, HS_SEM = 2, HS_MUTEX = 3 };

/* hs_wait results */
enum { HS_OK = 0, HS_TIMEOUT = 1, HS_ABANDONED = 2, HS_ALERT = 3 };

struct hs_obj
{
    int32_t type;
    int32_t refs;
    int32_t a, b, c;       /* event: a=manual b=signaled; semaphore: a=count b=max; mutex: a=owner b=count c=abandoned */
    int32_t wait_head;     /* waiter list (node ids) */
    int32_t wait_tail;
    int32_t next_free;
};

struct hs_node { int32_t next, prev, obj; };

struct hs_wait
{
    int32_t   in_use;
    int32_t   next_free;
    int32_t   sem;
    int32_t   owner;       /* thread id for mutex ownership */
    int32_t   all;
    int32_t   count;       /* objects, the alert (if any) is the last one */
    int32_t   has_alert;
    int32_t   result;      /* -1 while pending, else index | 0x100 if abandoned */
    int32_t   objs[HS_MAX_WAIT_OBJS];
    struct hs_node nodes[HS_MAX_WAIT_OBJS];
};

struct hs_shared
{
    int32_t magic;
    volatile int32_t lock;
    volatile int32_t lock_holder;
    int32_t free_obj;
    int32_t free_wait;
    int32_t used_objs;     /* high-water mark */
    struct hs_obj  objs[HS_MAX_OBJS];
    struct hs_wait waits[HS_MAX_WAITS];
};

static struct hs_shared *hs_area_base;
static area_id           hs_area_id = -1;

/* ---- area ---- */

static inline int hs_create_area( area_id *id_ret )
{
    void *addr = NULL;
    area_id id = create_area( "wine sync", &addr, HS_B_ANY_ADDRESS, (sizeof(struct hs_shared) + HS_PAGE_SIZE - 1) & ~(size_t)(HS_PAGE_SIZE - 1),
                              HS_B_LAZY_LOCK, HS_B_AREA_PROT );
    struct hs_shared *s = addr;
    int i;

    if (id < 0) return -1;
    memset( s, 0, sizeof(*s) );
    s->magic = HS_MAGIC;
    for (i = 0; i < HS_MAX_OBJS; i++) s->objs[i].next_free = i + 1 < HS_MAX_OBJS ? i + 1 : -1;
    for (i = 0; i < HS_MAX_WAITS; i++) s->waits[i].next_free = i + 1 < HS_MAX_WAITS ? i + 1 : -1;
    s->free_obj = 0;
    s->free_wait = 0;
    hs_area_base = s;
    hs_area_id = id;
    *id_ret = id;
    return 0;
}

static inline int hs_attach_area( area_id id )
{
    void *addr = NULL;
    area_id mine = clone_area( "wine sync", &addr, HS_B_ANY_ADDRESS, HS_B_AREA_CLONE_PROT, id );

    if (mine < 0) return -1;
    if (((struct hs_shared *)addr)->magic != HS_MAGIC) { delete_area( mine ); return -1; }
    hs_area_base = addr;
    hs_area_id = id;
    return 0;
}

/* ---- lock ---- */

/* Signals stay blocked while the lock is held. Wine suspends threads and delivers APCs from signal handlers that wait for the
 * server, and the server needs this lock: a holder interrupted by one of them deadlocks every process of the prefix. */
static __thread sigset_t hs_saved_mask;

static inline void hs_lock( struct hs_shared *s )
{
    int spins = 0;
    bigtime_t start = 0, delay = 10;
    sigset_t block, old;

    sigfillset( &block );
    sigdelset( &block, SIGSEGV );
    sigdelset( &block, SIGBUS );
    sigdelset( &block, SIGILL );
    sigdelset( &block, SIGFPE );
    sigdelset( &block, SIGTRAP );
    sigdelset( &block, SIGABRT );
    pthread_sigmask( SIG_BLOCK, &block, &old );

    while (__atomic_exchange_n( &s->lock, 1, __ATOMIC_ACQUIRE ))
    {
        if (++spins < 200) continue;
        if (spins < 220) { sched_yield(); continue; }
        /* sleep, so that a stuck holder cannot make every thread burn a core */
        snooze( delay );
        if (delay < 1000) delay *= 2;
        if (!start) start = system_time();
        else if (system_time() - start > 500000)
        {
            /* held for half a second: steal the lock if the holder is gone */
            int32_t holder = s->lock_holder;
            if (holder <= 0 || send_signal( holder, 0 ) != HS_B_OK)
            {
                s->lock = 0;
                start = 0;
            }
            else start = system_time();
        }
    }
    hs_saved_mask = old;
    s->lock_holder = find_thread( NULL );
}

static inline void hs_unlock( struct hs_shared *s )
{
    sigset_t old = hs_saved_mask;

    s->lock_holder = 0;
    __atomic_store_n( &s->lock, 0, __ATOMIC_RELEASE );
    pthread_sigmask( SIG_SETMASK, &old, NULL );
}

/* ---- thread semaphore ---- */

static __thread sem_id hs_thread_sem = -1;

static inline sem_id hs_get_thread_sem( void )
{
    if (hs_thread_sem < 0)
    {
        hs_thread_sem = create_sem( 0, "wine wait" );   /* a kernel-team owner would forbid acquiring it */
    }
    return hs_thread_sem;
}

static inline void hs_thread_cleanup( void )
{
    if (hs_thread_sem >= 0) delete_sem( hs_thread_sem );
    hs_thread_sem = -1;
}

/* ---- waiter lists ---- */

#define HS_NODE_WAIT(n)  ((n) / HS_MAX_WAIT_OBJS)
#define HS_NODE_SLOT(n)  ((n) % HS_MAX_WAIT_OBJS)

static inline struct hs_node *hs_node( struct hs_shared *s, int n )
{
    return &s->waits[HS_NODE_WAIT(n)].nodes[HS_NODE_SLOT(n)];
}

static inline void hs_link( struct hs_shared *s, int obj, int n )
{
    struct hs_obj *o = &s->objs[obj];
    struct hs_node *node = hs_node( s, n );
    node->obj = obj;
    node->next = -1;
    node->prev = o->wait_tail;
    if (o->wait_tail >= 0) hs_node( s, o->wait_tail )->next = n; else o->wait_head = n;
    o->wait_tail = n;
}

static inline void hs_unlink( struct hs_shared *s, int n )
{
    struct hs_node *node = hs_node( s, n );
    struct hs_obj *o = &s->objs[node->obj];
    if (node->prev >= 0) hs_node( s, node->prev )->next = node->next; else o->wait_head = node->next;
    if (node->next >= 0) hs_node( s, node->next )->prev = node->prev; else o->wait_tail = node->prev;
    node->next = node->prev = -1;
}

/* ---- object state ---- */

static inline int hs_can_acquire( struct hs_obj *o, int32_t owner )
{
    switch (o->type)
    {
    case HS_EVENT: return o->b != 0;
    case HS_SEM:   return o->a > 0;
    case HS_MUTEX: return o->c || o->b == 0 || o->a == owner;
    }
    return 0;
}

/* returns 1 if the mutex was abandoned */
static inline int hs_acquire( struct hs_obj *o, int32_t owner )
{
    switch (o->type)
    {
    case HS_EVENT:
        if (!o->a) o->b = 0;
        break;
    case HS_SEM:
        o->a--;
        break;
    case HS_MUTEX:
        if (o->c) { o->c = 0; o->a = owner; o->b = 1; return 1; }
        if (o->b == 0) o->a = owner;
        o->b++;
        break;
    }
    return 0;
}

#define HS_WAKE_MAX 128
struct hs_wakelist { sem_id sems[HS_WAKE_MAX]; int n; };

static inline void hs_wake_add( struct hs_wakelist *w, sem_id sem )
{
    if (w->n == HS_WAKE_MAX)
    {
        int i;
        for (i = 0; i < w->n; i++) release_sem_etc( w->sems[i], 1, HS_B_DO_NOT_RESCHEDULE );
        w->n = 0;
    }
    w->sems[w->n++] = sem;
}

static inline void hs_wake_flush( struct hs_wakelist *w )
{
    int i;
    for (i = 0; i < w->n; i++) release_sem_etc( w->sems[i], 1, 0 );
    w->n = 0;
}

static inline void hs_complete( struct hs_shared *s, struct hs_wait *w, int index, int abandoned, struct hs_wakelist *wake )
{
    int wid = (int)(w - s->waits), i;
    w->result = index | (abandoned ? 0x100 : 0);
    for (i = 0; i < w->count; i++) hs_unlink( s, wid * HS_MAX_WAIT_OBJS + i );
    hs_wake_add( wake, w->sem );
}

/* object `obj` may have become signaled: complete the waits that can succeed now */
static inline void hs_satisfy( struct hs_shared *s, int obj, struct hs_wakelist *wake )
{
    struct hs_obj *o = &s->objs[obj];
    int n = o->wait_head, next;

    while (n >= 0)
    {
        struct hs_wait *w = &s->waits[HS_NODE_WAIT(n)];
        int slot = HS_NODE_SLOT(n);
        int is_alert = w->has_alert && slot == w->count - 1;
        int real = w->has_alert ? w->count - 1 : w->count;

        next = hs_node( s, n )->next;

        if (is_alert)
        {
            if (hs_can_acquire( o, w->owner )) hs_complete( s, w, real, 0, wake );
        }
        else if (!w->all)
        {
            if (hs_can_acquire( o, w->owner ))
            {
                int ab = hs_acquire( o, w->owner );
                hs_complete( s, w, slot, ab, wake );
            }
        }
        else
        {
            int i, ok = 1, ab = 0;
            for (i = 0; i < real && ok; i++) ok = hs_can_acquire( &s->objs[w->objs[i]], w->owner );
            if (ok)
            {
                for (i = 0; i < real; i++) ab |= hs_acquire( &s->objs[w->objs[i]], w->owner );
                hs_complete( s, w, 0, ab, wake );
            }
        }
        n = next;
    }
}

/* ---- object creation / lifetime ---- */

static inline int hs_new_obj( int type, int32_t a, int32_t b, int32_t c )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o;
    int id;

    hs_lock( s );
    if ((id = s->free_obj) < 0) { hs_unlock( s ); return -1; }
    o = &s->objs[id];
    s->free_obj = o->next_free;
    if (id >= s->used_objs) s->used_objs = id + 1;
    o->type = type;
    o->refs = 1;
    o->a = a; o->b = b; o->c = c;
    o->wait_head = o->wait_tail = -1;
    hs_unlock( s );
    return id;
}

static inline int hs_new_event( int manual, int signaled ) { return hs_new_obj( HS_EVENT, manual != 0, signaled != 0, 0 ); }
static inline int hs_new_sem( unsigned int initial, unsigned int max ) { return hs_new_obj( HS_SEM, initial, max, 0 ); }
static inline int hs_new_mutex( int32_t owner, unsigned int count ) { return hs_new_obj( HS_MUTEX, owner, count, 0 ); }

static inline void hs_ref( int id )
{
    __atomic_add_fetch( &hs_area_base->objs[id].refs, 1, __ATOMIC_RELAXED );
}

static inline void hs_unref( int id )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];

    if (__atomic_sub_fetch( &o->refs, 1, __ATOMIC_ACQ_REL ) != 0) return;
    hs_lock( s );
    o->type = HS_FREE;
    o->next_free = s->free_obj;
    s->free_obj = id;
    hs_unlock( s );
}

static inline int hs_type( int id ) { return hs_area_base->objs[id].type; }

/* ---- operations; each returns 0 or an errno value ---- */

static inline int hs_event_set( int id, int *prev )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];
    struct hs_wakelist wake; wake.n = 0;

    hs_lock( s );
    if (prev) *prev = o->b;
    o->b = 1;
    hs_satisfy( s, id, &wake );
    hs_unlock( s );
    hs_wake_flush( &wake );
    return 0;
}

static inline int hs_event_reset( int id, int *prev )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];

    hs_lock( s );
    if (prev) *prev = o->b;
    o->b = 0;
    hs_unlock( s );
    return 0;
}

static inline int hs_event_pulse( int id, int *prev )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];
    struct hs_wakelist wake; wake.n = 0;

    hs_lock( s );
    if (prev) *prev = o->b;
    o->b = 1;
    hs_satisfy( s, id, &wake );
    o->b = 0;
    hs_unlock( s );
    hs_wake_flush( &wake );
    return 0;
}

static inline int hs_event_read( int id, int *manual, int *signaled )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];

    hs_lock( s );
    *manual = o->a;
    *signaled = o->b;
    hs_unlock( s );
    return 0;
}

static inline int hs_sem_release( int id, unsigned int count, unsigned int *prev )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];
    struct hs_wakelist wake; wake.n = 0;
    int ret = 0;

    hs_lock( s );
    if ((uint32_t)o->a + count > (uint32_t)o->b || (uint32_t)o->a + count < count) ret = EOVERFLOW;
    else
    {
        if (prev) *prev = o->a;
        o->a += count;
        hs_satisfy( s, id, &wake );
    }
    hs_unlock( s );
    hs_wake_flush( &wake );
    return ret;
}

static inline int hs_sem_read( int id, unsigned int *count, unsigned int *max )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];

    hs_lock( s );
    *count = o->a;
    *max = o->b;
    hs_unlock( s );
    return 0;
}

/* *prev gets the recursion count before the release; ntsync semantics */
static inline int hs_mutex_unlock( int id, int32_t owner, unsigned int *prev )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];
    struct hs_wakelist wake; wake.n = 0;
    int ret = 0;

    hs_lock( s );
    if (!owner) ret = EINVAL;
    else if (o->a != owner || o->b == 0) ret = EPERM;
    else
    {
        if (prev) *prev = o->b;
        if (--o->b == 0)
        {
            o->a = 0;
            hs_satisfy( s, id, &wake );
        }
    }
    hs_unlock( s );
    hs_wake_flush( &wake );
    return ret;
}

/* ret EOWNERDEAD when abandoned */
static inline int hs_mutex_read( int id, int32_t *owner, unsigned int *count )
{
    struct hs_shared *s = hs_area_base;
    struct hs_obj *o = &s->objs[id];
    int ret = 0;

    hs_lock( s );
    *owner = o->a;
    *count = o->b;
    if (o->c) ret = EOWNERDEAD;
    hs_unlock( s );
    return ret;
}

/* a thread died: drop a wait it was still in (it would swallow later signals) and abandon its mutexes */
static inline void hs_mutex_kill( int32_t owner )
{
    struct hs_shared *s = hs_area_base;
    struct hs_wakelist wake; wake.n = 0;
    int i;

    hs_lock( s );
    for (i = 0; i < HS_MAX_WAITS; i++)
    {
        struct hs_wait *w = &s->waits[i];
        int j;
        if (!w->in_use || w->owner != owner) continue;
        if (w->result < 0) for (j = 0; j < w->count; j++) hs_unlink( s, i * HS_MAX_WAIT_OBJS + j );
        w->in_use = 0;
        w->next_free = s->free_wait;
        s->free_wait = i;
    }
    for (i = 0; i < s->used_objs; i++)
    {
        struct hs_obj *o = &s->objs[i];
        if (o->type != HS_MUTEX || o->a != owner || o->b == 0) continue;
        o->c = 1;
        o->a = 0;
        o->b = 0;
        hs_satisfy( s, i, &wake );
    }
    hs_unlock( s );
    hs_wake_flush( &wake );
}

/* ---- wait ----
 * ids: objects; alert: object id or -1; deadline: system_time() microseconds or HS_INFINITE; owner: thread id.
 * Returns HS_OK (*index = object), HS_ABANDONED (*index = object), HS_ALERT (alert signaled) or HS_TIMEOUT.
 * For all=1, *index is 0. */
static inline int hs_wait( const int *ids, int count, int all, int alert, int64_t deadline, int32_t owner, int *index )
{
    struct hs_shared *s = hs_area_base;
    struct hs_wakelist wake; wake.n = 0;
    struct hs_wait *w;
    int i, wid, result, total;
    sem_id sem;

    if (count < 0 || count > HS_MAX_WAIT_OBJS - 1) return HS_TIMEOUT;

    hs_lock( s );

    /* try to succeed right away */
    if (!all)
    {
        for (i = 0; i < count; i++)
        {
            struct hs_obj *o = &s->objs[ids[i]];
            if (hs_can_acquire( o, owner ))
            {
                int ab = hs_acquire( o, owner );
                hs_unlock( s );
                *index = i;
                return ab ? HS_ABANDONED : HS_OK;
            }
        }
    }
    else
    {
        int ok = 1;
        for (i = 0; i < count && ok; i++) ok = hs_can_acquire( &s->objs[ids[i]], owner );
        if (ok && count)
        {
            int ab = 0;
            for (i = 0; i < count; i++) ab |= hs_acquire( &s->objs[ids[i]], owner );
            hs_unlock( s );
            *index = 0;
            return ab ? HS_ABANDONED : HS_OK;
        }
    }
    if (alert >= 0 && hs_can_acquire( &s->objs[alert], owner ))
    {
        hs_unlock( s );
        *index = count;
        return HS_ALERT;
    }

    if (deadline != HS_INFINITE && deadline <= system_time())
    {
        hs_unlock( s );
        return HS_TIMEOUT;
    }

    if ((sem = hs_get_thread_sem()) < 0 || (wid = s->free_wait) < 0)
    {
        hs_unlock( s );
        return HS_TIMEOUT;
    }
    w = &s->waits[wid];
    s->free_wait = w->next_free;
    w->in_use = 1;
    w->sem = sem;
    w->owner = owner;
    w->all = all;
    w->has_alert = alert >= 0;
    total = count + (alert >= 0 ? 1 : 0);
    w->count = total;
    w->result = -1;
    for (i = 0; i < count; i++) w->objs[i] = ids[i];
    if (alert >= 0) w->objs[count] = alert;
    for (i = 0; i < total; i++) hs_link( s, w->objs[i], wid * HS_MAX_WAIT_OBJS + i );
    hs_unlock( s );

    for (;;)
    {
        bigtime_t timeout = HS_B_INFINITE_TIMEOUT;
        uint32_t flags = 0;
        status_t st;

        if (deadline != HS_INFINITE)
        {
            bigtime_t left = deadline - system_time();
            if (left < 0) left = 0;
            timeout = left;
            flags = HS_B_RELATIVE_TIMEOUT;
        }
        st = acquire_sem_etc( sem, 1, flags, timeout );

        hs_lock( s );
        if (w->result >= 0)
        {
            result = w->result;
            w->in_use = 0;
            w->next_free = s->free_wait;
            s->free_wait = wid;
            hs_unlock( s );
            if (result & 0x100) { *index = result & 0xff; return HS_ABANDONED; }
            *index = result & 0xff;
            return (alert >= 0 && *index == count) ? HS_ALERT : HS_OK;
        }
        if ((st == HS_B_TIMED_OUT && deadline != HS_INFINITE && system_time() >= deadline) ||
            (st != HS_B_OK && st != HS_B_TIMED_OUT && st != HS_B_INTERRUPTED))
        {
            for (i = 0; i < total; i++) hs_unlink( s, wid * HS_MAX_WAIT_OBJS + i );
            w->in_use = 0;
            w->next_free = s->free_wait;
            s->free_wait = wid;
            hs_unlock( s );
            return HS_TIMEOUT;
        }
        hs_unlock( s );   /* interrupted by a signal or a stale wake-up: wait again */
    }
}

#endif /* __HAIKU__ */
#endif /* __WINE_HAIKU_SYNC_H */
