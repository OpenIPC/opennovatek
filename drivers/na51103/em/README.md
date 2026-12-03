# open_em (vendor `hdal/kflow_common/em/em.ko`, v3.15)

The HDAL **entity manager**. Every flow module that does work on frames or
bitstreams (capture `vcap316`, `kflow_videoenc`, `kflow_vpe`,
`kflow_videodec`, `kflow_dei`, `kflow_osg`, `kflow_audio`, the LCD `pip`
modules) registers itself with em as an *entity* of one type; em hands it
*jobs* and passes the finished jobs on. Jobs come from two places:

- the graph service (`gs.ko`), through `em_putjob()`: the frame pipeline
  set up by `vpd.ko`, with per-fd parameters (`em_set_param()`) turned
  into job properties and buffers reserved through gs;
- user triggers (`usr_proc.ko`), through `em_user_putjob()`: one-off jobs
  with named parameters and caller-supplied buffers.

Load order (`Load_NT98331`): after `open_kwrap`, `open_nvt_drv_sys`,
`open_log` and `open_ms`: `insmod open_em.ko max_channels=4`. The
behaviour description below was worked out from the vendor binary (see
[docs/em-ms.md](../docs/em-ms.md)); the structures follow the NA51068 SDK
headers with this build's differences, all in
[`include/kflow_common/em.h`](../include/kflow_common/em.h) and pinned by
static asserts in `em_main.c`.

## Files

| File | |
|---|---|
| `em_main.c` | module init, ms caches, `/proc`, `/dev/em`, layout asserts |
| `em_entity.c` | type table, entity registration, fds, per-fd containers, parameters/properties, notifications, sync tuning |
| `em_job.c` | `em_putjob` flow: putjob thread, callback tasklet/thread, pre/postprocess hooks, buffer reservation, stop |
| `em_user.c` | `em_user_putjob` (trigger jobs) |
| `em_prop.c` | host-buildable: property lists and names, fd slot search, user-job conversion, capture property mapping (tested by `tests/em_test.c`) |

## fds and entities

An fd is `type[31:24] | chip[23:20] | engine[19:12] | minor[11:0]`
(`EM_FD()`; the SDK packs chip/engine/minor in 4/8/8 bits, this build in
4/8/12). One entity per type; at most 255 engines, 4095 minors and 1024
channels in all. `em_alloc_fd(type, chip, engine, minor)` takes a fixed
channel, or with `minor = -1` (and `engine = -1`) the first free one among
the last 5 minors of the engine (of any engine), counting down — vpe
warns when a fixed minor falls in that range. Returns 0 if the type has
no entity or the channel is taken. `em_free_fd()` frees the channel and
drops the fd's parameters, queued hooks and counters, unless jobs or
reserved buffers of the fd are still out (then they stay for those).

`struct video_entity_t` is 0x450 bytes in this build (the SDK's 0x250
plus a 1024-byte `ch_used`); em writes up to offset 0x447 of it.

## Jobs from gs: `em_putjob()`

1. Every job of the chain (`next_job`) gets its entity and container.
   Unless the priority is `PRIORITY_FORCE`, a chain whose fds already
   have jobs waiting or have preprocess hooks queued goes to the putjob
   thread (FIFO); otherwise it is processed at once.
2. Per job: `put_job_count++`, status 0, `callback = em_callback` if
   none, the first in/out property cleared, flags `PUTJOB` (+`ROOTJOB`
   for the first, +`TRIGGER_MODE` for user jobs), then the type's
   *prepare_job_in*: the job's input properties are the fd's stored
   properties of the job's version (`em_set_param`/`em_set_property`);
   a missing version fails the chain (-1). In the thread, the fd's
   queued preprocess hooks run now.
3. `entity->ops->putjob(root)` is called with em's ops spinlock held and
   interrupts off: it must not sleep. Once called, the entity completes
   every job of the chain through `job->callback`, failed ones too (as
   vcap316 does, even when its putjob returns -1); em only logs a
   negative return. A queued chain that cannot be prepared is completed
   as failed (`src_callback` with status -1).
4. The entity calls `video_preprocess()`/`video_postprocess()` around its
   work and `job->callback(job)` (on the root) when done, from any
   context. em queues the chain for the callback tasklet (entities of a
   realtime type with no postprocess hooks pending) or thread. There,
   postprocess hooks run (thread only), each job's type *merge_buf_out*
   writes the properties that go downstream into
   `out_buf.buf[0].buf_prop` (unless the job failed), counters and the
   last root time are updated (failures counted for
   `em_get_entity_fail_count()`, which reads and resets), sync-tuning
   targets are told the root time, and `root->src_callback(root)` runs.

Pre/postprocess hooks (`em_queue_preprocess(fd, high_priority, fn,
priv)`, `em_queue_postprocess`) are one-shot: they run for the fd's next
job, highest `high_priority` first, with `(fd, ver, &in_prop, &out_prop,
&in_buf.buf[0], &out_buf.buf[0], &in_buf.buf[1], &out_buf.buf[1],
root_time, priv ?: job)`. `/proc/videograph/em/user_process` switches
them off.

Buffers: `video_reserve_buffer(job, dir)` /
`..._with_buf_index(job, dir, 0|1)` record the job's buffers in a handle
and ask gs's `buffer_reserve_func(job, index, dir, bitmap)` (bitmap
`MS_EM << type index`); for user jobs the trigger's `reserve_buf(pa,
ddr, fd)` of the job's own work is used instead (buffer 0 only), and
buffers marked `behavior_bitmap & 2` are not reserved. A refused
reservation returns NULL. `video_free_buffer(handle)`
releases through the matching free function; a double free is refused.

## Jobs from usr_proc: `em_user_putjob()`

Each `struct video_user_work_t` of the group (`->next`) becomes a job of
one chain: its named input parameters are resolved to ids
(`em_query_propertyid`, short or SDK long names; unknown names are
skipped and logged) and stored as the fd's properties under a fresh
version (0xffff0001.., one per work); its buffer addresses become
`in_buf`/`out_buf` (sizes default to 2 bytes a pixel of
`src_bg_dim`/`dst_bg_dim`/`dup_dst_bg_dim`); `h26x_param_addr` is
replaced by the address of the work's extra data (up to 1 KiB, copied
behind the properties). `fd == 0` allocates an fd (engine required) and
frees it when the chain is done (with a callback too, and after a
timeout once the entity completes it); with an fd, `engine` must be -1.
`need_stop = 3` stops the fd 100 ms after putting the job.

Without `em_cb_func.callback_job` the call waits up to 3 s for the
entity. Then each work's `out_param` gets the results: encoders all their
output properties (named as the vendor names them, e.g.
`bitstream_size`, `slice_type`, `qp_value`), the decoder `dst_fmt`,
`dst_dim`, `dst_bg_dim`, `poc_info`, `sub_yuv`, `sub_yuv_frac`, audio
grab `au_buf_offset`/`au_buf_length` per channel, other types nothing;
the list ends with `"null"`/0xfefefefe. Returns 0, or -1 (bad arguments,
no entity, timeout, job failed). With a callback it returns 0 at once and
`callback_job(status, head work)` runs from the entity's completion
context once the results are written.

## Properties and names

A property is `{pch[7:0] | id[31:8], value}`; a list ends at its size or
the first id 0; 0xfefefefe means "not set" and is never added. The name
table (`em_prop.c`) is the vendor's, with the Xiongmai additions
(`md_feature`, `md_region_*`, `ts_user_flag`, `side_info_ofs/size`,
`dec_out_mode`, `sub_yuv_frac`, `jpeg_vbr_mode`, `min/max_qp_value`,
`frame_rate_base/incr`, `aq`, ...).

Capture (`TYPE_CAPTURE`) parameters: `em_set_param(fd, ver, struct
video_data_cap_t *)` (0x4c bytes) becomes, in the vendor's order,
`src_xy src_dim src_bg_dim dst_fmt dst_bg_dim dst_xy dst_dim buf_offset
buf_sz tar_frm_rate fps_ratio src_type(=2) cap_feat cap_ext_h cap_ext_v
flip_rot md_offset` (channel from `util_get_pch_by_fd`). A finished
capture job passes `dst_dim cap_feat src_type` from its input and
`flip_st buf_clean yuv_range frm_interlace` from its output downstream.

## /dev/em

| ioctl | arg | |
|---|---|---|
| 0x5050 | `unsigned int` | user virtual address in, physical out (`vos_cpu_get_phy_addr`) |
| 0x5564 | `struct em_param_name[140]` | fill `id` from `name` until an empty name |
| 0x5565 | `struct em_param_name` | fill `name` from `id` (-EFAULT if unknown) |
| 0x5570 | | vendor self test: not implemented (-ENOTTY) |

Other commands return 0, as the vendor's.

## /proc

| File | |
|---|---|
| `/proc/videograph/em/dbglevel` | log level (printm): 0 errors, 1 flow, 2 detail |
| `/proc/videograph/em/entity` | registered entities; `echo <type> <0|1>` sets completion in tasklet (1) or thread (0) |
| `/proc/videograph/em/user_process` | pre/postprocess switches and fds with queued hooks; `echo <pre> <post>` |
| `/proc/videograph/em/buffer_alloc` | reserved buffer handles |
| `/proc/videograph/event` | notification counts, in total and per fd |

Formats are this module's own; the vendor's `videograph/property`,
`videograph/entity_job` and `videograph/debug/flow_info` job tracing
files are not provided.

## Module parameters

`max_channels` (int, sizes the container cache), `max_vch` (uint),
`latency_debug` (uint): accepted as the vendor's; only `max_channels` is
used.

## Exported symbols

All 49 of the vendor module. Implemented: `em_alloc_fd em_free_fd
em_query_fd em_fd_exist em_query_entity_name em_query_entity_fd
em_get_entity_info_by_fd video_entity_register video_entity_deregister
video_entity_notify video_preprocess video_postprocess
video_reserve_buffer video_reserve_buffer_with_buf_index
video_free_buffer video_process_tick em_putjob em_stopjob
em_user_putjob em_get_entity_fail_count em_query_buffer em_set_param
(capture) em_destroy_param em_set_property em_destroy_property
em_query_propertyid em_query_propertystr em_get_property_value
em_print_properties em_get_bufinfo em_check_preprocess
em_check_postprocess em_queue_preprocess em_queue_postprocess
em_dequeue_preprocess em_dequeue_postprocess em_register_buffer_ops
em_register_vpd_ops em_register_clock em_sync_tuning_setup_latency_range
em_sync_tuning_target_register em_function_init em_function_cleanup
em_signal` (accepted, see below).

Stubs (fail, logging once): `em_get_entity_buffer_info` (used by gs),
`em_get_entity_spec`, `em_get_align_level_table` (per-type capability
tables), `video_scaling`, `video_scaling2`; the last four are imported by
no module of the two boards.

## Not implemented yet

The vendor has per-type code for 18 entity types; open_em has the type
table (indices, realtime attribute, sizes) for all of them, but the
type-specific steps only for capture:

- `em_set_param()` for types other than capture returns -1 (logged): the
  vpe/di/h26x/jpeg/decode/audio/display/osg/ivs/datain/dataout parameter
  structures and their property builders. Only vpd calls it.
- prepare_job_in is the capture one (copy the version's properties) for
  every type; the vendor's vpe (crop, scaling ratio, pip), h26x
  (parameter set) and audio (per-channel) transformations are missing.
  User jobs therefore reach the entity with the user's properties as
  sent.
- merge_buf_out exists for capture only; the other types pass nothing
  downstream in `buf_prop`.
- the per-type pre/postprocess and signal handlers (`video_preprocess`
  and `video_postprocess` return 0; `em_signal()`, used by usr_proc for
  `SIG_FORCE_KEYFRAME`, is accepted and ignored).

These belong with the open vpd/gs and the open entity drivers that use
them, where they can be exercised.

## Deliberate differences from the vendor module

- Errors are logged (kernel log and printm) and returned; the vendor
  called `damnit()` (dump and crash script) or `panic()` for many of them
  (property list overflow, chip -1, fixed minor with automatic engine).
- A second entity of a registered type is refused (the vendor listed it
  and never used it).
- `em_putjob()` returns -1 when a job cannot be prepared (the vendor
  returned 0 and the job was lost; a synchronous user job then timed out).
- Parameter property lists have 32 entries for every type: the vendor's
  16 for capture cannot hold all 17 capture properties and the end mark
  (it panicked when vpd set them all).
- A user job group with a callback gets one callback, with the head work,
  after the results are written; the vendor called each job's fd
  callback in turn, reading the next job from memory it had just freed
  (usr_proc's vpe completion frees the whole group in the first call).
- `put_job_count` is decremented for every job of a user chain (the
  vendor: the root only).
- Each work of a user group gets its own property version (the vendor
  shared one, so two works on one fd read the last work's inputs).
- Completion and buffer callbacks of user jobs come from the job's own
  work, not from the fd's last submission.
- A freed fd's parameters and hooks are dropped (the vendor passed them
  to the next owner of the channel).
- A refused gs reservation returns NULL (the vendor returned the
  handle); a queued chain that cannot be prepared completes as failed
  (the vendor dropped it).
- Containers still referenced by jobs or buffer handles are kept at
  deregistration.
- A synchronous user job that times out is freed when (if) the entity
  completes it, without touching the caller's work; the vendor leaked it.
- Containers are freed when the entity deregisters (the vendor leaked
  them); `ms` caches are destroyed at unload.
- The putjob/callback threads run at nice -20 as the vendor's; the
  callback tasklet is a `tasklet_setup()` one.
