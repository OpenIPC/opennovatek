// SPDX-License-Identifier: GPL-2.0
/* Host tests for XmRtc's register coding (XmRtc/xm_rtc_regs.c). */
#include "host.h"
#include "../XmRtc/xm_rtc_regs.c"

static void test_bcd(void)
{
	CHECK_EQ(xm_rtc_bcd_to_bin(0x59, 0x7f), 59);
	CHECK_EQ(xm_rtc_bcd_to_bin(0xd9, 0x7f), 59);	/* masked flag bit */
	CHECK_EQ(xm_rtc_bcd_to_bin(0x1a, 0xff), -1);
	CHECK_EQ(xm_rtc_bcd_to_bin(0xa1, 0xff), -1);
	CHECK_EQ(xm_rtc_bin_to_bcd(0), 0x00);
	CHECK_EQ(xm_rtc_bin_to_bcd(47), 0x47);
	CHECK_EQ(xm_rtc_bin_to_bcd(99), 0x99);
}

static void test_calendar(void)
{
	CHECK_EQ(xm_rtc_days_in_month(1, 100), 29);	/* 2000 */
	CHECK_EQ(xm_rtc_days_in_month(1, 200), 28);	/* 2100 */
	CHECK_EQ(xm_rtc_days_in_month(1, 124), 29);	/* 2024 */
	CHECK_EQ(xm_rtc_days_in_month(1, 125), 28);
	CHECK_EQ(xm_rtc_days_in_month(10, 125), 30);
	CHECK_EQ(xm_rtc_weekday(1, 0, 100), 6);		/* 2000-01-01 Sat */
	CHECK_EQ(xm_rtc_weekday(29, 1, 124), 4);	/* 2024-02-29 Thu */
	CHECK_EQ(xm_rtc_weekday(2, 11, 126), 3);	/* 2026-12-02 Wed */
}

static void test_roundtrip(enum xm_rtc_chip chip)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[chip];
	struct xm_rtc_tm in = { .sec = 7, .min = 34, .hour = 23, .mday = 31,
				.mon = 11, .year = 126 };
	struct xm_rtc_tm out;
	u8 regs[XM_RTC_NREGS];

	CHECK_EQ(xm_rtc_encode(chip, &in, regs), 0);
	CHECK_EQ(regs[l->sec], 0x07);
	CHECK_EQ(regs[l->min], 0x34);
	CHECK_EQ(regs[l->hour], 0x23);
	CHECK_EQ(regs[l->mday], 0x31);
	CHECK_EQ(regs[l->mon], 0x12);
	CHECK_EQ(regs[l->year], 0x26);
	CHECK_EQ(regs[l->wday], 4 + l->wday_base);	/* Thursday */

	CHECK_EQ(xm_rtc_decode(chip, regs, &out), 0);
	CHECK_EQ(out.sec, 7);
	CHECK_EQ(out.min, 34);
	CHECK_EQ(out.hour, 23);
	CHECK_EQ(out.mday, 31);
	CHECK_EQ(out.mon, 11);
	CHECK_EQ(out.year, 126);
	CHECK_EQ(out.wday, 4);
}

static void test_layouts(void)
{
	CHECK_EQ(xm_rtc_layouts[XM_RTC_BM8563].addr << 1, 0xa2);
	CHECK_EQ(xm_rtc_layouts[XM_RTC_RSM4337].addr << 1, 0xd0);
	/* BM8563 burst at 0x02: sec min hour day weekday month year */
	CHECK_EQ(xm_rtc_layouts[XM_RTC_BM8563].time_reg, 0x02);
	CHECK_EQ(xm_rtc_layouts[XM_RTC_BM8563].wday, 4);
	/* RSM4337 burst at 0x00: sec min hour weekday date month year */
	CHECK_EQ(xm_rtc_layouts[XM_RTC_RSM4337].time_reg, 0x00);
	CHECK_EQ(xm_rtc_layouts[XM_RTC_RSM4337].wday, 3);
	CHECK_EQ(xm_rtc_layouts[XM_RTC_RSM4337].mday, 4);
}

/* Registers as the vendor XmRtc.ko leaves them: tm_year and tm_mon as is. */
static void test_vendor_coding(void)
{
	/* 2024-03-15 10:20:30: tm_year 124 -> 0xC4, tm_mon 2 -> 0x02 */
	u8 bm[XM_RTC_NREGS] = { 0x30, 0x20, 0x10, 0x15, 0x00, 0x02, 0xc4 };
	u8 ds[XM_RTC_NREGS] = { 0x30, 0x20, 0x10, 0x00, 0x15, 0x02, 0xc4 };
	struct xm_rtc_tm t;

	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, bm, &t), 0);
	CHECK_EQ(t.year, 124);
	CHECK_EQ(t.mon, 2);
	CHECK_EQ(t.mday, 15);
	CHECK_EQ(t.hour, 10);
	CHECK_EQ(t.wday, 5);		/* Friday */
	CHECK_EQ(xm_rtc_decode(XM_RTC_RSM4337, ds, &t), 0);
	CHECK_EQ(t.year, 124);
	CHECK_EQ(t.mon, 2);
	CHECK_EQ(t.mday, 15);

	/* vendor December after the chip's own rollover: month 12, invalid */
	bm[5] = 0x12;
	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, bm, &t), -EINVAL);
}

static void test_invalid(void)
{
	u8 regs[XM_RTC_NREGS] = { 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x24 };
	struct xm_rtc_tm t;
	struct xm_rtc_tm bad = { .mday = 1, .mon = 0, .year = 99 };

	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, regs, &t), 0);
	regs[0] = 0x80;			/* BM8563 VL: time not reliable */
	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, regs, &t), -EINVAL);
	CHECK_EQ(xm_rtc_decode(XM_RTC_RSM4337, regs, &t), -EINVAL); /* mday 0 */
	regs[0] = 0x00;
	regs[3] = 0x30;			/* 30 February */
	regs[5] = 0x02;
	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, regs, &t), -EINVAL);
	regs[3] = 0x01;
	regs[5] = 0x13;			/* month 13 */
	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, regs, &t), -EINVAL);
	regs[5] = 0x01;
	regs[1] = 0x5a;			/* not BCD */
	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, regs, &t), -EINVAL);
	CHECK_EQ(xm_rtc_decode(XM_RTC_NCHIPS, regs, &t), -EINVAL);

	CHECK_EQ(xm_rtc_encode(XM_RTC_BM8563, &bad, regs), -EINVAL); /* 1999 */
	bad.year = 200;					/* 2100 */
	CHECK_EQ(xm_rtc_encode(XM_RTC_BM8563, &bad, regs), -EINVAL);
	bad.year = 130;
	bad.hour = 24;
	CHECK_EQ(xm_rtc_encode(XM_RTC_BM8563, &bad, regs), -EINVAL);
}

int main(void)
{
	test_bcd();
	test_calendar();
	test_layouts();
	test_roundtrip(XM_RTC_BM8563);
	test_roundtrip(XM_RTC_RSM4337);
	test_vendor_coding();
	test_invalid();
	TEST_DONE();
}
