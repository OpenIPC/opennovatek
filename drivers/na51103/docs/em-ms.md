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

| idx | type | rt | props | data | steps in the vendor table |
|---|---|---|---|---|---|
| 0 | 0x10 capture | 1 | 16 | 0x4c | build, prepare, merge, spec |
| 1 | 0x20 decode | 1 | 16 | 0x30 | build, pre, post, prepare, merge, pool id, spec |
| 2 | 0x30 encoder | 1 | 16 | 0 | none |
| 3 | 0x31 h26x enc | 1 | 16 | 0x234 | build, pre, post, signal, prepare, merge, spec |
| 4 | 0x33 jpeg enc | 0 | 16 | 0x3c | build, pre, post, prepare, merge, spec |
| 5 | 0x40 vpe | 1 | 32 | 0x124 | build, pre, prepare, merge, spec |
| 6 | 0x42 di | 1 | 16 | 0x2c | build, pre, prepare, merge, spec |
| 7 | 0x41 osg | 1 | 16 | 0xc | build, data, prepare, merge, spec |
| 8..11 | 0x60..0x63 display | 1 | 16 | 0x20 | build, prepare, spec |
| 12 | 0x80 audio render | 0 | 16 | 0x24 | build, pre, post, prepare |
| 13 | 0x81 audio grab | 0 | 32 | 0x338 | build, pre, post, prepare, merge, spec |
| 14 | 0x70 datain | 0 | 16 | 0x1c | build, pre, post, prepare, merge |
| 15 | 0x71 dataout | 0 | 16 | 0x14 | build, prepare |
| 16 | 0x90 ivs | 0 | 16 | 0x24 | build, data, pre, post, prepare, merge |
| 17 | 0x91 3dnr | 0 | 16 | 0x8 | build, prepare, merge (all empty) |

Every entry also has `init` and `get_binfo` (both return 0) and most a
`build_data` that returns 0; only osg and ivs read properties back.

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
the type's data builder. The builders: see "Per-type steps".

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

## Per-type steps

What the type table's functions do (the struct layouts are in
`include/kflow_common/em.h`; "own pch" means the entry keeps its channel,
"pch of in[0]" the channel of the job's first input property; "upstream"
is `in_buf.buf[0].buf_prop`, what the previous entity's merge passed).

**build (em_set_param)** — the data become properties in a fixed order;
a field holding 0xfefefefe is left out. Capture: see em/README.md. Decode
(its `pch`): dst_xy dst_bg_dim bitstream_size dst_fmt yuv_width_threshold
sub_yuv max_ref_num sub_bg_dim dec_out_mode src_fmt sub_yuv_frac. H26x
(its `pch`): src_fmt src_bg_dim src_xy src_dim, then, if the parameter
set's `ver` is non-zero, only `h26x_param_addr` = the kernel address of
the parameter set inside em's copy (whose `param_ver` em sets to the
version); otherwise src_frame_rate enc_feature fps_ratio didn_mode
idr_interval bitrate rc_mode rc_feature i_qp p_qp vui_format vui_sar
slice_type profile flip_rotate qp_offset aq evbr_qp (checksum is not
passed). Jpeg (its `pch`, this build's field order): src_fmt src_bg_dim
src_xy src_dim restart_interval flip_rotate jpeg_vbr_mode bitrate
qp_value min_qp max_qp frame_rate_base frame_rate_incr. Vpe: the first
`pch_param[0..max_pch_index]` whose pch is set, on that pch: src_fmt
src_bg_dim src_xy src_dim dst_fmt dst_bg_dim dst_xy dst_dim dup_dst_bg_dim
vpe_feature image_quality flip_rotate (if non-zero) buf_offset buf_sz
dst_xy2 dst_dim2 hole_xy hole_dim cas_scl_ratio cas_scl_offset
sub_ratio_thld; nothing if `max_pch_index` is not set. Di (if
`max_pch_index` set, on `pch_param.pch`): src_fmt src_bg_dim src_dim
dst_fmt dst_bg_dim dst_dim, didn_mode if non-zero. Osg (pch 0): src_bg_dim
src_fmt osg_param_1. Display (pch 0): src_fmt src_bg_dim src_dim src_xy
src_frame_rate disp1_dim disp1_xy feature. Audio render (pch 0):
sample_rate sample_bits tracks dec_type ch_bmp ch_bmp2 bitstream_size
block_size resample_ratio. Audio grab: per `pch_param[0..max_pch_index]`
until an unset pch, `au_type_len` = enctype_buflen on that pch (all
channels must have the same buf_length, else -1), then on pch 0
sample_rate sample_bits tracks ch_bmp ch_bmp2 frame_samples. Datain (its
`pch`): slice_type, src_xy = 0, src_dim, src_bg_dim, and side_info
offset/size when the size is non-zero. Dataout (pch 0): identifier
bitstream_size src_frame_rate slice_type md_offset. Ivs (pch 0): 0xe01
(ivs type, no name in the vendor table) src_fmt src_bg_dim. 3dnr: nothing.

**data (em_set_property)** — osg: src_bg_dim, src_fmt, osg_param_1 back
into the data; ivs: src_bg_dim, 0xe01, src_fmt.

**prepare_job_in** — every type first refuses a job whose input list is
not empty and one whose version has no data.
- capture, osg, display, audio grab, datain: the version's properties.
- h26x: upstream flip_status, src_type, frame_interlace, timestamp_h/l
  (own pch), then the version's properties.
- jpeg: the version's properties; before the first of each channel, the
  upstream entries of that channel: dst_dim as **src_dim** (so it wins over
  the version's), flip_status. A dst_dim with bit 0 or 16/17 set is an
  alignment error (the vendor crashed).
- decode: as jpeg, passing timestamp_h/l, flow_control, ts_user_flag and
  bitstream_size; src_xy/dim/bg_dim dropped; anything else logged.
- audio render: the version's properties, then all upstream ones.
- ivs: the version's properties; upstream entries of its channels other
  than frame_interlace are logged.
- di: the version's src_fmt, src_bg_dim, src_dim, dst_fmt, dst_bg_dim and
  didn_mode are read; upstream cap_feature, frame_interlace, flip_status,
  buf_clean, yuv_range pass (own pch); dst_bg_dim, src_type, src_xy/dim/
  bg_dim are dropped; upstream **dst_dim** becomes dst_dim followed by the
  six version values on its pch, and the version's list is not used; any
  other upstream property fails the job (-1). Without an upstream dst_dim
  the version's list is used when it has both background sizes.
- dataout: the version's properties on pch 0, noting which of
  bitstream_size, src_frame_rate, slice_type (value 6 = raw data clears the
  bitstream_size note), md_offset it has; then the upstream ones except
  flip_status, buf_clean, dst_dim, frame_interlace; upstream src_type
  becomes bitstream_size = in_buf.buf[0].size (not for raw data); an
  upstream property the version also has is a "collision" (the vendor
  crashed) and is passed anyway.
- 3dnr: nothing (the job has no input properties).
- vpe (`vpe_prepare_job_in`): the data's `pch_param[i]` with pch 0
  (i < max_pch_index) is used; without one, the version's properties are
  copied as they are. Upstream: dst_dim (the picture), dst_bg_dim,
  cap_feature, sub_yuv, src_type (default "not a decoder"), dst_fmt
  ([7:0] main, [15:8] sub picture format) are read; flip_status and
  buf_clean pass on pch 0 when non-zero; yuv_range passes on pch 0 as 1
  if it was 2, else 0; src_xy/dim/bg_dim, dst_xy are dropped; everything
  else passes. The version's properties pass except sub_ratio_thld, which
  (when non-zero, with a dst_dim and an upstream dst_bg_dim) replaces the
  default sub-picture threshold 2/3 (num << 16 | den; a zero part falls
  back to 2/3). cap_feature bit 10 (side by side) doubles the picture
  width. Then:
  - from capture/ISP (src_type != 0): format = pch_param.src_fmt,
    background = src_bg_dim, window = src_xy/src_dim scaled from the
    background to the picture (`compute_XY_DIM_by_ratio`: x*W/bw, y*H/bh,
    w*W/bw, h*H/bh; with no picture size the background itself); unset
    window: (0, picture);
  - from a decoder (src_type 0): the sub picture is used when the decoder
    made one and target width <= num * (upstream bg width + 3) / den;
    sub_ratio_thld (num << 16 | den) and sub_yuv (0/1) are added on pch 0;
    format = main | extra << 8, aligned by the format actually read;
    background = upstream dst_bg_dim; window from crop_xy/crop_dim/
    crop_bg_dim scaled to the picture, else (0, picture).
  - a zero crop background ends here (the vendor returned 0, leaving the
    job without source sizes).
  - alignment by format (tables below; rotation 1/2 in flip_rotate[3:0]
    uses the second): background and dims aligned down and raised to at
    least 64x64, xy aligned down, all capped at 8192; unknown format:
    bg 64x64, xy 2x2, wh 8x8. Alignments other than 2..64 leave a value
    as it is.
  - the second (PiP) window from crop_xy2/crop_dim2/crop_bg_dim2 the
    same way, else (0, picture); both windows are clipped to the
    background (the vendor clipped the height and the second window only).
  - added on pch 0: src_fmt, src_bg_dim, src_xy, src_dim, src_xy2,
    src_dim2.

  | format | bg w,h | xy | wh | rotated bg | rotated wh |
  |---|---|---|---|---|---|
  | 0x20 | 8,2 | 2,2 | 8,2 | 8,8 | 8,8 |
  | 0x10 | 16,2 | 2,2 | 8,2 | 16,16 | 8,8 |
  | 0x11 | 32,2 | 2,2 | 8,2 | 32,32 | 8,8 |
  | 0x15, 0x16 | 64,16 | 2,2 | 8,2 | 64,64 | 8,8 |
  | 0x13 | 16,4 | 2,2 | 8,2 | 16,16 | 8,8 |
  | 0 | none | none | none | none | none |

**merge_buf_out** (downstream properties, not for failed jobs)
- capture: em/README.md.
- decode (replaces): in timestamp_h/l, ts_user_flag (own pch); then out
  frame_interlace dst_fmt dst_dim dst_bg_dim src_type sub_yuv yuv_range
  sub_bg_dim side_info_ofs/size sub_yuv_frac (pch of in[0]). An input
  flow_control with [3:0] == 1 sets the job's `is_cb_not_put_next`.
- h26x (replaces): in enc_feature src_dim fps_ratio timestamp_h/l
  idr_interval h26x_param_addr 0x811 bitrate (own pch), then every output
  property (pch of in[0]).
- jpeg (appends): out bitstream_size, bitstream_offset, checksum.
- vpe (appends): in ts_user_flag idr_interval bitrate yuv_range
  timestamp_h/l not already there (own pch); out frame_interlace.
- di (replaces): in yuv_range idr_interval bitrate dst_dim; out
  frame_interlace.
- osg (replaces): in src_frame_rate src_dim frame_interlace flip_status,
  all on pch of in[0].
- audio grab (appends): slice_type = 5 (audio bitstream) on pch of in[0];
  out au_buf_offset/length, au_bs_offset/length (own pch).
- datain (replaces): in src_xy/dim/bg_dim, side_info_ofs/size; out
  timestamp_h/l flow_control ts_user_flag bitstream_size frame_interlace.
- ivs (appends): out bitstream_size.
- display, audio render, dataout, 3dnr: nothing.

**preprocess / postprocess** (`video_preprocess(job, param)`,
`video_postprocess(job, param)`, the type's function's return value):
- h26x pre: when `out_buf.buf[0]` needs reallocation and is variable
  memory (mtype 0x2001), gs's `buffer_realloc_func(&out_buf, jid)`; fails
  (-1) if that fails or leaves no pa (or no va on DDR 0/1). Then fills
  `param` (a property array) with force_intra (0x80c) = a pending
  SIG_FORCE_KEYFRAME, src_out_buf_pa (0x804) = a pending SIG_SOURCE_OUT
  value, and an end mark; both are consumed.
- h26x post: `param` is the bitstream length; used sizes = (min(len,
  buf0 size), the rest); for variable memory gs's
  `buffer_complete_func(&out_buf, used)` (the vendor passed a pointer to
  the two sizes in the int argument).
- jpeg pre: the same reallocation, failing without a va. Post: as h26x
  with the length from its output bitstream_size.
- datain pre: unless fixed memory (0x2002), reallocation when needed
  (result returned). Post: used sizes from output bitstream_size (unset:
  -1), buf[1] overflow logged, completion unless fixed memory.
- audio render pre: `param` gets au_video_latency (0xc0d) = the sync
  target's latest source root time - its last root time (0 and the former
  reset when over 5000) and an end mark.
- vpe, di, ivs pre and ivs post return 1; decode, audio grab return 0.
- The older NBD build (Feb 2023) differs only here: its encoders'/datain
  post passes the bitstream length itself as `buffer_complete_func`'s
  int argument (no buf[1] split) and its h26x reallocation does not check
  the result; open_em follows the AHB build (pointer to the two used
  sizes), so gs must read it as `unsigned int used[2]`.

**signal** (`em_signal(fd, sig, param)` calls the type's handler, else
returns 0) — h26x only, per channel index chip/engine/minor < 256:
SIG_FORCE_KEYFRAME marks a forced keyframe, SIG_SOURCE_OUT stores
`*(u32 *)param`; returns 1 (-1 for a channel index over 255).

**spec** (`em_get_entity_spec(type, p)`: the type's spec structure;
-1 for a NULL pointer, the vendor returned 0 for a type without one) and
`em_get_align_level_table(&n)` (9 entries, per buffer type: source/
destination background and window alignment, rotated background):
fixed tables, see `em/em_type_prop.c`. The decoder's `get_pool_id`
panics in the vendor ("not implement"); nothing calls it.

**em_get_entity_buffer_info(job, dir, fd, ver, info)** (gs) — clears
`info` (0x180 bytes) and describes the job's input (dir 0) or output
(dir 1) buffer from the version's properties and the job's: for a vpe
input or a capture output whose version has buf_offset properties, one
plane per buf_offset (offset, size from in dst_dim/dst_bg_dim (capture)
or src_dim/src_bg_dim (vpe) of that channel, format dst_fmt/src_fmt of
that channel); otherwise one plane: input size in src_bg_dim/src_dim,
format src_fmt; output size in dst_bg_dim/dst_dim of the input (the
decoder: of the output), format dst_fmt. Returns 1, 0 if a format or
size is missing, -1 without entity or version.

**video_scaling(fmt, src_pa, w, h, dst_pa, w, h)** builds a vpe user
work (src/dst formats, sizes as background and window, 2 bytes a pixel)
and runs it synchronously through `em_user_putjob()`; the vendor's asked
for an automatic engine with fd 0, which its own `em_user_putjob()`
refuses. `video_scaling2()` only prints "should be token out".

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

## ms pools

From `ms.ko` v2.58 (AHB build, cross-checked with NBD: the NBD build lacks
the ring-buffer mode and `ms_get_varbuf_size`), its callers in `gs.ko` and
`vpd.ko`, and the SDK's `ms_internal.h`/`ms_ioctl.h`.

**Manager.** Eight DDR managers, each with an rb tree of pools by name,
a list of user buffers and their count, a spare pool (the first pool
created whose name starts with `common`), one spinlock; a global wakeup
lock.

**Creation** (gs `gs_create_hybrid_buffer_pool`): attributes `{name, ddr,
type, size}`, all on one DDR, sizes summed. One pool object takes every
fixed attribute (extra names kept, up to 4), another every variable one;
both span `[start_pa, start_pa+total)`. The range is the linear map for
kernel RAM (`pa + 0x80000000`), else `ioremap_cached`. A pool named
`enc_out_ddr*` gets the half-size retry. `flag_array[i]`: 0x4 never use
the spare pool, 0x8 keep using it after gs catches up, 0x10 check job ids.

**Fixed layout** (`ms_fixed_pool_layout_change(pairs, n, ver)`, gs passes
`{pool, {fbds, user_layout}}`, fbds `{size, nr, range}` ended by a zero):
up to 64 descriptors of all pairs merged, sorted by size, same sizes
summed; gs_ver = ver; if the total exceeds the pool, every nr becomes
nr * ratio / 100 (at least 1), failing if still too big. The old-old
layout is destroyed, current becomes old, a new one gets `change_ver+1`:
sub-pools from `pa + layout_start`, each buffer 256-aligned, with a
header made in advance. `can_from_spare = !(flag & 4) && (by_user ||
gs_ver > 1)`; layout_end = max(previous layout end, new end). A by-user
pool ignores layouts from gs. `ms_clear_fixed_pool_layout` applies the
given list (gs: empty) twice and sets layout_end to the pool start.

**Fixed allocation** (`ms_fixed_buf_alloc(pool, size, user, name, tag, fd,
ver)` - the 8th argument is the job's gs version): the sub-pool of exactly
that size in the current layout, its first buffer not overlapping a used
region; by-user pools may take a bigger sub-pool whose size minus `range`
still covers the request; else out of layout: the highest free region
above layout_end (carved from its top); else the spare pool (out of
layout) when `can_from_spare`; else, if `gs_ver != ver`, the old layout.
Each attempt counts in the sub-pool's histogram of buffers left (0, 1, 2,
more) for `fixed_pool_count`. Header: magic 0x5A5A7878 (0xDEDEDEDE once
back in its layout), pool, pa, size, ddr, va, owner/free/alloc tags,
count, fd, layout version, out-of-layout flag, user-buffer flag.

**Free** (`ms_buf_free(header, tag)`): tag must be among the owners (tag
0x2 always passes for fixed buffers); count--, owner &= ~tag, free |= tag;
at 0 the buffer leaves the user list, goes back to its sub-pool (or is
dropped if its layout is older than old) or its region merges back into
the free regions; then waiters: synchronously for tag `MS_GS`, otherwise
from a vg timer thread.

**Waiters** (`ms_fixed_buf_start_to_wait(pools[2], sizes[2], priv, user,
cb)`, `cb(priv, size)`): accepted (0) if the current layout has the size,
or the old one has and the spare pool may be used, else -1 (-2 no
memory); a second entry goes to the ratio pool. On a free, waiters are
tried in order of decreasing size: one with a ratio pool is woken at once;
one whose size was freed in a layout too; others if the current or old
layout, the free regions or the spare pool can serve; the first is called
(outside the locks) and stays listed, marked, until gs cancels it
(`ms_two_fixed_buf_cancel_wait(pool, sub, user)`: 1, or -1). A free in
the spare pool tries the waiters of the pools that borrow from it.
`ms_fixed_buf_query_wait` gives the first waiter's job id.

**Variable layout** (`{slot_size, win_size, slot_id}` ended by size 0, at
most 159): slot < 0x5000 or window < 0x1000 or > 64 MiB panics; sorted by
slot size, consecutive from the page-aligned start; too big: slots scaled
by ratio when that stays above the window, then cut to the windows, then
"Fatal Error" (empty layout). Slot: range, used area (the last fragment
handed out), count, "incomplete" flag, bytes in use, va.

**Variable allocation** (`ms_varlen_buf_alloc(pool, slot, size,
&need_realloc, user, can_from_free, tag)`; `can_from_free` is unused):
`*need_realloc == 0` is a probe that allocates nothing and sets it to 1.
In a layout only if `size` equals the slot's window; one incomplete
buffer per slot (else panic). Linear mode: 64-byte aligned, after the used
area, else from the slot start up to it. Ring mode (`ring_buf_state` 1):
4 KiB granularity, a buffer that does not fit at the end continues at the
start (two fragments). Failing that: out of layout from the pool's free
regions, then the spare pool; `enc_out_ddr*` pools retry once with half
the size (>= ~8 KiB). Header magic 0x23017A88, two fragments {pa, va,
size}.

**Complete** (`ms_varlen_buf_complete(pool, slot, header, u32 sz[2])`,
gs passes a pointer on AHB): each fragment shrinks to its size rounded up
to 4 KiB (not past its end), a 0-size second fragment is dropped, the
slot's used area ends there (the ring position) and its incomplete flag
clears. Freed incomplete: completed with 4 KiB. A slot whose count drops
to 0 restarts at its start.

**References by pa** (vpd and gs): `ms_reserve_buffer(pa, tag, ddr, fd)`:
the fixed pool holding pa, the live buffer containing pa (-5 if none);
a module tag (bits 0..23) already owning it is a double reserve (-1); a
path tag (bits 24..31) with fd 0xFEFEFEF1 (an output) fails if the buffer
is pushed (owner 0x2/0x8) or held by a driver (owner >= 0x80); count++,
owner |= tag (path: fd 0xFEFEFEF0 sets 0x2, 0xFEFEFEF1 sets 0x8), alloc_fd
set if it had none; returns the count. `ms_release_buffer(pa, tag, ddr)`
= `ms_buf_free`. `ms_reserve_varlen_buffer(header, tag)` (0; refuses an
incomplete buffer), `ms_release_varlen_buffer(pa, tag)` (exact pa).

**vpd helpers.** `ms_check_user_buffer(pa, ddr)`: 0 if a fixed pool holds
pa. `ms_user_pa_to_va(pa, ddr)`: through any pool's mapping, 0 if none.
`ms_clear_all_blk(arg)` / `ms_clear_pool_blk(name, ddr)` (-2 no pool):
free the user buffers owned by 0x20 (lib). `ms_query_reserve_buf_fd(n,
fds)`: with fds NULL the number of user buffers pushed (owner 0x2/0x8),
else their fds (not 0 or 0xFEFEFEFE), at most n.

**Tag names** (from /proc): 0x1 gs, 0x2 push_in, 0x4 usr, 0x8 push_out,
0x10 dump, 0x20 lib, 0x40 trig, then cap, dec, ecn, h26xe, jpge, vpe, di,
osg, disp0..3, adec, aenc, dti, dto, ivs, 3dnr from 0x80 up.

**/dev/ms** and **/proc**: see [ms/README.md](../ms/README.md); the
vendor's quirks there (ioctl 6 falling into 8, unknown ioctls returning
0, the buffer-info overrun) are listed under its deliberate differences.
