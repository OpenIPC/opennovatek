# open_vpd (vendor `kflow_common/vpd/vpd.ko`, v2.133)

`/dev/vpd`, the kernel side of the HDAL library that Xiongmai's `App` links
statically (libhdal). Through it user space

- describes **graphs** of em entities (capture, scaler, encoders, display,
  audio, datain/dataout) and applies them as gs graph versions,
- lays the **buffer pools** over the video memory,
- updates entity parameters, requests key frames, reads notifications,
- runs **user-triggered jobs** (`USR_PROC_*`) through open_usr_proc.

Load after open_log, open_ms, open_em, open_usr_proc and open_gs, as the
vendor script does: `insmod open_vpd.ko quiet=1 max_channels=16`.
It links against em, gs (`gs_*`, `sch_reset_entity`), ms, usr_proc, log and
nvt_drv_sys; without open_gs it does not load.

The user ABI (ioctl numbers, structures) is
[`include/kflow_common/vpd.h`](../include/kflow_common/vpd.h); sizes and the
key offsets are pinned in [`vpd_abi.c`](vpd_abi.c). The graph description
format and the reverse-engineering notes are in [docs/vpd.md](../docs/vpd.md).

Single chip only: the vendor module routes every command through a
master/slave layer (`vpmst_*`/`vpslv_*`, `slvsys`) meant for a second chip on
PCIe. The two boards have one chip; here the commands are plain calls and
that layer does not exist.

## Files

| File | |
|---|---|
| `vpd_main.c` | module, parameters, `/dev/vpd` (ioctl dispatch, read, poll, mmap), notifications, /proc, small ioctls |
| `vpd_graph.c` | graph slots, apply (em fds, em parameters, gs versions/links/modes, pool layouts), lookups, em notifications |
| `vpd_mem.c` | pools (`VPD_SET_MEM_INIT` ...) |
| `vpd_usr.c` | `USR_PROC_*` ioctls: triggers to open_usr_proc, result queues |
| `vpd_queue.c` | the exported `vg_*_queue` result queues |
| `vpd_dt.c` | the datain/dataout em entities and the exported `dt_*` |
| `vpd_data.c` | `VPD_POLL`, bitstream/frame copy out and in, free by time |
| `vpd_vgbuf.c` | buffers handed out by address (`VPD_GET/RELEASE_VG_BUFFER`, `VPD_PULL_OUT/RELEASE_OUT_BUFFER`) |
| `vpd_disp.c` | clear window (painted into the display frames), draw lines (accepted, not drawn) |
| `vpd_lib.c/.h` | host-buildable: graph walking and checks, em fd slots, entity data to em parameter words, features to gs modes, pool parameters, time helpers, trigger/result conversions |
| `vpd_abi.c` | static asserts of the ABI |

## ioctls

Numbers are those the vendor module decodes; "App" marks the ones the AHB
`App` issues (found as constants in its code). `-1` is what the vendor
returns for most failures.

| nr | name | arg (bytes) | here |
|---|---|---|---|
| V1 | `VPD_SET_GRAPH` | graph description (72 header + body) | stores it in slot 1..8, writes the id back (App) |
| V2 | `VPD_APPLY` | graph bit mask (4) | new gs versions of those graphs, applied together (App) |
| V3 | `VPD_POLL` | 12 | implemented (App) |
| V4 | `VPD_GET_COPY_MULTI_DOUT` | 8 | implemented (App); an entry whose bitstream or extra buffer is not the caller's user memory: its `retval` -EFAULT, its bitstream left queued; the ioctl returns the count copied, -EFAULT if none was |
| V5 | `VPD_PUT_COPY_MULTI_DIN` | 12 | implemented (App); an entry whose bitstream is not the caller's user memory is not put, the ioctl -EFAULT (before a timeout of another entry) |
| V6 | `VPD_UPDATE_ENTITY_SETTING` | 568 + data | new parameters for capture/decoder/vpe/h26x of an applied graph (App) |
| V20 | `VPD_REQUEST_KEYFRAME` | channel fd (20) | `em_signal(h26x fd, 'FKEY')` |
| V22..25 | `VPD_GET/RELEASE_VG_BUFFER`, `PULL_OUT/RELEASE_OUT_BUFFER` | 256 | implemented (App; PULL_OUT copies 520 bytes) |
| V30 | `VPD_FREE_DATAOUT_JOB_BY_TIME` | 16 | implemented |
| V40, 42 | `VPD_CLEAR_WINDOW`, `VPD_GET_CLEAR_STATE` | 80, 24 | the picture scaled (CPU, nearest) into the rectangle of every frame of `disp<lcd>_in`, by a nice-19 kthread worker outside the ioctl (as the vendor's kthread): a one-colour picture filled by HWCOPY, any other painted into the first frame and copied by HWCOPY: mode 1 at once, mode 0 after the next apply; state 2 while one waits (dropped 1 s after the first look), 0 while one is painted, else 1 (App) |
| V43, 44 | `VPD_DRAW_LINE`, get | 32 | lines kept per display and returned; not drawn (App) |
| V50 | `VPD_GET_GMLIB_DBG_MODE` | 12 | gmlib_dbglevel, gmlib_dbgmode, quiet (App) |
| V51 | `VPD_SEND_LOGMSG` | 8 | printm("AP", text), at most 318 bytes (App) |
| V52, 53 | `VPD_GET/UPDATE_PLATFORM_INFO` | 8328 | stored and returned (App) |
| V54 | `VPD_GET_PLATFORM_VERSION` | 36 | version 0x010e: libhdal parses its "1.14" as 1 << 8 | 14 and refuses to start on a mismatch (App) |
| V55 | `VPD_GET_SIG_INFO` | 64 | oldest notification, or zeros |
| V56 | `VPD_ENV_UPDATE` | 8 | accepted; platform info not rebuilt (see below) (App) |
| V57, 58 | `VPD_GET/SET_SIG_NR` | 4 | stored |
| V60 | `VPD_GET_TIMESTAMP` (4) / `TIMESTAMP2` (8) | | nvt jiffies (ms); with Linux jiffies (App) |
| V61 | `VPD_GET_SYS_SPEC_INFO` | 280 | qp→ratio tables (vendor defaults) (App) |
| V71 | `VPD_QUERY_GRAPH` | 8 | ids of the graphs in use into the user array (App) |
| V72 | `VPD_GET_FD` | 40 | em fd of the entity of a type on a line |
| V73 | `VPD_ALLOC_USR_PROC_FD` | 24 | em fd from the fixed slot table; returned and stored (App) |
| V74, 75 | `VPD_SET_MEM_INIT/UNINIT` | 6784, 4 | pools through gs (App) |
| V76 | `VPD_GET_POOL_INFO` | 52 | the entry of (ddr_id, type) |
| V77 | `VPD_MODULE_INIT_DONE` | 4 | stored ("lcd ready") |
| V78 | `VPD_FLUSH` | 12 | `vos_cpu_dcache_sync` of the caller's user memory (a kernel range: -EFAULT) |
| V79 | `VPD_GET_JIFFIES_U64` | 8 | hwclock long counter (µs) |
| V80 | `VPD_SET_ENC_QP_RATIO` | 8 | codec 0 jpeg (100 entries), 1 h264, 2 h265 (20) |
| V81 | `VPD_GET_USR_VA_INFO` | 12 | physical address and cache mode of a user address (App; a kernel address: -EFAULT) |
| V82 | `VPD_GET_MEM_INIT_STATE` | 4 | (App) |
| V83, 84 | `VPD_SET/GET_HDAL_MODULE_INFO` | 80 | HDAL process list / flag (App: `VPD_SHM_*_HDAL_PID`); GET: byte 8 bit 0 a pid registered, 0x30 the flag |
| V85 | `VPD_CLEAR_ALL_BLK` | 4 | stop the fds holding buffers, `ms_clear_all_blk` (App) |
| V86 | `VPD_CLEAR_BLK_BY_POOL` | 36 | same for one pool (App); `{ ddr_id, name[32] }` |
| V87 | `VPD_GET_HDAL_DDR_INFO` | 16 | implemented: the 8 x 16-byte DDR ranges of `VPD_SET_MEM_INIT` (128 bytes, as the vendor) (App: `pif_address_sanity_check`) |
| V88, 89 | `VPD_SET/GET_CHK_TRI_BUF_INFO` | 12 | per-trigger-type buffer check switches (App) |
| V90, 91 | `VPD_SET/GET_HDAL_MAX_FPS` | 8 | per display, default 30, at most 60 (App) |
| U1..3 | `USR_PROC_ALLOC/FREE_USER_FD` | 24 | `usr_alloc_fd`, `usr_free_fd` |
| U4, 5 | `USR_PROC_CREATE/DESTROY_CB_QUEUE` | 8 | result queue (App) |
| U6 | `USR_PROC_STOP_TRIGGER` | 32 | `usr_stop_fd`; downstream: `sch_reset_entity(fd, 1)`; buffer clear: waits ≤100 ms for `em_query_buffer` (App) |
| U7 | `USR_PROC_QUERY_STATUS` | 40 | jobs pending and results waiting (App) |
| U10, 12 | `USR_PROC_TRIGGER_VPE`, `PUSH_LIST_VPE` | 360 | `usr_trigger_vpe` / `usr_push_list_vpe` (queue required) (App) |
| U11 | `USR_PROC_TRIGGER_DECODE` | 464 | implemented (App) |
| U14 | `USR_PROC_TRIGGER_CAPTURE` | 224 | `usr_trigger_capture` (App) |
| U15 | `USR_PROC_TRIGGER_OSG` | 144 | `usr_trigger_osg` (App) |
| U16 | `USR_PROC_TRIGGER_LCD` | 192 | `usr_trigger_lcd` (always asynchronous) (App) |
| U17 | `USR_PROC_TRIGGER_ADV_ENCODE` | 760 | implemented (App) |
| U18, 19 | `USR_PROC_TRIGGER_AU_GRAB/RENDER` | 104 | `usr_trigger_au_grab/render` (App); a render job with a result queue holds its buffer in ms (a pool block) until it is played, as the vendor's (-2 when ms will not); a record job's buffer gets its kernel address from ms |
| U30..37 | `USR_PROC_RECV_DATA_*` | 24..280 | one result of the queue (waits `wait_ms`); -15 when none (App) |

Sizes are the AHB build's (v2.133, Aug 2023). The NBD build (v2.132, Feb
2023) and its libhdal differ in two places:

- `VPD_PUT_COPY_MULTI_DIN` entries are 176 bytes (`vpd_multi_din_v2132_t`):
  the datain buffer in them has no second fragment (no `va2`, `pa2`,
  `size2`, `total`), so `used_size` is at +96, `user_flag` +100,
  `fail_job_count` +104, `time_ofs` +112, the timestamps +116/+124,
  `priv` +132 and the tail +136 (v2.133: +112 ... +152). With
  `vendor_build=v2.132` this module reads that layout (see Module
  parameters); the ioctl number is the same in both builds (it carries
  only the 12-byte header).
- `usr_buffer_info_t` is one word shorter (60 bytes, as the SDK): the
  VG-buffer structures are 248 bytes and the triggers with buffers 4 bytes
  less per buffer before their padding to 8 (U10/U12 352, U11 440, U14
  216, U18/19 96). U17 (`TRIGGER_ADV_ENCODE`) is 744: its three buffers
  are shorter and it has no `force_keyframe` word after `enc_type`, so
  everything after that is 16 bytes earlier (`out_bs_length` /
  `out_slice_type` at 728 / 732). These sizes are in the ioctl numbers.
  This module serves both layouts of V22/V23 (`VPD_GET/RELEASE_VG_BUFFER`)
  and of U10, U11, U12, U14, U17, U18 and U19 at once (a v2.132 structure
  is expanded to the AHB one, `vpd_usr_from_v2132()`, `vpd_enc_from_v2132()`;
  U18/19 96 bytes, the NBD libhdal's audioout push); U15 and U16
  (`TRIGGER_OSG`, `TRIGGER_LCD`) come out the same size in both builds, so
  `vendor_build` says which layout they are.
- The dataout bitstream description (`vpd_dout_bs_t`) is 168 bytes (no
  `ddr_id`, `bs_pa`, second part; `vpd_bs_to_v2132()`), so
  `vpd_get_copy_dout_t` is 232 and a `VPD_GET_COPY_MULTI_DOUT` entry 456
  (with `vendor_build=v2.132` the entries are read and written in that
  layout); `VPD_PULL_OUT_BUFFER` / `RELEASE_OUT_BUFFER` (V24/V25) carry 248
  in their numbers but pass a 456-byte buffer (channel +0, the bitstream
  words +48, `ddr_id` / `bs_pa` / `bs_len` +208/+212/+216, `timeout_ms`
  +220, the dout to release it with +224) and that 232-byte dout. Both
  layouts are served; v2.132 has no second part, so a bitstream that
  wrapped round its buffer is given with its first part (logged).

As the vendor vpd, `USR_PROC_TRIGGER_VPE` / `PUSH_LIST_VPE` take a job
group either linked through `p_next` or, as libhdal sends it (`p_next` 0,
`vpe_num` > 1), as `vpe_num` entries one after the other; and since
libhdal states an input picture's size rather than its buffer's (a
640x360 picture in a 640x384 decoder buffer), the input size is raised to
the frame size of `in_frame_info` (4:2:0 / 4:2:2) for the scaler's
bounds check. `VPD_RELEASE_VG_BUFFER` finds the held buffer by
`entity_fd`, or, when that is 0 (libhdal sends the line, the entity type
and the buffer only), by the buffer's address. `VPD_GET_VG_BUFFER` of a
display's input (`post_handling` 0) takes the picture on the screen at
once: the display's newest job, which it holds until the next picture
comes (`em_peek_putjob()`, open_em's), so a pull of a paused line still
gets what is shown; the vendor's display repeats its shown picture every
tick, and a hook on its next job sees it. A scaler's output (`post_handling`
1) waits for its next job, and when none comes within 150 ms (a paused
line) the frame shown by the display its line ends at is taken, which
holds what the scaler last wrote (the vendor's scaler, too, repeats its
job every tick). Other entities' pulls wait for their next job. `VPD_UPDATE_ENTITY_SETTING`
reads the line index at +8 and the graph id at +12, where libhdal puts
them.

### AArch64 (vpd v2.136, NBD80N36RA-KL-V3)

In the AArch64 build the ABI is the vendor's aarch64 vpd v2.136 (the
only `vendor_build` there; its handlers' copy sizes and offsets, pinned
in `vpd_abi.c` for both widths): pointers, queue handles, `p_user_data`
and addresses are longs, `usr_buffer_info_t` 88 bytes, `vpd_channel_fd_t`
24 (an 8-byte `entity_fd`), and so the numbers: U10/12 0xc1a8, U11
0xc268, U14 0xc100, U15 0xc0b0, U16 0xc0e0, U17 0xc358, U18/19 0xc088,
U30..37 0x38 0x28 0x68 0xa0 0x28 0x28 0x120 0x20, U7 0x30; V1 0x50, V3/4/5
0x10, V6 0x248, V20 0x18, V22..25 0x118 (PULL_OUT copies 544), V40 0x58,
V51 0x10, V52/53 8400, V55 0x50, V60 (timestamp2) 0x10, V71 0x10, V74
0x1d00, V76 0x38, V78/81 0x18, V80 0x10, V87 0x20 (256 bytes written).
Datain entries are the short (v2.132) layout with longs, 208 bytes;
dataout entries 520, their bitstream head differs (bs_len at 24, the
physical address with the DDR id in [3:0] at 48) and a pull describes
no wrapped second part. v2.136 adds `vpe_slice` to the vpe trigger
(sent on as the em property `vpe_slice`) and a word to the vpe entity
(268 bytes, use unknown).

### 32-bit callers on the AArch64 kernel

With CONFIG_COMPAT the AArch64 module also serves the AArch32 libhdal:
its numbers and layouts (the 32-bit pins above, v2.133 or, with
`vendor_build=v2.132`, the v2.132 ones as the AArch32 build serves them;
native callers always get v2.136). A v2.132 structure (60-byte buffers:
U10, U11, U12, U14, U17, U18, U19, V22, V23; U15 and U16 under the
v2.133 numbers, V4 entries, V24 and V25) is first made the v2.133 image
(`vpd_usr_from_v2132`, `vpd_enc_from_v2132`, `vpd_dout_from_v2132`) and
then converted like that one, and back the same way. `vpd_compat.c` converts every command whose layout differs
into the native structure in a kernel buffer, runs it through the native
handler on that buffer (`vpd_kernel_ioctl()`, as NA51068's front does: the
structure and the converted arrays of `VPD_POLL` and the multi copies are
read and written in place, no address limit is raised) and converts the
result back; pointers inside the structures still name the caller's user
memory, reached with `copy_*_user()` under its own limit; the layouts are segment lists in
`vpd_compat_lib.c` (both sizes checked at load and by the host test).
Graph descriptions are rebuilt entity by entity (vpe data one word
longer, the h26x parameter set 480 bytes, offsets remapped), accepting
what the AArch32 build's check accepts (size limit at the caller's size,
line links to entities off the chain too); poll,
dataout and datain lists are converted entry by entry; vpe job chains
(p_next, or vpe_num consecutive entries as libhdal sends them) become one
kernel array; `read()` hands a 32-bit caller the 64-byte
notification. Result queue handles are small numbers for every caller.
A pulled bitstream describes no wrapped second part there.

A refused 32-bit graph description or entity update logs the check that
failed, with the caller's offset, the value and the limit. Only this
module has `compat_dbg` (0): 1 also logs the other refusals and dumps the
refused structure (first 512 bytes, as little-endian words), and a
converted description the native check refuses in both forms; 2 also
dumps what the caller sent with every failing command (timeouts aside).

### Graphs (what apply does)

For each graph named in the mask, in slot order:

1. gs graph (created once per slot, named `Video_n`, `Au_Grab_n`, ...,
   `Empty_n` without entities), a new version number, `gs_new_graph_version`.
2. Each entity: its em fd from `sn` (type[31:24] chip[23:20] engine[19:12]
   minor[11:0]; NA51068: chip[19:16] engine[15:8] minor[7:0]) through the vendor's fixed slot table (allocated once with
   `em_alloc_fd`, kept); util bindfd/graph type/pch/vch; `em_set_param(fd,
   ver_no, data)` with the type's `video_data_*_t` built from the entity data
   (`vpd_build_em_data`, words as the vendor fills them; unset ones
   0xfefefefe).
3. Each line link whose source entity has an output pool: `gs_add_link(ver,
   src fd, dst fd, the source's pool handles, buffer template, pool[0].name)`,
   then the entity features as gs settings: flow ratio, buffer counts,
   entity modes, group action (on the source for most types, on the sink
   for display, dataout and audio render, as the vendor).
4. After all graphs: every pool layout reset and refilled with the
   size/count of each enabled, non-duplicate entity pool of the applied
   graphs; `gs_apply`.

The replaced version is kept and deleted (`gs_del_graph_version`, then
`em_destroy_param` for its fds) once gs reports an idle version and accepts
the deletion. An empty description in the slot, applied, releases the graph.

### Results of user triggers

With a queue handle the trigger returns at once; the result is put on the
queue by the callback (from em's completion, atomic context) and fetched
with `USR_PROC_RECV_DATA_*` of the same type, with the `p_user_data` of the
trigger. Queue handles are checked against the queues this module made.

## Notifications

em's entity notifications (signal loss/present, frame rate change, hardware
config change, tamper alarm/release, audio buffer under/overrun) become
`vpd_sig_info_t` (INFO_TYPE 5..12 with the entity type and the fd's vch),
and log's `/proc/hdal/setting`, `/proc/hdal/flow` and
`/proc/videograph/gmlib_flow` hooks INFO_TYPE 13, 14, 15. They queue in a
ring of 1024 while `/dev/vpd` is open; `read()` returns one (64 bytes) or 0,
`poll()` reports POLLIN while one is waiting. A full ring drops the oldest.

## mmap

`mmap(/dev/vpd, offset = physical address)` maps that memory (the pools);
`NONCACHE_FLAG` (0x80000000) in the offset makes it uncached. VM_IO,
VM_DONTEXPAND, VM_DONTDUMP, as the vendor. The vendor maps any address;
here the range must lie in a device tree `/hdal-memory` region (the media
memory the pools are made from), unless the caller has `CAP_SYS_RAWIO`
(as for `/dev/mem`; libhdal's users run as root): -EPERM otherwise.

## Tested in qemu

With open_ms/em/usr_proc/gs and `tests/em_selftest/em_selftest.ko` (fake
`st_cap` and `st_jpeg` entities), `tools/vpd cap` sets up a capture pool
with `VPD_SET_MEM_INIT`, builds capture -> jpeg through `/dev/vpd` and runs
it for 2 s (about 2700 jobs through each entity over three pool buffers),
then releases the graph and the pool; all modules unload cleanly.
`tools/vpd all|mem|pipe` cover the other ioctls.

## /proc

| File | |
|---|---|
| `/proc/videograph/vpd/dbglevel` | `vpd_dbglevel` (read/write) |
| `/proc/videograph/vpd/time_align` | present; time-align debug not implemented |
| `/proc/videograph/vpd/graph` | slots, versions, entities with their em fds (this module's format) |
| `/proc/videograph/vpd/pool` | pools made by `VPD_SET_MEM_INIT` |
| `/proc/videograph/vpd/dataout` | datain/dataout jobs; `VPD_PUT_COPY_MULTI_DIN` calls, time-outs and interruptions, how long the entries put waited for their datain job, and what the entries left at a time-out lacked (a datain job, or its buffer) |
| `/proc/videograph/gmlib/dbglevel`, `dbg_mode` | what `VPD_GET_GMLIB_DBG_MODE` returns |
| `/proc/videograph/chk_trigger_buf` | the per-type buffer check table |

Not provided: `videograph/chip`, `lcd_channels`, `capture_channels`,
`audio_in_channels`, `audio_out_channels` (platform info views), `perf`,
`kflow_videoenc/qp_ratio`, `playback_flow`, `buffer`, `record_buffers`,
`playback_buffers`, `datain`/`dataout` directories, `disp_roi_dump`.

## Module parameters

All of the vendor's, same names, types and defaults: `max_channels` (16;
sizes the large graph limit, 30720 bytes per channel), `apply_num` (16, at
most 96; accepted), `gmlib_dbgmode`, `gmlib_dbglevel`, `vpd_dbglevel`,
`quiet`, `dmacopy_size` (524288), `vpd_audio_flow_time`, `destroy_timeout`
(2000 ms: queue destroy waits that long for pending jobs), `debug_user`
(queue log), `dataout_video_timeout_ms` (300), `dataout_au_timeout_ms` (400),
`dataout_minors` (356), `dataout_engines` (1), `datain_minors` (304),
`datain_engines` (1), `apply_mode`, `debug_buf`, `dec_sub_yuv`,
`check_enc_push_in_buf`, `check_vpe_push_out_buf`, `check_vpe_push_in_buf`
(1). Used: the ones named with an effect above; the rest are accepted.

One more, not the vendor's: `vendor_build` (string, read-only), the vendor
build whose user ABI this module serves, as its version string:

| value | vendor vpd.ko | board | |
|---|---|---|---|
| `v2.133` (default) | Aug 1 2023 | AHB80N04R-MH-V3 | `VPD_PUT_COPY_MULTI_DIN` entries of 192 bytes |
| `v2.132` | Feb 7 2023 | YK-NBD80N32RA-KL-V3 | entries of 176 bytes (`vpd_multi_din_v2132_t`) |

Any other value refuses to load (-EINVAL). On the NBD board open_vpd must
be loaded with `vendor_build=v2.132`.

## Exported symbols

All 20 of the vendor module (no other vendor module imports them):

- `vg_create_queue`, `vg_put_to_queue`, `vg_skip_to_queue`,
  `vg_get_from_queue`, `vg_add_count_to_queue`, `vg_del_count_to_queue`,
  `vg_get_count_of_queue`, `vg_destroy_queue`, `is_vg_queue_empty`,
  `vg_clear_queue`: implemented (data items are kmalloc'd, freed by the
  taker or by clear/destroy).
- `dt_init`, `dt_deinit`, `dt_get_type`, `dt_acquire`, `dt_dequire`,
  `dt_next_win_size`, `dt_get`, `dt_put`, `dt_set_fps`: over the datain /
  dataout entities below (`dt_dequire`, `dt_set_fps`: no effect).
- `vplib_timeval_to_jiffies`, `vplib_get_din_timestamp`: implemented;
  `vplib_adjust_din_timestamp_base`: no effect (time-align debug).

## datain / dataout

vpd registers em entities `datain` (0x70) and `dataout` (0x71) with the
engines/minors of its parameters, so graphs can end at a dataout (encoders)
or start at a datain. Jobs em puts to a dataout are held per fd (at most 8,
the oldest failed beyond that) for `dt_get`/`dt_put` and the user-space
transfer: `VPD_POLL` waits on them, `VPD_GET_COPY_MULTI_DOUT` copies
bitstreams or raw frames out, `VPD_PUT_COPY_MULTI_DIN` copies user data into
datain jobs (the user's timestamp, for `time_align_by_user` 2, is the
entry's `reserved[0..1]` and its flag `reserved[2]`: both vendor builds
copy them into the datain buffer description before use),
`VPD_PULL_OUT_BUFFER` hands a bitstream out by address. em calls
putjob and stop with its lock held, so completions run from a work item.
The waits wake on the arrivals they wait for (and after 10 ms, as the
vendor's, which only polls every 10 ms): a put for one datain on that fd's
jobs (16 hashed queues), a poll on datain or dataout jobs as its objects
ask, `VPD_PULL_OUT_BUFFER` on dataout jobs; not every waiter on every job.
Dataout jobs nobody takes fail after `dataout_video_timeout_ms` /
`dataout_au_timeout_ms` (waiting for an I frame after a drop, with a key
frame request upstream).

## Not implemented (and why)

- Draw lines: the vendor paints the lines into the display's frames from
  em preprocess hooks with its own scaler jobs. open_vpd accepts them
  (logged once) and keeps them for `VPD_GET_DRAW_LINE`.
- Clear window frame by frame: the vendor paints a mode-0 picture with
  scaler jobs into each frame as the display takes it (an em preprocess
  hook), a mode-1 one into all frames from its kthread. open_vpd paints all
  frames at once from a low-priority kthread after the apply or the
  ioctl, never in the caller's ioctl: a one-colour picture by HWCOPY block
  sets, any other by the CPU into the first frame and HWCOPY block copies
  (see `vpd_disp.c`).
- Time alignment of datain timestamps to the frame rate.
- `VPD_ENV_UPDATE` rebuilds only part of the platform info: the chip
  part (one chip, the byte at 0x2066 libhdal's videoproc needs, chip 0's
  DDR ids from nvtmem), the capture channels' `cap_info[]` from
  `/proc/vcap316/vcap0/vg_info` (one entry at index VCH# per line, as the
  vendor's `slvsys_parsing_cap_vginfo`), the displays' `lcd_info[]` from
  `/proc/flcd300_cmn/vg_info` and `/proc/flcd200_cmn/vg_info` and the
  audio grab and render entries from `/proc/videograph/kflow_audioio/vg_info`
  (also at load), as the vendor, with every capture entry's scaler limits
  from `/proc/vcap316/vcap0/ability` (`slvsys_parsing_cap_ability`); the
  `vpe308` part stays as user space last wrote it. Unused entries are -1, as the vendor's.
- Entity feature `VPD_FLAG_SYNC_TUNING` (it needs the capture info).
  `VPD_FLAG_REFERENCE_CLOCK` is set: `gs_set_reference_clock` on the
  entity's fd at its `src_frame_rate` (display or dataout), as the
  vendor's `vplib_get_reference_clock_fps_by_fd`.
- The user-trigger buffer checks (`ms_reserve_buffer` on the user's
  buffers while a job runs, per `chk_trigger_buf`): the switches are kept,
  the reservation is not done.

## Differences from the vendor module

- Every user pointer is copied with `copy_from_user`: the vendor walks a
  vpe job group through the user's `p_next` pointers, writes
  `VPD_QUERY_GRAPH` results straight to the user array, and takes queue
  handles from user space as kernel pointers (checking a magic in them);
  here handles must be queues this module made.
- A vpe job group gets one result (open_usr_proc calls back once, with the
  head job); the vendor counted one per job.
- Graph descriptions are checked before use (offsets, magics, entity data
  inside, link targets, chains moving forward); the vendor followed them
  as given and `damnit()`ed on bad magics.
- `damnit()`/`panic()` on bad input are logged errors.
- Dataout fd slots are refused for chip > 0 (the vendor's table has one
  range for all chips, so chips would share fds).
- The notification ring drops the oldest entry when full (the vendor
  overwrote without moving the reader).
- `VPD_GET_FD` returns 0 and the fd in `get_fd`.
- A graph set again while applied keeps its applied version's description
  (pool layouts, lookups and `/proc` use that one) until it is applied
  again. `VPD_APPLY` commits a graph's new version only once gs switched
  to it: a version gs refuses (`GS_OLD_VERSION_NOT_FINISH`, the one before
  is still stopping) is dropped and the ioctl fails (-1, as for any apply
  failure), where the vendor ignored `gs_apply()`'s result and recorded the
  version anyway.
- A `VPD_GET_VG_BUFFER` whose reservation fails half-way, or whose result
  cannot be copied out, gives back what it reserved.
- `mmap` is limited to the HDAL memory without `CAP_SYS_RAWIO` (above).
- Version strings: "open_vpd" / "v2.133" instead of build date and time.
- Xiongmai ships two builds of the module (v2.133 on the AHB board, v2.132
  on the NBD board), each matching the libhdal linked into that board's
  App; this one module serves both, chosen by `vendor_build` (so far only
  the `VPD_PUT_COPY_MULTI_DIN` entry layout depends on it). Entries are
  converted on the way in; as by the vendor, only `fail_job_count` and
  `time_ofs` of each entry are written back, at the build's offsets
  (before this, v2.132 entries were read with the 192-byte stride: entry 1
  on was read from the wrong place and the write-backs ran past the end of
  a full array).
