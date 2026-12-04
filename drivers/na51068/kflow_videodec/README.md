# open_kflow_videodec (NA51068)

Replaces `hdal/kflow_videodec/kflow_videodec.ko` (0x01000F00 on
AHB80N16T-LM-V2, NBD80N32RA-KL, AHB80N04R-MH; 0x01000E00 on AHB88N04R-LM,
the same logic): the em decoder entity (`TYPE_DECODER`, `"decode"`) and
`/dev/vdodec_ioctl`. H.26x jobs go to open_h26xdec, JPEG jobs to
kdrv_jpg's decoder.

The flow is NA51103's (`../../na51103/kflow_videodec/`, its
[README](../../na51103/kflow_videodec/README.md) and
[docs/kflow_videodec.md](../../na51103/docs/kflow_videodec.md)): entity,
putjob, failed-job list, reference buffers, stop, `/proc`. The vendor
module's debug objects in the NT9832x SDK (`vdodec_*.o`, same code as the
`.ko`) gave the layouts. What NA51068 does differently:

- [`include/kflow_videodec/kflow_videodec.h`](../include/kflow_videodec/kflow_videodec.h)
  (overrides NA51103's): the SDK's ABI. `KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO`
  is `0xc0906466` with 0x90 bytes (two format words per codec), the only
  ioctl the App's hd_videodec issues; `0x40106482` / `0x40106483` set and
  release the H.265 work buffer (hd_common, per pool block).
- [`include/kflow_videodec/vdodec_chip.h`](../include/kflow_videodec/vdodec_chip.h):
  64 minors, a 1024-entry failed-job list, version 0x01000F00, and that
  the property conversions and the JPEG backend are the two files below.
- [`vdodec_prop68.c`](vdodec_prop68.c) (host-buildable, NA51103's
  `vdodec_prop.c` included for the shared helpers):
  - `DST_BG_DIM` (0x103) must be 16-aligned for both codecs (NA51103:
    64); the picture area is 16-aligned for H.264, 64-aligned for H.265;
    the out buffer's size is the job's buffer's; mbinfo after the
    picture, `area * 5 / 16` (H.264) or `area / 16` (H.265).
  - Out buf 0 must hold the picture, and for H.265 its mbinfo too. For
    H.264 the picture alone: the SDK sizes no MB info for it
    (`kdrv_videodec_lmt.h`: `H264D_MBINFO_SIZE` 0, "sdk mode is not
    support B frame"), and the NBD80N32RA-KL's Sofia decodes H.264 into
    720x576 backgrounds with the H.265 size, 691200 bytes: the picture
    and less than `area * 5 / 16`. H.264 writes no MB info with
    h26xdec's `disable_mv_wo` (the vendor's default); the size passed
    down is `area * 5 / 16` or the room after the picture, the smaller,
    the bound h26xdec keeps to with `disable_mv_wo=0`.
  - `SUB_YUV` (0x500): 0, 2, 4, 8, 16 (NA51068's copies), else the job
    fails.
  - Results: `DST_FMT` = vpd type of the picture, then the sub copy's
    three times; `0x513` (sub size) only when there is a copy; `0x500` =
    the ratio itself; no `0x517` fraction. vpd types: 4 -> 0x10, 7 (16x2)
    -> 0x13, 8 -> 0x14, else 0.
  - The hardware spec: 64..4096, H.264 aligned 16, H.265 64, addresses
    16 / 32, formats 0x10 / 0x13, bitstream alignment 4; JPEG 64..4096,
    16, format 0x14.
  - JPEG: the SDK's 48-byte `KDRV_VDODEC_PARAM` with kernel virtual
    addresses (`jpeg_hdr_addr` = in buf 0, `y_addr` = out buf 0),
    `raw_size`, `fd`, `job_id`; results `DST_DIM` = the picture,
    `DST_BG_DIM` = it 16-aligned, `DST_FMT` = vpd(`yuv_fmt`) (0x14).
- [`vdodec_jpeg68.c`](vdodec_jpeg68.c): NA51068's kdrv_jpg interface,
  the functions taken by name when kdrv_jpg is there:
  `kdrv_videodec_jpeg_open(chip, 0x3300)` (0 or negative: failed),
  `kdrv_videodec_jpeg_set(0, 4, &ops)` once, the two-argument
  `kdrv_videodec_jpeg_trigger(id, &param)`, `ops.callback(&param, NULL)`
  (the item found by `param.job_id`, done when `errorcode` is 0),
  `kdrv_videodec_jpeg_close(id)`. The same block the enc group's
  open_kdrv_jpg implements
  ([`include/kdrv_videojpeg/kdrv_videodec_jpeg.h`](../include/kdrv_videojpeg/kdrv_videodec_jpeg.h),
  theirs, copied unchanged).

## Load

    insmod open_kflow_videodec.ko

after open_em, kdrv_jpg and open_h26xdec (`vg_boot.sh`). Parameters:
`max_job_array` (1024), `en_h264`, `en_h265`, `en_jpeg`,
`dec_dump_error_bs`; NA51103's `max_minor_num` (64 here) is accepted.

## Differences from the vendor module

NA51103's list applies (failed jobs instead of panics, unload closes the
channels, kdrv_jpg optional at load). And:

- JPEG: the bitstream size is `BS_LENGTH` (0x700) when the job has it;
  the vendor takes the first input property's value, whatever its id.
- A bitstream longer than in buf 0 continues in in buf 1 (a wrapped ring
  buffer), as NA51103's AHB build; the vendor passes in buf 0 only.
- NA51103's `0x40086484` (the channel's last property 0x40c) is answered;
  the vendor returns 0 for it without doing anything.
- An H.26x job whose out buf 0 cannot hold the picture (and, for H.265,
  its mbinfo) fails; the vendor checks nothing.
- No `kflow_videodec_jpeg_get` export (the vendor has none either).
- On unload the JPEG callback is cleared with `set(0, 4, NULL)`;
  open_kdrv_jpg refuses a NULL callback (see the enc group's README),
  as the vendor kflow, which never clears it.

## Tests

- `tests/kflow_videodec68_test.c` (`make test`): ioctl numbers and
  sizes, parsing (alignment, areas, ratios), results, JPEG block and
  results, the spec word by word.
- `tests/vdec68_e2e/` (`make selftest`, qemu-smoke.sh): usr_proc's decode
  trigger through em, this module and open_h26xdec, H.264 and H.265
  pictures checked against ffmpeg; a JPEG job through
  `tests/kdrv_jpg68_stub/` (NA51068's kdrv_jpg decode interface, stubbed)
  when no kdrv_jpg is loaded.
- `tools/vdodec68.c`: `spec` (the 0x90-byte query, checked against the
  vendor's values), `cabac` (set / release).
