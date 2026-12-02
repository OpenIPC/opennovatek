# open_ddr_arb (vendor `ddr_arb.ko`, priority control only)

The vendor `ddr_arb.ko` is the DDR arbiter driver (`nvt_arb@f0080000`,
`"nvt,nvt_arb"`): bandwidth monitors, a DRAM "heavy load" generator,
address-range write protection, and the arbitration priorities. It creates
`/proc/nvt_drv_sys/{dram_info,dram_heavyload,dram_protect}` and
`/dev/nvt_ddr_arb0`, and exports nothing.

`Load_NT98331` loads it last and then writes one priority command:

    echo w dy_pri 5 1 0 > /proc/nvt_drv_sys/dram_info	# "Set DDR to dynamic high"

`open_ddr_arb` implements that file: priorities, dynamic priorities and
grant counts, plus the read-out. Registers, commands and the DMA channel
table: [docs/hdal-core.md](../docs/hdal-core.md).

## /proc/nvt_drv_sys/dram_info

Write (one command per write):

| Command | |
|---|---|
| `w pri <ch> <pri>` | static priority of DMA channel 0..63, read and write |
| `w pri <ch> <pri> <rw>` | rw 0: read, 1: write |
| `w dy_pri <ch> <pri> <rw>` | dynamic priority of AXI channel 0..7 (enables it) |
| `w grant <dram> <ch> <cnt>` | grant count 0..15 of channel 0..7; dram must be 0 |

pri: 0 urgent, 1 high, 2 middle, 3 low. Invalid commands return `EINVAL`
and print the usage (the vendor did not range-check).

Read: BUSY/EFF/UTI percentages from the bandwidth monitor (0 and a note
when the monitor window is not set up), the grant counts and the dynamic
priorities of channels 0..7 in the vendor layout, and the 64 static
read/write priorities.

## Not implemented

- Probe-time setup of the vendor: monitor window (`0x330`), interrupt
  enables (`0x190`) and its interrupt handler.
- `dram_info` commands `monitor_start`, `monitor_stop`, `mon_start`,
  `mon_stop` (per-channel bandwidth monitors).
- `/proc/nvt_drv_sys/dram_heavyload` and `dram_protect`, `/dev/nvt_ddr_arb0`.
- The second DRAM arbiter: the vendor's `arb2_is_exist()` is 0 on NA51103.
