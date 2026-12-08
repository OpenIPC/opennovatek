# vcap316 capture driver: software interface

Specification of the software side of Novatek's `vcap316` video capture
driver as Xiongmai ships it for NA51103 (NT98331, board AHB80N04R-MH-V3,
4/8-channel AHD DVR, Linux 4.19.148 AArch32). It is the input for a
clean-room `open_vcap316`: everything above the register level (module
split, exported API, the em/videograph entity and its jobs, `/dev/vcap0`,
`/proc`, internal state machine, logging hooks). The hardware registers are
documented separately.

Sources:

- `vcap316_common.ko` v0.4.3 and `vcap316_host0.ko` v0.3.2 from the
  AHB80N04R-MH-V3 firmware (symbols intact). Every statement names the vendor
  function it was read from, so a reviewer can check it.
- The GPL headers of the NA51068 HDAL SDK (`kflow_videocapture/vcap316`,
  driver v0.2.12, ioctl ABI 0.2.3; `kflow_common/em`), used for names and
  structure layouts. Where they disagree with the NA51103 binary, the binary
  wins and the difference is called out.
- The board's load script `Load_NT98331` and the user-space `App` (Sofia with
  the HDAL libraries linked in).

Conventions: offsets are hexadecimal bytes, little endian, ARM32 alignment
(`unsigned long long` aligned to 8). "vcap index" is the vcap device under a
host (always 0 here), "VI" a video input port (0..3), "CH" a channel of a VI
(0..3), "path" an output path of a channel (0..3, 0..7 with VI duplication).
`vcap_ch = VI*4 + CH` (0..15) is the flat channel number used everywhere
inside the driver.

## 1. Module structure

### 1.1 Split

| Module | Role |
|---|---|
| `vcap316_common.ko` | Everything: the em/videograph entity (`vcap_vg_*`), the host object and `/dev/vcap0` (`vcap_drv_*`, `vcap_misc_*`), the device/LLI engine that programs the hardware and runs the interrupt and tasklets (`vcap_dev_*`, `vcap_lli_*`, `vcap_plat_*`), motion/tamper detection (`vcap_md_*`), privacy masks (`vcap_mask_*`), palette, `/proc` (`vcap_proc_*`, `*_proc_*`), the input-device registry used by AD-chip drivers (`vcap_input_*`) and the in-kernel "kdrv" API that the ioctls are a thin wrapper of (`vcap_kdrv_*`). Depends on `kwrap`, `em`, `nvt_drv_sys`, `log`. |
| `vcap316_host0.ko` | A platform driver for compatible `"nvt,vcap316"` that only holds the board/system module parameters, packs them into a platform-data block and calls `vcap_drv_lli_init(pdev)` on probe and `vcap_drv_lli_remove(pdev)` on remove. It imports nothing else from common. |

The DT node on this board is `vcap@f0700000`, `compatible = "nvt,vcap316"`,
`reg = <0xf0700000 0x1a000>`, one interrupt (SPI 4, level high),
`host-id = <0>`, clocks `vcap_aclk_m0`, `vcap_aclk_m1`, `vcap_aclk_m2`,
`vcap_mclk`, `vcap_patclk`, `pll0`, `pll6`, `pll9`, `pll11`, `pll19`.

### 1.2 Load order (Load_NT98331)

`kwrap` → `kdrv_hwcopy` → `nvt_dmasys` → `nvt_drv_sys` → `log`
(`log_ksize=64`) → `ms` and `em` (`max_channels=4` or 8) → video-out
modules → `vcap316_common.ko vi_dup=0` → `vcap316_host0.ko sync_time_div=90
ts_sync_time=300` → `kdrv_vpe`/`kflow_vpe` and the rest. After `mdev -s` the
script writes four scaler rules:

    echo 1 4 0 0 3 58 > /proc/vcap316/vcap0/scaler_rule
    echo 2 4 0 0 3 58 > /proc/vcap316/vcap0/scaler_rule
    echo 3 4 0 0 7 50 > /proc/vcap316/vcap0/scaler_rule
    echo 4 4 0 0 15 34 > /proc/vcap316/vcap0/scaler_rule

(format in §5). No AD-chip driver is loaded: the `tp28xx_kdrv`/`nvp6158_kdrv`
lines are commented out. The AD chip is programmed by the App from user
space over I²C, and the capture inputs are described to the driver by the
App through `/dev/vcap0` ioctls (§4), which is why `sys_mode` defaults to
"KDRV".

### 1.3 vcap316_common init/exit (`init_module`, `cleanup_module`)

1. Print the version banner (`VCAP316 Version: 0.4.3`).
2. `vcap_plat_pmu_init()`: empty in this build (returns 0). The check that
   the chip has a capture block is done later, when the device is
   constructed (`vcap_plat_is_vcap_available`: efuse query
   `efuse_check_available_extend2(0x1005, 0, …) == 1`; if it fails no device
   is built).
3. `vcap_proc_register("vcap316")`: `proc_mkdir("vcap316")`; then the file
   `/proc/vcap316/version`.
4. `vcap_input_interface_register(vi_dup)`: allocate the input registry
   (32 slots), its semaphore and spinlock; `/proc/vcap316/input_module/` with
   `version` and `table`. Stores `vi_dup > 0` as the duplication flag.
5. `vcap_kdrv_interface_register()`: allocate the kdrv state (semaphore
   "vcap_kdrv" + a table of registered VIs).
6. `register_panic_notifier(vcap_drv_panic_handler)` and
   `register_printout_notifier(vcap_drv_panic_printout_handler)` (log.ko).

Any failure unwinds the previous steps in reverse. `cleanup_module` calls
`vcap_kdrv_interface_deregister`, `vcap_input_interface_deregister`,
`vcap_drv_proc_remove`, `vcap_proc_unregister`, `vcap_plat_pmu_exit`. It
does **not** unregister the two log.ko notifiers (vendor bug: unloading
common leaves dangling callbacks in log.ko; the open driver must call
`unregister_panic_notifier`/`unregister_printout_notifier`).

### 1.4 vcap316_host0 init and probe (`init_module`, `vcap_host_drv_probe`)

`init_module` validates the parameters, fills the platform-data block
(§1.5) and registers the platform driver. `vcap_host_drv_probe(pdev)`:

- If `pdev->id == -1`, read the u32 `host-id` from DT into `pdev->id`
  (missing → "missing required parameter 'host-id'", `-ENODEV`).
- Store the platform-data block pointer in `pdev->dev.platform_data`
  (offset 0x60 of `struct platform_device` in 4.19; the common module reads
  it from there).
- If `run_mode == 1` (LLI) call `vcap_drv_lli_init(pdev)`, otherwise print
  "vcap#%d run_mode=%d not support!" and return `-EINVAL`. SSF mode does not
  exist in this build.

`vcap_host_drv_remove` calls `vcap_drv_lli_remove(pdev)` when
`run_mode == 1`.

`vcap_drv_lli_init(pdev)` (common) builds the host object "vcap%d"
(`%d` = host id):

1. Allocate the host info, semaphore "vcap_drv", name `vcap0`.
2. Fail with -EINVAL if there is no platform data.
3. Record `run_mode = 1`, `vi_dup` and `cap_pinctrl` (from common's module
   parameters), the platform data, `frame_filter` (common's parameter), and
   `sync_time_unit = 1000 / sync_time_div` ms.
4. Copy the default scaler-rule table (17 entries, from `.rodata`) into the
   host; init the host tasklet (`vcap_lli_host_tasklet`).
5. `vcap_misc_register`: misc device, dynamic minor, name `vcap0` →
   `/dev/vcap0` (mdev creates it).
6. Install host callbacks: deconstruct, dev_init, dev_construct,
   dev_deconstruct, dev_notify (`vcap_drv_host_*`).
7. `/proc/vcap316/vcap0/` with `vg_info`, `scaler_rule`, `frame_filter`.
8. Publish the host in the global host table (`vcap_drv_host_get_info(0)`
   returns it; `/dev/vcap0` open uses it).
9. `vcap_vg_init(0, "vcap0", chips = ep_count + 1 (= 1), engines, minors,
   chip_ops = {vcap_drv_host_vg_putjob, vcap_drv_host_vg_stop}, host)`:
   engines = 16 and minors = 4 when `vi_dup == 0`; engines = 9 and
   minors = 8 when `vi_dup != 0` (vendor values; see §3.2 and open
   questions).
10. If `sys_mode == 0` (normal), construct the capture device now
    (`dev_construct` then `dev_init`) and mark the host "sys_inited". If
    `sys_mode == 1` (KDRV, the default) stop here: the device is constructed
    later by `VCAP_IOC_HOST_INIT` (§4).

### 1.5 Module parameters

`vcap316_common.ko`:

| Name | Type | Default | Effect |
|---|---|---|---|
| `vi_dup` | int | 0 | VI duplication mode (one VI feeds a second VI so a channel gets 8 output paths). 0 off, >0 on. Changes entity geometry (engines/minors) and enables `vcap_input_device_get_vi_dup_idx`. XM sets 0. |
| `frame_filter` | int | 0x80 | Bit mask of error conditions under which a frame is still reported OK (bit set) instead of failed: bit0 VI FIFO full, bit1 pixel lack, bit2 pixel fatal lack, bit3 line lack, bit4 CM overflow, bit5 SD fail, bit6 SD job overflow, bit7 DMA overflow (names from the `.rodata` table and `vcap_drv_host_proc_frame_filter_show`; the parameter description lists only bits 0..3). Copied into the host at init; changeable via `/proc/vcap316/vcap0/frame_filter` and `VCAP_IOC_HOST_SET_FRAME_FILTER`. |
| `cap_pinctrl` | int | 0 | 0: the driver programs the capture pinmux (`nvt_pinmux_capture`/`nvt_pinmux_update`); 1: leave pinmux to the device tree. |

`vcap316_host0.ko` (clamping done in its `init_module`):

| Name | Type | Default | Effect / clamping |
|---|---|---|---|
| `sys_mode` | int | **1** | 0 normal (VI modes from `vi_mode`, device built at probe), 1 KDRV (system config from `VCAP_IOC_HOST_INIT`). >1 → 1. |
| `run_mode` | int | 1 | 0 SSF, 1 LLI. >1 → 1. Only 1 probes. |
| `power_mode` | int | 0 | 0 auto power-down (device not constructed while every `vi_mode` is 0), 1 keep power. >1 → 0. |
| `mclk` | int[2] | {0, 450000000} | [0] master clock source 0 VCAP (PLL19), 1 AXI0 (PLL0); >1 → 0. [1] frequency Hz; <1 → 450 MHz. |
| `tclk_freq` | int | 12000000 | Sync/timestamp timer input clock (Hz); <1 → 12 MHz. |
| `sync_time_div` | int | 60 | Sync timer divide: tick = 1/div s; <1 → 60. XM: 90. |
| `vi_mode` | int[4] | {0,0,0,0} | Per VI: 0 disable, 1 1CH, 2 2CH, 3 4CH, 4 2CH_2P, 5 4CH_2P, 6 3CH_2P_MIX0, 7 3CH_2P_MIX1, 8 1CH_2P. A value >8 makes the module fail to load (-EINVAL). Ignored in KDRV mode (HOST_INIT supplies it). |
| `chid_chk` | int[2] | {1, 10} | [0] enable VI channel-id check and automatic clock-edge swap (dual-edge inputs, §6.6); [1] threshold (consecutive mismatches). |
| `cap_md` | int[4] | {1, 128, 128, 0} | [0] motion/tamper detection support on; [1] MB_Y_NUM_MAX, [2] MB_X_NUM_MAX (1..256, else 256); [3] MD buffer source 0 driver, 1 library (HDAL assigns via `VCAP_IOC_MD_BUFFER_ASSIGN`). |
| `cap_patgen` | int[3] | {1, 0, 3} | [0] pattern generator support; [1] clock 0 DISP0 297 MHz, 1 SDC 200 MHz, 2 DISP2 54 MHz (>2 → 0); [2] norm 0 VGA@25, 1 VGA@30, 2 720P@25, 3 720P@30, 4 1080P@25, 5 1080P@30. |
| `ts_sync_time` | int | 0 | Seconds between automatic resyncs of the capture timestamp timer to system time; 0 off. XM: 300. Negative → 0. |

Platform data block handed to common (`pdev->dev.platform_data`), 32-bit
words: 0 `sys_mode`, 1 `power_mode`, 2..5 `vi_mode[0..3]`, 6 `mclk[0]`,
7 `mclk[1]`, 8 `tclk_freq`, 9 `sync_time_div`, 10 `cap_md[0]>0`,
11 `cap_md[3]`, 12 MB_X max (`cap_md[2]`), 13 MB_Y max (`cap_md[1]`),
14 `chid_chk[0]>0`, 15 `chid_chk[1]` (≥0), 16 `cap_patgen[0]>0`,
17 `cap_patgen[1]`, 18 `cap_patgen[2]`, 19 `ts_sync_time` (≥0),
20 raw `power_mode`. This is a private contract between our two modules;
the open driver may change it as long as both halves agree. Compared with
the SDK's `vcap_host_module_param_t`, `power_mode` and `ts_sync_time` are
new and `mclk` became a source + frequency pair.

## 2. Exported symbols

67 symbols (`readelf -p __ksymtab_strings vcap316_common.ko`). Callers on
this firmware: `vcap316_host0.ko` imports `vcap_drv_lli_init` and
`vcap_drv_lli_remove`; nothing else imports anything (checked with `nm -u`
over every module in the image). The rest exist for AD-chip drivers
(`vcap_input_*`) and for kernel users of the kdrv API (`vcap_kdrv_*`). An
open driver must export all of them with the same names so that open AD
drivers (tp28xx, nvp6158) can be written against them.

### 2.1 Host and /proc helpers

| Symbol | Prototype | Semantics |
|---|---|---|
| `vcap_drv_lli_init` | `int (struct platform_device *pdev)` | Build host `pdev->id` from `pdev->dev.platform_data`, register the entity, `/dev/vcap%d`, host proc (§1.4). 0 or -errno. |
| `vcap_drv_lli_remove` | `int (struct platform_device *pdev)` | Tear down in reverse: close entity, deconstruct device, remove proc and misc device, free host. |
| `vcap_proc_create_entry` | `struct proc_dir_entry *(const char *name, umode_t mode, struct proc_dir_entry *parent, const struct file_operations *fops, void *data)` | `proc_mkdir` (when `mode` has `S_IFDIR`, i.e. 0x416d) or `proc_create_data` under `parent`, or under `/proc/vcap316` when `parent` is NULL. |
| `vcap_proc_remove_entry` | `void (struct proc_dir_entry *e)` | `proc_remove(e)` if non-NULL. |

On 5.10 the `file_operations` argument becomes `struct proc_ops`; since no
external module calls these two, the open driver can change the prototype
(keep the names exported for completeness).

### 2.2 Input-device API (`vcap_input_*`, for AD-chip drivers)

An AD driver describes each VI it drives with a `struct vcap_input_dev_t`
it owns, registers it, keeps the per-channel fields up to date (norm, size,
fps, video-loss) and calls `vcap_input_device_notify` on changes. vcap316
stores the **pointer** and reads the channel fields directly whenever it
(re)starts a channel, so the structure must stay valid until deregistration.

Version: `vcap_input_get_version()` returns **0x000301** (SDK: 0x000202).

`struct vcap_input_dev_t`, NA51103 v0.4.3 layout (0x1b8 bytes):

| Off | Field | Meaning |
|---|---|---|
| 0x00 | `int index` | device index (AD driver's own numbering) |
| 0x04 | `char name[32]` | e.g. `vi_0.0.%d` when created by `VCAP_IOC_VI_REGISTER`; also the proc directory name |
| 0x24 | semaphore (kwrap `SEM_HANDLE`, 4 bytes) | owner's lock |
| 0x28 | `int sema_inited` | |
| 0x2c | `int attached` | set to −1 by register; the capture side writes the VI it attached to |
| 0x30 | `int used` | set to 0 by register; 1 while the capture side holds it (`vcap_input_device_module_get/put`) |
| 0x34 | `int shared` | |
| 0x38 | `int is_dup` | 1: this is the duplicate twin of another VI (no proc, notifications ignored) |
| 0x3c | `int vi_norm` | |
| 0x40 | `int vi_idx` | **registry slot**: `vcap*4 + vi`, 0..31 (only 0..3 exist on NT98331) |
| 0x44 | `enum vi_src` | 0..7 XCAP0..7, 8..11 XCAP0_1/2_3/4_5/6_7, 12..19 CSI0..CSI7 (CSI values are new vs SDK) |
| 0x48 | `enum vi_fmt` | 0 BT656, 1 BT1120, 2 CSI (new) |
| 0x4c | `enum tdm` | 0 1CH_BYPASS, 1 4CH_MUX, 2 2CH_DUALEDGE, 3 2CH_MUX, 4 2CH_2P_BYPASS, 5 4CH_2P_MUX, 6 3CH_2P_MIX1, 7 3CH_2P_MIX2, 8 1CH_2P_DUP |
| 0x50 | `enum id_extract` | 0 none, 1 EAV/SAV 4th byte, 2 H-active in V-blank, 3 H-blank |
| 0x54 | `enum latch_edge` | 0 single, 1 dual |
| 0x58 | `int data_swap[2]` | per vport: 0 none, 1 bit swap |
| 0x60 | `int clk_inv[2]` | pixel clock inversion |
| 0x68 | `int clk_dly[2]` | pixel clock delay (0..0x1f) |
| 0x70 | `int clk_div[2]` | pixel clock divider |
| 0x78 | `int clk_pin[2]` | pixel clock pin source |
| 0x80 | `struct vcap_input_ch_t ch[4]` | stride 0x4c, see below |
| 0x1b0 | `int (*module_get)(void)` | called when the capture side starts using the device (optional) |
| 0x1b4 | `void (*module_put)(void)` | called when it stops (optional) |

The SDK layout has `bt601` and `ts` words between `clk_pin` and `ch`, and a
0x48-byte `ch`; both differ here.

`struct vcap_input_ch_t` (0x4c bytes): 0x00 `norm`, 0x04 `active`, 0x08
`width` (capture width), 0x0c `height`, 0x10 `org_width`, 0x14
`org_height`, 0x18 `format` (0 BT656, 1 BT1120, 2 BT656DH, 3 BT656DE,
5 CSI_16BIT, 7 BT1120DE; 4 and 6 unnamed), 0x1c `prog` (0 interlace,
1 progressive), 0x20 `field_order` (0 any, 1 odd first, 2 even first),
0x24 `data_range` (0 256, 1 240 levels), 0x28 `yc_swap` (0 none, 1 YC,
2 CbCr, 3 both), 0x2c `ds2` (1/2 down-sample), 0x30 `h_scaling` (0 off,
1 ½ average, 2 ½ skip, 3 ¼ skip), 0x34 `fps`, 0x38 `timeout_ms`, 0x3c
`vch_id` (physical connector index), 0x40 `vlos` (0 video present,
1 loss), 0x44 `data_src` (0 VI, 1 pattern generator), 0x48 `csi_ch_src`
(new; CSI virtual-channel/source selector, copied to the hardware setup in
`vcap_input_device_register` only for `vi_fmt == 2`).

| Symbol | Prototype | Semantics |
|---|---|---|
| `vcap_input_get_version` | `u32 (void)` | 0x301. |
| `vcap_input_device_register` | `int (struct vcap_input_dev_t *dev)` | Validate (`vcap_input_param_check`), reject a `vi_idx` slot already taken ("vi source have registered to other device"), translate `vi_src/vi_fmt/tdm/latch_edge` into a platform VI mode and program VI mux/pinmux/clock source (`vcap_plat_vi_init`), then `attached = -1`, `used = 0` and store the pointer in slot `vi_idx`. `vi_src` ≥ 20 → -1. 0 or -1. |
| `vcap_input_device_deregister` | `void (struct vcap_input_dev_t *dev)` | Clear slot `vi_idx` if it holds `dev`. |
| `vcap_input_device_proc_init` | `int (struct vcap_input_dev_t *dev)` | Create `/proc/vcap316/input_module/<name>/` with `vi/param` and one `ch/param` covering the four channels (§5.3). |
| `vcap_input_device_proc_remove` | `void (struct vcap_input_dev_t *dev)` | Remove them. |
| `vcap_input_device_notify` | `int (int id, int ch, int type)` | `id` = slot (0..31), `ch` 0..3. Types: 0 signal loss, 1 signal present, 2 frame-rate change, 3 norm (resolution/interface) change. Forwards to the entity as `VG_SIGNAL_LOSS`, `VG_SIGNAL_PRESENT`, `VG_FRAMERATE_CHANGE`, `VG_HW_CONFIG_CHANGE` for engine `ch + (id%4)*4`, chip `id/4`, every minor that has an fd (§3.8). Ignored (returns 0) for an `is_dup` device or an empty slot; other types → -1. It does not touch vcap's own channel state; as far as the code shows, the new `ch[]` values take effect when the channel is set up again (`vcap_dev_vi_ch_setup` on the next start), which HDAL triggers after it receives the notification. |
| `vcap_input_device_set_data_swap` | `int (int id, int vport, int swap)` | `vport` 0..1. Program the VI port bit swap now (`vcap_plat_set_vi_data_swap(id/4, id%4, vport, v)`). |
| `vcap_input_device_set_clk_inv` | `int (int id, int vport, int inv)` | Same for clock inversion. |
| `vcap_input_device_set_clk_delay` | `int (int id, int vport, int dly)` | Same for clock delay. |
| `vcap_input_device_set_clk_divider` | `int (int id, int vport, int div)` | Same for clock divider. |
| `vcap_input_device_set_csi_ch_src` | `int (int id, int ch, int src)` | `ch` 0..3, `src` 0..3: select the CSI source for a channel (`vcap_plat_set_vi_csi_ch_src`). New in this version. |
| `vcap_input_proc_create_entry` | `struct proc_dir_entry *(const char *name, umode_t mode, struct proc_dir_entry *parent, const struct file_operations *fops, void *data)` | Like `vcap_proc_create_entry` but rooted at `/proc/vcap316/input_module` when `parent` is NULL; for AD drivers to add their own nodes. |
| `vcap_input_proc_remove_entry` | `void (struct proc_dir_entry *e)` | `proc_remove`. |

Unexported helpers the capture side uses (worth keeping as internal API):
`vcap_input_device_get_vi_cfg(id, *vi)` (snapshot of the VI fields),
`vcap_input_device_get_ch_cfg(id, ch, *ch)` (copy of one `ch[]` entry,
under the registry spinlock), `vcap_input_device_vi_attached(id, vi)`,
`vcap_input_device_module_get/put(id)` (sets/clears `used`, calls the
device's hook), `vcap_input_device_vport_invert_clk(id)` (toggle the
clock-invert of the device's vports; used by the chid check),
`vcap_input_device_get_vi_dup_idx(vi, fmt, tdm, latch)` (twin VI index or
−1; only when `vi_dup` is on).

Default channel set when `VCAP_IOC_VI_REGISTER` creates the device
(`vcap_kdrv_vi_register`): channels enabled by TDM mode — 1CH_BYPASS {0};
2CH_DUALEDGE, 2CH_MUX, 2CH_2P_BYPASS, 1CH_2P_DUP {0,2}; 4CH_MUX, 4CH_2P_MUX
{0,1,2,3}; 3CH_2P_MIX1 {0,2,3}; 3CH_2P_MIX2 {0,1,2} — each with norm 0,
active 1, 1280×720 (org 1280×720), progressive, 25 fps, timeout 120 ms,
`vch_id = ch + (vi%4)*4`, format BT1120 if `vi_fmt` is BT1120, CSI_16BIT if
CSI, else BT656. The App then sets the real values with
`VCAP_IOC_VI_CH_SET_NORM` (§4).

### 2.3 kdrv API (`vcap_kdrv_*`)

The kernel-side twin of every ioctl. Each `/dev/vcap0` ioctl copies the user
structure, checks its version, and calls the matching function with the
index bytes split out as `u8` arguments and a kernel structure that is the
ioctl structure minus its index header (first word: version 0x301). Nobody
outside the module calls them on this firmware; keep the names exported.
Return 0/-1 unless noted.

| Symbol | Prototype (SDK names) | ioctl |
|---|---|---|
| `vcap_kdrv_get_version` | `u32 (void)` → 0x301 | VER |
| `vcap_kdrv_get_hw_ability` | `int (hw_ability *)` | HW_ABILITY |
| `vcap_kdrv_get_hw_limit` | `int (hw_limit *)` | HW_LIMIT |
| `vcap_kdrv_host_init` | `int (u8 host, host *)` | HOST_INIT |
| `vcap_kdrv_host_uninit` | `void (u8 host)` | HOST_UNINIT |
| `vcap_kdrv_host_get_scaler_rule` / `_set_` | `int (u8 host, scaler_rule *)` | HOST_GET/SET_SCALER_RULE |
| `vcap_kdrv_host_get_frame_filter` / `_set_` | `int (u8 host, frame_filter *)` | HOST_GET/SET_FRAME_FILTER |
| `vcap_kdrv_vg_fd_make` | `u32 (u8 chip, u8 vcap, u8 vi, u8 ch, u8 path)` | VG_FD_MAKE |
| `vcap_kdrv_vg_fd_convert` | `int (u32 fd, u8 *chip, u8 *vcap, u8 *vi, u8 *ch, u8 *path)` | VG_FD_CONVERT |
| `vcap_kdrv_vg_get_info` | `int (u8 host, vg_info *)` | VG_GET_INFO |
| `vcap_kdrv_vi_register` | `int (u8 chip, u8 vcap, u8 vi, vi *)` | VI_REGISTER |
| `vcap_kdrv_vi_deregister` | `void (u8 chip, u8 vcap, u8 vi)` | VI_DEREGISTER |
| `vcap_kdrv_get_vi_info` | `int (u8 chip, u8 vcap, u8 vi, vi *)` | VI_GET_INFO |
| `vcap_kdrv_get/set_vi_vport_param` | `int (u8 chip, u8 vcap, u8 vi, u8 vport, u32 pid, param *)` | VI_VPORT_GET/SET_PARAM |
| `vcap_kdrv_get/set_vi_ch_norm` | `int (u8 chip, u8 vcap, u8 vi, u8 ch, norm *)` | VI_CH_GET/SET_NORM |
| `vcap_kdrv_get/set_vi_ch_param` | `int (u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, param *)` | VI_CH_GET/SET_PARAM |
| `vcap_kdrv_get/set_vi_ch_path_param` | `int (u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, param *)` (path in the struct) | VI_CH_PATH_GET/SET_PARAM |
| `vcap_kdrv_get/set_scaler_param` | `int (u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, param *)` | SCALER_GET/SET_PARAM |
| `vcap_kdrv_get/set_dma_param` | `int (u8 chip, u8 vcap, u32 pid, param *)` | DMA_GET/SET_PARAM |
| `vcap_kdrv_get/set_palette_color` | `int (u8 chip, u8 vcap, palette *)` | PALETTE_GET/SET_COLOR |
| `vcap_kdrv_set_md_ctrl` | `int (u8 chip, u8 vcap, u8 vi, u8 ch, md_ctrl *)` | MD_CTRL |
| `vcap_kdrv_get_md_info` | `int (… ch, md_info *)` | MD_GET_INFO |
| `vcap_kdrv_get/set_md_param` | `int (… ch, u32 pid, md_param *)` | MD_GET/SET_PARAM |
| `vcap_kdrv_set_md_mb_level` | `int (… ch, mb_level *)` | MD_SET_MB_LEVEL |
| `vcap_kdrv_md_buffer_assign` | `int (… ch, md_buf *)` | MD_BUFFER_ASSIGN |
| `vcap_kdrv_md_buffer_release` | `int (u8 chip, u8 vcap, u8 vi, u8 ch)` | MD_BUFFER_RELEASE |
| `vcap_kdrv_set_md_reset` | `int (… ch, md_reset *)` | MD_RESET |
| `vcap_kdrv_get/set_md_mb_size` | `int (… ch, mb_size *)` | MD_GET/SET_MB_SIZE |
| `vcap_kdrv_get_td_info` | `int (… ch, td_info *)` | TD_GET_INFO |
| `vcap_kdrv_get/set_td_param` | `int (… ch, u32 pid, td_param *)` | TD_GET/SET_PARAM |
| `vcap_kdrv_set_mask_ctrl` | `int (… ch, mask_ctrl *)` | MASK_CTRL |
| `vcap_kdrv_get/set_mask_win` | `int (… ch, mask_win *)` | MASK_GET/SET_WIN |
| `vcap_kdrv_get_patgen_info` | `int (u8 chip, u8 vcap, patgen_info *)` | PATGEN_GET_INFO |
| `vcap_kdrv_get/set_patgen_param` | `int (u8 chip, u8 vcap, u32 pid, patgen_param *)` | PATGEN_GET/SET_PARAM |
| `vcap_kdrv_get/set_misc_param` | see §4.4 | MISC_GET/SET_PARAM (new) |

That is 2 + 2 + 13 + 50 = 67.

Parameter ids, enum differences and range checks are in §4.4.

## 3. The em/videograph entity

### 3.1 em and log imports

From `em.ko`: `video_entity_register`, `video_entity_deregister`,
`video_entity_notify`, `video_preprocess`, `video_postprocess`. Nothing
else (no buffer allocation: capture only fills buffers the pipeline hands
it). Prototypes (SDK `video_entity.h`): `int video_entity_register(struct
video_entity_t *)`, `int video_entity_deregister(struct video_entity_t *)`,
`int video_entity_notify(struct video_entity_t *, int fd, enum notify_type,
int count)`, `int video_preprocess(struct video_entity_job_t *, void *)`,
`int video_postprocess(struct video_entity_job_t *, void *)`.

### 3.2 The registered entity (`vcap_vg_init`)

One entity per host, embedded at offset 0x90 of the vg-info object and
registered with `video_entity_register`:

| Off | Field | Value |
|---|---|---|
| 0x00 | `type` | 0x10 `TYPE_CAPTURE` |
| 0x04 | `name[32]` | `"vcap0"` |
| 0x24 | `chips` | 1 (`vcap_plat_ep_count() + 1`; no PCIe EP here) |
| 0x28 | `engines` | 16 (`vi_dup=0`) or 9 (`vi_dup=1`) |
| 0x2c | `minors` | 4 (`vi_dup=0`) or 8 (`vi_dup=1`) |
| 0x30 | `ops` | → `{ putjob = vcap_vg_putjob, stop = vcap_vg_stop, reserved…, register_clock = NULL }` |
| 0x34.. | em-internal (`ch_used[512]`, `func`, list, rb-root, `realtime`, reserved) | left zero; `realtime` 0 |

The structure must be zero-initialised; in this em build it is 0x450
bytes (the SDK's 0x250 plus a 1024-byte `ch_used`), and em writes its
private fields up to 0x447 — see `include/kflow_common/em.h`, which
settles §9 items 1 and 2. The ops table
(`struct video_entity_ops_t`) is: 0x00 `putjob(void *job)`, 0x04
`stop(unsigned int fd)`, 0x08..0x13 reserved, 0x14
`register_clock(void *)`, then 4 reserved words.

Deregistration (`vcap_vg_close`) is `video_entity_deregister` before the
job lists and caches are freed.

### 3.3 Entity fd and channel mapping

This em build uses a different fd layout from the SDK's `ENTITY_FD`
(which has chip in bits 19..16, engine 15..8, minor 7..0):

| Bits | Field |
|---|---|
| 31..24 | type (0x10 for capture) |
| 23..20 | chip |
| 19..12 | engine |
| 11..0 | minor |

so fd = `0x10000000 | chip<<20 | engine<<12 | minor`. This is how
`vcap_vg_putjob`, `vcap_vg_stop` and the log filter decode it, and how the
App's own fd helper builds it. Entity geometry: chip 0 only; **engine = `vcap_ch` = VI*4 + CH** (0..15);
**minor = path** (0..3).

With `vi_dup = 1` (not used by XM) engines are 9 and minors 8: paths 4..7 of
a channel are served by the duplicate twin VI (`vcap_drv_host_vg_putjob`
maps path p ≥ 4 to channel `dup_vi*4 + CH%4`, path `p%4`).

`vcap_drv_host_vg_putjob(host, chip, engine, minor, item)` and
`vcap_drv_host_vg_stop(host, chip, engine, minor)` reject chip > 0,
engine > 15, or minor ≥ 4 (≥ 8 with duplication) with
"put job fail(invalid param…)" and return -1; then call the device's
putjob/stop for `(vcap_ch, path)`.

### 3.4 The job structure (`struct video_entity_job_t`, as this em build lays it out)

Offsets read from the vendor `vcap_vg_putjob` and callbacks (and em's own
use of `internal_flags` at 0x218):

| Off | Field | Use by capture |
|---|---|---|
| 0x00 | `u32 id` | logged; copied into the job item |
| 0x04 | `u32 ver` | property version; group logic |
| 0x08 | `int fd` | decoded into chip/engine/minor |
| 0x0c | `void *entity` | must equal the registered entity, otherwise the job is rejected ("invalid entity") |
| 0x10 | `int priority` | not used |
| 0x14 | `int status` | written on completion: 1 finish, −1 fail (`JOB_STATUS_*`) |
| 0x18 | `int group_id` | 0 = not a group job; otherwise groups jobs of several channels (§3.6) |
| 0x1c | `int (*callback)(void *job)` | called on completion (root job only) |
| 0x20 | `int (*src_callback)(void *)` | not used |
| 0x28 | `u64 root_time` | written on completion (timestamp, §6.9); also set on putjob failure to `get_nvt_jiffies()` |
| 0x30 | `job *next_job` | multi-job chain (NULL-terminated) |
| 0x34 | `in_prop {u32 max_p_num; video_property_t *p}` | **input properties**, read by putjob (p at 0x38) |
| 0x3c | `out_prop {u32 max_p_num; video_property_t *p}` | **output properties**, written at completion (p at 0x40) |
| 0x44..0x11f | `in_buf` | not used (0xdc bytes: fd, count, a reserved word, 4 buffers; `include/kflow_common/em.h`) |
| 0x120 | `out_buf.fd`, 0x124 `out_buf.count`, 0x128 reserved | not used |
| 0x12c | `out_buf.buf[0]` (`struct video_buf_t`, 0x34 bytes) | 0x12c mtype, 0x130 btype, **0x134 addr_va**, **0x138 addr_pa**, **0x13c ddr_id**, 0x140 buf_prop, 0x148 need_realloc, **0x14c size**, 0x150 width/height |
| 0x1fc | `em_user_priv`, 0x200 `container`, 0x208 `putjob_list`, 0x210 `callback_list`, 0x218 `internal_flags` … | em-private, never touched |

`struct video_property_t` is 8 bytes: word 0 = `pch` in bits 7..0 and
`id` in bits 31..8, word 1 = value. A list ends at the first entry whose
`id` is 0 (the driver tests `word0 & 0xffffff00`).

### 3.5 Properties

Input properties parsed by `vcap_vg_putjob` (from `in_prop.p`; unknown ids
ignored; the `/proc/videograph/vcap0/property` name table `property_map`
lists the same ids):

| Id | Name | Stored as / meaning |
|---|---|---|
| 0x002 | `src_xy` | source crop origin (x<<16 \| y) |
| 0x003 | `src_dim` | source crop size (w<<16 \| h); 0 = whole input |
| 0x004 | `src_bg_dim` | source signal size |
| 0x100 | `dst_fmt` | output format, `enum buf_type_t`: 0x20 YUV422, 0x21 YUV422 SCE (compressed), 0x22 YUV422 MB-scan, 0x10 YUV420 SP, 0x11 YUV420 SCE, 0x12 YUV420 MB. Anything else → "dst_fmt not support", job fails. Sets the internal dma_yuv420 / dma_dpcm / dma_mbscan flags. |
| 0x101 | `dst_xy` | position of the picture inside the destination buffer |
| 0x102 | `dst_dim` | output (scaled) size |
| 0x103 | `dst_bg_dim` | destination buffer (background) size; stride = bg width |
| 0x106 | `dst_crop_xy` | crop of the scaled picture (target crop) |
| 0x107 | `dst_crop_dim` | crop size; when non-zero it, not `dst_dim`, is the size written |
| 0x200 | `cap_feature` | [3:0] method 0 frame, 1 two frames, 2 one field, 3 two fields; [4] auto aspect ratio; [6:5] DRC (data range) mode; [8] DMA channel; [23:20] extend control 0 off, 1 manual, 2 auto; [27:24] auto extend sides L/R/T/B; [31:28] extend palette colour |
| 0x201 | `target_frame_rate` | wanted output fps for this path (frame-rate control, §6.8) |
| 0x202 | `cap_extend_h` | left<<16 \| right extend pixels |
| 0x203 | `cap_extend_v` | top<<8 \| bottom extend lines |
| 0x401 | `fps_ratio` | M<<16 \| N: keep M of every N input frames (§6.8); takes precedence over 0x201 |
| 0x403 | `flip_rotate` | [7:4] flip: 0 off, 1 V, 2 H, 3 V+H (rotation bits ignored) |
| 0x404 | `buf_offset` | byte offset into `out_buf.buf[0]` |
| 0x405 | `buf_size` | usable bytes from that offset |
| 0x408 | `md_offset` | offset of the motion-detection data area in the buffer |

Validation in `vcap_vg_putjob` before a job is queued (failure → the job is
completed as failed through the normal callback path, with a `printm`+
`printk` diagnostic):

- `out_buf.buf[0].addr_pa` must not be 0 or 0xffffffff.
- method 0..3 only; `(addr_pa + buf_offset) & 7 == 0` (8-byte alignment).
- Let W×H be `dst_crop_dim` if non-zero, else `dst_dim`; (X,Y) = `dst_xy`;
  (BW,BH) = `dst_bg_dim`. Need `X + W ≤ BW`, `Y + H/d ≤ BH` with d = 1 for
  frame/field methods and 2 for "two frames/fields"; and the buffer must hold
  `BW*(Y + H/d − 1) + X + W` pixels at 2 bytes (YUV422) or 1.5 (YUV420),
  times 0.75 when SCE is on, within `buf_size` (halved for the two-picture
  methods; for method 3 only when the output is interlaced top/bottom).

Output properties written into `out_prop.p` at completion
(`vcap_vg_callback_tasklet`), in this order, terminated by an id-0 entry
with value 0xfefefefe:

| Id | Value |
|---|---|
| 0x008 `src_frame_rate` | channel input fps |
| 0x400 `frame_interlace` | 0 progressive, 1 interlaced (2D/mixed), 2 top/bottom fields |
| 0x402 `flip_status` | flip that was applied (0..3) |
| 0x407 `repeat_status` | how many times this frame stands for repeated output (frame-rate up-conversion), or 0xfefefefe for a dummy (repeated) job |
| 0x406 `buf_clean` | 1 only if the job failed **and** `/proc/videograph/vcap0/buf_clean` is 1 (default 1): tells the consumer the buffer holds garbage |
| 0x512 `yuv_range` | DRC applied: 0 bypass, 1 to 240 (PC→TV), 2 to 256 |

The capture driver writes these entries blindly from index 0: em must have
given `out_prop.p` room for at least 7 entries (it always does for capture
entities).

### 3.6 Job flow

1. **putjob** (`vcap_vg_putjob`, called by em, possibly in atomic
   context; takes the vg spinlock with IRQs saved, nothing sleeps). For a multi-job (linked by `next_job`)
   each element becomes a job item (0x110 bytes from a kmem cache); the
   first is the root and only the root carries `need_callback`. If
   `group_id != 0` and group run mode or group diagnostics are on, the
   root is attached to a per-group pool (created on demand) and may be
   held in state KEEP (5) until older-version jobs of the group finish
   ("pending new version group job to wait old version job finish").
2. Each item is validated (§3.5), `video_preprocess(job, NULL)` is called,
   then chip_ops.putjob → `vcap_drv_host_vg_putjob` → device putjob →
   `vcap_lli_putjob`, which pushes the item pointer into the per channel /
   per path kfifo (16 entries). A full FIFO or inactive channel → -1 →
   the item is failed.
3. Items are linked into a per-engine and a per-minor list, the last
   fd seen per (chip, engine, minor) is remembered for notifications, and
   the callback tasklet is scheduled if anything failed immediately.
   Return 0 if at least one item was accepted, else -1.
4. The host tasklet (§6) pops items from the FIFO when it builds the next
   hardware command list, marks them ONGOING (2) and calls
   `vcap_vg_mark_engine_start` (utilisation accounting, records the
   properties for `/proc/videograph/vcap0/property`).
5. The interrupt handler, on frame done for (ch, path), calls
   `vcap_vg_mark_engine_finish` and `vcap_vg_trigger_callback_finish(item,
   cap_time)` or, when an error is present that `frame_filter` does not
   mask, `vcap_vg_trigger_callback_fail`. The tasklet completes items as
   *dummy* (`vcap_vg_trigger_callback_dummy`) when frame-rate
   up-conversion repeats the previous frame, and as *fail* when a channel
   stops, times out or the hardware is reset. Each trigger stores the
   status (FINISH 3 / FAIL 4), the system time in ms and the capture
   timestamp in the item, and schedules the vg callback tasklet.
6. **Callback** (`vcap_vg_callback_tasklet`, tasklet context): walks every
   (chip, engine, minor) list in order and, for each item at the head that is
   FINISH or FAIL (stops at the first one still pending, so per-minor order
   is preserved), writes the output properties, calls
   `video_postprocess(job, NULL)`, sets `job->status` (1/−1) and
   `job->root_time`, unlinks it and, for a single job, calls
   `job->callback(job)`; for a multi-job, the root's callback runs once all
   items of the chain are done. Then the item is freed. Group bookkeeping
   (time diagnostics) is updated for group roots.

### 3.7 stop

`vcap_vg_stop(fd)`: fd type must be 0x10 and indices in range, else -1
("invalid entity type"/"invalid entity chip#… (fd)"). Calls chip_ops.stop
→ device stop for (vcap_ch, path): the path is stopped, every queued and
ongoing item of that path is failed (through the normal callback path) and
the remembered fd for notifications is cleared. Returns the device result.

### 3.8 Notifications

`vcap_vg_notify(id, chip, engine, minor, type)` → `video_entity_notify(
entity, fd, type, 1)` where fd is the remembered fd of that
(chip, engine, minor), or with minor = −1 the first minor of the engine
that has one; nothing is sent when no fd is known (no job was ever queued).
Types (`enum notify_type`): 0 `VG_NO_NEW_JOB`, 1 `VG_HW_DELAYED`,
3 `VG_SIGNAL_LOSS`, 4 `VG_SIGNAL_PRESENT`, 5 `VG_FRAMERATE_CHANGE`,
6 `VG_HW_CONFIG_CHANGE`, 7 `VG_TAMPER_ALARM`, 8 `VG_TAMPER_ALARM_RELEASE`;
2 (`VG_FRAME_DROP`) is never sent. Sources: the AD driver
(`vcap_input_device_notify`, loss/present/fps/norm), the input proc write
(`vcap_input_device_proc_ch_param_write` when someone changes a channel's
video-loss flag or norm by hand), and the device through the host's
`dev_notify` (`vcap_drv_host_dev_notify`, host notify codes 0..7 mapped to
0,1,3,4,5,6,7,8): channel timeout → `VG_HW_DELAYED` for every running path,
MD tamper → alarm/release.

The module-wide switches that change job completion (`buf_clean`,
`timestamp`, `repeat_dummy`, `dbglevel`, `filter`, `group_info`) live
under `/proc/videograph/vcap0/` (§5.6).

## 4. /dev/vcap0

### 4.1 Device and file operations

`/dev/vcap0`: misc device, dynamic minor, name `vcap0`, registered in
`vcap_drv_lli_init` (§1.4). File operations (`vcap_misc_register` fops):
`open` (`vcap_misc_dev_open`: looks up host 0 with `vcap_drv_host_get_info`
and stores it in the file's private data; -EINVAL if there is no host),
`release` (no-op) and `unlocked_ioctl` (`vcap_misc_dev_ioctl`). No read,
write, mmap, poll or compat_ioctl. Any number of opens; the App opens it
three times (HDAL `videocap.c`, `vendor_videocap_*`, `vendor_vcap_*_p`).

### 4.2 Common rules

- Magic `'V'` (0x56), standard Linux `_IOR` (0x8000_0000) / `_IOW`
  (0x4000_0000) encoding with the structure size in bits 29..16. Commands
  whose type byte is not 'V' return `-ENOIOCTLCMD` (shown to user space as
  `-ENOTTY`); unknown 'V' numbers too.
- Every structure starts with `u32 version` which must be **0x301**
  (`VCAP_IOC_VERSION` 0.3.1; the SDK header says 0x203). The App always
  writes 0x301. A mismatch prints "ioctl command[%x] version(%08x) not
  compatible(%08x)" and returns `-EFAULT`.
- `copy_from_user`/`copy_to_user` failures and every kdrv failure return
  `-EFAULT`; success returns 0. GET commands copy the whole structure back.
- Index bytes: chip must be 0, vcap 0, vi 0..3, ch 0..3, vport 0..1, path
  0..3 (0..7 when the VI has a duplicate twin), MD level 0..3; the internal
  channel `vi*4+ch` < 16.
- Commands that touch only the input-device table (VI_REGISTER,
  VI_DEREGISTER, VI_GET_INFO, VI_VPORT_*, VI_CH_*_PARAM, VI_CH_*_NORM)
  work before HOST_INIT; everything else needs the device built by
  HOST_INIT (KDRV mode) and fails with -EFAULT otherwise.

### 4.3 Command table

"App" marks the commands the XM App issues (static analysis of `App`,
three fds). All sizes equal the SDK's except HOST_INIT.

| nr | Number | Name | Size | App | Semantics (kdrv function) |
|---|---|---|---|---|---|
| 1 | 0x80045601 | VER | 4 | | returns 0x301 (no version check on input) |
| 2 | 0x41305602 | HOST_INIT | 0x130 | yes | build the capture device (`vcap_kdrv_host_init`) |
| 3 | 0x40085603 | HOST_UNINIT | 8 | yes | destroy it; always 0 |
| 4 | 0x80105604 | VG_FD_MAKE | 0x10 | | fd from chip/vcap/vi/ch/path |
| 5 | 0x80105605 | VG_FD_CONVERT | 0x10 | yes | chip/vcap/vi/ch/path from fd; never fails |
| 6 | 0x810c5606 | VG_GET_INFO | 0x10c | | list of active channels |
| 7 | 0x80585607 | HW_ABILITY | 0x58 | yes | constants, §4.5 |
| 8 | 0x81245608 | HW_LIMIT | 0x124 | yes | constants, §4.5 |
| 10 | 0x4074560a | VI_REGISTER | 0x74 | yes | create input device `vi_0.0.<vi>` |
| 11 | 0x4008560b | VI_DEREGISTER | 8 | yes | remove it (and its twin) |
| 12 | 0x8020560c | VI_VPORT_GET_PARAM | 0x20 | yes | |
| 13 | 0x4020560d | VI_VPORT_SET_PARAM | 0x20 | yes | applied to the hardware now and to the twin VI |
| 14 | 0x8074560e | VI_GET_INFO | 0x74 | yes | VI description back |
| 20 | 0x80505614 | VI_CH_GET_NORM | 0x50 | yes | |
| 21 | 0x40505615 | VI_CH_SET_NORM | 0x50 | yes | channel input format (the App's get-modify-set in `videocap_vi_ch_set_norm`, `_norm3` and `vendor_videocap_set_srctype`) |
| 22 | 0x80205616 | VI_CH_GET_PARAM | 0x20 | yes | |
| 23 | 0x40205617 | VI_CH_SET_PARAM | 0x20 | yes | |
| 24 | 0x80245618 | VI_CH_PATH_GET_PARAM | 0x24 | | |
| 25 | 0x40245619 | VI_CH_PATH_SET_PARAM | 0x24 | | |
| 30 | 0x8024561e | DMA_GET_PARAM | 0x24 | | |
| 31 | 0x4024561f | DMA_SET_PARAM | 0x24 | | |
| 32 | 0x80145620 | PALETTE_GET_COLOR | 0x14 | yes | |
| 33 | 0x40145621 | PALETTE_SET_COLOR | 0x14 | yes | |
| 40 | 0x80245628 | SCALER_GET_PARAM | 0x24 | | |
| 41 | 0x40245629 | SCALER_SET_PARAM | 0x24 | | |
| 50 | 0x401c5632 | MD_CTRL | 0x1c | yes | start/stop MD of a channel (device md_start/md_stop) |
| 51 | 0x80645633 | MD_GET_INFO | 0x64 | yes | AArch64 0x80805633 (0x80: event / level addresses as longs); an AArch32 caller on the AArch64 kernel gets the 0x64 layout (compat_ioctl) |
| 52 | 0x80245634 | MD_GET_PARAM | 0x24 | yes | |
| 53 | 0x40245635 | MD_SET_PARAM | 0x24 | yes | |
| 54 | 0x402c5636 | MD_SET_MB_LEVEL | 0x2c | yes | |
| 55 | 0x40585637 | MD_BUFFER_ASSIGN | 0x58 | yes | AArch64 0x40705637 (0x70: `{long paddr; size; ddr_id}` per buffer); the 0x58 layout converted for AArch32 callers (compat_ioctl) |
| 56 | 0x40085638 | MD_BUFFER_RELEASE | 8 | yes | |
| 57 | 0x401c5639 | MD_RESET | 0x1c | yes | |
| 58 | 0x8018563a | MD_GET_MB_SIZE | 0x18 | | |
| 59 | 0x4018563b | MD_SET_MB_SIZE | 0x18 | yes | |
| 60 | 0x8020563c | TD_GET_INFO | 0x20 | yes | |
| 61 | 0x8020563d | TD_GET_PARAM | 0x20 | yes | |
| 62 | 0x4020563e | TD_SET_PARAM | 0x20 | yes | |
| 70 | 0x40245646 | MASK_CTRL | 0x24 | yes | enable/disable one privacy-mask window of a path |
| 71 | 0x803c5647 | MASK_GET_WIN | 0x3c | | |
| 72 | 0x403c5648 | MASK_SET_WIN | 0x3c | yes | |
| 80 | 0x817c5650 | HOST_GET_SCALER_RULE | 0x17c | | |
| 81 | 0x417c5651 | HOST_SET_SCALER_RULE | 0x17c | | |
| 82 | 0x80105652 | HOST_GET_FRAME_FILTER | 0x10 | | |
| 83 | 0x40105653 | HOST_SET_FRAME_FILTER | 0x10 | | |
| 90 | 0x8038565a | PATGEN_GET_INFO | 0x38 | yes | |
| 91 | 0x8020565b | PATGEN_GET_PARAM | 0x20 | | |
| 92 | 0x4020565c | PATGEN_SET_PARAM | 0x20 | yes | |
| 100 | 0x80205664 | MISC_GET_PARAM | 0x20 | | new, §4.4 |
| 101 | 0x40205665 | MISC_SET_PARAM | 0x20 | | new, §4.4 |

50 commands; the App issues 32 of them: 20 through the HDAL `videocap.c`
and `vendor_videocap_*` fds (App fd globals 0x13840cc and 0x14b79dc), and
the 12 MD/TD ones through the `vendor_vcap_*_p` fd (0x14c34d8). Never
issued: VER, VG_FD_MAKE, VG_GET_INFO, VI_CH_PATH_*, DMA_*, SCALER_*,
MASK_GET_WIN, HOST_*_SCALER_RULE, HOST_*_FRAME_FILTER, PATGEN_GET_PARAM,
MD_GET_MB_SIZE, MISC_*.

### 4.4 Structures

All start with `u32 version` at 0. Layouts identical to the SDK
`vcap_ioctl.h` unless noted; reserved words omitted. Enumerations are
32-bit.

| Structure | Layout |
|---|---|
| host (HOST_INIT, **0x130**) | 0x00 version · 0x04 u8 host · 0x08 u32 nr_of_vi (≤ 32) · 0x0c `vi[32]`, 8 bytes each: byte 0 chip, 1 vcap, 2 vi, 3 mode (VI mode 0..8 as `vi_mode`), then a reserved word · 0x10c md word: bit 0 enable, bits 1..12 mb_x_num_max, bits 13..24 mb_y_num_max, bit 25 buf_src · 0x110 8 reserved words. The SDK has `vi[16]` (0xb0 bytes). Only the first 4 `vi[]` entries are used; mode values outside 1..8 become 0. |
| host_id (HOST_UNINIT) | 0x04 u8 host |
| scaler_rule | 0x04 u8 host · 0x06 `rule[17]` of 0x16 bytes: u8 map_select, h_luma_algo, v_luma_algo, h_chroma_algo, v_chroma_algo, pad, s16 h_coef[4], s16 v_coef[4]. Rule index = scaling-ratio bucket 1.00×, 1/1.25, 1/1.5, 1/1.75, 1/2, 1/2.25, 1/2.5, 1/2.75, 1/3, 1/3.25, 1/3.5, 1/3.75, 1/4, 1/5, 1/6, 1/7, 1/8. Luma algo 0 HW auto, 1 bypass, 2 LPF, 3 LPF+bilinear; chroma 0 HW auto, 1 bypass, 2 bilinear, 3 average. Coefficients 10-bit two's complement. |
| frame_filter | 0x04 u8 host · 0x08 filter (bit index 0..7, §1.5) · 0x0c mask (1 = frame stays OK on that error) |
| vg_fd (FD_MAKE/CONVERT) | 0x04 u32 fd · 0x08 u8 chip · 0x09 vcap · 0x0a vi · 0x0b ch · 0x0c path. MAKE: fd = 0x10000000 \| (vi*4+ch)<<12 \| path (0 → error if chip/vcap ≠ 0 or vi/ch > 3). CONVERT: chip = fd bits 23..20, vcap 0, vi = bits 15..14, ch = bits 13..12, path = bits 7..0. |
| vg_info (0x10c) | 0x04 u8 host · 0x05 u8 nr_of_vch · 0x06 low nibble nr_of_path (4, or 8 with `vi_dup`) · 0x0c `vch[32]` 8 bytes each: byte 0 vch_id; byte 1 chip (low nibble) / vcap (high); byte 2 vi (low) / ch (high); byte 3 fps; then a u32 with width in bits 0..13, height in bits 14..27, prog bit 28, vloss bit 29. Lists channels in vi*4+ch order whose VI is not a twin and whose input channel is active. Width is the capture width corrected for data rate and horizontal duplication and capped by org_width; height likewise. |
| vi (REGISTER/GET_INFO, 0x74) | 0x04 u8 chip · 0x05 vcap · 0x06 vi · 0x08 src · 0x0c format · 0x10 tdm · 0x14 id_extract · 0x18 latch_edge · (4 reserved) · 0x2c `vport[2]` of 0x24 bytes: +0 data_swap, +4 clk_pin, +8 clk_inv, +0xc clk_dly, +0x10 clk_pdly (ignored), 4 reserved. Enumerations as the input device (§2.2): src 0..19 (12..19 CSI0..7 new), format 0 BT656 / 1 BT1120 / 2 CSI (new). |
| vi_id (DEREGISTER) | 0x04 chip · 0x05 vcap · 0x06 vi |
| vi_vport_param | 0x04 chip · 0x05 vcap · 0x06 vi · 0x07 vport · 0x08 pid · 0x0c value. pid 0 CLK_INV (0/1), 1 CLK_DELAY (0..0x1f), 2 CLK_PDELAY (accepted, no effect, reads 0), 3 DATA_SWAP (0/1). |
| vi_ch_norm (0x50) | 0x04 chip · 0x05 vcap · 0x06 vi · 0x07 ch · 0x08 cap_width · 0x0c cap_height · 0x10 org_width · 0x14 org_height · 0x18 fps · 0x1c format · 0x20 prog (0 interlace, 1 progressive) · 0x24 data_rate (0 single, 1 double = byte duplicated) · 0x28 data_latch (0 single, 1 dual edge) · 0x2c horiz_dup (0 off, 1 2×, 2 4×, 3 2× over-sampled) · 0x30 data_src (0 VI, 1 pattern generator). SET: format 0 BT656, 1 BT1120, 2 BT656DH, 3 CSI 16-bit (new); with data_latch = dual, BT1120 becomes BT1120DE, and BT656 becomes BT656DE in TDM 0/4/8 (and TDM 6 ch0–1, TDM 7 ch2–3); unknown values → BT656. Width/height 0 keep the old value. The timeout is recomputed as max(3000/fps, 60) ms. In TDM 8, ch0 is mirrored to ch2; the twin VI gets the same values. GET returns the internal format code (0..7, §2.2). |
| vi_ch_param | 0x04 chip · 0x05 vcap · 0x06 vi · 0x07 ch · 0x08 pid · 0x0c value. pid 0 DATA_RANGE (accepted, no effect, reads 0), 1 YC_SWAP (0..3, else 0), 2 FPS (> 0), 3 TIMEOUT_MS (> 0), 4 VCH_ID, 5 VLOS (any non-zero value is a loss, stored as 1; a change sends signal loss/present to em, the same value does nothing), **6 CSI_VC** (0..3, new). Channel must be active. |
| vi_ch_path_param | 0x04..0x07 chip/vcap/vi/ch · 0x08 u8 path · 0x0c pid · 0x10 value. pid 0 DMA_OVF_DROP (1 or 2 kept, else 0). |
| dma_param | 0x04 chip · 0x05 vcap · 0x08 dma_ch (0, 1 image; 2 motion data) · 0x0c pid · 0x10 value. pid 0 LINE_BURST_INTERVAL (ch 0/1, 16 bit), 1 WRITE_BURST_INTERVAL (ch 0/1/2), 2 READ_BURST_INTERVAL (ch 2), 3/4 FIFO watermark low/high (ch 0/1, 8 bit), 5/6 job watermark low/high (ch 0/1, 7 bit), 7 TRAFFIC_CTRL (ch 0/1; bit0 DDR0, bit1 DDR1). Other combinations fail. |
| palette | 0x04 chip · 0x05 vcap · 0x08 p_id (0..7) · 0x0c color_yuv |
| scaler_param | 0x04..0x07 chip/vcap/vi/ch · 0x08 u8 path · 0x0c pid · 0x10 value. pid 0 FIELD_ORDER_SWAP (per channel), 3..6 V/H luma/chroma algorithm, 7..10 V coef 0..3, 11..14 H coef 0..3, 15 MAP_SELECT, 16 HSTEP_OFFSET, 18 COEF_ADJUSTMENT (0 auto, 1..3 manual/manual_v/manual_h), 19 ALG_ADJUSTMENT (same), 20 MAP_ADJUSTMENT (0 auto, 1 manual), 21 CHROMA_SRC. **pids 1 (LUMA_SHRINK_LVL), 2 (PATH_LUMA_SHRINK) and 17 (PRESCAL_THRES) always fail** in this build. |
| md_ctrl | 0x04..0x07 chip/vcap/vi/ch · 0x08 enable |
| md_info (0x64) | 0x04..0x07 indices · 0x08 enable · 0x0c mb_x_start · 0x10 mb_y_start · 0x14 mb_x_num · 0x18 mb_y_num · 0x1c mb_x_size · 0x20 mb_y_size · 0x24 event_pa · 0x28 event_va · 0x2c event_size · 0x30 event_ddrid · 0x34 level_pa · 0x38 level_va · 0x3c level_size · 0x40 level_ddrid |
| md_param | 0x04..0x07 indices · 0x08 level (0..3) · 0x0c pid · 0x10 value. **Renumbered vs SDK**: 0 TIME_PERIOD, 1 DXDY, 2 TBG, 3 SCENE_CHANGE_THRES, **4 OUTPUT_MODE (new: 0 any, 1 odd field, 2 even field, 3 skip next)**, 5 LVL_ALPHA, 6 LVL_ONE_MIN_ALPHA, 7 LVL_INIT_WEIGHT, 8 LVL_MODEL_UPDATE, 9 LVL_TB, 10 LVL_SIGMA, 11 LVL_TG, 12 LVL_PRUNE, 13 LVL_LUMA_DIFF_THRES, 14 LVL_TEXT_DIFF_THRES, 15 LVL_TEXT_THRES, 16 LVL_TEXT_RATIO_THRES, 17 LVL_GM_MD2_THRES. |
| md_mb_level (0x2c) | 0x04..0x07 indices · 0x08 x_start · 0x0c y_start · 0x10 x_num · 0x14 y_num · 0x18 level |
| md_buf (0x58) | 0x04..0x07 indices · 0x08 mb_x_num_max · 0x0c mb_y_num_max · then six `{u32 paddr, u32 size, u32 ddr_id}`: 0x10 sta, 0x1c event, 0x28 level, 0x34 ep_sta, 0x40 ep_event, 0x4c ep_level (16-byte aligned addresses; the ep_* ones are for a PCIe endpoint, unused) |
| vi_ch_id (MD_BUFFER_RELEASE) | 0x04..0x07 chip/vcap/vi/ch |
| md_reset | 0x04..0x07 indices · 0x08 sta_clear |
| md_mb_size | 0x04..0x07 indices · 0x08 x_size · 0x0c y_size (16 or 32) |
| td_info | 0x04..0x07 indices · 0x08 type (0 edge, 1 intensity) · 0x0c alarm |
| td_param | 0x04..0x07 indices · 0x08 pid · 0x0c value: 0 TYPE (1 intensity, else edge), 1 EDGE_TEX_THRES, 2 EDGE_WIN_THRES, 3 AVG_TEX_THRES, 4 AVG_WIN_THRES |
| mask_ctrl | 0x04..0x07 indices · 0x08 u8 path · 0x0c win_idx (0..7) · 0x10 win_enb |
| mask_win (0x3c) | 0x04..0x07 indices · 0x08 win_idx · 0x0c x_start · 0x10 y_start · 0x14 width · 0x18 height · 0x1c bg_width · 0x20 bg_height · 0x24 color (palette index) · 0x28 alpha (0 0 %, 1 25 %, 2 37.5 %, 3 50 %, 4 62.5 %, 5 75 %, 6 87.5 %, 7 100 %) |
| patgen_info (0x38) | 0x04 chip · 0x05 vcap · 0x08 enable · 0x0c norm · 0x10 mode · 0x14 width · 0x18 height · 0x1c frame_rate · 0x20 fix_pattern · 0x24 lfsr_init_tap |
| patgen_param | 0x04 chip · 0x05 vcap · 0x08 pid · 0x0c value: 0 NORM (0 VGA@25, 1 VGA@30, 2 720P25, 3 720P30, 4 1080P25, 5 1080P30, **6 960x1080P25, 7 960x1080P30, 8 1080P15** new), 1 ENABLE, 2 MODE (0 fixed, 1 LFSR, **2 random repeat** new), 3 FIX_PATTERN, 4 LFSR_INIT_TAP |
| misc_param (new, 0x20) | 0x04 u8 chip (0) · 0x05 u8 vcap (0) · 0x08 pid · 0x0c value · 0x10..0x1f reserved (GET copies the caller's bytes back). Only pid 0: "MD timestamp" enable (a global capture setting, shown as "[23] MD TimeStamp" in `cfg/global`); SET non-zero enables, GET returns 0/1. Other pids and "no device" → -EFAULT. |

### 4.5 HW_ABILITY / HW_LIMIT values (`vcap_kdrv_get_hw_ability`, `vcap_kdrv_get_hw_limit`)

HW_ABILITY: vi_max 4, vi_ch_max 4, scaler_max 4, scaler_h_size_max 4088,
scaler_h/v_ratio_max 16/16, scaler_h/v_ratio_qty_max 8/4, scaler_ability
0xF, mask_win_max 8, palette_max 8, md_mb_x/y_num_max 256/256,
patgen_ability 1, dma_out_fmt_ability 0xF (YUV422, YUV420, YUV422 SCE,
YUV420 SCE; no MB scan).

HW_LIMIT (offsets in the SDK structure; align/min/max):

| Block | Values |
|---|---|
| vi_ch | w_align 4, h_align 1, w 64..4096, h 1..4096 |
| md | mb_x_align 8, mb_y_align 1, size align 16/16, size 16..32 |
| mask_win | x/y align 2/1, w/h align 4/1, w 4..4096, h 1..4096 |
| sc (source crop), tc (target crop) | x/y align 2/1, w/h align 4/1, w 64..4096, h 1..4096 |
| scaler | w/h align 4/1, w 64..4088, h 1..4096 |
| dma | md_addr_align 16, yuv_addr_align 8, ext align 2/1, ext min 0/0, ext max 65535/255 |
| dma yuv [0]=420, [1]=422 | w_align 8/4, h_align 2/1, w 64..8184, h 2/1..4592 |
| dma sce | w_align 32, h_align 2/1, w 64..8160, h 2/1..4592 |
| dma mb | align 16/16, w 64..8176, h 16..4592 |

### 4.6 HOST_INIT and VI_REGISTER in detail

`vcap_kdrv_host_init(host, cfg)`: fails if the host is already initialised
(normal mode always is). Clears the 4 VI modes, copies `mode` of the first
min(nr_of_vi, 4) entries (each must have chip 0, vcap 0, vi < 4) into
`vi_mode[vi]`, copies the MD word into the module-param block, then
constructs the device (`vcap_drv_host_dev_construct`: allocate, map
registers, IRQ, clocks, LLI tables, MD buffers, `/proc/vcap316/vcap0/vcap0.0/`
and the `ability`/`limit` symlinks) and runs `dev_init` (reset, global
setup, palette, MD, timers, pattern generator, first command list). When
every VI mode is 0 and `power_mode` is 0 no device is built but 0 is
returned; later device calls then fail. `vcap_kdrv_host_uninit`
deconstructs the device.

`vcap_kdrv_vi_register(chip, vcap, vi, cfg)`: chip 0, vcap 0, vi < 4.
Computes the twin VI (`vcap_input_device_get_vi_dup_idx`, only with
`vi_dup`; for 2-port TDM modes with BT656 or TDM 0 with BT1120); a twin
must be < 4 and greater than `vi`. Both slots must be free ("kdrv vi
already registered"). Allocates the input device(s) named `vi_0.0.<vi>`,
fills the VI fields from the ioctl (clk_pdly ignored) and default
channels (§2.2; the ioctl has no per-channel data), registers them, and
creates the proc directory for the primary only. Any failure rolls back
both. `vcap_kdrv_vi_deregister` removes primary and twin; no error if not
registered.

App sequence (call sites in `videocap_init`, `videocap_host_init`,
`videocap_vi_register`, `videocap_vi_ch_set_norm`,
`vendor_videocap_set_srctype`): HW_LIMIT and HW_ABILITY → HOST_INIT (struct
zeroed, version 0x301, up to 32 `vi[]`, MD word at 0x10c) → VI_REGISTER per
VI → VI_VPORT_SET_PARAM → per channel VI_CH_GET_NORM followed by
VI_CH_SET_NORM with the size/fps the AD chip reports (`set_srctype` runs on
every input format change) → output paths through em/vpd jobs →
MASK_*/PALETTE_* for privacy masks, MD_*/TD_* for motion and tamper
detection, PATGEN_GET_INFO/SET_PARAM for the pattern generator. The actual
VI mode/TDM/clock values the App passes were not decoded (they come from
XM's board tables; see §9).

## 5. /proc tree

### 5.0 General rules

- `vcap_proc_create_entry(name, mode, parent, fops, data)`: `proc_mkdir`
  when `mode & 0x4000`, else `proc_create_data`; NULL parent =
  `/proc/vcap316`. `vcap_input_proc_create_entry` is the same with NULL =
  `/proc/vcap316/input_module`. Directories use mode 0x416d (dr-xr-xr-x),
  files 0x16d (r-xr-xr-x): no write bit, so only root (DAC override) can
  write. The App runs as root. The open driver may use 0644 for writable
  files.
- Reads are `seq_file` single-show (`single_open`). Writes copy at most N
  bytes (N per file below; longer → -EFAULT), NUL-terminate and `sscanf`.
  Invalid or out-of-range arguments are ignored silently and the write
  still returns the full count.
- **Channel selector** (device-wide, initially 0): 0..15 shows only that
  `vcap_ch`, ≥ 16 shows all active channels. Used by `dump_ch`,
  `lli_info`, `dump_lli`, `jobq`, `cfg/channel`, `cfg/mask`, `cfg/scaler`,
  `diagnostic/channel`, `diagnostic/frame_cnt`. A `"%d"` write (≤ 8 bytes)
  to any of `dump_ch`, `lli_info`, `dump_lli`, `jobq`, `cfg/channel`,
  `diagnostic/channel`, `diagnostic/frame_cnt` sets it (one shared handler,
  `vcap_dev_proc_dump_ch_write`). A separate **MD selector** serves the
  `md/*` files.

### 5.1 Tree

| Path | Created by |
|---|---|
| `/proc/vcap316/`, `version` | `init_module`, `vcap_proc_register` |
| `/proc/vcap316/input_module/{version,table}` | `vcap_input_interface_register` |
| `/proc/vcap316/input_module/vi_0.0.<vi>/vi/param`, `.../ch/param` | `vcap_input_device_proc_init` (from `vcap_kdrv_vi_register`; not for twin VIs). Name `vi_%d.%d.%d` with the first two fields fixed at 0 (chip, vcap) and the VI index last. One `ch/param` covers all four channels. |
| `/proc/vcap316/vcap0/{vg_info,scaler_rule,frame_filter}` | `vcap_drv_lli_init` |
| `/proc/videograph/vcap0/{info,property,job,utilization,filter,dbglevel,buf_clean,timestamp,repeat_dummy,group_info,group_diag}` | `vcap_vg_init` with `proc_mkdir("videograph/vcap0", NULL)`: `/proc/videograph` must already exist (log.ko/em.ko create it; the load script writes `/proc/videograph/dumplog` before vcap loads). The open driver must create the directory itself if it is missing. |
| `/proc/vcap316/vcap0/vcap0.0/` and below | `vcap_dev_proc_init` from `vcap_drv_host_dev_construct` (so only after HOST_INIT in KDRV mode), in this order: dirs `vcap0.0`, `cfg`, `diagnostic`; files `dbg_mode`, `ability`, `limit`, `dump_reg`, `dump_ch`, `status`, `lli_info`, `dump_lli`, `jobq`, `measure`, `ts_timer`, `dma_drop`; `cfg/{global,channel,mask,scaler,patgen}`; `diagnostic/patgen`; `cfg/input_mux`; `diagnostic/{global,channel,frame_cnt,clear}`; then `md/{region,event,level,param,tamper}` (`vcap_md_proc_init`) |
| symlinks `/proc/vcap316/vcap0/ability → vcap0.0/ability`, `/proc/vcap316/vcap0/limit → vcap0.0/limit` | `vcap_drv_host_dev_construct` (`proc_symlink`, once per host) |

### 5.2 Files user space depends on

| File | Who | Required behaviour |
|---|---|---|
| `/proc/vcap316/vcap0/scaler_rule` | load script | accept `rule param v0 v1 v2 v3` (below) |
| `/proc/vcap316/vcap0/vcap0.N/diagnostic/clear` | App (`xmcap_vivo.c`, function at App 0x49fc9c) | accept `"1"` = clear all counters. The App writes it for `vcap0.0` and `vcap0.1`, plus `vcap0.2`/`vcap0.3` in some configurations; on this board only `vcap0.0` exists, so the other opens fail and are ignored (§9). |
| `/proc/vcap316/vcap0/vcap0.N/diagnostic/channel` | App | accept a `"%d"` channel selector, then on read print, for that channel, lines containing the substrings "VI no clock", "VI fifo full", "Pixel lack", "Pixel fatal lack", "Line lack", "CM overflow", "Grab Timeout", each followed by `: <decimal count>`. The App parses each matching line with `%*[^:]: %d`; any non-zero count marks the channel bad. Note "Pixel lack" is also a substring of "Pixel fatal lack": both lines are matched. |
| `/proc/vcap316/input_module/vi_0.0.<vi>/vi/param` | App (VI clock-delay auto-tune, App 0x49ff00 from `XmCap_ViVo_Vi_init`) | accept `"02 <d> <d>"`: set clock delay of vport 0 and 1 to d (d swept 0..14 until the diagnostics stay clean) |

The App's index arithmetic for `vi_%d.%d.%d` (`vch/(K*M)`, `(vch%(K*M))/4`,
`vch%4`) yields `0.0.<vi>` on this board; for `vcap0.%d` it uses
`vch/(4K)` and writes `(vch % 4K)*4/K` as the channel selector, with K the
VI multiplex count (4 for 4CH_MUX), i.e. selector = `vcap_ch` of the
channel's first... the exact mapping depends on XM's K/M tables (§9).

### 5.3 Root and input_module

| File | Read | Write |
|---|---|---|
| `vcap316/version` | `Version : 0.4.3`, `KDRV_Version : 0.3.1`, `IOCTL_Version: 0.3.1` | — |
| `input_module/version` | `Version: 0.3.1` | — |
| `input_module/table` | Table VI#, Name, TDM, XCAP#, CH#, VCH#, Format, Resolution WxH, P/I, FPS; one row per enabled channel (first four columns "-" on continuation rows); twin VIs only when "show hidden" is set | `"%d"` (8): < 2 sets the show-hidden flag; 99 creates proc dirs for hidden (twin) VIs, 98 removes them |
| `vi_0.0.N/vi/param` | `[VI Parameter]`, read-only `[--]` lines VI_IDX, VI_SRC (XCAPn/CSIn), VI_FMT, TDM, ID_Extract, Latch_Edge, Clock_Pin P0/P1; settable `[01] Clock_Invert` (Yes/No), `[02] Clock_Delay` (number), `[03] Clock_Div` (Yes/No), `[04] Data_Swap` (BIT/None), each `P0:… P1:…` | `"%d %d %d"` = `id p0 p1` (64); a missing value is −1 = unchanged; each port applied separately, stored only if the platform call succeeds. id 1 clock invert 0/1; **2 clock delay ≥ 0: only P0 reaches the hardware** (it is the XCAP clock delay of `cfg/input_mux`, 0..15, 0 = bypass; out of range fails), P1 is just stored; 3 clock divider (stored only); 4 data swap 0/1. Repeated on the twin VI. (`vcap_input_device_proc_vi_param_*`) |
| `vi_0.0.N/ch/param` | 4 columns CH#0..3: `[--] Active`, `[01] Format`, `[02] Resolution`, `[03] Prog`, `[04] FPS`, `[05] TimeOut(ms)`, `[06] YC_Swap`, `[07] Field_Order`, `[08] Data_Range` (read-only), `[09] DownSample`, `[10] H_Scaling`, `[11] VLOS`, `[12] VCH_ID`, `[13] DATA_SRC`, `[14] CSI_VC`, then help and a 29-entry norm list (0 = 720x576I@25 … 28 = 3840x2160P@30) | `"%d %d %d %d %d %d"` = `ch param v0 v1 v2 v3` (64). ch ≥ 4 = all; only active channels. param 0 norm (0..28: loads size/prog/fps/timeout from the norm table; v1/v2 > 0 override the original size), 1 format 0..7, 2 resolution (v0×v1, optional v2×v3 second size), 3 prog, 4 fps > 0, 5 timeout > 0, 6 YC swap 0..3, 7 field order 0..2, 9 down-sample 0/1, 10 H scaling 0..3, 11 VLOS, 12 VCH_ID, 13 data source 0/1, 14 CSI VC 0..3. Changes of 0..3, 7, 9, 10, 13 bump the channel's parameter version and send `VG_HW_CONFIG_CHANGE`; fps sends `VG_FRAMERATE_CHANGE`. Repeated on the twin VI. (`vcap_input_device_proc_ch_param_*`) |

### 5.4 Host files `/proc/vcap316/vcap0/`

**`scaler_rule`** (`vcap_drv_host_proc_scaler_rule_show/_write`, 128
bytes, under the host semaphore and lock). 17 rules of 22 bytes (layout as
the ioctl, §4.4): MAP (0/1), H_LUMA, V_LUMA (0 HW_Auto, 1 Bypass, 2 LPF,
3 LPFBI), H_CHROMA, V_CHROMA (0 HW_Auto, 1 Bypass, 2 BI, 3 Average),
H_COEF[4], V_COEF[4] (s16). Read: one row per rule with ratio label
(1.00X … 1/8.00X) and all fields, then help.

Write `"%d %d %d %d %d %d"` = `rule param v0 v1 v2 v3`:

| Input | Effect |
|---|---|
| `99` alone | restore the factory table |
| rule 0..16, param 0, v0 | MAP = v0 (if < 2) |
| param 1, v0 v1 | H_LUMA = v0, V_LUMA = v1 (each if < 4) |
| param 2, v0 v1 | H_CHROMA = v0, V_CHROMA = v1 (each if < 4) |
| param 3, v0..v3 | H_COEF[0..3] (no range check) |
| param 4, v0..v3 | V_COEF[0..3] (no range check) |

Factory table: MAP 1 and all algorithms 0 (HW_Auto) for every rule;
V_COEF {0,0,0,64} for rule 0 and {0,0,20,24} for rules 1..16; H_COEF by
rule: 0 {0,0,0,64}, 1 {0,0,3,58}, 2 {0,0,7,50}, 3 {0,0,11,42}, 4
{0,1,13,36}, 5 {0,2,15,30}, 6 {1,4,15,24}, 7 {1,5,15,22}, 8–10
{2,7,14,18}, 11 {3,8,13,16}, 12 {4,8,13,14}, 13 {4,9,12,24}, 14–16
{6,9,11,12}. Apart from rule 13's H_COEF, every set satisfies
2·(c0+c1+c2)+c3 = 64, i.e. a symmetric 7-tap low-pass [c0 c1 c2 c3 c2 c1
c0] with unity gain at 64.

Rule selection (`vcap_dev_scaler_get_ratio_rule_param`, per job in the
host tasklet): ratio r = source/destination size; r ≤ 1 → 0, ≤ 1.25 → 1,
≤ 1.5 → 2, ≤ 1.75 → 3, ≤ 2 → 4, ≤ 2.25 → 5, ≤ 2.5 → 6, ≤ 2.75 → 7, ≤ 3
→ 8, ≤ 3.25 → 9, ≤ 3.5 → 10, ≤ 3.75 → 11, ≤ 4 → 12, ≤ 5 → 13, ≤ 6 → 14,
≤ 7 → 15, else 16. The horizontal ratio selects the rule that supplies
H_LUMA, H_CHROMA and H_COEF; the vertical ratio the one for V_LUMA,
V_CHROMA, V_COEF and MAP. Per-path manual settings from SCALER_SET_PARAM /
`cfg/scaler` (coef/alg adjustment 1 or 2 → vertical manual, 1 or 3 →
horizontal manual; map adjustment 1) override the table. Changes apply
from the next job.

So the board script `echo R 4 a b c d` sets V_COEF of rule R: rules 1 and
2 get {0,0,3,58}, rule 3 {0,0,7,50}, rule 4 {0,0,15,34}, a sharper
vertical filter than the factory {0,0,20,24} for vertical downscaling up
to 2×.

**`frame_filter`** (`vcap_drv_host_proc_frame_filter_*`): read one line
per bit `[NN] name: Mask|UnMask` (bits as §1.5; Mask = error ignored,
frame OK). Write `"%d %d"` = `bit 0|1` (64), bit < 8.

**`vg_info`** (`vcap_drv_host_proc_vg_info_*`): read table VCH#, CHIP#,
VCAP_ID# (0), VCAP_CH# (0..15), #Path (4 or 8), FD_Start (`0x10000000 |
chip<<20 | vcap_ch<<12`), Resolution (after down-sample, H scaling, crop),
VLOS (Yes / No; vpd parses the table), FPS, P/I, Data_Src, for active channels (twin VIs only when the
show-all flag is set). Write `"%d"` (8): < 2 sets the show-all flag.

### 5.5 Device files `/proc/vcap316/vcap0/vcap0.0/`

| File | Read | Write |
|---|---|---|
| `dbg_mode` | `Debug_Mode: N` + help | `"%d"` (8): 0..3 debug level; 97/98 clear/set an "MD blocked" flag (98 also stops MD on all channels); 99 fatal reset (`vcap_lli_reset`); 100/101/102 path-stop mode 0/1/2 |
| `ability` | HW version/revision (registers), VI count, CSI and DRC support, mask windows, scaler count and limits (4088, 16/16/8/4), MD MB max 256, patgen, DMA formats | — |
| `limit` | constant align/min/max table (VI_CH, MOTION_BLOCK, MASK_WIN, SOURCE_CROP, SCALER, TARGET_CROP, DMA_MD, DMA_EXTEND, DMA YUV formats) | — |
| `dump_reg` | register dump `[dev]:0xOFFS:` 4 words per line over the global ranges 0x6000–0x609c, 0x6200–0x621c, 0x6300–0x631c, 0x6400–0x64ac, 0x6500–0x655c, 0x6600–0x67ec | — |
| `dump_ch` | 0x240 bytes of the selected channel's registers | selector |
| `status` | device state; per VI the VI state, per channel the path P0..P3 and MD states (IDLE/INITED/START/STOP) | — |
| `lli_info` | global update count; per channel/path Normal, NULL, Start, End counts | selector |
| `dump_lli` | per channel/path link-list entries and null table | selector |
| `jobq` | per channel/path `Ongoing=>` and `Pending=>` job ids `id[r:n]` (`(K)` keep), `[dummy]` | selector |
| `measure` | per active channel: format, CHID mode, region (Disable/Active/Blanking), H/V count, CHID, header hi/lo (live registers) | `"%d %d"` = `ch region` (64): region 0..2 sets the measure region (ch ≥ 16 all); 3 enables header watch for that VI/ch |
| `ts_timer` | capture timer value `[Re-Sync: N (s)]` and system time | `"%d %d"` (64): `98 N` re-sync period N s; `99` re-sync now |
| `dma_drop` | per channel P0..P3 Auto/Force_Line/Force_Frame | `"%d %d %d"` = `ch path mode` (64), ch ≥ 16 / path ≥ 4 = all, mode 0..2 (same as VI_CH_PATH pid 0) |
| `cfg/global` | capture mode and global settings `[00]`..`[20]`, `[23]` (timer gating, sync/timestamp dividers, frame-count channel, SD debug channel, LL latch, wait-MD-done, DMA burst intervals, FIFO/job watermarks, MD timestamp) | `"%d %d"` = `id value` (64) → `vcap_dev_global_set_param` (register meaning in the hardware document); 21/22 DMA traffic control off/on |
| `cfg/channel` | selected channel's full configuration: VI TDM, CHID, format, prog, YC swap, down-sample, H scaling, source size; per path source crop, scaler, target crop, field, flip, YUV mode, DMA settings and addresses | selector |
| `cfg/mask` | per channel mask windows (enable per path, x/y/w/h, colour, alpha, VP window) | up to 11 numbers `ch win cmd a…h` (128): win < 0 sets the selector; cmd 0/1 disable/enable window `win` on path a (≥ 4 all); cmd 2 set window (a..d x,y,w,h, e colour, f alpha, g,h background size; packing inferred) |
| `cfg/scaler` | per channel field-order swap; per path map select, H step offset, algorithms, V/H coefficients, coef/alg/map adjustment, chroma source, computed steps/divisors | `"%d %d %d %d"` = `ch id value [path]` (64): one number sets the selector; ids as SCALER_SET_PARAM |
| `cfg/patgen` | norm, enable, mode (Fix_Pattern/LFSR/Rand_Repeat), fixed pattern, LFSR tap, clock/size/blanking/rate | `"%d %x"` (value in **hex**) = PATGEN pid + value (64) |
| `cfg/input_mux` | XCAP0..3 clock delay (or BYPASS) and invert; per VI the clock/data select fields | `"%d %d %d"` = `id value vi` (64): 0..3 delay 0..15, 5..8 invert, 16..27 select fields (vi required) |
| `diagnostic/patgen` | frame start/end counters | — |
| `diagnostic/global` | per VI demux sync-not-ready and CHID-swap counts; SD/TC/MD/LLI error counters; DMA#0..2 bandwidth/overflow/job-overflow/width-zero/response/prefix errors; timestamp overflow; fatal resets | — |
| `diagnostic/channel` | `===== [CH#n Diagnostic] =====` for the selected active channel(s): VI no clock, VI fifo full, Pixel lack, Pixel fatal lack, Line lack, CM overflow, SD process fail, SD prefix decode error, SD param error, SD job/pjob count overflow, SD no frame done, DMA no write done, Measure no done, MD no frame done / no DMA done / read jam / write jam / job finish too late / scene change / tamper / reset, Grab Timeout, LL status id mismatch; then per path P0..P3: LL 1st field error, DMA overflow, jump table update, null table mismatch, null table not zero, Retrieve(1st_OVF), Retrieve(2nd_OVF), table lack, No_Job alarm, timeout, Null Frame. Each line `name: count`. | selector |
| `diagnostic/frame_cnt` | per selected channel per path top/bottom frame counts, measure, MD top/bottom, MD DMA, HW | selector |
| `diagnostic/clear` | menu: 1 all, 2 global, 3 channel, 4 channel frame count, 5 patgen | `"%d %d"` = `cmd ch` (32), under the device lock: 1 clears every counter (global, all channels, frame counts, patgen); 2 global; 3 channel `ch` (0..15, else all); 4 frame counts of `ch`; 5 patgen. The vendor reads an uninitialised `ch` when it is omitted for 3/4; treat omitted as "all". |
| `md/region` | per channel MD enable, start, MB size [max], MB count, buffer addresses, buffer source | `"%d"` (16) MD selector |
| `md/tamper` | tamper type, alarm, thresholds | as `md/region` |
| `md/event` | per-MB event digits (learning or difference view) | `"%d"` (16): 98 learning view, 99 difference view, else MD selector |
| `md/level` | per-MB level grid | `ch x y w h level` (128): x < 0 sets the MD selector; else sets MB levels 0..3 in the rectangle (ch ≥ 16 all) |
| `md/param` | MD and tamper parameters `[00]`..`[22]` (ids 0..17 as MD_SET_PARAM, 18..22 tamper as TD pids 0..4) | `ch id value [level]` (128): id < 0 MD selector; 0..22 set; 97 switch MB size to value; 98 stop MD; 99 start MD |

### 5.6 `/proc/videograph/vcap0/`

Settings that the vg layer keeps module-wide (one copy for all hosts):

| File | Read | Write (bytes) | Default |
|---|---|---|---|
| `info` | `VG_Malloc_Count` | — | |
| `property` | for the selected chip/engine/minor: system ticks, then the recorded input properties of the last jobs (`ID Name Value`, names from `property_map`, §3.5) | `"%u %u %u"` = chip engine minor (64) | |
| `job` | per chip/engine/minor the job items: id (`*` current, `(S)` single / `(M)` multi), status, put/start/end times | same selection write | |
| `utilization` | `Chip# Engine# Minor# Utilization(%)` over a period | `"%u"` period in s (16) | 5 |
| `filter` | include and exclude lists of `{chip,engine,minor}` | `"%u %u %u %u"` = mode chip engine minor (64): mode 0 adds to the exclude list, 1 to the include list (5 slots each, stored as fds), other clears both | empty |
| `dbglevel` | `Log level = N (0:emerge 1:error 2:debug)` | `"%d"` (16) | 0 |
| `buf_clean` | output buf_clean property on failed jobs, 0/1 | `"%d"` | **1** |
| `timestamp` | frame timestamp mode 0 system timer, 1 capture timer | `"%d"` | **1** |
| `repeat_dummy` | frame-rate up-conversion with dummy jobs, 0/1 | `"%d"` | 0 |
| `group_diag` | group time diagnostics switch and per-group table (job id/ver, root, first, last, callback times) | `"%d"` | 0 |
| `group_info` | group run mode (Normal / Wait_Old_Version_Done), version threshold, pool count, per-group jobs | `"%d %d"` = mode thres (32): mode < 2 sets the run mode; leaving mode 1 or changing the threshold re-runs held groups | 0, 0 |

## 6. Internal state model

### 6.1 Objects

| Object | Count | Created by | Holds |
|---|---|---|---|
| host (`vcap_host_info`) | 1 (`vcap0`) | `vcap_drv_lli_init` | name, run/dup/pinctrl modes, spinlock (IRQ-safe, protects the device pointer and is taken by the host tasklet), semaphore, module-param block, host tasklet, misc device, proc dirs, 17 scaler rules, frame-filter mask, sync time unit (ms), `dev[1]`, callbacks |
| vg info | 1 per host | `vcap_vg_init` | the entity, per-engine and per-minor job lists, last fd per minor, property record (24 per minor) and utilisation counters, group pools, job-item kmem cache (0x110 bytes), vg spinlock, callback tasklet |
| device (`vcap0.0`) | 1 | `vcap_drv_host_dev_construct` (normal mode at probe; KDRV mode on `HOST_INIT`) | register mapping, IRQ, clocks, 4 VI records (stride 0x114: mode, global setup state, chid-check counter, dup index), 16 channel records (stride 0x848), LLI tables (SRAM command lists, normal/null/update pools), MD buffers, statistics, op table (dev_init, start, stop, md_start, md_stop, md_buf_assign, md_buf_release, putjob, getjob, reset, deconstruct) |
| channel `vcap_ch` | 16 | inside device | `active` flag (set once the VI is set up and the channel exists in the TDM mode), status word (a nibble per path + the MD state), input copy (size, fps, format, prog), timeout limit and counter, 4 path records |
| path | 4 per channel | inside channel | job kfifo (16 pointers), ongoing item, LLI list of queued frames, target/skip accumulators, crop/scale/DMA settings |
| input device | up to 32 slots | `vcap_input_device_register` (from `VCAP_IOC_VI_REGISTER` or an AD driver) | §2.2 |

### 6.2 Path and channel state

Each path has a 4-bit state in the channel status word: 0 IDLE, 1 INITED,
2 START, 3 STOP (`/proc` prints these names). The MD unit of a channel has
its own nibble (2 = running, 3 = stopped).

- **Start**: the host tasklet looks at every path whose FIFO is not empty.
  A path in IDLE or STOP starts ("not start from IDLE/STOP!" otherwise):
  on the first path of a channel it reads the input device
  (`vcap_input_device_get_vi_cfg`, `vcap_input_device_vi_attached`), sets up
  the VI once (`vcap_dev_vi_global_setup`: mode, latch, chid, clocks,
  pinmux) and the channel (`vcap_dev_vi_ch_setup`: copies width/height/
  fps/prog/format/timeout from the input device's `ch[]`, rejects inactive
  channels, CSI formats on a parallel VI and zero sizes), calls
  `vcap_input_device_module_get`, initialises the channel parameters, and
  enables MD if it was requested. Path → START.
- **Running**: per frame the tasklet takes the next item from the path's
  FIFO (`vcap_lli_getjob`), validates crop/scale/DMA geometry against the
  current input size (errors: source crop bigger than source, scaling ratio
  over spec, target crop outside scaler output, DMA output over background,
  odd crop height on interlaced input, MB-scan unsupported, address over
  range), converts it into a link-list (LLI) command block in the
  hardware's command SRAM and links it after the previous one. If the path
  has no job for the next frame it links a "null" block (frame dropped,
  nothing written). Rescaling coefficients come from the host's scaler
  rule table (§5, `scaler_rule`) indexed by the scaling ratio.
- **Stop** (`vcap_lli_stop`, from `vcap_vg_stop` / HDAL path stop): path
  → STOP, its LLI blocks are unlinked, the ongoing item and everything in the
  FIFO are failed, and when no path of the channel is left running the
  channel is disabled, MD stopped and `vcap_input_device_module_put` called.
- **Parameter change** (`vcap_dev_ch_param_sync`): settings written through
  ioctl/proc while running (norm, crop, palette, mask, DRC...) are applied
  at the next frame boundary through an "update" LLI block, not by touching
  registers directly ("update command ongoing", "update register count over
  range" errors when the update pool is exhausted).

### 6.3 Interrupt and tasklets

- **IRQ** (`vcap_lli_host_irq_handler`, `request_threaded_irq` with a
  primary handler only and `IRQF_SHARED`): reads and acknowledges the status/flag
  registers, and for each channel/path: frame done → stamp the frame with
  the capture timer, `vcap_vg_mark_engine_finish`,
  `vcap_vg_trigger_callback_finish` (or `_fail` when an unmasked error bit
  is set, see `frame_filter`); counts errors (VI no clock, FIFO full, pixel
  lack, pixel fatal lack, line lack, CM overflow, SD failures, DMA overflow,
  LL id mismatch, MD traffic, tamper/scene change) into the per-channel
  diagnostic counters, rate-limited `printk`s; on the periodic sync-timer
  event adds the elapsed time to every running channel's timeout counter
  (reset on each frame done); then schedules the host tasklet with
  `tasklet_hi_schedule`.
- **Host tasklet** (`vcap_lli_host_tasklet`, high priority, under the host
  spinlock with IRQs off): channel timeouts (§6.5), chid check (§6.6),
  start/stop/param sync of paths (§6.2), job dequeue and LLI building,
  frame-rate control (§6.8), dummy jobs, timestamp re-sync (§6.9), and the
  fatal-reset recovery (§6.7). How the hardware is told to pick up the
  rebuilt command lists (`vcap_dev_single_fire` after init and reset, the
  update-block mechanism otherwise) is a register-level matter for the
  hardware document.
- **vg callback tasklet** (`vcap_vg_callback_tasklet`, normal priority):
  job completion towards em (§3.6). Scheduled by the trigger functions and
  by putjob on immediate failures, using `test_and_set_bit` on the tasklet
  state like `tasklet_schedule`.

### 6.4 Locking

| Lock | Type | Protects | Taken in |
|---|---|---|---|
| vg lock (vg info + 0x28) | spinlock, irqsave | job lists, per-minor fds, group pools, item state | putjob, triggers (IRQ context), callback tasklet (`spin_lock_irq`), notify, stop, proc readers |
| host lock (host + 0x28) | spinlock, irq | device pointer, host tasklet body | host tasklet, panic handler, dev construct |
| device lock (device + 0x20) | spinlock | device state while the tasklet runs | host tasklet |
| path FIFO lock (per path) | spinlock, irqsave | kfifo in/out | `vcap_lli_putjob`, `vcap_lli_getjob`, stop |
| LLI pool locks | spinlock, irqsave | normal/null/update block pools | tasklet, stop, reset |
| input registry | semaphore + spinlock | slot table | `vcap_input_*` |
| kdrv | semaphore "vcap_kdrv" | registered-VI table | `vcap_kdrv_vi_register/deregister`, host init/uninit |
| host semaphore "vcap_drv" / "vcap_host" | semaphore | ioctl/proc configuration | kdrv calls |

Putjob runs in em's context (may be atomic); nothing on the putjob path
sleeps.

### 6.5 Timeout, signal loss and no-signal handling

There is no explicit signal-loss state in the capture driver. Video loss
shows up as "no frame done": every running channel has a timeout limit in
ms (`ch[].timeout_ms` of the input device, 1000 if 0; the
`VI_REGISTER` default is 120 ms but the App sets the norm afterwards) and a
counter the IRQ increments by the sync tick (`1000/sync_time_div` ms) while
no frame completes. When counter ≥ limit the host tasklet:

1. prints "ch#N timeout!(T:..ms)" (rate-limited, only at debug level),
2. sends `VG_HW_DELAYED` for each running path (host `dev_notify` type 1),
3. disables the channel and its measurement, stops MD,
4. fails the ongoing item and all queued items of each path (they go back
   to em as failed jobs, so the pipeline keeps moving and re-queues
   buffers),
5. re-enables the channel and MD, resets the counter and increments the
   per-channel timeout statistic (shown as "Grab Timeout" in
   `diagnostic/channel`).

So without signal the App keeps receiving failed jobs at the timeout rate
and HDAL shows no video; when the signal returns frames complete again.
The AD side (here: the App via I²C) is responsible for sending
`VG_SIGNAL_LOSS/PRESENT` (`vcap_input_device_notify` or the proc write of
the channel `vlos` field).

### 6.6 Channel-id check (`chid_chk`)

Only for VIs whose host VI mode is 2CH or 4CH_2P and whose input is
configured for dual-edge latching: on every tasklet run the driver compares
the channel ids latched on the rising and falling clock edges (from the VI
status registers). A mismatch increments a per-VI counter (reset on a
match); at `chid_chk[1]` consecutive mismatches it toggles the clock
inversion of the input device's vports (`vcap_input_device_vport_invert_clk`)
and counts a "chid detect swapped" event. With the XM 4CH_MUX single-edge
configuration this logic is inactive.

### 6.7 Fatal reset

If the hardware stops answering (a watchdog counter of tasklet runs without
progress exceeds a time-based limit derived from `sync_time_div`), the
tasklet prints "Fatal Reset!", stops every active channel exactly like a
timeout (all items failed, LLI lists dropped, FIFOs drained), resets the
block (`vcap_dev_reset`), re-enables capture, re-syncs the timestamp
timer, restarts the pattern generator if enabled and fires a fresh command
list. `/proc/vcap316/vcap0/vcap0.0/dbg_mode` command 99 triggers the same
reset by hand (`vcap_dev_proc_dbg_mode_write`).

### 6.8 Frame-rate control

Per path, from the job's `fps_ratio` (0x401) if set, else
`target_frame_rate` (0x201), against the channel's input fps:

- **Down-conversion**: an accumulator per path gains 11111 (= 10⁶/90) per
  input frame; the path captures a frame each time the accumulator passes a
  threshold, and links a null block (no write) for the other frames. The
  threshold is `10⁶·S/(T·90)` for `target_frame_rate` T < input fps S, and
  `10⁶·N/(M·90)` for `fps_ratio` = M<<16 | N with 0 < M < N (N = 0 means the
  input fps), i.e. keep M of every N input frames. Note the half-words: the
  high half is the kept count, the low half the input count; the SDK
  comment calls them denominator/numerator.
- **Up-conversion** (target > source, only when
  `/proc/videograph/vcap0/repeat_dummy` is 1): the path completes extra
  *dummy* jobs (`vcap_vg_trigger_callback_dummy`, output property
  `repeat_status` = 0xfefefefe) so the consumer sees the target rate; the
  real frame's `repeat_status` carries the number of repeats it stands for.
- Equal or unset: every frame.

### 6.9 Timestamps

Two time bases:

- **system time**: `get_nvt_jiffies()` (nvt_drv_sys, ms, 32 bit) stored in
  the item at every trigger;
- **capture timer**: a hardware timer clocked from `tclk_freq` and divided
  by `sync_time_div`, latched by the hardware at frame end and read in the
  IRQ (`cap_time`). It is synced to system time at init, after resets,
  from `/proc/vcap316/vcap0/vcap0.0/ts_timer`, and every `ts_sync_time`
  seconds (`vcap_lli_ts_timer_auto_sync`, "timerstamp timer re-sync from
  platform system timer").

`job->root_time` (u64) = item system time (high word 0) when
`/proc/videograph/vcap0/timestamp` is 0, or the capture timestamp (high
word 0) when it is 1, the default.

### 6.10 Motion and tamper detection

With `cap_md[0] = 1` (default) and buffer source "driver", the device
allocates at construction, for every channel that exists, one contiguous
buffer (`vos_mem_alloc_contiguous`) holding an event area of
`MBx·MBy·256/8 + 16` bytes plus two level areas of `MBx·512/8` bytes;
with the defaults (128×128) that is about 540 KiB per channel. MD is
started per channel by `VCAP_IOC_MD_CTRL` (the App's `vendor_vcap_*_p`
functions) and its results reach user space through the MD buffer
(addresses returned by `VCAP_IOC_MD_GET_INFO`) and the job buffer at
`md_offset`. Tamper alarms raise `VG_TAMPER_ALARM/RELEASE`.

## 7. Logging and log.ko hooks

`vcap316_common` uses three `log.ko` exports (SDK `comm/util/log.h`):

| Import | Prototype | Use |
|---|---|---|
| `printm` | `void printm(char *module, const char *fmt, ...)` | Writes into log.ko's in-memory log (dumped by log.ko to the `dumplog` path on a crash). Module tag is always `"VC"`. Used by the vg layer for: every error that is also `printk`ed (invalid entity/fd, buffer checks, unsupported format/method, stop failures), and at `dbglevel ≥ 2` per-job traces ("put job#%d to engine…", "job#%d trigger finish/fail/dummy…", "job#%d callback finish/fail…", "multi-job#%d…"); at `dbglevel ≥ 1` the nested-use warnings of `vcap_vg_mark_engine_*`; and by both notifiers. Messages about a job are filtered by `/proc/videograph/vcap0/filter` (an fd on the exclude list suppresses them). |
| `register_panic_notifier` | `int (int (*fn)(int))` | `vcap_drv_panic_handler`: called by log.ko when a media module declares a fatal pipeline error (em's `damnit()` path). Prints "<<< PANIC!! Processing Start >>>", then under the host lock calls the device's stop op with path 4 (= all paths) for every active channel, so DMA stops writing into buffers that are being torn down, then "<<< PANIC!! Processing End >>>". Returns 0. |
| `register_printout_notifier` | `int (int (*fn)(int))` | `vcap_drv_panic_printout_handler`: called when log.ko dumps state. Prints "<<< PrintOut Start >>>", then `vcap_vg_panic_dump_job`: for every job item still in the per-minor lists, one line "ch#E-pM pending job#ID chip:C engine:E minor:M type:S\|M status:None\|STANDBY\|ONGOING\|FINISH\|FAIL\|KEEP call:need_callback root:root-job-id", then "<<< PrintOut End >>>". |

The vendor never unregisters the notifiers (§1.3); log.ko also exports
`unregister_panic_notifier` and `unregister_printout_notifier`, which the
open driver must call on unload.

Everything else goes to `printk` with a `[VCAP_ERR]`, `[VCAP_WRN]`,
`[VCAP_NTC]` or `[VCAP_INF]` prefix and the matching KERN level; error
paths in the IRQ handler use `__printk_ratelimit`. Per-device debug
output in the host tasklet is gated by a debug level held in the device
(set through `/proc/vcap316/vcap0/vcap0.0/dbg_mode`).

Other runtime imports worth noting:

- `get_nvt_jiffies()` (nvt_drv_sys): ms time base for job timestamps,
  utilisation and putjob error stamps.
- kwrap: `vos_sem_*`, `vk_spin_*`, `_vk_raw_spin_lock_irqsave` (locks
  embedded in vcap's structures are kwrap containers), `vos_mem_init_info`
  + `vos_mem_alloc_contiguous`/`vos_mem_release_contiguous` (MD buffers,
  LLI memory), `vos_cpu_dcache_sync`.
- `nvt_pinmux_capture`, `nvt_pinmux_update` (capture pinmux when
  `cap_pinctrl = 0`), `efuse_check_available_extend2` (whether the chip
  has the capture block), `nvt_enable/disable_sram_shutdown` (power of the
  capture SRAM), clk API (`vcap_mclk`, AXI and pattern clocks),
  `kfifo` (job FIFOs), tasklets, `misc_register`, `proc_*`, `ioremap`.

## 8. Scope proposal for a first open driver

### 8.1 What the XM App needs for live AHD video

1. **Module names and parameters**: `open_vcap316_common.ko` and
   `open_vcap316_host0.ko` (or one module, if the load script is changed)
   accepting `vi_dup`, `frame_filter`, `cap_pinctrl`, `sync_time_div`,
   `ts_sync_time` and the other host parameters (unknown parameters must
   not fail the load).
2. **`/dev/vcap0`** with the 32 commands the App issues (§4.3). Must be real:
   HW_LIMIT/HW_ABILITY (constants), HOST_INIT/UNINIT, VI_REGISTER/
   DEREGISTER/GET_INFO, VI_VPORT_GET/SET (clock invert/delay), VI_CH_GET/
   SET_NORM and VI_CH_GET/SET_PARAM (the input format per channel),
   VG_FD_CONVERT. Can be accepted and stored without hardware effect at
   first: MASK_CTRL/SET_WIN, PALETTE_GET/SET, PATGEN_GET_INFO/SET_PARAM
   (report the pattern generator as available but keep it off), all MD/TD
   commands (accept MD_BUFFER_ASSIGN, report MD disabled/zero events,
   TD no alarm). Whether the App treats a failing MD/TD ioctl as fatal is
   unknown, so returning success is the safe stub.
3. **The em entity**: register `TYPE_CAPTURE` "vcap0" with 1 chip, 16
   engines, 4 minors; implement putjob (property parsing, buffer checks,
   FIFO per channel/path), stop, completion with the six output properties,
   `status`, `root_time` and the callback, and the notifications
   (`VG_HW_DELAYED` on timeout at least; signal loss/present when the App
   writes the channel `vlos` via VI_CH_SET_PARAM pid 5). Group jobs can be
   treated as independent jobs at first; multi-job chains (`next_job`)
   must be supported, since nothing tells the driver in advance whether
   HDAL will send them (whether the XM pipeline does was not checked).
4. **Capture hardware path**: VI setup for the mode/TDM the App registers
   (expected BT656 multiplexed AHD from the techpoint chip), per-channel
   enable, per-path crop, scaler (sub streams), DMA write of YUV420/422
   (incl. SCE if HDAL asks for it; the App's formats are not decoded yet),
   frame done → job completion, timeout handling. The LLI command-list
   engine can be replaced by direct per-frame register programming from
   the IRQ if the hardware allows it; the job interface does not depend on
   it.
5. **`/proc` files the App reads/writes** (the rest are debug):
   - `/proc/vcap316/vcap0/vcap0.%d/diagnostic/clear` (write "1") and
     `/proc/vcap316/vcap0/vcap0.%d/diagnostic/channel` (write the channel
     number, read back lines containing "VI no clock", "VI fifo full",
     "Pixel lack", "Pixel fatal lack", "Line lack", "CM overflow",
     "Grab Timeout", each followed by `: <count>`). The App's VI init
     (`XmCap_ViVo_Vi_init`) uses these counters to tune the VI clock
     delay: any non-zero count marks the channel bad. They must exist and
     report real counters (at least timeouts and the VI error interrupts),
     otherwise the tuning loop either never ends early or tunes blindly.
   - `/proc/vcap316/input_module/vi_%d.%d.%d/vi/param`: the App writes
     `"02 <d> <d>"` (clock delay for vport 0 and 1) while sweeping d = 0..14.
   - `/proc/vcap316/vcap0/scaler_rule`: written by the load script only;
     accept the 6-number format (§5) even if the rules are ignored at
     first.
6. **Exports** for future open AD drivers: the `vcap_input_*` API (§2.2)
   with the v0.4.3 `struct vcap_input_dev_t` layout. Not needed by the XM
   App itself.

Can be stubbed or left out initially: VI duplication (`vi_dup=1`, 9×8
entity geometry, twin VIs), CSI inputs, pattern generator output, MD/TD
hardware, privacy masks and palette, DMA tuning (DMA_*), SCALER_* per-pid
tuning, MISC param, VG_GET_INFO/VG_FD_MAKE, frame-rate up-conversion
(dummy jobs; keep `repeat_dummy` 0), group-job time diagnostics, the
`/proc/videograph/vcap0/*` debug files except `dbglevel`, PCIe-EP code,
SSF run mode, the kdrv exports (keep as static functions behind the ioctl,
export later).

### 8.2 Loading without em.ko

`em.ko` (and `log.ko`) are vendor 4.19 binaries that are not being
replaced yet, so `open_vcap316` must load and probe on a kernel where they
are absent, and use them when they are present:

- Do not reference `video_entity_register`, `video_entity_deregister`,
  `video_entity_notify`, `video_preprocess`, `video_postprocess`, `printm`,
  `register_panic_notifier`, `register_printout_notifier` and their
  unregister counterparts as link-time symbols. Resolve them with
  `symbol_get()` (they are `EXPORT_SYMBOL`) into a small ops table, and
  `symbol_put()` them on teardown. `printm` falls back to `printk`; missing
  notifier registration is not an error.
- Register the entity lazily: try at host init (after HOST_INIT in KDRV
  mode, after probe in normal mode) and again on every `/dev/vcap0` open
  and HOST_INIT, so loading em.ko later still works. Keep a flag; while not
  registered, putjob is unreachable (em does not know the entity) and
  notifications are dropped.
- Because em keeps a pointer to the entity and calls putjob/stop through
  it, take a reference on the em module (`symbol_get` already pins it) and
  deregister before freeing anything on unload.
- For bring-up without em, provide a debug path that queues a job item
  with a physical buffer directly into a channel/path FIFO (e.g. a debug
  `/proc` write or a test ioctl outside the 'V' range) and dumps the frame,
  so the capture engine can be verified on its own.
- `get_nvt_jiffies` comes from the open `nvt_drv_sys` and kwrap from the
  open `kwrap`; both are normal link-time dependencies.

### 8.3 5.10 porting notes

- proc files use `struct proc_ops` (`proc_create_data`, `PDE_DATA` still
  available in 5.10); `proc_symlink` is unchanged.
- `arm_copy_from_user`/domain-access sequences seen in the binary are just
  inlined `copy_from_user`.
- Platform data in 4.19 is read at `pdev + 0x60`; use
  `dev_get_platdata()`, and the DT `host-id`.
- The entity/job layouts in §3 are em.ko's ABI on this firmware, not
  kernel structures: they do not change with the kernel version as long as
  the same em build is used.

## 9. Open questions

Each item says how it could be settled. None of them blocks starting the
implementation.

1. *Settled by open_em (`include/kflow_common/em.h`): `in_buf` is 0xdc
   bytes, `out_buf` starts at 0x120 with a reserved word before `buf[0]`,
   which stays at 0x12c.* **Job layout between 0x44 and 0x123** (`in_buf`): 0xe0 bytes in this em
   build against 0xd8 in the SDK layout. Capture never reads it, and the
   offsets it does use (properties at 0x38/0x40, `out_buf.buf[0]` at
   0x12c..0x14f, `internal_flags` at 0x218 inside em) are consistent with
   `out_buf` at 0x124. Confirm from em.ko's `em_query_buffer`/putjob code
   before relying on anything else in the job (`vcap_vg_putjob`).
2. *Settled: 0x450 bytes (`include/kflow_common/em.h`).* **Size of `struct video_entity_t` in this em build.** vcap embeds it at
   +0x90 of its vg info and the next field it uses is the tasklet at
   +0x4e0, so ≤ 0x450 bytes; the SDK size is 0x250. Allocate it zeroed
   with generous room until em's `video_entity_register` is checked.
3. **VI duplication geometry** (9 engines × 8 minors with `vi_dup=1`,
   `vcap_drv_lli_init`): why 9 engines is not clear; XM runs with
   `vi_dup=0`, so this only matters for completeness.
4. **The App's actual capture configuration** (HOST_INIT `vi[]` modes,
   VI_REGISTER src/format/tdm/id_extract/latch, vport clocks, SET_NORM
   sizes, job `dst_fmt` and `cap_feature`): the call sites are known (§4)
   but the values come from XM's board tables and were not decoded. They
   are the test vectors for the first hardware bring-up; decode them from
   `App` (`XmCap_ViVo_Vi_init`, `videocap_host_init` callers) offline.
   They also decide whether each AHD channel has its own VI (1CH bypass,
   which makes the App's `vi_0.0.<vch>` and selector arithmetic line up)
   or four channels share VI 0 (4CH mux).
5. **App tolerance of failures**: whether the App aborts when an MD/TD,
   mask, palette or patgen ioctl fails, or when a diagnostic file is
   missing. Until checked, stubs must return success and the diagnostic
   files must exist.
6. **MD buffer source**: the App calls `MD_BUFFER_ASSIGN`, which suggests
   HOST_INIT sets `buf_src = 1` (library) so the driver's own MD buffers
   (§6.10) would not be allocated; verify from the HOST_INIT md word the
   App builds.
7. **Fatal-reset trigger** (`vcap_lli_host_tasklet`): the reset fires
   when a per-device counter of tasklet runs exceeds a limit computed from
   a 1000-scaled time constant; the exact condition (and which hardware
   state sets the "pending" flag) was not fully decoded. The hardware
   document should say what "no response" looks like.
8. **`fps_ratio` half-words**: the binary keeps M of N frames with M in
   the high half-word and N in the low half (§6.8), the opposite of the
   SDK comment's naming. Check what HDAL puts there before relying on it.
9. **Group jobs** (`group_id`, group pools, KEEP state, group_diag): the
   full semantics of "wait old version done" were not decoded. Whether the
   XM pipeline sends group jobs is unknown; treat them as plain jobs first.
10. **`vcap_input_dev_t.ch[].csi_ch_src`** (offset 0x48 of the channel
    record): inferred from `vcap_input_device_register` copying it only
    for CSI and from the CSI_VC channel pid; NT98331 has no CSI input on
    this board, so it can stay 0.
11. **Unnamed channel formats 4 and 6** (internal codes): never produced
    by the ioctl path; their meaning (probably BT601 variants carried
    over) is unknown.
12. **Diagnostic writes to absent devices**: the App also writes
    `diagnostic/clear` of `vcap0.1` (and `vcap0.2`/`vcap0.3` in some
    configurations), which do not exist on a one-device chip; presumably
    the failed `fopen` is ignored. Do not create fake devices for them.
13. **`frame_filter` default 0x80**: frames with DMA overflow are reported
    as good by default, other errors fail the frame. Confirm the bit order
    against the hardware status bits in the register document.
