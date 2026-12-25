# gs: what the vendor graph service does

Written from the Xiongmai NA51103 builds of `gs.ko` (v3.69: AHB80N04R-MH-V3,
Aug 2023; YK-NBD80N32RA-KL-V3, Jan 2023, the same but for one variable-buffer
check) and the NA51068 SDK headers of the module
(`kflow_common/gs/{graph_service,graph_service_run_if,gsrun_inline,scheduler,
int_gs,int_sch,driver,global_unit,type}.h`, `graph_service_if.h`,
`scheduler_if.h`, `gs_ioctl.h`). This is the description
[gs/README.md](../gs/README.md)'s module was written from.

## Place in the stack

Only `vpd.ko` calls gs (22 of its 30 `gs_*` exports and
`sch_get_timesync_ongoing_version`, `sch_reset_entity`,
`sch_set_reserve_tag`). gs imports from em `em_putjob em_stopjob
em_register_buffer_ops em_register_clock em_get_entity_buffer_info
em_get_entity_info_by_fd em_query_entity_name em_fd_exist
em_print_properties`, from ms the object caches and the whole pool API
(~45 functions), and log/kwrap helpers (vg timers, semaphores, printm,
damnit). Load order: after the entity modules, before `usr_proc` and `vpd`
(`gs.ko max_channels=N preset_frame_width=0 preset_frame_height=0`).

## Objects

The builder side (`graph_service.c`), all from ms caches sized by
`max_channels` and `max_pools`:

- **graph** (76 bytes, magic 0x9A8F91E5): list of versions, user notify
  function and private data, current and previous version, name (32).
  `gs_create_graph` also creates version 0 (empty) as the current one.
- **graph version** (124 bytes, magic 0xBB3BAE59): name (copied from the
  graph), a global id counter, `ver_no`, parent graph, entity-node and
  buffer-node lists, reference-clock fd/fps, apply id, waiting entity
  count, notify state, node count, apply start/stop jiffies. **The
  "graph_ver_id" the API hands out is the version structure's address.**
- **entity node** (172 bytes): fd, input and output buffer node (an entity
  has one of each), ratio (default 30:30), flags, status (`ENODE_*`), job
  flow priority, group id/priority, name (from em), old/new version links.
- **buffer node** (924 bytes): name (the key within a version), a copy of
  the caller's `struct video_bufinfo_t` (the buffer template: count, per
  buffer mtype/btype/size/width/height/behaviour/window), 4 pool handles,
  max/min/real buffer counts (`gs_set_buffer_count` MAX 0, MIN 1, REAL 2),
  src and dst entity lists, up to 64 parallel groups.
- **pool** (88 bytes, magic 0x583DE109): name, type, size, DDR, option,
  the ms pool, the layout, `p_agent` = the first pool of its hybrid group.
- **pool layout** (0x610 bytes, magic 0x5DE6B333 at 0x60c, pool at 0x608):
  type, hybrid id, 96 items `{valid, size, count_or_id, win_size}`.
- **apply list** (24 bytes, magic 0x7332A9B7): list of version entries,
  flags (applying).

`gs_add_link(ver, src_fd, dst_fd, pools[4], bufinfo, name, &bnode)` finds
or creates both entity nodes and the buffer node `name`, refuses a second
output name for the source or input name for the destination, adds the
nodes to the buffer node's src/dst lists, copies the 4 pool handles and the
whole bufinfo. A duplicate link returns 0. Errors return -2/-6 and call
`damnit()` (the driver stops running after the first `GS_PANIC`).

## Pools and layouts

`gs_create_hybrid_buffer_pool(info[], n, start_pa)` checks each member
(DDR ≤ 8, first size non-zero, type 0/1), builds `ms_pool_attribute_t`
(fixed → `MS_FIXED_BUF` 0x78, var → `MS_VARLEN_BUF` 0x87) and flags and
calls `ms_pool_create`; each pool ms created gets a gs pool, written back
to `info[i].pool`, all pointing at the first as agent.

Layouts are built item by item (`gs_change_fix_pool_layout_count(layout,
size, count, idx, hybridid)`; `..._var_...(layout, size, win, fd, idx,
hybridid)` where the item's id is the slot = entity fd) and marked
modified. At apply (`fn_apply_start` → `sch_change_pools_layout`), pools
with hybrid id 0 change alone; pools with hybrid id 1..6 and the same DDR
(0..7) change together, up to 5 per `ms_fixed_pool_layout_change(info[],
n, ver)`, where `info[i] = {ms pool, {fbds, user_layout 0}}` and `fbds` is
`{size, nr, 0}` terminated by size 0; variable pools through
`ms_varlen_pool_layout_change(pool, {vbds = {size, win, slot}...}, ver)`.
`ver` is the graph version number. `gs_set_ms_extra_layout` only checks
its arguments.

## Apply and notification

`gs_apply(list)`: under the gs semaphore, bumps the apply id; per version:
prepares the new/old version change (entity and buffer nodes of the same
fd/name are linked old↔new), forms the stop list (old entities not in the
new version, or with `MODE_DIR_STOP_WHEN_APPLY`), starts reference clocks,
makes the new version current, calls the scheduler's `apply_start`, then a
notify timer. The old version counts its waiting entities; as each finishes
(`gsrun_notify(EVENT_ENODE_FINISH)`) the count drops; at 0 the notify
timer: waits (200 ms steps) while an older version of the graph is still
out, removes the version from its apply list, sends `ms_notify_fromGs(pool,
ver_no)` for its pools, and calls `fn_graph_notify(0, ver, priv)` — with
`(0, 0, NULL)` for version number 0. A version not finished within
`TEST_VER_FINISH_DURATION` (3500 ms) is reported by timeouts (optionally a
panic).

## Scheduler

`scheduler.c` keeps per-node data (enode data 0xAFEE9DC7, bnode data,
pool data), **run buffers** (0x6C11B6D3: a frame of a buffer node, with
bitmaps of putjob/callback/repeat/group per destination, counts of jobs
holding it, frame time, flags incl. `RB_FLAG_RESERVED_TAG` 0x80), **job
privates** (0x330 bytes: the em job first, then lists, in/out run buffer,
enode data, flags, id; in/out property arrays of 32 entries from a 0x100
cache), reference clocks (8, `gs_sim_clk%d` vg timers when the entity
cannot give one) and group actions. Head entities get jobs up to a permit
count; run buffers go out-wait → ready → in-wait per destination; ratio
(`METHOD_BY_RATIO`) or time-sync (`METHOD_BY_TIMESTAMP`, flow by tick)
decide which frames a destination takes; groups put the jobs of a group
as one chain (`LINK_JOBS`). Real buffers: per buffer of the template,
`ms_fixed_buf_alloc(pool_i, size, token, name, MS_GS, fd)` (mtype
`TYPE_FIX_MEM` 0x2002) or `ms_varlen_buf_alloc(pool, slot = producer fd,
win, &realloc, ...)`; freed with `ms_buf_free(header, MS_GS)`; a job that
finds no buffer waits (`ms_fixed_buf_start_to_wait`).

Variable-size buffers come in two steps, the same in both builds
(`allocate_real_buffer(rb, can_from_free, first, jid, rb_id, name, fd)`,
NBD 0x23b5c, AHB 0x23b60). `prepare_job_for_entity` →
`do_alloc_real_buffer` (first = 1) runs it for a new run buffer, whose
bufinfo is zeroed (`do_em_alloc_buffer_struct`): the realloc byte passed
to ms is the buffer's `need_realloc_val`, 0, so ms only probes and
allocates nothing; the buffer is stored with no address and
`need_realloc_val` 1 (NBD always; AHB only when ms answered 1, else -2).
Queued jobs hold no memory. em's h26x, jpeg and datain preprocess see
`need_realloc_val` and call `buffer_realloc_func` =
`fn_sch_realloc_job_buffer_by_user` (NBD 0x20c00, AHB 0x20c04): run buffer
(magic 0x6C11B6D3), `allocate_real_buffer(rb, 0, 0, jid, ...)`, which
skips buffers that already have an address and allocates the others
for real (realloc byte 1, size = the template's `vari_win_size`, slot =
the producer's fd); -1 when ms had none, else the run buffer's bufinfo
is copied into the job's (`do_copy_video_bufinfo`). ms allows one incomplete buffer
per slot, so only the job the entity starts holds one; the decoder (or
dataout) keeps completed ones. `sch_get_var_allocate_count_by_entity`
asks ms (`ms_varlen_get_usedbuf_counter(pool, fd)`) rather than counting
run buffers. On-site entities
(input and output buffer node of the same name, e.g. osg) get a "dup" of
the input as output.

The em job: `ver` = graph version number (the `em_set_param` version), fd,
priority, group id, `src_callback` = gs's, in/out properties (32 each),
in/out bufinfo from the run buffers.

em's buffer operations registered by gs:

| op | vendor behaviour |
|---|---|
| `buffer_reserve_func(job, index, dir, bitmap)` | for each buffer of the job's in (dir 0) or out run buffer, all (index 0) or index-1: `ms_reserve_buffer(pa, bitmap, ddr, fd)` |
| `buffer_free_func(binfo, index, bitmap)` | `ms_buf_free(buf[i].buf_header_addr, bitmap)` |
| `buffer_alloc_func` | not supported, -1 |
| `buffer_realloc_func(binfo, jid)` | the run buffer's real variable buffer (only probed at the run buffer's allocation), its bufinfo copied back; a buffer with an address is kept |
| `buffer_complete_func(binfo, arg)` | `ms_varlen_buf_complete(pool, slot, header, arg)`; fixed: logs, 0 |
| `buffer_va_to_pa` | `ms_phy_address` |
| `entity_clock_tick(clk, jiffies, job)` | time from the entity's jiffies, `fn_clock_tick` per period |

## Scheduler exports

`sch_get_timesync_ongoing_version(graph, clock_fd, &ver_no)`: scans the
job list for put, not called back jobs of flow-by-tick entities of the
graph whose input's clock is `clock_fd`; 1 and the version number if any.
`sch_set_reserve_tag(pa, set)`: run buffer with that buffer pa; sets
(1 if already set) or clears flag 0x80; 0xffffffff if none.
`sch_reset_entity(fd, downstream)`: em stop of the fd's node (and of its
output's destinations). `sch_query_current_tick_time(fd)`: tick time of
the clock of `fd`, sleeping 100 ms steps while it is 0.
`sch_get_left/done_frames_by_entity`, `sch_get_head_buf_cnt_by_entity`:
sums of ready and waiting counts upstream/downstream, head run buffers.

## /dev/gs, /proc, parameters

Misc device `gs` (dynamic minor), open/release do nothing, ioctls: see
[gs/README.md](../gs/README.md). `/proc/videograph/gs/{log,dbglevel,
config,perf,stat,sch,init_frame}` and `/proc/videograph/{dump_buffers,
graph,statistic,left_frames}`. Parameters: `preset_frame_delay
preset_frame_height preset_frame_width sch_head_latency max_pools
max_channels dbg_category dbg_level def_enc_stream_cnt def_disp_all_cnt
def_applylist_cnt def_refclk_cnt def_pool_cnt` (all int).
