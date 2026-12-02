/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Register layouts of the two I2C RTC chips found on Xiongmai NA51103
 * boards, and the conversion between their BCD time registers and a
 * broken-down time. No kernel dependencies: the host tests build this too.
 */
#ifndef XM_RTC_REGS_H
#define XM_RTC_REGS_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

enum xm_rtc_chip {
	XM_RTC_BM8563,		/* PCF8563 compatible, 8-bit address 0xA2 */
	XM_RTC_RSM4337,		/* DS1337 compatible, 8-bit address 0xD0 */
	XM_RTC_NCHIPS
};

/* The seven time registers are read and written in one burst. */
#define XM_RTC_NREGS	7

struct xm_rtc_layout {
	const char *name;
	u8 addr;		/* 7-bit I2C address */
	u8 time_reg;		/* first register of the burst */
	/* position of each field inside the burst */
	u8 sec, min, hour, mday, wday, mon, year;
	u8 wday_base;		/* value the chip uses for Sunday */
	u8 ctrl_reg;		/* register written to 0 at probe */
	u8 status_reg;		/* oscillator-stop flag register, 0xff: none */
	u8 stop_flag;		/* bit in status_reg (or seconds for BM8563) */
};

/* Broken-down time, same meaning as struct rtc_time's first seven fields. */
struct xm_rtc_tm {
	int sec, min, hour;
	int mday;		/* 1..31 */
	int mon;		/* 0..11 */
	int year;		/* years since 1900 */
	int wday;		/* 0..6, Sunday = 0 */
};

extern const struct xm_rtc_layout xm_rtc_layouts[XM_RTC_NCHIPS];

int xm_rtc_bcd_to_bin(u8 v, u8 mask);
u8 xm_rtc_bin_to_bcd(int v);
int xm_rtc_days_in_month(int mon, int year);
int xm_rtc_weekday(int mday, int mon, int year);
int xm_rtc_valid(const struct xm_rtc_tm *tm);
int xm_rtc_decode(enum xm_rtc_chip chip, const u8 regs[XM_RTC_NREGS],
		  struct xm_rtc_tm *tm);
int xm_rtc_encode(enum xm_rtc_chip chip, const struct xm_rtc_tm *tm,
		  u8 regs[XM_RTC_NREGS]);

#endif
