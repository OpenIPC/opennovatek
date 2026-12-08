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
| `em_type.c` | the per-type steps on jobs: prepare_job_in/merge_buf_out wrappers, pre/postprocess (gs buffer realloc/complete, h26x signals, audio latency), `em_signal`, spec/alignment/buffer-layout queries, `video_scaling` |
| `em_type_prop.c` | host-buildable: per-type property builders, prepare/merge transformations, vpe crop/ratio/alignment math, buffer layout, spec tables (tested by `tests/em_test.c`) |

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
   for the first, +`TRIGGER_MODE` for user jobs), the first entry of
   in/out properties and of `out_buf.buf[0].buf_prop` cleared, then the
   type's *prepare_job_in*: the job's input properties made from the
   fd's stored properties and data of the job's version
   (`em_set_param`/`em_set_property`) and what the upstream entity passed
   in `in_buf.buf[0].buf_prop` (see "Entity types"); a missing version
   fails the chain (-1). In the thread, the fd's queued preprocess hooks
   run now.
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
them off. `em_peek_putjob(fd, fn, priv)` (ours) calls such a function at
once on the newest job of the fd that is still at its entity (under a
spinlock, so it must not sleep), or returns -1 when there is none: a
display's newest job is the picture on the screen, which open_vpd hands
to a pull while the line is paused.

Buffers: `video_reserve_buffer(job, dir)` /
`..._with_buf_index(job, dir, 0|1)` record the job's buffers in a handle
and ask gs's `buffer_reserve_func(job, index, dir, bitmap)` (bitmap
`MS_EM << type index`); for user jobs the trigger's `reserve_buf(pa,
ddr, fd)` of the job's own work is used instead (buffer 0 only), or,
when the work has none (vpd's user triggers), buffer 0 is reserved in
ms under the entity's tag directly (a buffer no pool holds stays the
caller's), and buffers marked `behavior_bitmap & 2` are not reserved. A refused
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

## Entity types

All 18 types of the vendor table are handled as the vendor does; the
full description (property orders, which upstream properties each type
takes, the vpe source window and alignment computation, what is merged
downstream) is in [docs/em-ms.md](../docs/em-ms.md) "Per-type steps". In
short:

| type | `em_set_param()` data | prepare_job_in | merge_buf_out | pre / post |
|---|---|---|---|---|
| capture 0x10 | `video_data_cap_t` | version | dst_dim, cap_feat, src_type + output flip/clean/range/interlace | - |
| decode 0x20 | `video_data_decode_t` | version + upstream timestamps/flow/bs size per channel | timestamps + picture properties; flow_control sets `is_cb_not_put_next` | 0 / 0 |
| encoder 0x30 | none (`em_set_param()` -1) | none | none | - |
| h26x 0x31 | `video_data_h26x_enc_t` (or its parameter set by address) | upstream flip/src_type/interlace/timestamps + version | settings + all outputs | realloc + force-keyframe/source-out into `param` / complete with `param` = bs length |
| jpeg 0x33 | `video_data_jpeg_e_t` (this build's order) | version, upstream dst_dim as src_dim | appends bs size/offset, checksum | realloc / complete |
| vpe 0x40 | `video_data_vpe_t` | version + upstream + computed src_fmt/bg/xy/dim/xy2/dim2 (crop, ratio, sub-yuv, alignment) | appends timestamps etc., interlace | 1 / - |
| di 0x42 | `video_data_di_t` | upstream dst_dim expanded with the version's sizes | range/idr/bitrate/dst_dim, interlace | 1 / - |
| osg 0x41 | `video_data_osg_t` (and back from properties) | version | rate/dim/interlace/flip | - |
| display 0x60..0x63 | `video_data_display0_t` | version | - | - |
| audio render 0x80 | `video_data_adec_t` | version + all upstream | - | au_video_latency into `param` / 0 |
| audio grab 0x81 | `video_data_aenc_t` | version | appends slice_type 5, buffer offsets/lengths | 0 / 0 |
| datain 0x70 | `video_data_datain_t` | version | sizes, side info, timestamps, bs size | realloc / complete |
| dataout 0x71 | `video_data_dataout_t` | version + upstream (src_type -> bs size = input size) | - | - |
| ivs 0x90 | `video_data_ivs_t` (and back from properties) | version | appends bs size | 1 / 1 |
| 3dnr 0x91 | `video_data_dnr_t` (no properties) | nothing | nothing | - |

User (trigger) jobs from usr_proc go through the same prepare_job_in
(their "version" is the one em stores from the work's parameters, with no
data behind it), so they reach the entity as the vendor's would; their
completion does not run merge_buf_out (as the vendor's).

`video_preprocess(job, param)` / `video_postprocess(job, param)` return
the type's step's value (0 without one). `em_signal(fd, sig, param)`:
h26x `SIG_FORCE_KEYFRAME` (next job's preprocess reports force_intra=1)
and `SIG_SOURCE_OUT` (`*(u32 *)param` reported once as src_out_buf_pa);
returns 1, 0 for types without signals or no entity.

`em_get_entity_buffer_info(job, dir, fd, ver, info)` (gs): the job's
input/output plane(s) (offset, width, height, format) from the version's
and the job's properties; 1, 0 if incomplete, -1 without entity/version.
`em_get_entity_spec(type, p)`: the type's `struct em_spec_info_*`
(capture, decode, h26x, jpeg, vpe, di, osg, display, audio grab); -1 for
other types or a NULL pointer. `em_get_align_level_table(&n)`: 9
`struct em_spec_buf_align_level` entries.

`video_scaling(fmt, src_pa, w, h, dst_pa, w, h)`: one synchronous vpe
user job (engine 0, automatic minor), process context only; needs a vpe
entity. `video_scaling2()`: not implemented (-1, logged once) — the
vendor's only printed "should be token out".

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
em_destroy_param em_set_property em_destroy_property
em_query_propertyid em_query_propertystr em_get_property_value
em_print_properties em_get_bufinfo em_check_preprocess
em_check_postprocess em_queue_preprocess em_queue_postprocess
em_dequeue_preprocess em_dequeue_postprocess em_register_buffer_ops
em_register_vpd_ops em_register_clock em_sync_tuning_setup_latency_range
em_sync_tuning_target_register em_function_init em_function_cleanup
em_signal em_get_entity_buffer_info em_get_entity_spec
em_get_align_level_table video_scaling`. Stub: `video_scaling2` (logs
once, -1; see "Entity types"). Ours: `em_peek_putjob`.

## Not implemented

- the decoder's `get_pool_id` (the vendor's panics "not implement"; no
  path calls it);
- the vendor's debug dumps around the steps (`h26xe_print_param_set`,
  the audio render input hex dump, flow logs).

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
- Per-type steps: list overflows fail the step (-1) instead of `panic()`;
  "collisions"/alignment errors the vendor `damnit()`ed on are logged;
  every prepare/merge ends its list (the vendor left some lists without
  an end mark). em_set_param() clears a re-set version's properties
  first.
- vpe: the source width is clipped to the background like the height
  (the vendor only logged it); the channel search is bounded by the two
  entries the data has.
- `em_get_entity_spec()` returns -1 for a type without a spec (the
  vendor: 0, nothing filled). `video_scaling()` uses engine 0 (the
  vendor's request was always refused); `video_scaling2()` returns -1
  (the vendor: 0 without doing anything).
- datain postprocess checks the bitstream length itself for "not set"
  (the vendor checked the clamped size, which never is).
