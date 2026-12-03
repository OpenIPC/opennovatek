# open_ddr_arb (vendor `hdal/comm/ddr_arb/ddr_arb.ko`, NA51068)

The DDR arbiter ("MAU") driver: master priorities, dynamic priorities and
grant counts, bandwidth monitors and address-range protection. It binds the
tree's `nvt_arb@fc400000` (`"nvt,nvt_arb"`, `reg = <0xfc400000 0xa000
0xfd600000 0xa000>`, SPI 83), creates `/proc/nvt_drv_sys/{dram_info,
dram_heavyload,dram_protect}` and `/dev/nvt_ddr_arb0`, and exports the 14
symbols of the vendor module. Registers: [docs/ddr-arb.md](../docs/ddr-arb.md).
No parameters. Every board's `vg_boot.sh` loads it near the end and writes:

    echo w pri 5 0 > /proc/nvt_drv_sys/dram_info          # CPU (master 5) high
    echo w dynamic_pri 1 2 > /proc/nvt_drv_sys/dram_info  # LCD (master 1) dynamic high
    echo w dynamic_pri 7 2 > /proc/nvt_drv_sys/dram_info  # VCAP (master 7) dynamic high
    echo w grant <master> <cnt> > /proc/nvt_drv_sys/dram_info   # masters 0..7

## Why not NA51103's

NA51103's `open_ddr_arb` drives the same arbiter family, but its priorities
are 64 per-channel read/write fields at 0x540/0x550 and its commands are
`w pri <ch> <pri> [rw]`, `w dy_pri`, `w grant <dram> <ch> <cnt>`. NA51068
has per-master priorities in `MAU_LEVEL` (0x004), dynamic priority at 0x630
plus an enable bit in the clock generator, and two-number commands. Only
the grant (0x61C/0x620) and monitor-window (0x330, 0x600-0x608) registers
are common, so this is NA51068's own code (`arb_logic.h` + `ddr_arb.c`).

## /proc/nvt_drv_sys/dram_info

Write (one command per write; `r ...` is accepted and does nothing):

| Command | Effect |
|---|---|
| `w pri <m> <pri>` | `MAU_LEVEL[2m+1:2m]` = pri (0 high, 1 mid, 2 low), masters 0..7 |
| `w dynamic_pri <m> <pri>` | masters 1, 3, 7 only: `0x630[2m+1:2m]` = pri (0 off, 1 mid, 2 high) and CG `0xfe000024` bit (m1: 5, m3: 7, m7: 1) set when pri != 0, cleared when 0 |
| `w grant <m> <cnt>` | `0x61C` and `0x620` nibble m = cnt (0..15) |
| `w monitor_start <n> <ch> <rw>` | monitor n (0..3) counts DMA channel ch (0..79), rw 0 write / 1 read / 2 both |
| `w monitor_stop <n>` | stops it and prints `monitor n, channel c, total access N Bytes` |
| `w mon_start <id>` / `w mon_stop <id>` | `mau_ch_mon_start(id, 2, 0)` / prints `CPU N bytes` from `mau_ch_mon_stop(id, 0)` |

Read: the vendor's layout — utilization / efficiency / bandwidth (the
vendor's percentages of the window register), the dynamic priorities of
masters 1, 3, 7 (`X` off, `M`, `H`), the priorities (`H`/`M`/`L`) and the
grant counts of masters 0..7.

Differences: the vendor accepted any channel and value (fields are masked)
and returned success for every command; the open driver returns `EINVAL`
for an unknown command or a value out of range and prints the usage.
`cfg`/`start`/`stop` (the vendor's periodic utilization printer thread) are
not implemented: unknown command.

## /proc/nvt_drv_sys/dram_protect

`w start <set> <ch> <level> <start> <size>` (set 0..4 in range, 5 out of
range; level 0 protect write, 1 detect write, 2 protect read, 3 detect read;
start and size in hex, 256-byte aligned) → `arb_enable_wp()` for that one
channel. `w stop <set>` → `arb_disable_wp()`. A hit is logged (ratelimited)
by the interrupt handler; the vendor panicked on some of them. An empty
range or one past 4 GiB is refused (the vendor programmed `start + size - 1`
as it came out).

## /proc/nvt_drv_sys/dram_heavyload

Read: `DRAM HEAVYLOAD IS NOT START`. Writes return `EOPNOTSUPP`: the DRAM
load generator (the second register range, `0xfd600000`) is not implemented.

## /dev/nvt_ddr_arb0

| Command | Value | Argument |
|---|---|---|
| `DDR_IOC_MON_START` | 0xC0044D07 | `struct { int ch; int rw; int dram; u64 count; }` (24 bytes): `mau_ch_mon_start(ch, rw, dram)` |
| `DDR_IOC_MON_STOP` | 0xC0044D08 | same: `count` = `mau_ch_mon_stop(ch, dram)` |

Other commands: `ENOTTY` (the vendor's register read/write ioctls are not
implemented).

## Exported symbols

| Symbol | |
|---|---|
| `int arb_open(void)` | monitor window (pll3 clock / 640, doubled unless `MAU_SETTING[31:24] & 0x48 == 0x08`), clear status, enable read-timeout and monitor-update interrupts; called at probe |
| `void arb_set_priority(BOOL)` | no-op, as the vendor's |
| `void dma_set_priority(int m, int pri)` | as `w pri` |
| `void dma_channel_disable(int ch)` / `dma_channel_enable(int ch)` | `0x62C`: write and read of DMA channel ch's whole master (level-3 ids 64..79: master 0) |
| `void dma_enable_monitor(int n, DMA_MONITOR_CONFIG cfg)` | by value `{ int ch; int rw; }` → `0x334 + 4n` |
| `void dma_disable_monitor(int n)` | `0x334 + 4n` = 0 |
| `u32 dma_get_monitor_count(int n)` | words of the last window (from the interrupt; the counter register when there is no interrupt) |
| `u32 dma_get_utilization(int id)` / `dma_get_efficiency(int id)` | raw busy / data cycle counts of the last window; id 0 only |
| `int mau_ch_mon_start(int id, int rw, int dram)` | id 0 CPU, 1 CNN, 3 NUE, 4 NUE2, 6 DSP (two monitors); 0 or 1 |
| `u64 mau_ch_mon_stop(int id, int dram)` | bytes counted (4 × words) |
| `void arb_enable_wp(DDR_ARB id, DMA_WRITEPROT_SET set, DMA_WRITEPROT_ATTR *a)` | the SDK's layout (10-byte channel mask, level, start, size) |
| `void arb_disable_wp(DDR_ARB id, DMA_WRITEPROT_SET set)` | also masks every set's protection interrupts, as the vendor's |

No module of these boards imports them, and Sofia does not use the files
other than through `vg_boot.sh`.

## Not implemented

- The DRAM heavy-load generator and `dram_heavyload` commands.
- The `cfg`/`start`/`stop` utilization printer and the register ioctls.
- `mau_ch_mon_start` returns 1 when there are not enough free monitors (the
  vendor returned 0 in that case without starting one).

## Tests

`tests/ddr_arb_test.c` (host): the vg_boot.sh commands to register values,
errors, monitor/channel/protection fields. `tests/qemu-smoke.sh`: the
vg_boot.sh commands and the read-out, monitors, protection, a bad command.
qemu-bench maps its generic `nvt-ddrc` model over the arbiter window: plain
storage except that offset 0x004 behaves as another chip's controller
command register ([3:0] read 0, [10:8] read 1), so under QEMU the `pri` row
of `dram_info` does not show what was written (it does on the board, where
0x004 is MAU_LEVEL). No interrupt is raised there, so monitor totals stay 0.
