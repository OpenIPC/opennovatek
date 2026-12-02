# open_nvt_drv_sys (vendor `nvt_drv_sys.ko`)

Driver for the SoC timer block (`timer@f0100000`, `"nvt,nvt_timer"`) and
the time bases on its timer 0: the microsecond system counter (`hwclock_*`)
and `nvt_jiffies`. Registers and sequences:
[docs/hdal-core.md](../docs/hdal-core.md). API:
[`include/nvt_drv_sys.h`](../include/nvt_drv_sys.h) (also reachable as
`<comm/hwclock.h>`; the `get_nvt_jiffies*` prototypes are those of the
kernel's `<plat/nvt_jiffies.h>`).

Load after `open_kwrap.ko`, no parameters needed.

## Exported symbols

All 20 of the vendor module:

| Symbol | |
|---|---|
| `get_nvt_jiffies` | ms since timer 0 started, 32 bit |
| `get_nvt_jiffies_us` | µs, 32 bit |
| `get_nvt_jiffies_u64` | ms, 64 bit |
| `hwclock_get_counter` | timer 0 count (µs), wraps after 71.58 min |
| `hwclock_get_longcounter` | the same, 64 bit |
| `hwclock_diff_longcounter` | `end - start` |
| `hwclock_is_longcounter_ready` | true once the module is loaded |
| `timer_open` / `timer_open_auto_close` / `timer_close` | timers 1..15, callback `void cb(UINT32 id)` |
| `timer_cfg` / `timer_pause_play` / `timer_reload` | |
| `timer_wait_timeup` / `timer_check_timeup` | |
| `timer_set_config` / `timer_get_config` | divider 1 clock (`TIMER_CONFIG_ID_DIV1_CLK`) |
| `timer_get_sys_timer_id` | 0 |
| `timer_get_current_count` / `timer_get_target_count` | |

Of these the HDAL modules import `get_nvt_jiffies` (38 modules),
`get_nvt_jiffies_us`, `get_nvt_jiffies_u64` and `hwclock_get_longcounter`;
the timer API is exported for completeness.

## Behaviour

- Callbacks run in the threaded IRQ handler (the vendor ran them in a
  `timer_ist` kthread fed by a VOS flag), with the timer id as argument.
  `timer_wait_timeup` sleeps (uninterruptible, `TASK_IDLE`) when the timer
  has its interrupt enabled, and busy-polls the status bit otherwise, like
  the vendor's.
- `timer_open_auto_close`: the timer closes after its first expiry, after
  its callback has run. (The vendor closed it in the hard IRQ handler,
  before looking up the callback, so its callback never ran.)
- `hwclock_get_longcounter` extends timer 0 in software and is refreshed
  every 10 minutes; the vendor used a spare timer with a 1000 s period.
  `hwclock_diff_longcounter` subtracts: the vendor computed
  `(end_hi - start_hi) * 10^6 + (end_lo - start_lo)`, a seconds/µs split
  that its own long counter never produced.
- The time functions work before the platform device probes, or without
  one, by reading timer 0 through the kernel's `nvt_get_time()`.
- Timer 0 is left alone if the boot loader runs it; otherwise it is started
  free running at 1 MHz.
- Errors: `E_PAR` for an id outside 1..15 or interval 0, `E_SYS` for a
  timer that is not open, no free timer, or a reload still pending.

## /proc

| File | |
|---|---|
| `/proc/nvt_jiffies/nvt_jiffies_cmd` | read: `nvt jiffies: 0x…, HZ = 1000`, reference count; write `t`: compares nvt_jiffies with the kernel clock over 0.5 s and 5 s (log) |
| `/proc/nvt_jiffies/help` | usage |

## Module parameters

| Name | Default | |
|---|---|---|
| `timer_debug_level` | 2 | 0 silent, 1 errors |

## Not implemented

- `/dev/nvt_timer_module0` (class `nvt_timer_module`) and
  `/proc/nvt_timer_module/{cmd,help}`: the vendor's open/ioctl/read
  handlers do nothing and its `cmd` only knows the template commands
  `w auto` / `w write_pattern`; nothing uses them.
- The `/ep_info` (PCIe endpoint) clock switch: the clock was looked up but
  never enabled by the vendor driver either.
- `/proc/nvt_drv_sys/dram_info` is not part of this module: it belongs to
  the vendor `ddr_arb.ko`, see [../ddr_arb](../ddr_arb/README.md).
