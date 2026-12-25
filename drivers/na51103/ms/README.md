# open_ms (vendor `hdal/kflow_common/ms/ms.ko`, v2.58)

The HDAL **memory service**. Two halves:

- **object caches** (`ms_cache_*`) and small allocations
  (`ms_zalloc`/`ms_free`): fixed-size objects for the job structures of
  em, usr_proc, `kflow_videoenc`, `kflow_audio`, `kflow_gfx`, `gs` and
  `vpd`. **Implemented.**
- **video buffer pools** (`ms_pool_*`, `ms_*_buf_*`, ...): the fixed-size
  and variable-length pools that gs creates over the DDR areas vpd
  configures, the buffers gs and the entities pass along, the user
  buffers of `/dev/ms`. **Implemented** (ms_pool_core.c: allocator,
  host-tested; ms_pool.c: locking, mapping, exports, ioctls, /proc).

Load order (`Load_NT98331`): after `open_log`, before `open_em`:
`insmod open_ms.ko max_channels=4`. Prototypes:
[`include/kflow_common/ms.h`](../include/kflow_common/ms.h).

## Object caches

`ms_cache_create(size, reserve_count, can_extend, name)` preallocates
`reserve_count` objects in one block (vmalloc above 4 MiB). Objects are
taken with `ms_cache_alloc(cache, size)` — `size` must be the creation
size (as in the vendor module) — from any context, and returned with
`ms_cache_free()` (1 on success, 0 for a bad cache or object, including a
double free). Contents are not cleared.

When the cache is empty and `can_extend` is set (ignored for objects of
32 KiB and more) an object is allocated on the spot (GFP_ATOMIC). Once
the free objects drop below `reserve * (100 - threshold) / 100`, a work
item adds `reserve * extend / 100` objects (`ms_cache_config(cache,
threshold, extend)`, default 90 and 20, minimum 1 each). Objects added
after creation stay in the cache until it is destroyed.

`ms_cache_alloc_with_key()` / `ms_cache_free_with_key()` share an object
in use under a 64-bit key, with an access count, a constructor on first
allocation and a destructor on the last free.

`cache_run_cnt_alarm` (module parameter): warn when more than this many
objects of one cache are in use (0: off).

## Buffer pools

How the vendor module behaves is in
[docs/em-ms.md](../docs/em-ms.md#ms-pools); this is what open_ms does.

- **Pools.** `ms_pool_create(handles, n, attrs, flags, start_pa)`: the fixed
  attributes of one call make one ("hybrid") pool with up to 4 names, the
  variable ones another, each over `[start_pa, start_pa + sum of sizes)`.
  The first pool named `common*` of a DDR is its spare pool. The range is
  mapped once: kernel lowmem is used through the linear map, highmem pages
  are `vmap()`ed, memory outside the kernel's (reserved for media) is
  `memremap(MEMREMAP_WB)`ed.
- **Fixed layouts** (`ms_fixed_pool_layout_change`): the descriptors of all
  entries are merged by size, sorted ascending and laid out from the pool
  start, each buffer 256-aligned. Too big: counts scaled down (at least 1
  each), else -1. The previous layout stays as "old"; buffers still held
  keep their layout alive. A layout buffer is handed out only when no
  buffer in use overlaps it.
- **Fixed allocation**: the exact size in the current layout (by-user
  pools also a bigger one whose `range` slack covers it), else out of
  layout from the top of the pool above the layouts, else from the spare
  pool when allowed (`can_from_spare`: set by a layout change with gs
  version > 1 unless flag 0x4, cleared by `ms_notify_fromGs` once gs caught
  up unless flag 0x8), else (job of an older version) the old layout.
- **Waiting**: `ms_fixed_buf_start_to_wait(pools[2], sizes[2], priv, user,
  cb)` registers the job (in both pools for a two-pool wait). After a
  free, the first waiter whose buffer(s) can now be had is called once,
  `cb(priv, size)`, with no ms lock held: at once for frees by gs
  (`MS_GS`), from a work item for the others and after a layout change.
  `ms_two_fixed_buf_cancel_wait` removes it (1, or -1 if not waiting).
- **Variable pools**: slots `{size, window, slot_id}` sorted by size, the
  first page-aligned; slot below 20 KiB or window below 4 KiB refused;
  too big: scaled, then cut to the windows, else -1. A request is in a slot
  only when its size equals the slot's window; one uncompleted buffer per
  slot; the buffer goes after the last one (ring), else from the slot
  start. With the ring-buffer state on (`ms_set_varlen_pool_ringbuf_state`,
  ioctl 8), page granularity and a buffer may wrap into two fragments
  (`ms_get_buf_pa_idx(h, 1)`, `ms_get_varbuf_size(h, 1)`). Otherwise, or
  when the slot is full, out of layout, then the spare pool; an
  `enc_out_ddr*` pool retries once with half the size. `*need_realloc == 0`
  on input is a probe: nothing allocated, NULL returned, the flag set to 1.
  Completion shrinks each fragment to its size rounded up to a page; a
  buffer freed uncompleted is completed with one page; an emptied slot
  restarts its ring.
- **References**: a buffer has an owner tag mask and a count.
  `ms_reserve_buffer(pa, tag, ddr, fd)` (a pa anywhere in a fixed buffer)
  returns the new count; a tag already holding it is refused; path tags
  (bits 24..31) set push-in/push-out owner bits by fd 0xFEFEFEF0/1 and an
  output already pushed or held by a driver is refused.
  `ms_release_buffer(pa, ...)`, `ms_release_varlen_buffer(pa, ...)` (exact
  pa) and `ms_buf_free(header, tag)` drop one reference of a tag holding it
  (tag 0x2 may drop any fixed buffer, as in the vendor module).
- **User buffers** (`/dev/ms` alloc, tag `MS_USR` or `MS_LIB`, fd
  `MS_USR_FD`) are listed per DDR; `ms_clear_all_blk`/`ms_clear_pool_blk`
  free those held by `MS_LIB`; `ms_query_reserve_buf_fd(_by_pool)` report
  the fds of the pushed ones (`n`/NULL first to count).

## /dev/ms

Values are AArch32 / AArch64: addresses and user pointers in the
structures are `unsigned long`, as the vendor's aarch64 ms.ko (v2.63)
reads them (`ms_usr_buffer_info_t` 64 / 88 bytes, addr_pa2 at 16 / 32).
The 64-bit build adds `USR_MS_GET_POOL_LAYOUT` and has no
`USR_MS_SET_RINGBUF_STATE` (an AHB v2.57 addition); both are served in
either width. Physical addresses above 4 GiB are refused (the pools are
in the first GiB).

| cmd | | argument |
|---|---|---|
| 0xC0604D01 / 0xC0784D01 `USR_MS_ALLOC_BUFFER` | fixed buffer from pool_name/ddr_id; only addr_pa is written back | `ms_usr_alloc_info_t` (SDK struct + `user_name[32]`) |
| 0xC0604D02 / 0xC0784D02 `USR_MS_FREE_BUFFER` | free by addr_pa/ddr_id with alloc_tag | same |
| 0xC02C4D03 / 0xC0304D03 `USR_MS_GET_BUFFER_SZ` | bytes from addr_pa to the end of its buffer, into free_size | `ms_usr_query_size_t` |
| 0xC02C4D04 / 0xC0304D04 `USR_MS_POOL_LAYOUT` | user fixed layout (<= 64 sizes, no buffer in use), or `user_del_layout` to give the pool back to gs | `ms_user_fixed_pool_layout_t` |
| 0xC0284D05 / 0xC0304D05 `USR_MS_GET_POOL_BUF_INFO` | `{pa, size}` of the buffers in use, count back in buf_info_nr | `ms_user_pool_buf_info_t` |
| 0xC02C4D06 / 0xC0304D06 `USR_MS_GET_POOL_SIZE` | pool's total size into free_size (`ms_ioctl_user_get_pool_size`) | `ms_usr_query_size_t` |
| 0xC0284D07 / 0xC0304D07 `USR_MS_GET_POOL_LAYOUT` | the fixed pool's current layout: up to layout_nr 16-byte `{size, nr, range, 0}` entries, the count back in layout_nr (AArch64 vendor build v2.63; inferred from its handler) | `ms_user_get_pool_layout_t` |
| 0xC0244D08 `USR_MS_SET_RINGBUF_STATE` | ring state of the variable pools whose name matches pool_name minus its last 2 characters | `ms_usr_ringbuf_state_t` |

Errors as the vendor's (-EINVAL bad arguments/tag, -ENOENT no pool,
-ENOMEM no buffer, -EFAULT layout errors).

## /proc

- `/proc/videograph/ms/cache`, `dbglevel` (0..3), `ver`.
- `ms/fixed/<pool>`, `ms/varlen/<pool>`: state, layouts (old and current),
  waiters, buffers in use with owner/free tags (vendor format).
- `ms/pool_max_used_sz`: per pool range, size, highest layout end, most
  bytes allocated.
- `ms/fixed_pool_count`: reading restarts the statistics, sleeps the period
  (default 10 s; write the seconds, 0..99), then shows per sub-pool how
  many allocations found 0, 1, 2, more buffers free.
- `/proc/videograph/user_buf_info`: user buffers per DDR.
- The vendor creates no `free_map` (its name is only in an error message
  of the `cache` entry); neither does open_ms.

## Module parameters

`max_channels`, `max_pools` (int, informational), `cache_run_cnt_alarm` (int).

## Exported symbols

All 51 of the vendor module, implemented. Additions (declared in ms.h):
`ms_fixed_buf_alloc_ver` (the vendor gs passes the job's layout version
as an 8th argument the SDK prototype lacks), `ms_get_buf_pa_idx` /
`ms_get_buf_va_idx` (the vendor's fragment index argument),
`ms_varlen_buf_complete_sz` (the vendor's 4th argument is a pointer to two
sizes; ms.h's `ms_varlen_buf_complete` takes one byte count and spreads it
over the fragments). `ms_phy_address` returns its argument, as the vendor
build does; `ms_check_job_buf_id` returns 0 (the vendor only logs).

Argument notes: `ms_reserve_buffer`, `ms_release_buffer`,
`ms_check_user_buffer` and `ms_release_varlen_buffer` take a physical
address in their `void *`; `ms_reserve_varlen_buffer` and `ms_buf_free` a
buffer handle. `ms_check_fixed_buf` only checks that `pools[0]` is a pool
(MS_OK), as the vendor's. `ms_get_fixed_buf_nr` returns 1, -1 (none in the
first pool) or -2 (none in one of two).

## Deliberate differences from the vendor module

- `ms_cache_destroy()` frees the objects added after creation too (the
  vendor unlinked and leaked them) and warns about objects still in use.
- Errors are logged and returned; the vendor called `damnit()` for bad
  arguments, unknown objects and exhausted caches.
- `ms_cache_free()` recognises a double free by a flag in the object
  header instead of walking the in-use list.
- The background extension runs from a work item instead of a vg timer.
- Keyed objects are looked up and created under the cache lock, and only
  objects created through `ms_cache_alloc_with_key()` are found by key
  (the vendor could hand an ordinary object to a key-0 request, and two
  concurrent requests for a new key could each create one).
  `ms_cache_free_with_key()` refuses objects of another cache.
- Pools: the vendor's overlap check misses a new range that contains an
  old one; open_ms checks real overlap. Destroying a pool with buffers in
  use detaches them (freeing them later is safe: they keep the pool's
  mapping until then, and the release paths and `/dev/ms`'s free find
  them by address) instead of leaving dangling handles; layouts live until their last buffer is freed (the
  vendor frees the old-old layout under held buffers).
- Bad arguments, double frees, an uncompleted slot and the like are
  logged and fail; the vendor panics (`damnit`).
- A two-pool waiter is woken only when both buffers can be had (the vendor
  wakes it on any free and lets gs fail and wait again).
- Free space is searched with exact gap walks; the vendor steps through
  slots in coarse increments (same results where both find room).
- Ioctl `USR_MS_GET_POOL_SIZE` returns its own result (the vendor falls
  through into the ring-state case); unknown ioctls give -ENOTTY (vendor
  0); `USR_MS_GET_POOL_BUF_INFO` copies only the entries written (the
  vendor overruns its buffer by one and copies `nr` entries).
- `ms_clear_varlen_pool_layout` does not leave the pool locked on failure.
- `ms_varlen_buf_complete` updates the buffer's sizes (the vendor keeps the
  allocated ones in the header).
- One spinlock for all pools instead of per-pool, per-DDR and wakeup
  locks; /proc text is produced under it into a private buffer (the
  vendor's 128 KiB buffer is shared by all readers, unlocked).
