# open_usr_proc (vendor `usr_proc.ko`)

The HDAL "user trigger" (`kflow_common/usr`): vpd turns a user-space
request (a `USR_PROC_*` ioctl on `/dev/vpd`) into a call of one of the
exported `usr_trigger_*()` functions here, which builds one em job — a
`struct video_user_work_t` with buffers and named input properties — and
hands it to em (`em_user_putjob()`). Without a callback the call returns
when em has finished the job (results are read back from em's output
properties); with one it returns at once and the result reaches the caller
as a `usr_*_cb_info` structure from em's completion.

Load after open_log (it uses `printm`/`damnit` and the `/proc/videograph`
directory open_log creates): `insmod open_usr_proc.ko`, no parameters.

Prototypes, structures and the em/ms interfaces are in
[`include/kflow_common/usr.h`](../include/kflow_common/usr.h),
[`em.h`](../include/kflow_common/em.h), [`ms.h`](../include/kflow_common/ms.h)
and [`h26x_param.h`](../include/kflow_common/h26x_param.h).

## em.ko and ms.ko

The vendor module depends on em.ko and ms.ko (now `open_em.ko` and
`open_ms.ko`). open_usr_proc does not link against them, so it still
loads (and fails its triggers) without them:

- `em_alloc_fd`, `em_free_fd`, `em_signal`, `em_stopjob`, `em_user_putjob`
  are taken with `symbol_get()` the first time they are needed, and again
  on every later call until all five are there, so an em loaded after
  usr_proc is used. References are dropped at module exit (while held, em
  cannot be unloaded, as with the vendor dependency).
- While em is absent: every trigger returns -2 (the "em refused the job"
  code) before allocating anything, `usr_alloc_fd` returns 0 (no fd),
  `usr_free_fd`/`usr_stop_fd` return 0 as always (stop logs a failure). The
  first miss is logged once.
- `ms_cache_create/alloc/free/destroy` are taken at load time. With ms.ko
  present the job objects come from ms caches named as the vendor's
  (`USR_user_work`, 2200 bytes, 32 reserved; `USR_h26x_param`, 468
  bytes, 16 reserved); otherwise from slab caches of the same names and
  sizes (`GFP_ATOMIC`). ms loaded later is not picked up (it would only
  change where the same objects come from).

## Exported symbols

All 17 of the vendor module, same names and argument conventions
(`include/kflow_common/usr.h`):

| Symbol | em type / notes |
|---|---|
| `usr_alloc_fd(type, chip, engine, channel)` | `em_alloc_fd`; types 0x10 0x20 0x31 0x33 0x40 0x41 0x60..0x63 0x90; 0x80 and 0x81 are swapped (em: grab 0x81, render 0x80); others: error, 0 |
| `usr_free_fd`, `usr_stop_fd` | `em_free_fd`, `em_stopjob`; return 0 |
| `usr_trigger_capture` | 0x10; the output buffer is both in and out, address rounded up to 32 |
| `usr_trigger_vpe` | fd >> 24; `->next` chains several jobs into one em job group |
| `usr_push_list_vpe` | the same for an array of `num` parameters and fds |
| `usr_trigger_video_jpeg_encode` | 0x33; synchronous: `out_bs_info` = bitstream length (property 0x700) and slice type (0x809) |
| `usr_trigger_video_adv_h26x_encode` | 0x31; the 468-byte `h26x_param_set` goes as extra input data; `force_keyframe` sends `em_signal(fd, 'FKEY')` first |
| `usr_trigger_video_decode` | 0x20, chip = fd bits 23:20; out buffer 2 = sub-yuv plane; synchronous: decoded type (0x100) and dim (0x102) written back |
| `usr_trigger_osg` | 0x41; in = out |
| `usr_trigger_lcd` | fd >> 24; addresses rounded up to 32, output VA 0 |
| `usr_trigger_ivs` | 0x90; input only |
| `usr_trigger_au_render` | 0x80; input only |
| `usr_trigger_au_grab` | 0x81; four per-channel properties (`pch`) per set bit of `channel_bmp` |
| `usr_parse_buf_type`, `usr_get_buf_type` | accepted types: 0x10..0x16, 0x20..0x22, 0x31..0x34, 0x90 |
| `usr_get_info_from_property` | format/xy/dim/bg dim/frame rate from an em property list |

Return values of the triggers: 0, -1 (bad arguments, no memory), -2 (em
refused the job or is absent), -3 (synchronous encode result incomplete).

The property names and value packings each trigger sends are those of the
vendor build and are pinned by `tests/usr_proc_test.c`; dims and x/y go as
`hi << 16 | lo`. The input list ends with an empty-name entry (not for osg
and ivs, as in the vendor).

### Callback structures (Xiongmai layout)

Differences from the NA51068 SDK `usr_trigger.h`, from the offsets the
vendor callbacks write:

- `usr_vpe_cb_info`: `{ fd, ddr_id, status, out_addr_pa }` (ddr_id added).
- `usr_lcd_cb_info`: `{ fd, out_addr_pa, ddr_id, status }`.
- `usr_osg_cb_info`: `{ fd, out_addr_pa, status }`.
- `usr_enc_cb_info`: one word (em property 0x701, meaning unknown) between
  `bs_addr_pa` and `bs_len`.
- `usr_dec_cb_info`: `buf_type2` (sub-yuv plane format) after `buf_type`.
- `usr_cap_cb_info`, `usr_au_grab_cb_info`: timestamp is the low 32 bits
  of em's job root time.

### Parameter structures (Xiongmai layout)

- `usr_video_frame_info_t` is 64 bytes (SDK 40): poc_info at 20, src_fmt
  24, timestamp 32, sub_yuv_ratio 40, dec_out_mode 48, max_ref_num 52.
  Words 12..19, 44 and 56..63 are not read; their names are unknown.
- `usr_param_cap_dst_t` has one more word (`cap_method`, 0..2 go to
  `cap_feature` bits 6:5).
- `usr_param_vpe_t` (156 bytes) ends with `side_info_ofs`/`side_info_size`.
- `usr_video_adv_h26xenc_param_t` has `force_keyframe` between
  `slice_type` and the parameter pointers.
- `usr_video_jpeg_encode_param_t`: the JPEG block is
  `{ image_quality, src_dim, rotate, bitrate, frame_rate_base,
  frame_rate_incr, qp_value, min_qp_value, max_qp_value, vbr_mode }`
  (SDK: `{ rc_mode, init_quality, bitrate, src_dim, rotate }`).
- `h26x_param_set`: rate control block is 80 bytes (SDK 64); the tail is
  kept as raw words.
- `usr_buffer_info_t`: see "AHB and NBD builds".

`usr_proc/usr_main.c` pins all of these with static asserts.

## /dev/usr_proc

Misc device, dynamic minor, name `usr_proc` as in the vendor module. It has
no interface: `ioctl` logs "usr_proc_ioctl doesn't implement." and returns
0, as the vendor does. The Xiongmai `App` never opens it (its `USR_PROC_*`
ioctls go to `/dev/vpd`), so there is no exerciser in `tools/`.

## /proc/videograph/user_trigger/dbglevel

Read: `Log level = %d (0: none, 1: flow, 2: detail)`. Write a number to set
it. Flow and detail messages go to the printm log only; errors go to both
the printm log (module "TR") and the kernel log.

## Module parameters

None (the vendor module has none either).

## AHB and NBD builds

The two boards ship the same source (same strings and version v2.15)
built at different dates (NBD February 2023, AHB August 2023) with
different inlining; the job building matches field for field except for
one structure: **`usr_buffer_info_t`**. The AHB build (and this module)
reads `addr_pa2`/`addr_va2`/`size2` at offsets 20/24/28; the NBD build at
16/20/24, as in the SDK. It only matters to the decoder's sub-yuv plane
and only to a vpd built against the other layout; vpd will be rebuilt
against this header, so the AHB layout is used for both boards.

## Differences from the vendor module

- `usr_trigger_video_decode` with a bitstream or output address that is
  not 32-byte aligned: the vendor calls `damnit()` and goes on; this
  module logs and returns -1.
- `usr_trigger_au_grab`: a too small output buffer returns -1 (vendor: 0
  without queuing anything, so the callback never came); more than 6
  channels return -1 (the vendor wrote past the 32-entry property array).
- A property list that would exceed 32 entries is cut and logged (the
  vendor restarted it from index 0).
- The vpe completion copies what it needs before freeing the job group
  (the vendor read the callback pointer from freed memory).
- The synchronous encoders free the job on the "result incomplete" (-3)
  path; the vendor leaked it.
- Like the vendor, a job with a callback that em refuses is not freed here.

## Uncertainties

- The meaning of em output property 0x701 and of the unnamed words in
  `usr_video_frame_info_t` and `usr_buffer_info_t` (AHB word 16).
- `cap_method` is a guess at the name of the last capture word (its 0..2
  range matches `vpd_cap_method_t`).
- `usr_param_vpe_t.sub_ratio_thld` is not read: the vendor sends the
  di/dn/sharpness word as the `sub_ratio_thld` property; this module does
  the same so em sees what it saw before.
- Whether em completes (and so frees) a job with a callback that
  `em_user_putjob()` refused.

## AArch64

The callers are our own modules, so the kernel structures here are pinned
for AArch32 only (the vendor layouts, for mixing) and follow the headers
in AArch64. Differences of the aarch64 build (usr_proc v2.17) that are
followed: the parameter set's kernel address goes as two properties,
`h26x_param_addr_l` / `h26x_param_addr_h` (em ids 0x810 / 0x811), and the
vpe job sends `vpe_slice` (`usr_param_vpe_t.vpe_slice`, from vpd's
v2.136 trigger) after `side_info_size`. `h26x_param_set` is 480 bytes
there (the ms cache object follows).
