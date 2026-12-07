# In-process synchronization for Wine on Haiku (design, 2026-12-06)

## Why
Measured on old Haiku (Splitgate practice map): wineserver gets 40-48k requests/s, about 90% of them `event_op` (set/reset/pulse
event) and `select` (a wait). The server thread is busy nearly all the time, 88% of it inside the Haiku kernel (fifo wake-ups,
rw-locks, mutexes). CachyOS handles ~150k requests/s on the same game at 250 fps; per request Haiku costs ~4x more.
Linux Wine 11 avoids the server for events, mutexes and semaphores with /dev/ntsync; Haiku has no such device. We build the same
thing in user space.

## What stays the same
Wine 11 already has the seam: the server creates the sync object (`inproc_sync`), a client asks once per handle
(`get_inproc_sync_fd`) and then every operation (`linux_set_event_obj`, `linux_wait_objs`, ...) is local, keyed by an `int fd`.
We keep that code path and replace what is behind the `int`: the ntsync ioctls become calls into a small library.
Waits that include anything else (files, processes, queues) still go to the server, as on Linux.

## The library (`include/wine/haiku_sync.h`, header only, used by server and ntdll)
* One shared area (`create_area`, cloned by every process with `clone_area`) holds all state: an object table
  (event: manual/signaled; semaphore: count/max; mutex: owner/count/abandoned), and a table of wait records.
* One global spin lock in the area protects everything. Critical sections are a few hundred ns. If a holder dies the lock is
  stolen after a timeout (holder thread id is stored and checked with `get_thread_info`).
* Object id = index into the table. It replaces the unix fd in `struct inproc_sync` (the cache, handle refcounting and
  "closed but still referenced" logic of Wine stay unchanged; `close(fd)` becomes `hs_unref(id)`).
* Waiting is the ntsync driver's algorithm ported to user space: a wait record is linked into the waiter list of every object
  it waits on. Whoever changes an object (set, release, mutex unlock, abandon) walks that object's waiter list under the lock,
  completes every wait that can now succeed (consuming auto-reset events, semaphore counts, mutex ownership as the kernel driver
  does), records the result index in the wait record and releases that thread's Haiku semaphore (after unlocking).
  The waiter sleeps in `acquire_sem_etc(thread_sem, timeout)`; on wake-up, timeout or signal it re-checks its record under the lock.
  Wait-any, wait-all, alert object (APC), abandoned mutexes, pulse and absolute/relative NT timeouts follow the ntsync semantics.
* Each thread has one lazily created Haiku semaphore (owner moved to the kernel team so other teams may release it).

## Wine changes
1. `server_protocol.h` / `protocol.def` (+ regenerated handlers/trace): `get_inproc_sync_fd` and `get_inproc_alert_fd` replies get
   `sync_id`; `init_first_thread` hands out the area id instead of an fd (`inproc_device`).
2. `server/inproc_sync.c`: a `__HAIKU__` branch next to the ntsync one: create/ref/unref objects, `signal`/`reset`, `abandon_inproc_mutexes`,
   `get_inproc_device_fd()` returns a non-negative dummy once the area exists.
3. `dlls/ntdll/unix/sync.c`, `server.c`: `linux_*_obj` / `linux_wait_objs` get Haiku versions; no fd is received for sync objects.
4. Everything behind `HAIWAY_`-style opt-out env `WINE_HAIKU_NOSYNC=1` while this is new.

## Risks
* A crashed client leaks its references (slots, not memory growth beyond the table); table sizes are fixed (16k objects, 2k waits).
* A thread killed while holding the global lock: handled by the steal timeout, state may then be inconsistent.
* Old Haiku (hrev60531) and RenkuOS must both work: only semaphores, areas and atomics are used.

## Plan
1. Library + unit tests + benchmark against a fifo round trip in the Haiku VM (this step).
2. Wine integration on a branch (`haiku-user-sync`), built on shredder, counting build to confirm request rate drops.
3. Splitgate test, then Steam/Telegram/Wine regression checks, then a release.
