// SPDX-License-Identifier: GPL-2.0
/*
 * BCD time register coding for the BM8563 and RSM4337 RTCs.
 *
 * Two encodings can be found in the chip:
 *
 * - the standard one, which this driver writes: year register = year % 100
 *   in BCD (2000..2099), month register = month 1..12 in BCD, weekday set;
 * - the one the vendor XmRtc.ko writes: year register = tm_year (years
 *   since 1900) split into tens and units, so 2024 (124) becomes 0xC4, and
 *   month register = tm_mon (0..11) in BCD, weekday left alone.
 *
 * A standard year register never has a tens digit above 9, while the vendor
 * one always has for 2000..2059 (tm_year 100..159), so the two are told
 * apart by the year's high nibble and both are read back correctly.
 */
#ifdef HOST_TEST
#include <errno.h>
#else
#include <linux/errno.h>
#endif

#include "xm_rtc_regs.h"

const struct xm_rtc_layout xm_rtc_layouts[XM_RTC_NCHIPS] = {
	[XM_RTC_BM8563] = {
		.name = "BM8563", .addr = 0x51, .time_reg = 0x02,
		.sec = 0, .min = 1, .hour = 2, .mday = 3, .wday = 4,
		.mon = 5, .year = 6, .wday_base = 0,
		.ctrl_reg = 0x00, .status_reg = 0xff, .stop_flag = 0x80,
	},
	[XM_RTC_RSM4337] = {
		.name = "RSM4337", .addr = 0x68, .time_reg = 0x00,
		.sec = 0, .min = 1, .hour = 2, .wday = 3, .mday = 4,
		.mon = 5, .year = 6, .wday_base = 1,
		.ctrl_reg = 0x0e, .status_reg = 0x0f, .stop_flag = 0x80,
	},
};

/* Decimal value of a masked BCD byte, or -1 if a digit is above 9. */
int xm_rtc_bcd_to_bin(u8 v, u8 mask)
{
	v &= mask;
	if ((v & 0x0f) > 9 || (v >> 4) > 9)
		return -1;
	return (v >> 4) * 10 + (v & 0x0f);
}

u8 xm_rtc_bin_to_bcd(int v)
{
	return (u8)(((v / 10) << 4) | (v % 10));
}

static int is_leap(int year)
{
	year += 1900;
	return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int xm_rtc_days_in_month(int mon, int year)
{
	static const u8 days[12] = {
		31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
	};

	if (mon == 1 && is_leap(year))
		return 29;
	return days[mon];
}

/* Day of the week, 0 = Sunday (Sakamoto's method). */
int xm_rtc_weekday(int mday, int mon, int year)
{
	static const u8 t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
	int y = year + 1900;

	if (mon < 2)
		y--;
	return (y + y / 4 - y / 100 + y / 400 + t[mon] + mday) % 7;
}

int xm_rtc_valid(const struct xm_rtc_tm *tm)
{
	if (tm->sec < 0 || tm->sec > 59 || tm->min < 0 || tm->min > 59 ||
	    tm->hour < 0 || tm->hour > 23 || tm->mon < 0 || tm->mon > 11 ||
	    tm->year < 70)
		return -EINVAL;
	if (tm->mday < 1 || tm->mday > xm_rtc_days_in_month(tm->mon, tm->year))
		return -EINVAL;
	return 0;
}

int xm_rtc_decode(enum xm_rtc_chip chip, const u8 regs[XM_RTC_NREGS],
		  struct xm_rtc_tm *tm)
{
	const struct xm_rtc_layout *l;
	u8 yr;
	int mon;

	if ((unsigned int)chip >= XM_RTC_NCHIPS)
		return -EINVAL;
	l = &xm_rtc_layouts[chip];

	/* BM8563 keeps its "voltage low, time not reliable" bit in seconds */
	if (chip == XM_RTC_BM8563 && (regs[l->sec] & l->stop_flag))
		return -EINVAL;

	tm->sec  = xm_rtc_bcd_to_bin(regs[l->sec], 0x7f);
	tm->min  = xm_rtc_bcd_to_bin(regs[l->min], 0x7f);
	tm->hour = xm_rtc_bcd_to_bin(regs[l->hour], 0x3f);
	tm->mday = xm_rtc_bcd_to_bin(regs[l->mday], 0x3f);
	mon      = xm_rtc_bcd_to_bin(regs[l->mon], 0x1f);
	yr = regs[l->year];
	if (mon < 0 || (yr & 0x0f) > 9)
		return -EINVAL;

	if ((yr >> 4) > 9) {
		/* vendor coding: tm_year and tm_mon written as is */
		tm->year = (yr >> 4) * 10 + (yr & 0x0f);
		tm->mon = mon;
	} else {
		tm->year = 100 + (yr >> 4) * 10 + (yr & 0x0f);
		tm->mon = mon - 1;
	}

	if (xm_rtc_valid(tm))
		return -EINVAL;
	tm->wday = xm_rtc_weekday(tm->mday, tm->mon, tm->year);
	return 0;
}

int xm_rtc_encode(enum xm_rtc_chip chip, const struct xm_rtc_tm *tm,
		  u8 regs[XM_RTC_NREGS])
{
	const struct xm_rtc_layout *l;

	if ((unsigned int)chip >= XM_RTC_NCHIPS)
		return -EINVAL;
	if (xm_rtc_valid(tm) || tm->year < 100 || tm->year > 199)
		return -EINVAL;
	l = &xm_rtc_layouts[chip];

	regs[l->sec]  = xm_rtc_bin_to_bcd(tm->sec);	/* clears BM8563 VL */
	regs[l->min]  = xm_rtc_bin_to_bcd(tm->min);
	regs[l->hour] = xm_rtc_bin_to_bcd(tm->hour);	/* 24-hour mode */
	regs[l->mday] = xm_rtc_bin_to_bcd(tm->mday);
	regs[l->wday] = (u8)(xm_rtc_weekday(tm->mday, tm->mon, tm->year) +
			     l->wday_base);
	regs[l->mon]  = xm_rtc_bin_to_bcd(tm->mon + 1);	/* century bit 0 */
	regs[l->year] = xm_rtc_bin_to_bcd(tm->year - 100);
	return 0;
}
