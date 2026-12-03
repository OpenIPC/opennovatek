# em and ms: what the vendor modules do

Written from the Xiongmai NA51103 builds of `em.ko` (v3.15, Aug 2023) and
`ms.ko` (v2.58), both boards (AHB80N04R-MH-V3, YK-NBD80N32RA-KL-V3), and
the NA51068 (NT9832x) SDK headers of the same modules
(`kflow_common/em/{video_entity,job,common,em_api}.h`,
`kflow_common/ms/ms_core.h`, `ms_internal.h`). This is the description
the open modules were written from; [em/README.md](../em/README.md) and
[ms/README.md](../ms/README.md) say what they implement.

## Who uses what

Imports from the vendor modules of the AHB board (the NBD set is a
subset):

| Module | from em | from ms |
|---|---|---|
| `vcap316_common` | `video_entity_register/deregister/notify`, `video_preprocess/postprocess` | |
| `kflow_videoenc` | `video_entity_register/deregister`, `video_preprocess/postprocess` | caches |
| `kflow_vpe`, `kflow_dei`, `kflow_videodec` | `video_entity_register/deregister`, `video_reserve_buffer`, `video_free_buffer` | |
| `kflow_osg` | `video_entity_register/deregister` | |
| `kflow_audio` | `video_entity_register/deregister` | caches |
| `kflow_gfx` | | caches |
| `flcd200-pip`, `flcd300-pip` | register/deregister/notify, pre/postprocess, `video_free_buffer`, `video_process_tick`, `video_reserve_buffer_with_buf_index` | |
| `usr_proc` | `em_alloc_fd em_free_fd em_signal em_stopjob em_user_putjob` | caches |
| `vpd` | fds, names, `em_set_param`, `em_destroy_param`, pre/postprocess queues, sync tuning, `em_user_putjob`, `em_register_vpd_ops`, ... | caches, pool buffers and queries |
| `gs` | `em_putjob em_stopjob em_register_buffer_ops em_register_clock em_get_entity_buffer_info em_get_entity_info_by_fd ...` | caches and the whole pool API |

em itself imports only ms's caches; ms nothing of em. Neither needs vpd
or gs, which sit above them. Exported but imported by no module of
these boards: `video_scaling`, `video_scaling2`, `em_get_bufinfo`,
`em_get_property_value`, `em_query_propertyid`, `em_query_propertystr`,
`em_set_property`, `em_destroy_property`, `em_check_preprocess`,
`em_check_postprocess`, `em_get_entity_spec`, `em_get_align_level_table`,
`em_function_init`, `em_function_cleanup`.

## Structures (this build)

- fd: type 8 bits, chip 4, engine 8, minor **12** (`type<<24 |
  chip<<20 | engine<<12 | minor`).
- `struct video_entity_t`: type, name[32], chips, engines, minors, ops;
  then em's own: `ch_used[1024]` (0x34), func (0x434), list (0x438),
  rb root (0x440), realtime (0x444: 0x3699 tasklet, 0x6788 thread),
  reserved: 0x450 bytes. Limits checked at registration: engines ≤ 255,
  minors < 4096, chips×engines×minors ≤ 1024; chips 0 becomes 1.
- `struct video_bufinfo_t`: fd, count, **one more word**, 4 × `struct
  video_buf_t` (0x34 bytes: mtype, btype, va, pa, ddr, buf_prop, realloc,
  size, width/height, behaviour, window, header): 0xdc bytes.
- `struct video_entity_job_t`: 0x2d0 bytes; in_prop at 0x34, out_prop
  0x3c, in_buf 0x44, out_buf 0x120, em_user_priv 0x1fc, container 0x200,
  putjob list 0x208, callback list 0x210, internal flags 0x218 (bit 0
  put, 1 root, 2 user done, 3 trigger mode), flow log 0x21c..0x2a0,
  trigger-mode bits at 0x2a4.
- `struct video_user_work_t`: 0x898 bytes, as in the SDK.
- Per-fd container (em-private, 248 bytes): rb node and fd, preprocess
  and postprocess hook lists, last root time, sync-tuning target and
  threshold, latency target and latest source root time, 11 notification
  counters, ongoing-callback/putjob flags, queued job count, parameter
  list, jobs at the entity, failed jobs, the user callbacks.

## Entity types

A table of 18 entries `{index, type, attribute, max properties, data
size, init, build_property, build_data, get_binfo, preprocess,
postprocess, signal, prepare_job_in, merge_buf_out, pool id, spec}`:

| idx | type | rt | props | data | type-specific code |
|---|---|---|---|---|---|
| 0 | 0x10 capture | 1 | 16 | 0x4c | build, prepare, merge, spec |
| 1 | 0x20 decode | 1 | 16 | 0x30 | + pre/post, pool id |
| 2 | 0x30 encoder | 1 | 16 | 0 | none |
| 3 | 0x31 h26x enc | 1 | 16 | 0x234 | + pre/post, signal (force keyframe) |
| 4 | 0x33 jpeg enc | 0 | 16 | 0x3c | + pre/post |
| 5 | 0x40 vpe | 1 | 32 | 0x124 | + pre |
| 6 | 0x42 di | 1 | 16 | 0x2c | + pre |
| 7 | 0x41 osg | 1 | 16 | 0xc | |
| 8..11 | 0x60..0x63 display | 1 | 16 | 0x20 | build, prepare, spec |
| 12 | 0x80 audio render | 0 | 16 | 0x24 | + pre/post |
| 13 | 0x81 audio grab | 0 | 32 | 0x338 | + pre/post |
| 14 | 0x70 datain | 0 | 16 | 0x1c | + pre/post |
| 15 | 0x71 dataout | 0 | 16 | 0x14 | |
| 16 | 0x90 ivs | 0 | 16 | 0x24 | + pre/post |
| 17 | 0x91 3dnr | 0 | 16 | 0x8 | empty functions |

The index gives the buffer owner bit `0x80 << index`. Realtime types
complete jobs in a tasklet, the others in the callback thread.

## Flows

**fd allocation** — a fixed channel, or for an automatic minor the first
free channel counting down over the last 5 minors of an engine (of the
engines in order, for an automatic engine); a container is created for a
new fd. Freeing clears the channel only.

**Parameters** — `em_set_param(fd, ver, data)` stores per (fd, version)
a 2 KiB object: version, list link, property list `{max, p}`, count, the
type's data, then the property array; the type's builder turns the data
into properties, with the channel `util_get_pch_by_fd(fd)`.
`em_set_property(fd, ver, props)` copies a property list instead and runs
the type's data builder. Capture's builder: see em/README.md.

**em_putjob** (from gs) — see em/README.md "Jobs from gs"; the vendor
holds its global ops spinlock (interrupts off) around the entity's
putjob and stop. The putjob thread and the callback thread run at nice
−20 and wake at least once a second.

**em_user_putjob** (from usr_proc) — see em/README.md; the job's
callback is em's own user callback, which bypasses the gs callback
queue: when the entity completes, the results go into `out_param` and
the user callback (or the waiting caller) gets them.

**Buffers** — a 272-byte handle (magic 0xabab0916) records direction,
index, fd, job id, the pa/ddr of the buffers and the owner bitmap; gs
does the actual reservation.

**Notifications** — `video_entity_notify(entity, fd, type, count)`:
fd 0 or no entity −1, type > 10 −2; with vpd's handler registered,
types 3..10 are counted and handed to it (`handler(type, fd)`), types
0..2 return −3; the fd's counters add `count`.

## ms object caches

A cache: element size (object + 48), reserve, count, can-extend (off for
elements ≥ 32 KiB), name, free/in-use/max counts, free and in-use lists,
a spinlock, extension thresholds (`ms_cache_config(threshold, extend)`:
`reserve × (100 − threshold) / 100` and `reserve × extend / 100`, at
least 1), magic 0x11117777. Each object has a 40-byte header (magic
0x10700107, list link, size, on-demand flag, key, access count). The
reserve is one allocation (vmalloc above 4 MiB). Allocation requires the
exact creation size, takes a free object or (can-extend) allocates one
atomically, and starts a timer that extends the cache when the free
objects drop below the threshold. A free object returns to the free
list. Destroy frees the reserve block and the cache; objects allocated
later are unlinked but not freed.

## ms pools (not implemented yet)

Per DDR: base, size, used bytes, an rb tree of pools by name. A pool
(fixed or variable length) owns a physical range; its *layout* (from gs
or from the user through `/dev/ms`) splits a fixed pool into sub-pools of
equal-size buffers and a variable pool into slots used as ring buffers.
Buffers carry a header (magic 0x5a5a7878 fixed, 0x23017a88 variable) with
an owner tag mask (`MS_TAG`), reference counts by tag, the allocating fd
and the layout version; layout changes keep old-layout buffers alive
until freed, and allocators that find no buffer can register a wait with
a callback, woken when buffers are freed.
