// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_nvt_drv_sys: divider, timer allocation, counter extension. */
#include "host.h"
#include "../nvt_drv_sys/timer_logic.h"

static void test_divider(void)
{
	CHECK_EQ(tmr_div1_for_hz(3000000), 0);
	CHECK_EQ(tmr_div1_for_hz(2000000), 1);	/* 1.5 MHz, not above */
	CHECK_EQ(tmr_div1_for_hz(1000000), 2);
	CHECK_EQ(tmr_div1_for_hz(999999), 3);	/* 750 kHz */
	CHECK_EQ(tmr_div1_for_hz(11719), 255);	/* 11718.75 Hz */
	CHECK_EQ(tmr_div1_for_hz(1000), 255);	/* slowest possible */
	CHECK_EQ(tmr_hz_for_div1(0), 3000000);
	CHECK_EQ(tmr_hz_for_div1(2), 1000000);
	CHECK_EQ(tmr_hz_for_div1(255), 11718);
}

static void test_pick(void)
{
	int last = 0;
	u32 used = BIT(0);

	CHECK_EQ(tmr_pick(used, &last), 1);
	used |= BIT(1);
	CHECK_EQ(tmr_pick(used, &last), 2);
	used |= BIT(2);
	used &= ~BIT(1);
	CHECK_EQ(tmr_pick(used, &last), 3);	/* round robin, not the freed 1 */
	last = 15;
	CHECK_EQ(tmr_pick(used, &last), 1);	/* wraps past 15 to 1, never 0 */
	CHECK_EQ(tmr_pick(0xffff, &last), -1);
	CHECK_EQ(last, 1);
}

static void test_counters(void)
{
	struct us_ext e = { 0, 0 };
	struct nvt_jif j = { 0, 0, 0 };

	CHECK_EQ(us_ext_update(&e, 100), 100);
	CHECK_EQ(us_ext_update(&e, 0xfffffff0u), 0xfffffff0ull);
	CHECK_EQ(us_ext_update(&e, 5), 0x100000005ull);
	CHECK_EQ(us_ext_update(&e, 5), 0x100000005ull);

	nvt_jif_update(&j, 1500);
	CHECK_EQ(j.us, 1500);
	j.last = 0xffffff00u;
	nvt_jif_update(&j, 0x100);
	CHECK_EQ(j.us, 1500 + 0x200);
	CHECK_EQ(j.calls, 2);
}

int main(void)
{
	test_divider();
	test_pick();
	test_counters();
	TEST_DONE();
}
