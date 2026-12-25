// SPDX-License-Identifier: GPL-2.0
/* Host tests for the NA51068 XM board plan (include/xm/xm68_plan.h). */
#include "host.h"
#include <xm/xm68_plan.h>

int main(void)
{
	struct xm68_plan p321 = xm68_plan_for(98321);
	struct xm68_plan p323 = xm68_plan_for(98323);
	struct xm68_plan unk = xm68_plan_for(0);

	/* fvideo.ko NT98321 build: bus 1, decoders 0x30/0x31, ext0_clk */
	CHECK_EQ(p321.video_bus, 1);
	CHECK_EQ(p321.video_decoders, 2);
	CHECK_EQ(p321.extclk, XM68_EXTCLK0);
	CHECK_EQ(xm68_extclk_pinmux(p321.extclk), 0x01);
	/* NT98323 build: bus 0, 0x30..0x33, ext0_clk + ext1_clk, pinmux |= 0x11 */
	CHECK_EQ(p323.video_bus, 0);
	CHECK_EQ(p323.video_decoders, 4);
	CHECK_EQ(p323.extclk, XM68_EXTCLK0 | XM68_EXTCLK1);
	CHECK_EQ(xm68_extclk_pinmux(p323.extclk), 0x11);
	/* rtc_BM.ko (bus 0) and its rtc_BM_323 build (bus 1) */
	CHECK_EQ(p321.rtc_bus, 0);
	CHECK_EQ(p323.rtc_bus, 1);
	/* an unknown chip gets the NT98321 set-up */
	CHECK_EQ(unk.video_bus, p321.video_bus);
	CHECK_EQ(unk.rtc_bus, p321.rtc_bus);
	CHECK_EQ(XM68_VIDEO_RESET_GPIO, 3 * 32 + 10);
	TEST_DONE();
}
