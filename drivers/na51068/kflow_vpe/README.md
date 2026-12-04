# open_kflow_vpe (vendor `hdal/kflow_videoprocess/vpe/kflow_vpe.ko`, 1.1.19.000)

The scaler entity of the NA51068 HDAL video graph: it registers with em
as `TYPE_VPE` (0x40, `kflow_vpe`), turns each em job chain into one
VPE321 job list for [open_vpe321_drv](../vpe321_drv/), and serves
`/dev/kflow_vpe`, the scaler and IQ settings Sofia's HDAL uses. See
[docs/vpe321.md](../docs/vpe321.md).

Load (vg_boot.sh, AHB80N16T-LM-V2 DVR mode):

    insmod open_kflow_vpe.ko mod_init=1 max_chip_num=1 max_eng_num=1 max_minor_num=64 max_md_lv_num=4 max_total_cam_ch=64

## Files

| File | |
|---|---|
| `vpe68_flow_main.c` | module, em entity, `/dev/kflow_vpe`, `/proc/kflow_vpe`, exports |
| `vpe68_flow.h` | host-buildable: properties, the VPE321 job of an em job, per-fd settings, the ioctl commands, HW spec (tested by `tests/kflow_vpe68_test.c`) |
| [`include/kflow_videoprocess/vpe_ioctl.h`](../include/kflow_videoprocess/vpe_ioctl.h) | the ioctl ABI (the SDK's GPL header; NA51103's of the same name is shadowed) |

## Jobs

Each em job (properties `0x001..0x007` source, `0x100..0x105` destination,
`0x300` feature, `0x301/0x302` hole, `0x403` flip / rotation, `0x512` YUV
range; `in_buf.buf[0]`, `out_buf.buf[0]`) becomes one VPE321 job with one
output, as the vendor's flow builds it (the builder was matched job for
job against the stock module, 328 jobs): source and destination types and
the vendor's alignment checks, keep-aspect result regions (feature
[11:8], background palette entry [19:12]), the UV swap of a 4:2:0
"type 0" source, flips and rotation, the YUV range on every output,
scaler taps from `SCA_INFO` by ratio (the first table step not below
it), columns from `kdrv_vpe321_get()` with the vendor's statistics block
step, sharpening and edge smoothing on with the SDK's IQ defaults, MRNR
on request, the mask mosaic block and alphas, the palette. A chain fails
as a whole when one job is refused (as the vendor's). Every chain in
vpe321_drv holds a module reference: rmmod is refused (EBUSY) until their
callbacks, this module's code, have run (as NA51103's kflow_vpe).

## /dev/kflow_vpe, parameters, exports

- All `VPE_IOC_*` of the SDK header with its structure sizes; settings per
  fd (index chip × engines × minors + engine × minors + minor) or global
  (palette, scaler table, pattern images). The answers (defaults, round
  trips, `GET_HW_SPEC_INFO` for every format pair, which returns 1 as the
  vendor's) were compared with the stock module (`tools/vpe68_ioctl`):
  identical. `GET_SCA_WK_BUF` is -EPERM until a buffer is set (vendor).
  Setting physical addresses through `/dev/kflow_vpe` (`SET_PATTERN_IMAGE`,
  `SET_TMNR_MTN_BUF`, `SET_SCA_WK_BUF`, non-zero) needs `CAP_SYS_RAWIO`,
  as `/dev/mem` (EPERM otherwise); `SET_MASK_PARAM_INFO` takes an alpha
  of 0..256 only (EINVAL).
- `/proc/kflow_vpe/ver`, `/proc/kflow_vpe/dump_info`; the vendor's per-block
  tuning directories are not provided.
- Parameters as the vendor's (`mod_init`, `max_chip_num`, `max_eng_num`,
  `max_minor_num`, `max_md_lv_num`, `max_total_cam_ch`, `max_proc_num`);
  `dbg` added.
- Exports `vpe_module_init/uninit/get/set` (no module imports them).

## The fd's masks, pattern image, TMNR; picture in picture

Matched against the stock module the same way (`kflow_vpe68_selftest
feat=1`: before each job the fd is set up through `/dev/kflow_vpe` with
random masks, TMNR, a pattern image, and a hole with a second picture;
540 chains in two boots, 231 jobs the vendor ran, recorded under the
4.9 stack and kept in `tests/kflow_vpe68_ref.h`):

- Masks (`SET_MASK_WIN_INFO`, `_PARAM_INFO`, `_MOSAIC_SIZE`,
  `_BITMAP_INFO`): the vendor's `mask_corner_sorting()` makes a window's
  four lines when the window is set (the leftmost corner, the others by
  their slope from it, largest first: counter-clockwise on the screen;
  a window whose corners are refused is turned off and keeps its old
  lines). Every job carries every window as `mask_data_transform_process()`
  copies it, on or off: mosaic, bitmap type, palette entry, area,
  `256 - alpha`, the lines as last made, "outside" on each line of an
  outside window.
- A pattern image (`SET_PATTERN_IMAGE`, `_SEL`) is the source (all of it
  or its crop, not turned), scaled into the selected percent of the
  window (aligned as a result region, flush right / bottom at 100 %,
  64x32 at least), the rest in the selection's background colour; no
  TMNR for it. A job with a pattern whose `buf_size` is short of its
  picture (uncompressed) is refused.
- TMNR (`SET_TMNR_ENABLE`, `_INFO`, `_MAP_INDEX`, `_MTN_BUF`): the fd's
  parameters; the reference is the fd's previous source of the same
  size, or the source itself ("reference as source", status 3, no
  strengths); the two motion buffers take turns. The vendor's turn
  follows its em buffer reservation, which fails at times on the
  selftest's synthetic jobs: 13 recorded jobs have the buffers the other
  way round (`kflow_vpe68_test` counts them apart). A chain the engine
  does not take leaves no reference behind (its sources may be reused):
  the fd's next job starts from its own source again.
- Picture in picture (a hole, `0x301/0x302`, with a second destination,
  `0x104/0x105`, and optionally a second part of the source,
  `0x005/0x006`): output 0 the job's crop into the window minus the hole,
  output 1 the second part into the second window of the same frame;
  the engine reads the source from its origin to the farther corner of
  the two parts. A turned job with a second part keeps only that
  output. A hole without a second destination is refused (vendor), and
  so is one not inside the window.

## Motion detection and bitmap masks

As the vendor's (see [docs/vpe321.md](../docs/vpe321.md#motion-detection)):
with `SET_MD_ENABLE` an fd's jobs carry MD (the crop in windows of
`SET_MD_WIN_SIZE`, the columns' windows from vpe321_drv), events to the
fd's `evt_buf`, statistics in place in its `sta_buf`, a level map of the
job's own (8 x 32 bytes a window row, allocated with the chain and freed
when it is done, filled from `SET_MD_LV_VPLANE_INFO`; the vendor keeps
one per fd, written when the settings change, which a chain with two MD
jobs of an fd or a chain built while another runs would overwrite before
the engine read it; the columns' windows follow each other, where the
vendor's map is wrong from the third column on),
`md_clr` once after `PARAM_RST` (vpe321_drv does not write it to the
engine, as the vendor's), `md2_upd_on` every `TIME_PERIOD`-th job; the
parameters' defaults are the vendor's. Traced against the stock modules
(`tests/kflow_vpe68_selftest mdtrace=1`): the same lists, the level
map's address aside. A job's tamper / scene-change
status and its windows are kept for `MD_STS_INFO` / `MD_EVT_INFO`. A
buffer missing or too small leaves MD out of the job. Bitmap masks: the
map, its sizes and `bitmap_step` go to the job as the vendor computes
them, or every bitmap mode is turned off.

## Not implemented

- Scaling beyond 8x (the vendor's two passes through `SCA_WK_BUF`):
  refused, as the vendor does without a working buffer.
- Merging the jobs of a chain that share a source into one multi-output
  job, software balancing: one VPE321 job per em job.
- The second MD event copy (`md_evt_duplicate` 2, the vendor's type-53
  buffer with its 144-byte header) and `evt_buf_ep` (PCIe endpoint
  chips); `MD_EVT_INFO` answers at once (the vendor polls up to 200 ms
  for a first finished job).
- TMNR's own reference buffers (the vendor's second mode, writing the
  filtered picture) and the em reservation of the reference.
