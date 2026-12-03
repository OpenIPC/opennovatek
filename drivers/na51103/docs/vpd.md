# vpd: graph descriptions, em parameters and reverse-engineering notes

Notes for `open_vpd` (see [vpd/README.md](../vpd/README.md)), worked out from
the vendor `vpd.ko` v2.133 (AHB80N04R-MH-V3, Aug 2023), cross-checked with
v2.132 (NBD80N32RA, Feb 2023), the NA51068 SDK headers (`vpd_ioctl.h`,
`trig_ioctl.h`, `common_param.h`, `vplib.h`, `dt_entity_if.h`) and the
ioctl constants in both boards' `App`.

## ABI evidence

- The vendor `vpd_ioctl()` compares the command against 71 constants (`V`
  and `U` types); all are in `include/kflow_common/vpd.h` and pinned by
  `vpd/vpd_abi.c`. The AHB `App` uses the same constants plus `V23`
  (`VPD_RELEASE_VG_BUFFER`, not decoded by the kernel: -ENOTTY). Its error
  strings name the commands (`VPD_SHM_SET_HDAL_PID*` are V83/V84,
  `VPD_GET_HDAL_DDR_INFO` V87, `VPD_SET/GET_CHK_TRI_BUF_INFO` V88/V89,
  `VPD_SET/GET_HDAL_MAX_FPS` V90/V91, `VPD_DRAW_LINE` V43).
- Sizes in the command words fix the structures: e.g. `vpd_entity_t` 532
  (`VPD_UPDATE_ENTITY_SETTING` 568 = 36 + 532), `vpd_sys_spec_info_t` 280
  (two 20-entry h26x tables + a 100-entry jpeg table, the copy sizes in
  `VPD_SET_ENC_QP_RATIO`), `vpd_mem_init_t` 6784 = 128 × 52 + 128 (13-word
  pool entries walked by `vpbuf_mem_init`).
- The NBD `App` and kernel use 8 bytes less in every structure with a
  `usr_buffer_info_t` (see the README).
- Entity data sizes are the vendor's `vplib_get_entityStructSize`: capture
  128, decoder 52, vpe 264, h26x 732, mjpeg 68, display 56, datain 40,
  dataout 24, audio grab 1592, audio render 40, osg 20, 3dnr 0, di 52.

## The graph description

`VPD_SET_GRAPH` passes one buffer of `vpd_graph_t.len` bytes:

```
0     vpd_graph_t (72): valid, name[20], len, id, buf_size, type,
      entity_nr, line_nr, group, gs_priv, entity_priv, entity_offs, line_offs
...   entity: "ENTY", next entity offset (0 ends), vpd_entity_t (532), data
...   line:   "LINE", next line offset, line_idx, link_nr,
              link_nr x { in entity offset, out entity offset }
```

All offsets are from the start of the buffer; links point at an entity's
magic. `vpd_entity_t.sn` is the entity's em fd layout with the em type in
bits 31:24. The vendor keeps the copy (one of 8 slots: 0..8 with slot 0
unused) and appends 88 bytes of private data per entity; open_vpd keeps the
private data apart. A large graph (types 1, 2, 6) may be 30720 × max_channels
bytes, others 98304.

## em fd slots

`vpem_alloc_em_fd_by_fixed` keeps one fd per (type, chip, engine, minor) in
a table, allocating it with `em_alloc_fd` on first use and never freeing it:

| em type | limits | slots |
|---|---|---|
| capture 0x10 | chip ≤ 3, engine ≤ 31, minor ≤ 7 | 0..1023 |
| decoder 0x20 | engine 0, minor ≤ 127 | 1024 + chip × 128 |
| di 0x42 | engine 0, minor ≤ 127 | 1536 + ... |
| vpe 0x40 | engine ≤ 1, minor ≤ 255 | 2048 + (engine + 2 chip) × 256 |
| osg 0x41 | engine 0, minor ≤ 255 | 4096 + chip × 256 |
| display 0x60..0x63 | one per chip | 5024 + type + 4 chip |
| datain 0x70 | engine 0, minor < 384 | 5136 + chip × 384 |
| dataout 0x71 | engine 0, minor < 512 | 6672 (chip not used) |
| h26x 0x31 | engine 0, minor ≤ 127 | 7184 + chip × 128 |
| jpeg 0x33 | engine 0, minor ≤ 127 | 7696 + chip × 128 |
| audio grab 0x81 | engine ≤ 4, minor ≤ 15 | 8208 + 16 (5 chip + engine) |
| audio render 0x80 | engine ≤ 4, minor ≤ 3 | 8528 + 4 (5 chip + engine) |

## Entity data to em parameters

`em_set_param(fd, ver_no, data)` gets the type's `video_data_*_t` (em.h),
every word preset to 0xfefefefe. `w[]` below are its words; "dim" and "xy"
pack `hi << 16 | lo` (w, h / x, y).

- capture → `video_data_cap_t`: pool dim (pool[0] w/h), pch, dst_fmt,
  dst_bg_dim, dst xy/dim, buf offset/size, crop xy/dim (as src), src_bg_dim,
  target fps, fps ratio, cap_feature = method[1:0] | auto_aspect << 4 |
  drc << 5 (unset or > 8: 0) | dma << 8, with right-extend | 0x0a100000 |
  palette << 28; ext h/v, flip << 4, dummy skip, md offset.
- vpe → `video_data_vpe_t`: pool dim, 0, pch_count (as max_pch_index), then
  `pch_param[0]`: pch, src_fmt, src xy/dim (or, without a source rect, the
  crop rect and its background in crop_xy/dim/bg_dim), src_bg_dim, x
  offset, dst_fmt, dst xy/dim, dst_bg_dim, dup bg dim, vpe_feature =
  draw_sequence[2:0] | has_palette << 8 | palette << 12 (8 bits) |
  (predict == 1) << 20 | (copy_raw == 1) << 24 | (combined == 1) << 25 |
  dup_region (1, 2) << 28; didn = false_color << 12 | (sharpen == 1) << 8 |
  di << 4 | dn; spnr | tmnr << 8 | sharpness << 16; flip << 4 | rotate;
  buf offset/size, sub ratio threshold, dst rect 2, hole, cascade ratio and
  offset, crop rect 2.
- h26x → `video_data_h26x_enc_t`: pch, src fmt/bg dim/xy/dim, fps, fps
  ratio; if the parameter set's first word is non-zero it is copied as is
  (em then uses only it), else: enc_feature = (codec != h264) | (source out
  == 1) << 8 | slice number << 12; idr | svc << 16 | ltr << 20; rc mode
  0..3 → 1..4; rc feature static | change pos << 8 | still << 16; i/p qp
  init | min << 8 | max << 16; bitrate; vui format | 0x10000000 |
  is_enc_frame_rate << 29; vui sar; didn; slice type (0, 1, 2, 3, 5, 6, else
  unset); profile | level << 8 | coding << 16; checksum; rotate; qp offsets
  (ip, kp << 8, range << 16, step << 20, enable << 24, motion aq << 25,
  strength << 26); aq (enable, i << 4, p << 8, max << 12, min << 20); evbr
  qps (bytes).
- mjpeg → `video_data_jpeg_e_t`: pch, fmt, bg dim, xy, dim, 1, restart
  interval, rotate, then the XM rate-control block (vbr mode, quality, min
  qp, max qp, bitrate, frame rate base, incr) as vbr_mode, qp_value,
  min/max_qp_value, bitrate, frame_rate_base/incr.
- decoder → `video_data_decode_t`: pch, dst xy, dst bg dim, fmt, width
  threshold, sub-yuv ratio, max refs, codec (jpeg 145, h264 146, h265 147,
  else 144), XM words 11/12 packed as dec_out_mode.
- display → `video_data_display0_t`: bg dim, src dim, src xy, disp1 dim,
  disp1 xy, fmt, fps, feature; the display index (≤ 5) must match a
  display fd.
- datain → `video_data_datain_t`: pch, audio ? 5 : 0, dim, bg dim, fmt,
  side info offset/size. dataout → `video_data_dataout_t`: id, raw out ? 6,
  raw size, md offset; frame rate = src fps × num / den (≥ 1; 0 without a
  ratio).
- audio grab → `video_data_aenc_t`: 0, rate, bits, tracks, ch bitmaps,
  largest pch, frame samples, then per channel pch, enc type | vch << 16,
  bitrate, offset, length, type | vch << 4 | min(length, 0xffff) << 16.
- audio render → `video_data_adec_t`: rate, bits, tracks, enc type, ch
  bitmaps, unset, block size, 100.
- osg: bg dim, fmt, direction (bits 31:30). di: dst dim, pch × 3, src
  fmt/dim/dim, dst fmt/dim/dim, didn. 3dnr: pool dim, 0x20.

vpd also sets util's pch/vch/bindfd/graph type for the fd.

## Entity features to gs

On a link, from the source entity (all types but vpe_n, display, audio
render) and the sink (display, dataout, audio render):

- `gs_set_flow_ratio`: pool[0].gs_flow_rate = in | out << 16, by ratio when
  both set and within 1:1000, else by timestamp;
- `VPD_FLAG_OUT/INBUF_MAX_CNT` with pool[0].max_counts: buffer count max,
  and (count_decuple + 9) / 10 real buffers, for pool[0].name;
- modes: DONT_CARE_CB_FAIL → 4, HIGH_PRIORITY → 8 (high), STOP_WHEN_APPLY →
  6, FLOW_BY_TICK → 1, ONE_BY_TICK → 9, NO_PUTJOB → 2 (no putjob),
  ENODE_ENABLE → 2 (enable), NON_BLOCK → 5, DIR_CB → 2 (direct callback),
  NEED_INBUF → 7, JOB_SEQUENCE_FIRST/LAST → 11 (1/0), LOW_FRAMERATE → 10,
  NEED_TWO_JOB → 12;
- GROUP: `gs_set_entity_group_action(group_id, priority)`, priority the
  capture vch, `ENTITY_LOWEST_PRIORITY` for vpe, else 0.

## Pools

Each `VPD_SET_MEM_INIT` entry (13 words: ddr, type, an XM word printed as
"Type", size, start, block size/count, 5 shared pool types, add_to_ms; the
list ends at size 0, entries with add_to_ms 0 are skipped) becomes one
`gs_create_hybrid_buffer_pool` with the pool and its shared pools as members
(only the first has the size), named `<type name>_ddr<n>` (user types
`Pool_type_<t>_ddr<n>`, except 103 `osg` and 106 `cnn`, the names libhdal
itself looks up for those types), variable for types 18..24 and 29, with per-type
option/flag values (table in `vpd_lib.c`, `vpd_pool_option`). Each member
gets a layout; at apply the layouts are rebuilt from the entity pools.

## Platform information

`vpd_sys_info_t` (8328 bytes) is graph type/name, 4 chip entries, 128
capture channel entries (40 bytes) at 164, 6 display entries (228 bytes) at
5284, then audio and codec information whose layout differs from the SDK
(kept opaque). The vendor fills it at load and on `VPD_ENV_UPDATE` by
reading text files of other drivers with `kernel_read`
(`/proc/vcap316/vcap0/vg_info` and `ability`,
`/proc/videograph/kflow_audioio/vg_info`, `/proc/flcd300_cmn/vg_info`,
`/proc/flcd200_cmn/vg_info`, `/proc/videograph/vpe308/output_line_buf`),
keeping the display part across updates.
