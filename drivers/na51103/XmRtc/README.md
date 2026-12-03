# XmRtc -> open_XmRtc.ko

External I2C real-time clock: a BM8563 (PCF8563 compatible, 7-bit 0x51) or
an RSM4337 (DS1337 compatible, 0x68) on one of the SoC's I2C buses. Register
maps, detection and the vendor's date coding are in
[../docs/board-peripherals.md](../docs/board-peripherals.md#external-rtc-xmrtc).

    insmod open_XmRtc.ko g_I2C=2

## Device nodes

- `CONFIG_RTC_CLASS=y`: an rtc-class device (`/dev/rtcN`), named `xm_rtc`
  under the I2C client (`xm-bm8563` or `xm-rsm4337`), range 2000..2099.
  This is what the vendor module registers.
- `CONFIG_RTC_CLASS` off (the NA51103 5.10 kernel): misc `/dev/rtc`
  (major 10, minor 135) and a dynamic-minor misc `/dev/rtc0` alias, so
  busybox `hwclock` and `XmServices_Mgr` (whose binary names both
  `/dev/rtc0` and `/dev/rtc`) find it.

## ioctls (misc nodes)

| Number | Name | Argument |
|---|---|---|
| 0x80247009 | `RTC_RD_TIME` | `struct rtc_time *` (out) |
| 0x4024700a | `RTC_SET_TIME` | `struct rtc_time *` (in), needs `CAP_SYS_TIME` |

Others return `-ENOTTY`. `RTC_RD_TIME` returns `-EINVAL` while the chip
flags its time as unreliable (BM8563 VL, RSM4337 OSF) or holds no valid
date; setting the time clears the flag.

## Module parameters

| Name | Default | Meaning |
|---|---|---|
| `g_I2C` | 0 | I2C bus number |
| `g_Addr` | 0xa2 | 8-bit address of the chip probed first: 0xa2 BM8563, 0xd0 RSM4337 (the vendor used it only as the address of its dummy client and always probed BM8563 first) |

## Exported symbols

None. The vendor module's global functions (`Rtc_Getaddr`, `Rtc_Setaddr`,
`Rtc_Setreg`, `xm_rtc_i2c_read`, `xm_rtc_i2c_write`) were not exported and
nothing uses them.

## Differences from the vendor module

- Standard BCD coding in the chip (year % 100, month 1..12, weekday set);
  the vendor's own coding (`tm_year`, `tm_mon` as is) is still read back.
- One burst per read or write instead of one transfer per register.
- The RSM4337 oscillator-stop flag is not cleared at load, and an
  unreliable time is reported as an error instead of being returned.
- The client is a real I2C device bound to this driver, at the detected
  chip's address.
