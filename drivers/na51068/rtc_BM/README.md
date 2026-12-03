# rtc_BM -> open_rtc_BM.ko

The external RTC of the NA51068 boards: a BM8563 (PCF8563 compatible,
7-bit 0x51) or an RSM4337 (DS1337 compatible, 0x68), on FTIIC010 bus 0 on
NT98321 boards (AHB80N04R-MH, AHB88N04R-LM) and bus 1 on NT98323 boards
(AHB80N16T-LM-V2, NBD80N32RA-KL; Xiongmai ships an `rtc_BM_323` build there,
under the same file name). Loaded without parameters:

    insmod open_rtc_BM.ko

The SoC's own RTC is the kernel's `rtc-na51068` (`/dev/rtc0`); this module is
the misc device `/dev/rtc_BM8563`, which Sofia uses. Chip register layouts and
the time coding are NA51103's `XmRtc` code (`../../na51103/XmRtc/xm_rtc_regs.c`).
The bus comes from the board tree's chip (`include/xm/xm68_plan.h`).

## Load

BM8563 first (`g_Addr` 0xd0 puts RSM4337 first): its two control registers
are written 0 and read back, twice; then RSM4337: control register 0x0e
written 0 and read back. Neither: the module does not load (-ENODEV), as the
vendor's did.

## ioctls on /dev/rtc_BM8563

| Number | | Argument |
|---|---|---|
| 0x80247009 `RTC_RD_TIME` | read the time | the first 28 bytes of `struct rtc_time` (sec..wday), as the vendor copies |
| 0x4024700a `RTC_SET_TIME` | set it, `CAP_SYS_TIME` | same |
| 7 | write one register of any chip on the bus, `CAP_SYS_RAWIO` | `{u8 dev_addr; u32 reg @4; u8 data @8}` (12 bytes), 8-bit address |
| 8 | read it, copied back | same |

Others: -ENOTTY. `RTC_RD_TIME` fails with -EINVAL while the chip flags its
time as unreliable (BM8563 VL, RSM4337 OSF) or holds no valid date.

## Time coding

The vendor stored `tm_year` and `tm_mon` as they are (2026 as 0xC6, March as
2) and read them back the same way. This driver writes the standard coding
(year % 100, month 1..12, weekday) and reads both.

## Differences from the vendor module

- Unreliable time is an error until the time is set; the vendor printed a
  message, cleared the flag and returned the registers.
- One burst per read or write (vendor: one transfer per register).
- The RSM4337 oscillator-stop flag is cleared when the time is set, not at load.
- One module for both buses.

Tests: `tests/rtc_bm_test.c` (structures, chip checks, both codings);
NA51103's `tests/xm_rtc_test.c` covers the shared coding.
