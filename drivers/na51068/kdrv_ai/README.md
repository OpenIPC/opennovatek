# open_kdrv_ai (NA51068: the NT9832x SDK's `vendor/ai` `kdrv_ai.ko`, 01.11.2104270)

The NT98321 / NT98323's neural-network engines: the CNN, NUE and NUE2,
for a program that builds its own link lists (`tools/nvtm_run` and an
OpenIPC/nvtnpu-models `.nvtm`). NA51103's
[open_kdrv_ai](../../na51103/kdrv_ai/) through wrappers: the same
driver, the same in-kernel interface (`include/kdrv_ai/kdrv_ai.h`) and
user link-list commands on `/dev/nvt_ai_module0`, with NA51068's register
table (`kdrv_ai_regs.h`, `CHIP_NA51068`). No board ships the vendor
module and `load_novatek` does not load this one.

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
