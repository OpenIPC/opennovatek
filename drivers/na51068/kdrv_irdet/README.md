# open_kdrv_irdet (vendor `hdal/comm/irdet/kdrv_irdet.ko`)

NA51068's IR remote receiver. Every NT9832x board's `vg_boot.sh` loads it;
Xiongmai's App writes `w ch 8` to `/proc/irdet/cmd` (the receiver on input
pad 8, `X_GPIO_2`), sets a protocol through `/dev/nvt_irdet0` and waits for
frames there.

Binds `"nvt,nvt_irdet"` (`irdet@fe540000`, SPI 65, clock `fe540000.irdet`,
12 MHz). The kernel's own `drivers/media/rc/novatek_ir` binds the same
compatible but is not enabled in OpenIPC's config. Depends on nothing (the
vendor's depends on kwrap for its semaphores).

## Registers

`irdet_logic.h`: control (enable, header detect, input inverse, bi-phase,
MSB first), the thresholds in 10 µs ticks (12 MHz / 120), clock divider,
frame length and input channel, status (frame / repeat / timeout, write 1 to
clear), the 64-bit frame and the interrupt enables. The block clears its
enable bit when it latches a frame; the interrupt handler stores the frame,
wakes waiters and enables it again.

## /dev/nvt_irdet0

Magic `'M'`, every number with size 4 (`include/comm/irdet_ioctl.h`):

| Nr | Name | Argument |
|---|---|---|
| 1, 2 | `START`, `STOP` | none; no-ops |
| 3, 4 | `READ_REG`, `WRITE_REG` | `{offset, value}`, offset 0x00..0x1C |
| 5, 6 | `READ_REG_LIST`, `WRITE_REG_LIST` | `{count ≤ 10, {offset, value}[10]}` |
| 7 | `SET_ENABLE` | `u32` |
| 8 | `SET_CONFIG` | `{IRDET_CONFIG_ID, value}`; thresholds in µs |
| 9 | `SET_INTERRUPT_ENABLE` | `u32` mask, ORed in |
| 10 | `SET_PROTOCOL` | `u32` 0 NEC, 1 Sharp, 2 RCA, 3 JVC, 4 RC-5, 5 NRC17 |
| 11 | `SET_INPUT_CH` | `u32` 0..10; also sets the pinmux |
| 12 | `GET_DATA` | out `{low, high}`: the last frame |
| 13 | `GET_DATA_WAIT` | out: the next frame; `ETIME` after the wait time |
| 14 | `SET_DATA_WAIT` | `u32` ms, default 5000 |
| 15 | `GET_DATA_WAIT_BLOCK` | out: the next frame, no time limit |
| 16 | `SET_REPEAT_IS_DATA` | `u32`: repeat codes also wake the waiters |

`SET_PROTOCOL` stops the receiver, writes the preset (`irdet_presets[]`:
the vendor's thresholds, header mode, polarity, bit order and length), the
input channel (the one set before, or the one the board's `PIN_FUNC_REMOTE`
pinmux selects), enables all three interrupts and starts it.

## /proc/irdet

`help`, and `cmd`: `r reg <off>`, `w reg <off> <val>` (log the value),
`w rt <0..5>` (a protocol), `w ch <0..10>` (an input channel). Reading
`cmd` shows the control/status registers and the last frame.

## Parameters

`irdet_debug_level` (default 1 here; the vendor's is 7 but only prints in
debug builds).

## Differences

- Failed copies return `EFAULT` (the vendor returned the uncopied byte
  count); unknown commands `ENOTTY`; invalid register offsets `EINVAL`.
- The vendor's interrupt handler busy-waits 100 µs before reading the
  status; this one does not.
