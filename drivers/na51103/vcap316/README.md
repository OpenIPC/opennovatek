# open_vcap316_common, open_vcap316_host0 (vendor `hdal/kflow_videocapture/vcap316/vcap316_common.ko` 0.4.3, `vcap316_host0.ko` 0.3.2)

The NT98331's video capture block (VCAP316, `vcap@f0700000`, SPI 4):
four VI ports of up to four channels each (BT.656 / BT.1120 from the
board's AHD receiver), four scaled DMA outputs ("paths") per channel,
driven through a link-list (LLI) command engine. AHB80N04R-MH-V3 only:
the NT98332 NVR's eFuse turns the block off.

`open_vcap316_host0` is the platform driver of `"nvt,vcap316"`: it holds
the board's module parameters and calls `vcap_drv_lli_init()`.
`open_vcap316_common` does the rest: the em entity, `/dev/vcap0`, the
input-device API for AD-chip drivers, `/proc/vcap316`, and the hardware.
Load order as in `Load_NT98331`, after `open_em`:

    insmod open_vcap316_common.ko vi_dup=0
    insmod open_vcap316_host0.ko sync_time_div=90 ts_sync_time=300

Hardware and software descriptions: [docs/vcap316-hw.md](../docs/vcap316-hw.md)
(registers, LLI command format, interrupt, bring-up) and
[docs/vcap316-sw.md](../docs/vcap316-sw.md) (exports, entity, ioctls,
`/proc`). `include/kflow_videocapture/vcap_ioctl.h` is the ioctl ABI,
`vcap316.h` the exported API.

## How it works

- **Probe** (`sys_mode=1`, the default): only the host — `/dev/vcap0`,
  `/proc/vcap316/vcap0`, the em entity. No register is touched. The device
  is built when HDAL (the App) issues `VCAP_IOC_HOST_INIT` with the VI
  modes, and taken down by `HOST_UNINIT`. With `sys_mode=0` it is built
  at probe from `vi_mode`. Building it needs
  `efuse_check_available_extend2(EFUSE_ABILITY_VCAP1_AVL)` (0x1005) to
  say the chip has the block; `skip_efuse=1` (common) overrides that for
  bring-up.
- **Bring-up** (`vcap_dev.c`): clocks (`vcap_aclk_m0..2`, `vcap_mclk`
  from pll19, `vcap_patclk`), VCAP SRAM power, soft reset, register
  defaults, MD parameter defaults, palette, a NULL slot per path in
  LL_NEXT, LLI mode, the sync / timestamp timers, the pattern generator,
  capture enable, single fire, then the sync tick (0x654C bit 16) is
  unmasked. That tick, `sync_time_div` times a second, is the interrupt.
- **Jobs**: em calls `putjob` (with its lock held); each job of the
  chain is parsed (`dst_fmt`, `dst_dim`, `dst_bg_dim`, `dst_xy`, crops,
  `cap_feature`, frame-rate properties, `buf_offset`/`buf_size`), checked
  against the buffer and queued on its channel/path FIFO (16 deep). The
  host tasklet starts the channel on first use (VI port and channel
  registers from the input device; identity scaler, full crops), computes
  the path's crop / scaler / target crop / DMA registers, and links the
  frame: a normal table (STATUS0, STATUS1, DMA address, skip, UV offset,
  SUBCH), the changed parameter registers in 12-slot update tables, a new
  NULL to park on — fired by turning the current park slot into a
  NEXT_CMD. Up to 4 frames per path are linked ahead. Frame-rate control
  (`target_frame_rate`, `fps_ratio`) links dummy frames (captured, not
  written) for the frames it drops.
- **Output geometry**: source crop, scaler (rule table by ratio, or the
  path's SCALER_SET_PARAM coefficients, map select and H step offset),
  target crop, border extension (manual `cap_extend_h/v`, or auto: the
  picture keeps its aspect ratio inside `dst_dim` and the rest is border
  on the sides `cap_feature` [27:24] enables; palette colour from
  `cap_feature` [31:28]; with an extension `dst_dim` is the whole
  output [inf]). YUV422 or YUV420, progressive, one field, or both
  fields interleaved into a frame — for YUV420 too: field 1 a line
  further, both stepping two lines, which with the one UV offset
  interleaves the CbCr lines as well [inf].
- **Up-conversion** (`/proc/videograph/vcap0/repeat_dummy` 1, target
  rate above the input's): each linked frame takes the jobs it stands for
  from the FIFO; they complete right after it as dummies
  (`repeat_status` 0xfefefefe, nothing written) and the frame reports
  their number in `repeat_status`.
- **Group jobs** (`group_info` mode 1, Wait_Old_Version_Done): a chain
  with `group_id` waits (KEEP) while an older-version chain of the same
  group has not been called back, then goes to the device. Mode 0: plain
  jobs. The version threshold is kept, its effect is not known.
- **Motion and tamper detection** (`vcap_md.c`): the MD block's
  registers (region, the 18 MD and 5 tamper parameters with the four
  levels, the GAU/LVL/EVT addresses) live with the channel's other
  registers and reach the hardware with its next frame, or at once while
  it is idle. MD_CTRL takes the driver's buffers (HOST_INIT `buf_src` 0,
  sized by the MB maxima, allocated on first use) or the library's
  (MD_BUFFER_ASSIGN); MD runs (0x6438, re-learn 0x643C) once the
  channel runs, on the region for its capture size (16x16 MBs, 32x32
  above 1080p, capped by the VI mode and the maxima; MD_SET_MB_SIZE
  overrides). MD_GET_INFO gives the region and the EVT / LVL buffers,
  which the App reads; MD_SET_MB_LEVEL writes LVL. Each frame's STATUS1
  (or, idle, 0x6630/0x662C) carries MD done and tamper; tamper changes
  go to em as VG_TAMPER_ALARM / VG_TAMPER_ALARM_RELEASE and TD_GET_INFO
  reports the alarm.
- **VI duplication** (`vi_dup=1`): VI_REGISTER of a BT.656 two-port mode
  (VI0 -> VI2, VI1 -> VI3) or BT.1120 1CH_BYPASS (VI0 -> VI1, VI2 -> VI3)
  also registers a twin input on the other VI, set up like the primary
  from the same XCAP pins (its input mux selects the primary's source
  [inf]) and kept in step on norm / channel / vport changes. Minors 4..7
  of a channel are paths 0..3 of the twin's channel; masks drawn on
  primary paths 4..7 go to the twin.
- **Fatal reset** (`dbg_mode` 99, or a watchdog: no sync tick for 1 s
  while the device is up): every job fails back (`VG_HW_DELAYED`), the
  block is reset and brought up again, channels restart with their next
  job, MD parameters are kept. The vendor's own trigger was not decoded;
  the watchdog is this driver's.
- **Completion**: on each tick the handler acknowledges the flags; for
  every channel whose 0x663C bit is set it retires, oldest first, the
  tables whose STATUS0 the hardware marked ready — checking the
  channel/path ids, the error bits against `frame_filter`, a "null frame"
  (ended within 5 ms of its link), a list that jumped — and frees their
  slots. The em callback tasklet completes the jobs in put order per
  (engine, minor): output properties (`src_frame_rate`,
  `frame_interlace`, `flip_status`, `repeat_status`, `buf_clean`,
  `yuv_range`), `video_postprocess`, `status`, `root_time` (the STATUS1
  capture timestamp, or system time with `/proc/videograph/vcap0/timestamp`
  0), then the root job's callback once its whole chain is done.
- **Timeout**: a channel with frames linked and none completed for its
  `timeout_ms` (from the input channel; 1000 if 0) is restarted: its
  frames fail back to em, the paths re-park, `VG_HW_DELAYED` goes to em,
  and "Grab Timeout" counts in `diagnostic/channel`.
- **Stop** (em `stop(fd)`): path stop bit, SUBCH cleared, everything
  queued or linked fails back, a fresh NULL, the pending parameter
  updates written by CPU, the channel disabled when no path runs.

## em entity

`TYPE_CAPTURE` `"vcap0"`: 1 chip, 16 engines (`vi * 4 + ch`), 4 minors
(paths); fd `0x10000000 | engine << 12 | path`. Supported `dst_fmt`:
0x20 YUV422, 0x21 YUV422 SCE, 0x10 YUV420, 0x11 YUV420 SCE; capture
methods frame and field. A YUV420 SCE output is laid out as HDAL sizes it
(3/4 of the plain picture) and as both chips' vendor tasklets program it:
lines of ((3 * ALIGN32(bg_w)) / 4 + 15) & ~15 bytes, DMA_W (w / 32) * 24,
DMA_CW ALIGN32(w) * 3 / 4, x at 3 * (x & ~31) / 4 (`vcap_dma_geometry`). Imports `video_entity_register`,
`video_entity_deregister`, `video_entity_notify`, `video_preprocess`,
`video_postprocess` (link-time: `open_em` is loaded first) and `printm`,
`register_/unregister_panic_notifier`, `register_/unregister_printout_notifier`
(`open_log`).

## /dev/vcap0

Misc device; all 50 vendor ioctls (`'V'`, version 0x301, numbers and
structures in `vcap_ioctl.h`), each a wrapper of the exported
`vcap_kdrv_*` function. Wrong version or a failure: `-EFAULT`; unknown
command: `-ENOTTY`. Input-device commands (`VI_REGISTER`,
`VI_DEREGISTER`, `VI_GET_INFO`, `VI_VPORT_*`, `VI_CH_*_NORM`,
`VI_CH_*_PARAM`) work before `HOST_INIT`; the others need the device.

| Group | State |
|---|---|
| VER, HW_ABILITY, HW_LIMIT, HOST_INIT/UNINIT, VG_FD_MAKE/CONVERT, VG_GET_INFO | implemented |
| VI_REGISTER/DEREGISTER/GET_INFO, VI_VPORT_*, VI_CH_*_NORM, VI_CH_*_PARAM | implemented (input devices `vi_0.0.<vi>`; clock delay/invert and data swap reach 0x6200/0x6208) |
| HOST_*_SCALER_RULE, HOST_*_FRAME_FILTER, PALETTE_*, DMA_* | implemented (DMA burst and watermark registers; traffic control stored) |
| MASK_CTRL, MASK_*_WIN | implemented: windows go into the channel's mask registers with the next frame (mirrored onto a twin VI) |
| PATGEN_* | implemented (registers; a channel takes the pattern with `data_src` 1) |
| MISC_* | pid 0, MD timestamp (0x6400 bit 27) |
| SCALER_* | coefficients (with COEF_ADJUSTMENT), map select (MAP_ADJUSTMENT) and H step offset reach SD_CTRL / SD_*COEF; algorithm selections, FIELD_ORDER_SWAP, CHROMA_SRC kept (their bits are not known); pids 1, 2, 17 fail as the vendor's |
| VI_CH_PATH_* | DMA_OVF_DROP kept: the register it sets is not known |
| MD_*, TD_* | implemented (`vcap_md.c`) |

`tools/vcap_ioctl.c` exercises them (`info`, `vi [n]`, `host`).

## Module parameters

`open_vcap316_common`: `vi_dup` (0; 1 enables twin VIs, 16 engines x 8 minors — the vendor registers 9 x 8, which engine = vi * 4 + ch cannot address), `frame_filter`
(0x80), `cap_pinctrl` (0: the driver ORs the VI's capture data and clock
pins into the TOP `PIN_FUNC_VCAP` word; 1: left to the device tree),
`skip_efuse` (0; bring-up only).

`open_vcap316_host0`: `sys_mode` (1), `run_mode` (1; 0 is refused as by
the vendor), `power_mode` (0), `mclk` ({0, 450000000}), `tclk_freq`
(12000000), `sync_time_div` (60; the board uses 90), `vi_mode[4]`,
`chid_chk[2]` (accepted, not implemented), `cap_md[4]`,
`cap_patgen[3]` ({1, 0, 3}), `ts_sync_time` (0; the board uses 300).

## /proc

| Path | |
|---|---|
| `/proc/vcap316/version` | `Version : 0.4.3`, `KDRV_Version`, `IOCTL_Version` |
| `/proc/vcap316/input_module/{version,table}` | input devices; `table` write `0|1` shows twin VIs |
| `/proc/vcap316/input_module/vi_0.0.N/vi/param` | VI parameters; write `id p0 p1` (the App's `02 <d> <d>` clock-delay sweep) |
| `/proc/vcap316/input_module/vi_0.0.N/ch/param` | the four channels; write `ch param v0 v1 v2 v3` |
| `/proc/vcap316/vcap0/{vg_info,scaler_rule,frame_filter}` | `scaler_rule` takes the load script's `rule param v0..v3` (and `99`) |
| `/proc/vcap316/vcap0/vcap0.0/` | after HOST_INIT: `dbg_mode` (0..3, 99 fatal reset), `ability`, `limit`, `dump_reg`, `dump_ch`, `status`, `lli_info`, `ts_timer` (`98 N`, `99`), `diagnostic/{global,channel,clear}`; symlinks `vcap0/ability`, `vcap0/limit` |
| `/proc/videograph/vcap0/` | `info`, `job`, `dbglevel`, `buf_clean`, `timestamp`, `repeat_dummy`, `group_info` (`mode thres`) |

`diagnostic/channel` prints `VI no clock`, `VI fifo full`, `Pixel lack`,
`Pixel fatal lack`, `Line lack`, `CM overflow`, `Grab Timeout`, ... as
`name: count`, the format the App's clock-delay tuning parses;
`diagnostic/clear` takes `1` (all), as the App writes it.

## Exports

All 67 of the vendor module: `vcap_drv_lli_init`, `vcap_drv_lli_remove`,
`vcap_proc_create_entry`, `vcap_proc_remove_entry` (taking `struct
proc_ops` on 5.10), the 13 `vcap_input_*` functions with the 0.4.3
`struct vcap_input_dev_t` (0x1b8 bytes, input version 0x301) and the 50
`vcap_kdrv_*` functions.

## Testing

- `tests/vcap316_test.c` (host): LLI command words, scaler divisors,
  averages, steps and rule bands, the default rule table, DMA geometry
  (YUV422, YUV420, interleaved fields), job properties and buffer checks,
  the per-path registers against the 1080p25 BT.1120 bring-up of the
  hardware document, interlaced capture, status decoding with
  `frame_filter`, frame-rate control, VI register values, ABI offsets;
  YUV420 interleaved fields, border extension (manual and auto),
  scaler overrides; MD region rules (the 1080p bring-up), every MD and
  tamper parameter field incl. the split texture threshold, the EVT/LVL
  map layout.
- `tests/vcap_selftest/` (target): builds the device through the kdrv API,
  registers a BT.1120 VI, sets a 320x240 norm and puts capture jobs into
  `open_em` as user (trigger) jobs, the way `usr_proc` does; checks the
  buffers against the test pattern qemu-bench's `nvt-vcap316` model
  writes (YUV422 whole frame; a newer frame on the next job; YUV420
  scaled into a placed window with the CbCr plane and the untouched
  border; a refused format; motion detection end to end — MD_CTRL before
  the channel runs, the region at its start, the EVT map of the model's
  moving square read at MD_GET_INFO's address, the square in the frames,
  MB levels into LVL, parameters, tamper state; a border in palette 3;
  with `updummy=1` up-conversion 25 -> 50 fps as frame, dummy, frame,
  dummy; the device down and up again with an interlaced input captured
  into a YUV420 frame. `fatal=1`: capture, the shell's fatal reset,
  capture again at rmmod. `dup=1`: a minor-5 job captured by the twin
  VI's channel).
- `tests/qemu-smoke.sh` loads both modules as `Load_NT98331` does,
  writes the board's scaler rules, runs `vcap_ioctl info|vi|host` and
  `vcap_selftest.ko` (with `repeat_dummy` on; then `fatal=1` around a
  `dbg_mode` 99), unloads, loads again with `sys_mode=0 vi_mode=3,1`
  (device at probe) to read `status` and `diagnostic/channel`, and with
  `vi_dup=1` for `vcap_selftest.ko dup=1`.

In qemu-bench (branch `na51103-hdal-models`, `qemu/hw/misc/nvt-vcap316.c`,
test `qemu/tests/test-nvt-vcap316.py`) on `-M nt98331,aarch32=on`, all of
it passes and frames reach em. Not testable there: real video input
(sync, measure, VI errors, interlaced fields from a decoder), the scaler
and mask pixel work (the model writes its pattern at the output size),
the MD algorithm itself (the model flags the MBs of a moving square),
SCE compression, the clocks' real rates, group jobs (HDAL's gs sets
`group_id`; user jobs cannot) and the watchdog's trigger.

## Not implemented

- The channel-id check / clock-edge swap (`chid_chk`): the VI status
  registers holding the latched channel ids are not described.
- DMA overflow drop (`dma_drop`, VI_CH_PATH pid 0), the scaler algorithm
  selections, FIELD_ORDER_SWAP and CHROMA_SRC: stored, their register
  bits are not known.
- Flip (`flip_rotate`): no flip register is known; `flip_status` reports 0.
- Data-range conversion (TC_Y [31:30] is known, but nothing selects it:
  `yuv_range` 0), MB-scan output, the two-frame / two-field capture
  methods, `md_offset` (MD data copied into the job buffer).
- `/proc` debug files not listed above (`dump_lli`, `jobq`, `measure`,
  `dma_drop`, `cfg/*`, `diagnostic/frame_cnt`, `md/*`,
  `/proc/videograph/vcap0/{property,utilization,filter,group_diag}`).
- Per-channel measure results and the 0x6440/0x6668 per-path bits the
  vendor tasklet mirrors (meaning unknown).

## Shared with NA51068

NA51068 (`../../na51068/vcap316`) compiles these sources with its own
`kflow_videocapture/vcap316_chip.h` and `vcap_plat.c`. So: what differs
between the chips is in `include/kflow_videocapture/vcap316_chip.h`
(versions, the per-channel register layout behind `vcap_reg.h`'s
`CH_*` macros, the window size, the ABI choices: `HOST_INIT`'s VI count,
mask windows, MISC and CSI, pattern-generator and MD parameter ranges)
and in `vcap_plat.c` (eFuse, clocks, SRAM, pinmux, the VI input mux,
HW_ABILITY / HW_LIMIT). Channel register offsets are written as
NA51103's through `CH_*` / `CH_MD()`, never as literals.

## Deliberate differences from the vendor modules

- The log.ko notifiers are unregistered on unload (the vendor left them
  dangling in log.ko).
- LLI pointers are computed as SRAM offsets, not by masking the slot's
  kernel virtual address.
- `diagnostic/clear` with a channel command and no channel clears all
  channels (the vendor read an uninitialised value).
- At unload, jobs still queued are failed back to em before the entity
  is deregistered.
- `VCAP_IOC_MD_BUFFER_ASSIGN` (physical addresses the driver clears and
  hands to the MD DMA) needs `CAP_SYS_RAWIO`; sizes and MB rectangles
  (`MD_SET_MB_LEVEL`) are checked without 32-bit wrap.
- A job's buffer-size property (0x405) can only narrow the job's buffer,
  not widen it.
