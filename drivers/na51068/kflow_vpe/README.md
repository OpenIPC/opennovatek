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
- `/proc/kflow_vpe/ver`, `/proc/kflow_vpe/dump_info`; the vendor's per-block
  tuning directories are not provided.
- Parameters as the vendor's (`mod_init`, `max_chip_num`, `max_eng_num`,
  `max_minor_num`, `max_md_lv_num`, `max_total_cam_ch`, `max_proc_num`);
  `dbg` added.
- Exports `vpe_module_init/uninit/get/set` (no module imports them).

## Not implemented

- Picture in picture: a hole (`0x301/0x302`) or a second destination
  (`0x104/0x105`) is refused (the vendor builds a second output for it;
  without a second destination it refuses too).
- Scaling beyond 8x (the vendor's two passes through `SCA_WK_BUF`):
  refused, as the vendor does without a working buffer.
- Merging the jobs of a chain that share a source into one multi-output
  job, software balancing: one VPE321 job per em job.
- TMNR and motion detection in jobs: their settings are stored and read
  back, `MD_EVT_INFO` reports no event, `MD_STS_INFO` zero; pattern
  images and privacy-mask windows are stored but not applied to jobs yet.
