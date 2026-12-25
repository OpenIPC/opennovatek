/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_rtc_BM: the /dev/rtc_BM8563 argument layouts and the chip checks,
 * host-testable (tests/rtc_bm_test.c).
 */
#ifndef RTC_BM_CMD_H
#define RTC_BM_CMD_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif
#include "../../na51103/XmRtc/xm_rtc_regs.h"

/*
 * RTC_RD_TIME / RTC_SET_TIME: the first seven ints of struct rtc_time;
 * the vendor module copies only these 28 bytes, not the whole structure.
 */
struct rtc_bm_time {
	int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday;
};
#define RTC_BM_TIME_COPY	sizeof(struct rtc_bm_time)	/* 28 */

/*
 * Plain-number commands 7 (write) and 8 (read, copied back): one register
 * of any chip on the RTC's bus, dev_addr being its 8-bit address (the
 * vendor module's EEPROM-style access, kept).
 */
struct rtc_bm_raw {
	u8 dev_addr;
	u8 reserved0[3];
	u32 reg;		/* low byte used */
	u8 data;
	u8 reserved1[3];
};
#define RTC_BM_RAW_WRITE	7
#define RTC_BM_RAW_READ		8

/* BM8563 control registers 0/1 after writing 0: STOP/TEST and flags stuck */
static inline int rtc_bm_bm8563_stuck(u8 ctrl0, u8 ctrl1)
{
	return (ctrl0 & 0xa8) && (ctrl1 & 0x1f);
}

/* RSM4337 control register after writing 0 */
static inline int rtc_bm_rsm4337_stuck(u8 ctrl)
{
	return (ctrl & 0x9f) != 0;
}

static inline void rtc_bm_from_tm(const struct xm_rtc_tm *t, struct rtc_bm_time *o)
{
	o->tm_sec = t->sec;
	o->tm_min = t->min;
	o->tm_hour = t->hour;
	o->tm_mday = t->mday;
	o->tm_mon = t->mon;
	o->tm_year = t->year;
	o->tm_wday = t->wday;
}

static inline void rtc_bm_to_tm(const struct rtc_bm_time *i, struct xm_rtc_tm *t)
{
	t->sec = i->tm_sec;
	t->min = i->tm_min;
	t->hour = i->tm_hour;
	t->mday = i->tm_mday;
	t->mon = i->tm_mon;
	t->year = i->tm_year;
	t->wday = i->tm_wday;
}

#endif
