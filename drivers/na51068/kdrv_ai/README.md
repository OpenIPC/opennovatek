# open_kdrv_ai (NA51068: the NT9832x SDK's `vendor/ai` `kdrv_ai.ko`, 01.11.2104270)

The NT98321 / NT98323's neural-network engines: the CNN, NUE and NUE2,
for a program that builds its own link lists (`tools/nvtm_run` and an
OpenIPC/nvtnpu-models `.nvtm`, `tools/nue2_run`, vigil's recorder
detection). NA51103's
[open_kdrv_ai](../../na51103/kdrv_ai/) through wrappers: the same
driver, the same in-kernel interface (`include/kdrv_ai/kdrv_ai.h`) and
user link-list commands on `/dev/nvt_ai_module0`, with NA51068's register
table (`kdrv_ai_regs.h`, `CHIP_NA51068`). No board ships the vendor
module; OpenIPC's `load_novatek` loads this one.

    insmod open_kdrv_ai.ko [timeout_ms=2000]

- Binds the board's `ai@fecc0000` node (`"nvt,kdrv_ai"`: NUE
  `0xFECC0000` + 0x1F8, NUE2 `0xFEC20000` + 0xF4, CNN `0xFEC40000` +
  0x218, SPI 3 / 94 / 2, the order NA51103's node has).
- Clocks `fecc0000.ai`, `fec20000.ai`, `fec40000.ai` on `pll2`
  (na51068-clk.c; 600 MHz in its table). Preparing one releases the
  engine's reset (CG 0x50: CNN [0], NUE [13], NUE2 [14]), enabling it
  ungates the bus and APB clocks (0x60: [9], [28], [22]; 0x74: [1], [18],
  [17]); unloading gates them and puts the engines back in reset. Without
  its clock an engine is left out: its registers are not touched.
- SRAM out of shutdown while loaded: `CNN_SD` 4, `NUE_SD` 5, `NUE2_SD` 6
  (plat-na51068 `nvt-sramctl.h`). There is no shared SRAM mux to move
  (NA51103's `cnn_shared_sram`).
- `AI_IOC_GET_VER` is `'M'` 36 (`0xc0044d24`), the version
  `"01.11.2104270"`; the user link-list commands (`OPEN` 7 ... `ENG_INIT`
  21) have NA51103's numbers and layouts.

## The engines, against NA51103

From the SDK's register headers (`cnn_reg.h`, `nue_reg.h`,
`nue2_reg.h`) and what its `cnn` / `nue` / `nue2` objects write:

| | NA51103 | NA51068 |
|---|---|---|
| list base (offset updates) | CNN 0x204, NUE 0x1CC, NUE2 0x09C | none: a job with `ll_base` is refused |
| list address bits 35:32 | CNN 0x254 / 0x260 | none: lists below 4 GiB |
| CNN reset | AXI disable 0x214 [0], idle 0x214 [16] | the same (the SDK's `cnn_reset` waits for `CNN_IDLE`, 0x1FC [15], which stays 0 on an NT98321) |
| CNN list fire | LL_FIRE [28] | LL_FIRE [28], `CNN_SRAMCTRL` [25:24] cleared (`cnn_ll_enable`) |
| NUE2 | NT98533's: terminate 0x094 | NT98520's: terminate 0x090 |

The rest (interrupt enable / status, list address, terminate, the NUE's
DMA disable and idle, NUE2's AXI disable and idle at 0x0F0 [0] / [31],
the link-list command format) is the same. Of the CNN's computation
registers nvtc writes, three are reserved on NA51068:
`POOLING_SIGNEDNESS` (0x064 [14]), `FCD_KQ_TBL_UPDATE_DISABLE` (0x004
[20]) and `CYCLE_COUNT_EN` (0x200 [16]). The first changes nothing: the
NT98321's max pool compares int8 as signed with the bit set or clear.

The NUE's reset still warns "DMA not idle": 0x1AC [0] does not read back
set on an NT98321 and [15] stays 0 (it reads 0x1F00). Nothing runs on
the NUE yet; the wait is bounded (10 ms).

## NUE2 on an NT98321

The NT98520 generation (the SDK's `nue2_reg.h`, `NT98520_NUE2_Reg.h`):
against NA51103's NUE2, for the registers a YUV-to-RGB list writes,

- sizes are 11 bits (at most 2047): input 0x044, scaled 0x058, and 0x05C
  is the mean's input size (`SUB_IN`), not NA51103's field there; with
  the DC mean (0x004 bit 15 clear) its value changes nothing;
- 0x004: YUV to RGB [0], mean [1], signed out [14], YUV mode [23:21]
  (0 NV12, 1 NV21, what the SDK's `nue2_set_yuv_parm` writes); no
  upscale bits (NA51103's [24], [25]): the SDK refuses a scaled size past
  the input's, so NUE2 here only scales down;
- 0x048 / 0x04C: the down rate and the step's fraction, as on NA51103
  (the SDK's `nue2_set_scale_parm` works them out the same way);
- terminate 0x090, no list base (above).

Measured with `tools/nue2_run` against `tests/nue2_ref.py` (random
pictures; NV12 and NV21; 640x384 and 160x160 unscaled; 1920x1080,
704x576 and 1280x720 scaled down; a mean of 123, 116, 103 with signed
output): every output byte equal, about 2.4 million, with NA51103's
rules (its `docs/ai.md`, "NUE2 on silicon": the matrix, each chroma
sample for its 2x2 pixels, the bilinear weights and rounding) but one:
**the scaling runs between rows first, then along each row** (NA51103
along each row first), each pass rounded to 8 bits
(`nue2_ref.py --vfirst`).

    nue2_run PHYS IW IH OW OH IN OUT [-m R,G,B] [-s] [-21]
    nue2_ref.py ref IW IH OW OH IN OUT --vfirst [--nv21] [--mean R,G,B --signed]
    nue2_ref.py cmp REF OUT OW OH

## Tests

`tests/kdrv_ai68_test.c` (host): the ioctl numbers, structure sizes and
version, and the register table against the node's windows.

On an AHB8008R-LME-NVT (NT98321, the CNN at 600 MHz, PLL2 ratio
0x640000), `tools/nvtm_run` (NA51103's, built here too) with
nvtnpu-models' `scripts/hwtests.py` set: every test's outputs equal the
simulator's byte for byte -- a 3x3 and a 1x1 convolution reading the
per-pass limit (129024 bytes) in one pass, an int8 eltwise add, SPPF's
signed max pool with `POOLING_SIGNEDNESS` set and clear, and the release
`yolov8n.nvtm` (640x384) on two coco128 pictures, all six outputs, in
15.9 ms a run (15.84 to 15.93 over 20). Loads, runs and unloads with no
error; unloaded, the three engines are back in reset and gated.
