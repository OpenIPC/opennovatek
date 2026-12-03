// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_rtc_BM's interface (rtc_BM/rtc_bm_cmd.h). */
#include "host.h"
#include <stddef.h>
#include "../../na51103/XmRtc/xm_rtc_regs.c"
#include "../rtc_BM/rtc_bm_cmd.h"

int main(void)
{
	/* BM8563 registers 2..8 as the vendor module writes 2026-03-05 (tm_year 126, tm_mon 2) */
	const u8 vendor[XM_RTC_NREGS] = { 0x30, 0x15, 0x08, 0x05, 0x04, 0x02, 0xc6 };
	struct rtc_bm_time t, back;
	struct xm_rtc_tm tm;
	u8 regs[XM_RTC_NREGS];

	CHECK_EQ(sizeof(struct rtc_bm_time), 28);
	CHECK_EQ(sizeof(struct rtc_bm_raw), 12);
	CHECK_EQ(offsetof(struct rtc_bm_raw, reg), 4);
	CHECK_EQ(offsetof(struct rtc_bm_raw, data), 8);

	CHECK(!rtc_bm_bm8563_stuck(0, 0));
	CHECK(!rtc_bm_bm8563_stuck(0x08, 0));
	CHECK(rtc_bm_bm8563_stuck(0xff, 0xff));	/* absent chip */
	CHECK(!rtc_bm_rsm4337_stuck(0x00));
	CHECK(rtc_bm_rsm4337_stuck(0xff));

	CHECK_EQ(xm_rtc_decode(XM_RTC_BM8563, vendor, &tm), 0);
	rtc_bm_from_tm(&tm, &t);
	CHECK_EQ(t.tm_year, 126);
	CHECK_EQ(t.tm_mon, 2);
	CHECK_EQ(t.tm_mday, 5);
	CHECK_EQ(t.tm_hour, 8);
	CHECK_EQ(t.tm_sec, 30);

	/* written back in the standard coding, read back the same */
	rtc_bm_to_tm(&t, &tm);
	CHECK_EQ(xm_rtc_encode(XM_RTC_RSM4337, &tm, regs), 0);
	CHECK_EQ(regs[6], 0x26);
	CHECK_EQ(regs[5], 0x03);
	CHECK_EQ(xm_rtc_decode(XM_RTC_RSM4337, regs, &tm), 0);
	rtc_bm_from_tm(&tm, &back);
	CHECK_EQ(back.tm_year, 126);
	CHECK_EQ(back.tm_mon, 2);
	CHECK_EQ(back.tm_wday, t.tm_wday);
	TEST_DONE();
}
