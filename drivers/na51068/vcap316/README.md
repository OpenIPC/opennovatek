# open_vcap316_common, open_vcap316_host0 (vendor `hdal/kflow_videocapture/vcap316/vcap316_common.ko` 0.2.12, `vcap316_host0.ko` 0.2.4)

The NT98321/NT98323 video capture block (VCAP316, `vcap316@f9d00000`,
SPI 5): the IP NA51103 has, driven by the same open driver
([../../na51103/vcap316](../../na51103/vcap316/README.md)), compiled here
through one-line wrappers. What NA51068 does differently is in
[../docs/vcap316-68.md](../docs/vcap316-68.md):

- `include/kflow_videocapture/vcap316_chip.h` (wins over NA51103's):
  versions (0.2.12; ioctl structures 0x203, kdrv 0x202), the per-channel
  layout (0x280 a channel; source crop, scaler, MD, target crop, DMA, MD
  DMA and border blocks 0x40 higher; LL pointers at +0x260), the 0x18000
  window, the ABI choices (`HOST_INIT` with 16 VIs, 16 mask windows, no
  MISC, no CSI, pattern-generator norms 0..5, MD parameter ids without
  OUTPUT_MODE).
- `vcap_plat.c` (this chip's, in place of NA51103's): no eFuse check,
  clocks `vcap_aclk_s/m0..2`, `vcap_mclk` (pll0/pll8), `vcap_patclk`
  (pll9/6/8/13), SRAM `VCAP316_SD`, the pinmux in the VCAP and VCAPINT
  TOP groups, the VI input mux at 0x6478/0x647C, HW_ABILITY / HW_LIMIT.
- `vcap68_logic.h`: the pinmux table and the input-mux byte (host-tested).
- `vcap_host0.c` (this chip's): 0.2.4's parameters.

Load order as in `vg_boot.sh`, after `open_em`, no parameters:

    insmod open_vcap316_common.ko
    insmod open_vcap316_host0.ko
    echo 1 4 0 0 3 58 > /proc/vcap316/vcap0/scaler_rule   # ... rules 2, 3, 4

## Interfaces

As NA51103's (device `/dev/vcap0`, the em entity `vcap0`, `/proc/vcap316`,
`/proc/videograph/vcap0`), with NA51068's ABI:

- ioctls: the NT9832x SDK's `vcap_ioctl.h` 0.2.3 — 48 commands (no
  `MISC_*`), structure version 0x203 (`VCAP_IOC_VER` returns it),
  `HOST_INIT` 0x40B05602 (`vi[16]`); MD parameter ids 0..16 (no
  OUTPUT_MODE); no CSI source, format or channel parameter; norms 0..5.
- exports: the vendor's 64 (NA51103's 67 less `vcap_input_device_set_csi_ch_src`
  and `vcap_kdrv_get/set_misc_param`).
- parameters: `open_vcap316_common` `vi_dup`, `frame_filter`,
  `cap_pinctrl`; `open_vcap316_host0` `sys_mode`, `run_mode`, `mclk`
  ({1, 465000000}: pll8), `tclk_freq`, `sync_time_div` (60), `vi_mode`
  (0..7), `chid_chk`, `cap_md`, `cap_patgen` ([1] 0..3 picks pll9/6/8/13).
- `/proc/vcap316/version`: `Version : 0.2.12`, `KDRV_Version : 0.2.2`,
  `IOCTL_Version: 0.2.3`.

## Testing

- `tests/vcap316_68_test.c` (host): NA51103's `vcap_logic.c` with this
  chip header: every per-channel offset against what 0.2.12 writes, the
  park NULL command, the MD defaults and parameter fields at their
  NA51068 places, the MD id mapping, the ABI sizes and limits, the
  pinmux table, the input-mux byte. The shared logic is
  `make -C ../../na51103 test`'s.
- `tests/vcap_selftest` (target): NA51103's selftest built here.
  qemu-bench's `nt98321` / `nt98323` have the `nvt-vcap316` model in
  NA51068's layout (`na51068=on`, branch `na51068-cap-models`): frames
  (YUV422 whole frame, YUV420 scaled and placed, a border, interlaced),
  motion detection (EVT map of the model's moving square, MB levels,
  parameters, tamper), up-conversion, the fatal reset and VI duplication
  all pass there. With `ahd=1 ahd_bus=N` the source is the board's first
  AHD decoder instead (qemu-bench branch `na51068-ahd-capture`: the AHB
  boards' NVP6158Cs feed the model, chip k's port 1 on XCAP k): VI0 is a
  BT.656 input on XCAP0, the selftest programs the decoder's port as the
  boards' Sofia does (4-mux, slot n = input n) over I2C, the same checks
  run on the camera's picture, and `test_ahd` moves an input without a
  camera into slot 0 (black) and back. `dup=1` has no twin VI for a
  single-port BT.656 input and says so.
- `tests/qemu-smoke.sh` loads both modules as `vg_boot.sh` does, writes
  the four scaler rules, runs `vcap_ioctl info|vi|host` and the selftests
  (with `repeat_dummy`, then `fatal=1` around `dbg_mode` 99), loads again
  with `sys_mode=0 vi_mode=3,1` and with `vi_dup=1`. On the AHB boards
  (`BOARD` AHB*) the selftests run with `ahd=1` on the decoder's bus (I2C
  0 on AHB80N16T-LM-V2, 1 on the NT98321 boards). Passes on `nt98323`
  (AHB80N16T-LM-V2; `board=nbd80n32ra-kl` for the NVR) and `nt98321`
  (AHB80N04R-MH, AHB88N04R-LM).

Not testable in QEMU: the real VI path (pad timing, clocks, the
decoders' analog side), the scaler's pixel work, the MD algorithm. The SD_CTRL
/ SD_STEP field widths are taken from NA51103 (only the offsets were
checked against 0.2.12). The two-port input-mux bits (port-1 clock and
data sources) stay 0.

## Deliberate differences from the vendor modules

NA51103's list applies, and:

- HW_ABILITY reports DMA formats 0xF (the vendor 0x3F, with MB formats
  this driver does not write).
- HW_LIMIT fills the YUV422 fields 0.2.12 leaves unset.
- The input-device API keeps NA51103's `struct vcap_input_dev_t` and
  version 0x301 (no NA51068 module uses it).
- The LLI SRAM pool is NA51103's 0xE00 slots (0.2.12 may use more of the
  0x8000 bytes).
