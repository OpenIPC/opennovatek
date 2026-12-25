# DEI: deinterlacer and temporal noise reduction (`dei@f0610000`)

The DEI engine turns the two fields of an interlaced capture into a frame
(spatial and motion-adaptive temporal deinterlacing) and can denoise it
against the previous frames (TMNR) with a Gaussian-mixture motion model
(GMM). On the boards it is used by the AHB80N04R-MH-V3 DVR only (capture);
the NVR loads neither module.

| Module | Open replacement | Role |
|---|---|---|
| `kdrv_videoprocess/dei/kdrv_dei.ko` 1.00.01 | [`open_kdrv_dei.ko`](../kdrv_dei/) | the engine: link lists, interrupt, job queue |
| `kflow_videoprocess/dei/kflow_dei.ko` 2.0.5 | [`open_kflow_dei.ko`](../kflow_dei/) | em entity `kflow_dei` (TYPE_DI), `/dev/kflow_dei` |

Load order (`Load_NT98331`): `kdrv_dei.ko sw_bal_mode=1`, then
`kflow_dei.ko max_chip_num=1 max_eng_num=1 max_minor_num=255 max_total_cam_ch=2`.

Sources of the facts below, in this order of weight:

- the vendor modules (NA51103 4.19.148 builds), read in Ghidra: the
  register setters `dei_eng_set_*_buf_reg`, `dei_eng_trig_ll_hw_reg`,
  `dei_eng_trig_single_hw_reg`, `dei_eng_isr_hw_reg`, the list writer
  `dei_drv_ll_*`, the job steps `dei_drv_{roi,tmnr,gmm,dif}_proc` and
  `dei_drv_chk_roi` (kdrv_dei); `dei_flow_to_vg_process`,
  `dei_{roi,tmnr,gmm,dif}_data_transform_process`, the ioctl handlers and
  `dei_roi_get_hw_info` (kflow_dei); their `.data` tables (alignments, IQ
  defaults, destination format codes);
- qemu-bench's `nvt-engine` model of the engine (`hw/arm/novatek.c`,
  `na51103_engines[]`, "nvt-dei", `work=dei`, the DEI321's register file:
  it deinterlaces and denoises as programmed; `docs/novatek.md`), itself
  written from kdrv_dei;
- the NA51068 SDK's GPL `dei321` headers (`dei321_drv.h`, `dei321_drv_ll.h`,
  `dei321_drv_ctl.h`), the previous generation of the block: same
  configuration groups and global enables, but a different list format and
  job interface, and `di_ioctl.h` / `di_iq_def_*.h` (ioctls, IQ defaults).

## Device tree, clock, interrupt

`dei@f0610000 { compatible = "nvt,dei"; reg = <0xf0610000 0x204>;
interrupts = <GIC_SPI 6 ...>; clock-names = "f0610000.dei"; host-id }`.
kdrv_dei matches `nvt,dei` (engine 0), `nvt,dei2` (engine 1) and the PCIe
endpoint variants `nvt,dei{,2}_ep{0,1}` (the open driver: the first two).
The clock is looked up by the device's name (`clk_get(dev,
"f0610000.dei")`) and enabled when the engine is opened. `host-id` is not
read by the vendor driver.

## Registers

32-bit registers; the vendor keeps a 0x204-byte shadow of 0x000..0x200 and
a dirty byte per register, and writes the dirty ones through the link
list (or straight to the engine in single mode).

| Offset | Bits | Meaning |
|---|---|---|
| `0x000` CTRL | 31 | fire the link list at `0x180` (bits 29:24 and 23:0 kept) |
|  | 30 | fire the programmed job (single mode) |
| `0x004` GLB | 0 | TMNR enable |
|  | 1 | spatial deinterlace (SPDI) |
|  | 2 | temporal deinterlace (TMNDI) |
|  | 3, 4 | destination channel 0 / 1 write enable |
|  | 5 | TMNR learning |
|  | 6, 7 | GMM, GMM scene change |
|  | 8 | PMMB (per-line motion block) |
|  | 9 | colour key |
|  | 10 | FCS (false colour suppression) |
| `0x008` FMT | 0 | TMNR result write (`tmnr_rlt_w`) |
|  | 1 | destination compressed (SCE / YC) |
|  | 3:2 | source: 0 progressive (fields one after the other), 1 interleaved |
|  | 5:4 | reference format, same codes |
|  | 8 | destination 4:2:0 (else 4:2:2); bits 7:6 are cleared with it |
| `0x01C` STATUS | 0 | frame done |
|  | 1, 3 | logged as errors by the vendor ISR (meaning unknown) |
|  | 2 | link list done |
|  |  | written back with the value read to clear |
| `0x030` | 15:0 | GMM scene-change threshold |
| `0x034`/`0x038` |  | GMM scene-change weights w0/w1 |
| `0x03C`/`0x040` |  | previous GMM scene-change weights |
| `0x044`/`0x048` |  | PMMB scene-change weights |
| `0x04C` | 15:0, 30:16 | `gmm_alpha`, `gmm_one_min_alpha` |
| `0x050` | 7:0, 11:8, 16:12 | `gmm_init_val`, `gmm_tb`, `gmm_sigma` |
| `0x054` | 27:0, 31:28 | `alpha * 0x1FFF` (accuracy), `gmm_tg` |
| `0x058` | 17:0 | `gmm_prune` (two's complement) |
| `0x070` | 7:0, 15:8, 23:16, 27:24 | TMNR Y/Cb/Cr variance, `k` |
|  | 28, 30, 31 | td GMM motion enable, auto recover, rapid recover (29 kept) |
| `0x074` | 7:0, 15:8, 31:24 | trade threshold, suppress strength, `nf` |
| `0x078` | 3:0, 7:4, 15:8 | variance offset, td GMM motion threshold, motion variance |
|  | 23:16, 28:24, 31 | FCS threshold, weight, enable |
| `0x07C`..`0x08C` |  | nine block motion thresholds: `0x07C` top-left [15:0], top-normal [31:16]; `0x080`..`0x088` two 12-bit values each; `0x08C` [11:0] bottom-right |
| `0x08C` | 23:16, 27:24, 30, 31 | DPR (defect pixel removal) motion threshold, count threshold, mode, enable |
| `0x0A0` | 7:0 | colour key Y pattern (the vendor writes the colour-key enable here) |
| `0x0A4` | 9:0, 16, 17 | top/bottom motion, auto threshold, strong motion, MMB, SMB, EMB, LMB, corner detect, GMM motion; all motion; all static |
| `0x0A8` | 7:0, 15:8, 23:16 | strong edge, strong motion threshold, motion threshold |
| `0x0AC` | 3:0, 15:8 | line admit, LMB threshold |
| `0x0B0` | 7:0, 15:8, 23:16 | MMB, SMB, EMB thresholds |
| `0x0B4` | 7:0, 15:8 | ELA high / low threshold |
| `0x0B8` | 0, 1, 2, 31:16 | OSG top/bottom, MMB scene change enable, its threshold |
| `0x0BC`..`0x0C4` |  | OSG (logo) detection parameters (zero from kflow) |
| `0x0C8` | 0, 1, 2, 15:8, 23:16 | FCS Y motion, compare-reject, polarity judge, reject threshold, reject enable |
| `0x110`/`0x114`/`0x118` |  | source buffer (w, h), window size (w, h), window position (x, y): [12:0] and [28:16]; heights are the frame's (both fields), see below |
| `0x11C`..`0x124` |  | read reference: the same three |
| `0x128`..`0x130` |  | write reference: the same three |
| `0x134`..`0x13C` |  | destination: the same three |
| `0x150 + 4n` |  | DMA address n, bits 31:0 |
| `0x1D0 + 4n` | 3:0 | DMA address n, bits 35:32 |
| `0x190` | 1:0, 3:2, 5:4, 7:6 | boundary: ch0 / ch1 first row, ch0 / ch1 last row |

DMA channels: 0/1 source top/bottom field, 2/3 read reference top/bottom,
4/5 write reference top/bottom, 6 TMNR variance (4 KiB per stripe), 7 TMNR
motion (512 B), 8 PMMB (0x440 B), 9 GMM model (0xFF00 B per stripe), 10/11
destination channel 0/1, **12 = the link list** (`0x180`, bits 35:32 in
`0x200`).

`0x0E4` / `0x0E8` are the IP version and info registers in dei321; the
NA51103 driver does not read them. No interrupt-enable register is
written by the vendor driver; qemu-bench raises the line while the status
is non-zero.

### Parameter checks (`dei_drv_chk_roi`)

Window inside the buffer, nothing zero, and these alignments (pixels):

| | buffer w | buffer h | x | y | w | h |
|---|---|---|---|---|---|---|
| source (both types) | 4 | 2 | 4 | 2 | 16 | 16 |
| destination 4:2:2 | 8 | 2 | 4 | 2 | 16 | 16 |
| destination 4:2:2 compressed | 32 | 2 | 32 | 2 | 32 | 16 |
| destination 4:2:0 | 16 | 2 | 8 | 2 | 16 | 16 |
| destination 4:2:0 compressed | 32 | 2 | 32 | 2 | 32 | 16 |

### Source heights are the frame's

The source (and reference) buffer and window heights, `0x110`..`0x130`,
are those of the whole frame, both fields, for either source type: the
engine reads h / 2 lines of each field. Measured on the NT98332 with an
interleaved source: with the field height programmed (and the destination
twice as high) the engine deinterlaces the top half of the picture only
and leaves the rest of the destination unwritten; with the frame height in
both, the whole picture comes out. The vendor modules pass the em heights
through unchanged (kflow_dei's `dei_roi_data_transform_process` copies
`ID_SRC_BG_DIM`/`ID_SRC_DIM` into the job, kdrv_dei's
`dei_eng_set_src_roi_param_buf_reg` writes them as they are) and place
type 0's bottom field at `top + bg_w * bg_h` bytes, half of a bg_w x bg_h
4:2:2 frame: so `ID_SRC_*_DIM` carry the frame size, the same as
`ID_DST_*_DIM` (the engine does not scale), and the source buffer is one
4:2:2 frame of `bg_w * bg_h * 2` bytes.

### Interlaced inputs on the DVR, and heights not a multiple of 16

vcap316's norm table (`vcap316_common.ko`, the 29-entry list of
`/proc/vcap316/input_module/vi_*/ch/param`; the capture group's docs/vcap316-sw.md) has four
interlaced norms only: 720x576I@25, 720x480I@30, 960x576I@25 and
960x480I@30 (CVBS / 960H). There is no 1080i: AHD/TVI/CVI HD inputs are
progressive. The open vcap316 writes an interlaced input in frame mode as
both fields interleaved and reports `frame_interlace` 1 (it refuses the
two-field method; a single captured field is not a DEI source frame). So
what reaches DEI on the AHB board is a 576- or 480-line interleaved frame
of 288/240-line fields, at most 960 wide (one stripe): all 16-aligned.
kflow_dei also takes `frame_interlace` 0 (two fields one after the other,
the frame's height all the same) and 2.

A height that is not a multiple of 16 (a 1080-line 1080i frame) is refused
by the vendor twice: kflow_dei checks the source and destination windows
against the same alignment table before building the job
(`dei_roi_data_transform_process`) and fails the em job; kdrv_dei checks
again (`dei_drv_chk_roi`). Neither pads or rounds to 1088. The open modules
refuse it once, in kdrv_dei: the job ends with status ERROR and the em
job fails (status -1, callback called), the same outcome. Only a custom
size set through `VI_CH_SET_NORM` (prog 0, height 1080) could produce
such a frame; the stock firmware does not.

## Link list

64-bit commands, low word first (`dei_drv_ll_write_reg`,
`dei_drv_ll_fire_null_cmd`, `dei_drv_ll_fire_next_cmd`):

| hi | lo | |
|---|---|---|
| `0x8000F000 \| offset` | value | register write (hi[15:12] byte enables, all four) |
| `0x20000000 \| addr[39:24]` | `addr[23:0] << 8 \| id` | continue at `addr` |
| `0` | `id` (bits 3:0) | end of the list |

The vendor gives each job one block of 0x650 bytes (202 commands; one job
writes at most 129 registers), six blocks per engine, chains the blocks of
the jobs queued so far with "continue" commands and ends the last one with
an end command (id 0). Fire: `0x180` = list address, `0x200` = bits 35:32,
then CTRL with bit 31 set and bit 30 clear. The engine sets STATUS bit 2
when the list is done (and bit 0 per frame); the ISR writes the status
back, and on bit 2 completes every job of the list.

Single mode (CTRL bit 30, STATUS bit 0) is used by the vendor only before
`dei_drv_module_init` has run; the open driver always uses lists.

## Job flow

```
gs/vpd --em_putjob--> em --putjob(root)--> kflow_dei
  kflow_dei: per em job: properties -> description; stripes of 960 pixels;
             per-channel IQ parameters and state buffers; TMNR references
  --dei_drv_ctl_put_job(head of 1..4 stripe jobs)--> kdrv_dei
  kdrv_dei:  queue per engine (sw_bal_mode=1: the least loaded engine);
             one list block per job, chained; fire; IRQ: list done
  --head->callback(head)--> kflow_dei: job->status = 1 / -1;
             all jobs of the chain done -> root->callback(root)
```

The vendor's head (`struct dei_drv_job_head` here) carries chip, engine,
the job count and a list of job configurations, and a callback;
`dei_drv_ctl_put_job()` returns 7 when it took the head and 6 when it
refused it (then it has set every job's status to 6 and called back).
Job status codes (the vendor's names): 0 IDLE, 1 QUEUE, 2 PROC, 3 PEND,
4 DONE, 5 FLUSH, 6 ERR.

## em properties (input, `dei_flow_to_vg_process`)

| id | name | use |
|---|---|---|
| `0x001` | `ID_SRC_FMT` | only `0x20` (YUV 4:2:2) |
| `0x002` | `ID_SRC_XY` | window x << 16 \| y |
| `0x003` | `ID_SRC_DIM` | window w << 16 \| h (not 0); h of the frame, both fields |
| `0x004` | `ID_SRC_BG_DIM` | buffer w << 16 \| h (not 0); h of the frame |
| `0x100` | `ID_DST_FMT` | `0x20` 4:2:2, `0x21` 4:2:2 compressed, `0x10` 4:2:0, `0x11` 4:2:0 compressed |
| `0x101` | `ID_DST_XY` | destination x, y |
| `0x102` | `ID_DST_DIM` | destination h (w is the source's: the engine does not scale) |
| `0x103` | `ID_DST_BG_DIM` | destination buffer |
| `0x400` | `ID_FRAME_INTERLACE` | 0: source type 0 (bottom field at `top + bg_w * bg_h`); 1, 2: type 1 (bottom field on the next line, `top + bg_w * 2`) |
| `0x703` | `ID_DIDN_MODE` | [3:0] non-zero: TMNR; [7:4] 0 none, 1 temporal (TMNDI), 2 spatial, 3+ both |

Buffers: `in_buf.buf[0].addr_pa` is the source; `out_buf.buf[0]` and
`buf[1]` (when their size is non-zero) are destination channels 0 and 1.
No output properties are set.

A source wider than 960 is cut into stripes of 960 (up to 4): stripe i
moves the source and destination x by `i * 960`.

From a job to the engine (per stripe):

- spatial deinterlace always on; the DIE parameters (`DI_IOC_SET_DIE_INFO`)
  go to `0x0A0..0x0C8` and the boundary register; MMB is forced on when
  EMB or PMMB is;
- PMMB when the DIE `pmmb_en` is set and the channel has its buffer;
- TMNR when the channel's TMNR enable is 1, or 0 and the job's DIDN mode
  asks for it; with the variance and motion buffers; references: the two
  previous source frames of the channel (reserved with
  `video_reserve_buffer(job, 0)`, released when a newer one replaces them,
  the picture size changes, TMNR goes off or the channel is stopped);
  motion thresholds from `motion_th_mult` and the buffer size (100-pixel
  first column, 128x32 blocks, `area * mult / 100`); `td_gmm_motion_th`
  8, auto/rapid recover 1;
- GMM when the channel's GMM enable is non-zero and it has its buffer;
  scene change on, `alpha_accuracy = alpha * 0x1FFF`.

The vendor additionally pre-reserves one more reference at the start of a
stream and rotates three slots; the open driver keeps two (n-1 read,
n-2 write reference), which is what the engine's two reference ports
take. What the engine expects in the write-reference port is not known
for certain.

## /dev/kflow_dei ioctls

Magic `'x'`, `_IOW`/`_IOWR` with the size of a pointer (the numbers
below are AArch32's; in AArch64, as the NBD80N36RA-KL-V3 App's HDAL
issues them, 100..104 and 217 carry 8: `0xC0087864` .. `0x400878D9`;
219 stays `0xC02C78DB`; AArch32 callers on the AArch64 kernel use the
AArch32 numbers through `compat_ioctl`, the structures being alike); the
structures (`include/kflow_videoprocess/di_ioctl.h`) are copied with the
sizes below. `fd` is the channel's em fd; only its chip, engine and minor
are used.

| Number | Name | Structure, bytes |
|---|---|---|
| `0xC0047864` / `0x40047864` | `DI_IOC_GET/SET_GMM_ENABLE` | `fd_di_en_info_t`, 8 |
| `0xC0047865` / `0x40047865` | `DI_IOC_GET/SET_GMM_INFO` | `fd_di_gmm_param_t`, 32 |
| `0xC0047866` / `0x40047866` | `DI_IOC_GET/SET_TMNR_ENABLE` | `fd_di_en_info_t`, 8 |
| `0xC0047867` / `0x40047867` | `DI_IOC_GET/SET_TMNR_INFO` | `fd_di_tmnr_param_t`, 28 |
| `0xC0047868` / `0x40047868` | `DI_IOC_GET/SET_DIE_INFO` | `fd_di_die_param_t`, 120 |
| `0x400478D9` | `DI_IOC_SET_INIT` | `di_die_init_info_t`, 20 (`st_size` must be 20) |
| `0x000078DA` | `DI_IOC_SET_UNINIT` | |
| `0xC02C78DB` | `DI_IOC_GET_HW_SPEC_INFO` | `di_hw_info_t`, 44 |

`DI_IOC_GET_HW_SPEC_INFO`: in `feature` (interlace), `src_fmt`, `dst_fmt`;
out the limits (source 64x32..960x4096, destination 64x48, compressed
160x48, ..960x4096, alignments as in the table above but the source's
reported as 4/4/2/4/16/16 -- the vendor's table read with an offset) and
`src_valid` / `dst_valid` at 0x28 / 0x29. The source minimum width is
raised to the destination's.

Defaults (`di_iq_def_*.h`, the same in the NA51103 `.data`): GMM off,
alpha 32, 1-alpha 32736, init 7, tb 9, sigma 11, tg 9, prune -8207; TMNR
enable 0, learn 1, Y/Cb/Cr 20/12/12, k 3, trade 64, suppress 24, nf 5,
var offset 2, motion var 8, motion_th_mult 3, FCS 16/8/off, DPR 64/1/0/off;
DIE everything on, scene change threshold 1080, strong edge 40, strong md
40, md 10, line admit 4, mmb 16, smb 4, emb 8, lmb 6, ELA 60/20,
boundaries 0.

## Motion of progressive pictures

[`open_dei_motion`](../dei_motion/) uses the TMNR stage as a motion detector
for an NVR, on the pictures it already scales for its neural network
(640x384 4:2:0). Measured on an NT98332 (NBD80N36RA-KL-V3):

- **Input.** The engine takes 4:2:2 only. The luma plane is handed over as a
  packed 4:2:2 frame of w / 2 pixels a line (the engine's Y the odd luma
  bytes, its chroma the even ones: luma all the same for motion), source
  type interleaved (`DEI_DRV_SRC_YUV422_INTER`, the bottom field one line
  on), and the window's and buffer's heights the whole frame's: with a
  field's height the engine processes the top half only.
- **Reference.** TMNR with `rlt_w`: it reads the reference and writes its
  result over it, in place, one buffer a stream; next time the reference
  is the last picture as the engine denoised it. A pair of buffers in turn,
  or the previous raw picture with a scratch write reference, gave the
  same maps. A stream's first picture is its own reference (nothing moves).
- **A destination is needed.** With neither `ch_en` set the engine writes
  no motion map (all zero): a scratch destination is kept.
- **The map (DMA 7, `motion_addr`).** One 32-bit word per 32-line row;
  bit c is block column c, the first 100 engine pixels (200 luma pixels)
  wide, the others 128 (256); at 640x384, 12 words of 3 bits. The block
  thresholds are the vendor's (`area * mult / 100`, first column 100 wide);
  `mult` 1 and `y_var` 8 caught a person-sized object of modest contrast in
  every picture and nothing on still scenes, noise or exposure drift.
- **Cost.** 0.65-0.75 ms at 640x384, 1.2 ms at 704x576, 2.4 ms at
  1280x720; the CPU only reads 48 bytes of map.
