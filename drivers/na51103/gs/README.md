# open_gs (vendor `hdal/kflow_common/gs/gs.ko`, v3.69)

The HDAL **graph service**. vpd describes the video pipeline as graphs:
entity fds (capture, vpe, encoder, display, ...) linked by named buffer
nodes whose buffers come from ms pools. gs keeps the versions of each
graph, switches to a new version on apply, allocates the frame buffers,
puts jobs to the entities through em (`em_putjob`), moves finished frames
downstream and frees them when every consumer is done.

What the vendor module does is in [docs/gs.md](../docs/gs.md). Prototypes:
[`include/kflow_common/gs.h`](../include/kflow_common/gs.h), ioctls:
[`include/kflow_common/gs_ioctl.h`](../include/kflow_common/gs_ioctl.h).

Load order (`Load_NT98331`): after `open_em` and the entity modules, before
`open_usr_proc` and vpd:
`insmod open_gs.ko max_channels=4 preset_frame_width=0 preset_frame_height=0`.

## Files

| File | |
|---|---|
| `gs_graph.c` | host-buildable: graphs, versions, links, pools and layouts, apply lists, entity settings (the `gs_*` API) |
| `gs_sched.c` | host-buildable: run buffers, jobs, scheduling, completion, ticks, version switch and notifications, em buffer operations, the `sch_*` exports |
| `gs_show.c` | host-buildable: `/proc` text |
| `gs_main.c` | kernel: locks, work items, `/dev/gs`, `/proc`, parameters, module |
| `gs_core.h` | internal structures and the `gsp_*` kernel services |

`tests/gs_test.c` runs all of the host-buildable part against a fake em
(records jobs; the test completes them) and a fake ms (pools of numbered
buffers with per-tag references); `tools/gs.c` exercises `/dev/gs`.

## Building and applying a graph (what vpd does)

The minimal graph, capture fd → encoder fd over one fixed-size pool. The
fds are em fds (`em_alloc_fd`), the entities registered with em, and their
parameters set with `em_set_param(fd, ver_no, ...)` for the graph version
number used below (the job's `ver` is that number).

```c
static int notify(int status, int graph_ver_id, void *priv)
{
	/* status GRAPH_VER_IDLE: version graph_ver_id finished (all its jobs
	 * back, buffers freed); called from a work item, may sleep */
	return 0;
}

mspool_info_t m = { .name = "cap_pool", .ddr_vch = 0, .size = 0x400000,
		    .type = POOL_FIXED_SIZE };
BUFFER_POOL_HDL pools[4] = { 0 };
struct video_bufinfo_t bi = { 0 };
POOL_LAYOUT_HDL lay;
APPLY_LIST_HDL al;
GRAPH_HDL g;
int ver;

gs_create_hybrid_buffer_pool(&m, 1, start_pa);	/* -> m.pool (ms_pool_create) */
pools[0] = m.pool;
lay = gs_new_pool_layout(m.pool);
gs_change_fix_pool_layout_count(lay, 0x100000, 4, 0, 0);	/* 4 x 1 MiB, item 0 */

g = gs_create_graph(notify, priv, "ch0");	/* its version 0 is empty and current */
ver = gs_new_graph_version(g, 1);		/* id > 0; ver_no 1 */
bi.count = 1;					/* the template of each frame */
bi.buf[0].mtype = TYPE_FIX_MEM;
bi.buf[0].size = 0x100000;
bi.buf[0].width = 1920;
bi.buf[0].height = 1080;
gs_add_link(ver, cap_fd, enc_fd, pools, &bi, "cap0_out", NULL);
gs_set_buffer_count(ver, "cap0_out", 3, MAX_BUF_COUNT);	/* optional, default 4 */

al = gs_create_apply_list();
gs_add_graph_to_apply_list(al, ver);
gs_apply(al);		/* layouts to ms (version 1), version 1 runs */
gs_destroy_apply_list(al);
/* notify(GRAPH_VER_IDLE, 0, NULL) follows for the empty version 0 */
```

From the apply on: the capture fd gets up to 3 jobs (`em_putjob`), each
with `out_buf` = a buffer of `cap_pool` (`ms_fixed_buf_alloc(.., MS_GS,
cap_fd)`, pa/va/ddr/header filled, `buf[0].buf_prop` = 32 property slots
for what em passes downstream), `ver` = 1, `src_callback` = gs's. When the
capture completes a job successfully, the encoder fd gets a job whose
`in_buf` is that buffer (and properties); when the encoder completes it,
the buffer is freed (`ms_buf_free(header, MS_GS)`) and the capture gets
the next job. A failed capture job frees its buffer.

To stop: build an empty version (`gs_new_graph_version(g, 2)`, no links)
and apply it. The capture and encoder fds are not in it: gs calls
`em_stopjob` for both, waits for their jobs, frees what is left, then
calls `ms_notify_fromGs(pool, 1)` and `notify(GRAPH_VER_IDLE, ver, priv)`.
After that `gs_del_graph_version(ver)` succeeds (before: -9), and once
the graph's current version is empty, `gs_destroy_graph(g)` and, with no
version linking it, `gs_destroy_buffer_pool(m.pool)`.

A test entity driven this way must complete every job it gets through
`job->callback(job)` (em's), as vcap316 does.

## The scheduler (this module's)

Per running version:

- a **head** node (no input buffer node) gets a job whenever its output
  buffer node has fewer live frames than its count (`MAX_BUF_COUNT`, else
  `REAL_BUF_COUNT`, else 4) and ms gives a buffer; when ms has none, the
  node is retried every 10 ms. A variable-size pool's buffer is only
  probed then (`ms_varlen_buf_alloc` with `need_realloc` 0: nothing
  allocated): the job waits with `need_realloc_val` 1 and no address, and
  gets its buffer from `buffer_realloc_func` when the entity starts it
  (em's h26x, jpeg and datain preprocess), as the vendor's. ms keeps one
  incomplete buffer per slot (the producer's fd), so queued jobs must not
  hold one: a datain's jobs wait for `VPD_PUT_COPY_MULTI_DIN` in any
  number, an encoder's for the hardware;
- a finished job's output frame becomes ready for every destination of
  its buffer node; each destination takes it once. With `METHOD_BY_RATIO`
  in:out (out < in) a node takes `out` of every `in` frames (the others
  are skipped); without an output buffer available it waits (or, with
  `MODE_ENTITY_NON_BLOCKING`, skips the frame);
- `MODE_FLOW_BY_TICK` nodes take the newest ready frame per tick of the
  reference clock of the display they feed (the first node downstream
  with one; else the version's first clock), and repeat the last frame when nothing new
  came: every tick, so a display's video windows are all drawn again on
  each display tick (the vendor's time-sync jobs). The frame kept only for
  repeating does not count against its buffer node's count (`MAX_BUF_COUNT`),
  as the vendor's permit to put a producer job counts the frames at the
  producer, ready and at consumers: the App's decoder output (max 2, real 3)
  has two pictures on the way while the display repeats a third. The clock
  (`gs_set_reference_clock(ver, fd, fps)`; vpd sets it on the display at
  its `src_frame_rate`): `em_register_clock(fd, clk)`, then the entity
  reports its time with `video_process_tick` (em calls gs's
  `entity_clock_tick`, e.g. every display frame) and gs ticks once
  1000 / fps ms of it have passed (`fn_entity_clock_tick`; one tick a
  report, a second period passed in the same report owed to the next
  one, a pause of over 1 s one tick and a fresh start); an entity
  without a clock is simulated at fps (100 without one). A tick finding
  no output frame free (a display holds the one shown, the one latched
  for the next frame and one queued; the one it lets go at a frame end
  comes back through its callback, after its clock report) stays due and
  is served by the next scheduling run that can (the callback's), rather
  than lost: lost ticks halved the 64-bit NBD App's display rate. A tick
  while the node's previous job is still out is dropped, as the vendor's
  time-sync skips a source whose run buffer before is not done
  (`check_run_buffer`); a display's windows are one chain, so they skip
  it together (`ticks`, `waited` and `dropped` per node in `gs/stat`);
- `MODE_ENODE_STATUS`: `ENODE_NO_PJ` puts nothing, `ENODE_DIRECT_CB` and
  `ENODE_DIRECT_CB_WITH_BUF` take frames without a job;
  `MODE_DO_NOT_CARE_CALLBACK_FAIL` passes failed output on;
  `MODE_JOB_FLOW_PRIORITY` PRIO_HIGH: scheduled first, `PRIORITY_HIGH` jobs;
  `MODE_DIR_STOP_WHEN_APPLY`: em_stopjob at the next apply even if kept;
  `MODE_TICK_ONE_JOB`: no tick job while one is out (a head's tick is
  dropped then; any other tick node waits anyway, above); `MODE_NEED_INBUF`
  holds nothing back: a tick source without an input frame yet (a window
  whose camera has not sent one, or has none) puts nothing on a tick, and
  the others are drawn from the first tick on. So do both vendor stacks
  (NBD80N32RA-KL-V3 AArch32 and NBD80N36RA-KL-V3 AArch64, libhdal
  `hdal-play -E 3`: the windows' vpe jobs start within 0.3 s, the empty
  window's vpe takes a direct callback on every tick; the AArch32 one
  logs no "display waits buffer"). In the NA51068 vendor gs, read for the cause, the
  apply (`fn_apply_start`) sets every such source of a clock's buffer
  node failed ("Set ... failed and start"), so its `TICK_WAIT` check
  (`fn_clock_tick_handler`) has nothing left to wait for;
- nodes of one group (`gs_set_entity_group_action`, same id, same entity
  type) that take the same frame in one pass go to em as one chain
  (`next_job`), the higher group priority first;
- the sources of one buffer node write into the same frame, as the
  vendor's `acquire_run_buffer`: a source joins the oldest frame still
  being produced that it has not written, and the frame is READY when all
  its producers are back (one succeeding is enough). A display's video
  windows (one vpe per camera, all into the display's input) thus fill one
  frame instead of each taking a frame of their own;
- the jobs of a group for one such frame go to em as one chain once every
  member (same id, same output buffer node, not `ENODE_NO_PJ`) had its
  turn -- its tick, for flow-by-tick nodes; one without a new frame has its
  turn without a job -- or 1 s after the first job (the vendor's
  `add_job_to_group` / `check_to_put_group_job` / `fn_group_job_checker`);
  a version switch fails the jobs still held. `/proc/videograph/gs/sch`
  counts them (`group frames put`) and lists the held ones;
- an on-site node (input and output buffer node with the same name, e.g.
  osg) works on its input frame: its output carries the same buffer, and
  the other destinations of that buffer node only see frames it produced.

### Keep-frame (not the vendor's)

The vendor scales every window of a display into every display frame, on
every tick, whether its camera sent a new picture or not: a pool frame
holds what it was drawn with three or more ticks before, so nothing can
be left out. With `keep_frame=1` (the default where there is a copy
engine) a display's input frame instead starts as a copy of the newest
frame done, and a window gets a job only when that frame does not show
its picture:

- a frame records, per window, the picture it shows and when it was
  drawn (`stamp`); a copy carries the record over, a window's job sets
  its entry, a failed job (the windows pass failures on as done) or a
  failed copy clears it;
- on a tick, a window without a new picture whose picture the frame
  being written (or, with none, the newest done) shows has no job
  (`kept` in `gs/stat`); a tick with nothing new for any window puts no
  frame, and the display shows the last one on;
- the copy is made only when a window keeps its picture from it, before
  the frame's chain goes to em, by the HWCOPY engine (`open_kdrv_hwcopy`'s
  `kdrv_hwcopy_trigger`, looked up at load), one block after the other:
  in a YUV420 frame the kept windows' places only (luma and chroma, from
  each window's `dst_xy`/`dst_dim` in its `dst_bg_dim` frame, widened to
  the engine's 4-byte steps (`GS_COPY_STEP`; NA51068's GM2D, which a
  chip's `GS_COPY_BACKEND` puts in HWCOPY's place, takes 8); windows side by side or one above the other
  merged), else, or when that is most of the frame or over 16 blocks,
  the frame whole (as many bytes as its `dst_bg_dim` and `dst_fmt` take:
  the pool's buffers are often sized for the largest mode). No window
  joins the frame while it runs; one not done in 200 ms is given up (its
  chain goes without it);
- a window unchanged for `keep_refresh_ms` (default 1000, 0 never) is
  drawn again: anything drawn on the frame in place (the osg node's OSD)
  or written by the CPU lasts that long at most where no window is drawn;
- a version (a layout change) starts afresh: its first frame is drawn
  whole. Only a buffer node whose sources are all windows (flow-by-tick
  group members, on-site nodes aside) from a fixed-size pool keeps its
  frames (`keep-frame` on its line in `/proc/videograph/graph`).

`keep_frame` and `keep_refresh_ms` can be changed at any time
(`/sys/module/open_gs/parameters/`); `gs/sch` counts the copies made
(of them as window blocks, and the bytes), failed and not needed. NA51068 builds the same code without a copy engine
(its FTDMAC030 is `open_nvt_dmasys`'s): `keep_frame` stays off there.

Applying a version switches the graph to it at once; the old version's
nodes not in the new one (or with stop-when-apply) get `em_stopjob`
(unless `sch_set_no_call_em_stop`), frames nobody took are dropped, and the
old version is reported idle when its jobs are back (or after 3.5 s,
`apply_timeout` in `/proc/videograph/gs/log`).

Locking: a mutex for the graph-building API (process context), a
spinlock (interrupts off) for the run state; `em_putjob`, `em_stopjob`
and `em_register_clock` are called with neither held, in the order the
scheduler decided them. The scheduler runs on one CPU at a time: a
callback or tick while it runs only asks it for another round.
Notifications run from a work item, woken when a version finished; the
service work (retries, simulated clocks, group and apply timeouts) runs
when the next of those is due.

## em buffer operations

Registered with `em_register_buffer_ops` at load (cleared at unload):

| op | |
|---|---|
| `buffer_reserve_func(job, index, dir, bitmap)` | `ms_reserve_buffer(pa, bitmap, ddr, fd)` for the job's in (dir 0) or out buffers, all (index 0) or index-1; gs records pa → header |
| `buffer_free_func(binfo, index, bitmap)` | `ms_buf_free(header, bitmap)`, the header from that record (or `buf_header_addr`): em's handle may carry only pa and ddr |
| `buffer_alloc_func` | -1, as the vendor |
| `buffer_realloc_func(&job->out_buf, jid)` | the run buffer's real variable-size buffer (`ms_varlen_buf_alloc` in the producer's slot, the node's window), copied into the job's out_buf (a buffer it already has is kept); -1 when ms has none, and for fixed buffers |
| `buffer_complete_func(binfo, arg)` | `ms_varlen_buf_complete(pool, producer fd, header, arg)`, arg passed unchanged as by the vendor (AHB: a pointer to `unsigned int used[2]`; NBD: the length); fixed buffers: 0 |
| `buffer_va_to_pa` | `ms_phy_address` |
| `entity_clock_tick` | a tick of the clock (see above) |

## /dev/gs

Misc device `gs`, dynamic minor. Structures in `gs_ioctl.h` (this build's
sizes; the SDK's are smaller). Values are AArch32 / AArch64 where they
differ (vendor gs.ko v3.69 / v3.84).

| ioctl | arg | |
|---|---|---|
| `0xC0184701` GET_LEFT_FRAMES | `gs_left_frames_t` (24) | in fd, path fd; out left (upstream), done (downstream), head buffers; a count set to 0xffffffff is not queried |
| `0xC0104702` GET_NOT_CALL_EM_STOP | `gs_no_stop_t` (16) | fd in, enable out |
| `0xC0104703` SET_NOT_CALL_EM_STOP | `gs_no_stop_t` | fd, enable in |
| `0xC0284704` / `0xC0304704` USR_INIT_FRAME | `gs_preset_frame_t` (40 / 48: `addr_va` is a long) | stores the preset frame (shown in `gs/init_frame`) |
| `0xC0084705` QUERY_TICK_TIME | `gs_tick_time_t` (8) | out: tick time (ms) of display 0's clock (fd 0x60000000), waiting up to 1 s while that clock has not ticked |
| `0xC0084706` / `0xC0104706` GET_STATUS_LIST | `gs_status_list_t` (8 / 16) | `nr` (<= 256) 24-byte `gs_status_t` at `list`: per entity fd and path fd, out left and done frames, the no-em-stop flag and the head buffer count (the AArch64 vendor build v3.84 adds it; served in both widths) |

Failures and unknown commands return -EFAULT (-14), as the vendor's.

## /proc

| File | |
|---|---|
| `/proc/videograph/graph` | graphs, versions, buffer and entity nodes; `echo pool/ratio/group/info >` picks what is shown |
| `/proc/videograph/statistic`, `gs/stat`, `gs/perf` | the same with per-node counters (jobs out, put, ok, failed, direct callbacks, skipped, repeated, no buffer, refused) |
| `/proc/videograph/left_frames` | `echo <entity name> >`, then read: frames waiting for it |
| `/proc/videograph/dump_buffers` | usage only: writing returns -EOPNOTSUPP |
| `/proc/videograph/gs/sch` | totals, clocks, jobs at entities, tagged frames, no-stop fds |
| `/proc/videograph/gs/dbglevel` | 0..2 (printm; level 0 also the kernel log) |
| `/proc/videograph/gs/log` | categories (`echo flow 1 >`), `echo apply_timeout <ms> >` |
| `/proc/videograph/gs/config` | `echo d|b|g <value> >`: stored and shown only |
| `/proc/videograph/gs/init_frame` | the preset frame |

Formats are this module's own.

## Module parameters

All 13 of the vendor, int: `preset_frame_delay preset_frame_height
preset_frame_width sch_head_latency max_pools max_channels dbg_category
dbg_level def_enc_stream_cnt def_disp_all_cnt def_applylist_cnt
def_refclk_cnt def_pool_cnt`. Used: `dbg_level`, `dbg_category`
(shown); the others are accepted (the preset frame ones shown).

Not the vendor's: `keep_frame` (int, default 1) and `keep_refresh_ms`
(int, default 1000), see Keep-frame above.

## Exported symbols

All 43 of the vendor module, implemented: `gs_init gs_exit
gs_create_graph gs_destroy_graph gs_change_graph_name gs_new_graph_version
gs_del_graph_version gs_get_ver_id gs_get_graph_ver_no gs_add_link
gs_create_hybrid_buffer_pool gs_destroy_buffer_pool gs_new_pool_layout
gs_del_pool_layout gs_reset_pool_layout gs_set_ms_extra_layout` (checks its
arguments only, as the vendor) `gs_change_fix_pool_layout_count
gs_change_var_pool_layout_count gs_get_pool_fragment_entry
gs_create_apply_list gs_destroy_apply_list gs_add_graph_to_apply_list
gs_apply gs_set_flow_ratio gs_set_buffer_count gs_set_reference_clock
gs_set_entity_mode gs_set_entity_group_action gs_query_entity_fd
gs_print_all_structure_values sch_change_pool_layout
sch_check_job_schduler sch_find_buffer_by_fd sch_get_done_frames_by_entity
sch_get_head_buf_cnt_by_entity sch_get_left_frames_by_entity
sch_get_no_call_em_stop sch_set_no_call_em_stop
sch_get_timesync_ongoing_version sch_get_var_allocate_count_by_entity
sch_query_current_tick_time sch_reset_entity sch_set_reserve_tag`.

Return values follow the vendor's: `gs_*` 0 or a `GS_*` error (-2
invalid argument for unknown handles and ids, -9 a version still
finishing, -10 `gs_query_entity_fd` out of room). Prototypes of the
`sch_*` functions are in `gs.h`, read from the vendor's code (the SDK has
some; `sch_get_done_frames_by_entity` takes a path fd here,
`sch_get_timesync_ongoing_version` and `sch_query_current_tick_time` are
not in the SDK).

## Deliberate differences from the vendor module

- **graph_ver_id** is a small positive number, not the address of the
  version structure (the vendor's ids are kernel addresses, negative as
  int). Callers must treat it as opaque and check the `GS_*` errors.
- Errors are logged and returned; the vendor called `damnit()` and then
  stopped working (`GS_PANIC` sets the driver state to stopped).
- `gs_add_link` refuses versions already applied (`GS_WRONG_GRAPH`): the
  vendor let vpd change a running version under the scheduler.
- A duplicate link returns `GS_DUPLICATED_LINK` and a second output (input)
  buffer name for one entity `GS_LINK_CONFLICT` (vendor: 0 and -6).
- `gs_new_pool_layout` frees the pool's previous layout (the vendor leaked
  it); `gs_destroy_buffer_pool` refuses a pool still linked (-8).
- Handles are checked by looking them up, not by reading a magic through
  the pointer.
- Every job handed to em holds a module reference until em calls it back:
  `rmmod open_gs` fails (EBUSY) while jobs are at entities, instead of
  freeing them under their callbacks.
- Version switch: frames in flight at an apply are not carried into the
  new version (`MODE_ACCEPT_DIFF_VER_INPUT` is refused by both); jobs of
  the old version finish and their output is dropped.
- Waiting for ms buffers is a 10 ms retry, not `ms_fixed_buf_start_to_wait`.
- `QUERY_TICK_TIME` waits at most 1 s (the vendor slept until the clock
  ticked).
- `sch_check_job_schduler` reports a job out for more than 3 s (-1)
  instead of panicking.
- Keep-frame (above): unchanged windows are not scaled again into each
  display frame.

## Not implemented

- Time-sync by timestamps between several heads (`METHOD_BY_TIMESTAMP`
  sets the head's filler flag only), latency limits (`sch_head_latency`),
  `MODE_JOB_SEQUENCE`, `MODE_NEED_TWO_JOB`,
  `MODE_LOW_FRAMERATE`: accepted and shown, not acted on.
- The preset frame is stored, not shown on displays.
- Buffer dumps (`dump_buffers`), the vendor's statistic periods, AV-sync
  dumps, and the extra ms layouts.
- `em_get_entity_buffer_info`, `em_get_entity_info_by_fd` and
  `em_print_properties` (imported by the vendor for dumps and debug
  output) are not used.

## Tested

- `make test`: `tests/gs_test.c` (also clean under ASan/UBSan): graph
  building and errors, layouts (hybrid group in one ms call, variable
  pools, versions), the capture → encoder flow, failures, flow ratio,
  buffer counts, pool exhaustion and retry, reservations and frees with
  pa-only handles, variable buffers (probed while queued, allocated at
  realloc, kept on a second realloc, fragments; an encoder and a datain
  head with 7 jobs over a fake ms that keeps one incomplete buffer per
  slot) and their completion, version switch with
  stops, no-em-stop, notifications, tagged frames, apply timeout, ticks
  (simulated and entity clocks, newest frame, repeat, a tick waiting for
  a free display frame, dropped while the windows' chain is out), groups as chains,
  group frames (shared output frame, member turns, the timeout, a version
  switch with jobs held),
  direct callback, non-blocking, on-site nodes, refused jobs, the `sch_*`
  queries and the `/proc` text; keep-frame (the copy before the chain, a
  tick with nothing new, a failed copy, a failed window job, the refresh,
  window blocks from the jobs' properties, no engine, a copy never done,
  switched off and on, a version switch with a copy out).
- NT98332 (AArch64), vigild's live view of seven cameras (sub streams
  800x448 and 704x576 at 19-25 fps, 1080p60 output, 30 Hz display clock),
  `keep_frame` 1 against 0 on the same boot, 20 s each: scaler jobs 210/s
  to 140 (4x4) and 125 (6x6), the 33-39 % that repeated a picture none;
  one 3840x2160 camera full screen 30/s to 15. DDR busy unchanged (28 and
  28 %, 27 and 26; 36 and 38 % full screen), CPU 9-11 % either way, no
  display underrun (LCD310 interrupt status), no copy failed; the copies
  were all window blocks, 441 KB each on average against a 3.1 MB frame.
  A whole-frame copy instead cost 2 % more DDR busy than it saved there.
- qemu-bench `nt98331`: loads after open_kwrap, open_kdrv_hwcopy,
  open_nvt_dmasys, open_nvt_drv_sys, open_log, open_ms, open_em (before
  open_usr_proc), all `/proc` files read and written, `tools/gs.c
  selftest` on `/dev/gs`, unload and reload without a kernel warning. With
  ms pools still stubs in this branch, no graph could run there.
