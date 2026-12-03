# open_ms (vendor `hdal/kflow_common/ms/ms.ko`, v2.58)

The HDAL **memory service**. Two halves:

- **object caches** (`ms_cache_*`) and small allocations
  (`ms_zalloc`/`ms_free`): fixed-size objects for the job structures of
  em, usr_proc, `kflow_videoenc`, `kflow_audio`, `kflow_gfx`, `gs` and
  `vpd`. **Implemented.**
- **video buffer pools**: the fixed-size and variable-length pools that
  vpd lays over the DDR areas and gs allocates frame and bitstream
  buffers from. Used only by gs and vpd, which are still closed (and
  cannot load on 5.10). **Not implemented yet** (exported stubs, see
  below).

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

## /dev/ms, /proc

- `/dev/ms`: the buffer-pool ioctls (`USR_MS_*`, magic `'M'`) return
  `-EOPNOTSUPP`.
- `/proc/videograph/ms/cache`: one line per cache: name, object size,
  reserve, all, free, in use, most in use; and the `ms_zalloc` counts.
- `/proc/videograph/ms/dbglevel` (0..3), `/proc/videograph/ms/ver`.
- `/proc/videograph/ms/fixed/`, `varlen/`: the per-pool directories,
  empty. The vendor's `fixed_pool_count`, `pool_max_used_sz`, `free_map`
  and `/proc/videograph/user_buf_info` are not created.

## Module parameters

`max_channels` (int, informational), `cache_run_cnt_alarm` (int).

## Exported symbols

All 52 of the vendor module.

Implemented: `ms_cache_create ms_cache_config ms_cache_destroy
ms_cache_alloc ms_cache_free ms_cache_alloc_with_key
ms_cache_free_with_key ms_zalloc ms_free ms_print_memory_status
ms_mgr_create ms_mgr_destroy ms_phy_address` (returns its argument, as
the vendor build does), `ms_clear_all_blk` and `ms_query_reserve_buf_fd`
(no pools: nothing held, 0).

Stubs, logging once and failing as the vendor does for an unknown pool
or buffer (NULL, -1, 0 or `MS_ALL_FAIL`): `ms_pool_create
ms_pool_destroy ms_fixed_buf_alloc ms_varlen_buf_alloc ms_buf_free
ms_reserve_buffer ms_release_buffer ms_reserve_varlen_buffer
ms_release_varlen_buffer ms_fixed_pool_layout_change
ms_varlen_pool_layout_change ms_clear_fixed_pool_layout
ms_clear_varlen_pool_layout ms_notify_fromGs ms_fixed_buf_start_to_wait
ms_two_fixed_buf_cancel_wait ms_fixed_buf_query_wait ms_check_job_buf_id
ms_varlen_buf_complete ms_get_fixed_pool_usage_in_order
ms_check_fixed_buf ms_get_fixed_buf_nr ms_get_buf_pa ms_get_buf_va
ms_get_ddr_id ms_get_varbuf_size ms_user_pa_to_va ms_check_user_buffer
ms_varlen_get_usedbuf_counter ms_get_pool_size
ms_get_alloc_fixedbuf_cnt_by_fd ms_get_fixedpool_unused_size
ms_set_varlen_pool_ringbuf_state ms_clear_pool_blk
ms_query_reserve_buf_fd_by_pool ms_ioctl_user_get_pool_size`.

The prototypes of `ms_clear_pool_blk(pool_name, ddr_id)`,
`ms_query_reserve_buf_fd_by_pool(n, fds, pool_name, ddr_id)`,
`ms_get_varbuf_size(header, index)` and
`ms_set_varlen_pool_ringbuf_state(pool, state)` are not in the SDK
headers; they were read from the vendor's use of their arguments.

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
