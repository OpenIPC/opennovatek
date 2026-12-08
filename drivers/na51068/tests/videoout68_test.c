// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the NA51068 display ABI: every command number of the
 * shared <videoout/lcd300.h> / lcd200.h that NA51068's vendor modules
 * handle, against the numbers their handlers compare with
 * (flcd300-pip.ko 2.1.24: pip_ioctl and lcd300_hdal_ioctl;
 * flcd200-pip.ko 2.0.34: lcd200_hdal_ioctl), and the structure sizes
 * those numbers carry.
 */
#define CHIP_NA51068 1
#include "host.h"
#include <errno.h>
#include <sys/ioctl.h>
#include <videoout/lcd300.h>
#include <videoout/lcd200.h>
#include "../../na51103/flcd300-common/lcd310_logic.h"
#include <nvt_abi.h>

/*
 * enum lcd300_otype is the vendor's numbering, which differs between the chips:
 * NA51068's flcd300-pip 2.1.24 turns otype n into lcd_codec output vendor_out[n]
 * (no VGA 720x480 at 2, unlike NA51103's). Each type LCD310 drives comes out on
 * that output, except the VGA ones open_nvt_tve100 has no codec for.
 */
static void test_otype_numbers(void)
{
	static const signed char vendor_out[] = {
		0, 1, 7, 8, 18, 13, 16, 11, 42, 43, 46, 53, 50, 57, 51, 56, 54, 52, 9, 17,
		10, 40, 49, 41, 45, 92, 93, 81, 94, 83, 82, 97, 95, 96,
	};
	enum l3_out out;
	int o, hd, vg, n = 0;

	CHECK_EQ(LCD300_OTYPE_MAX, sizeof(vendor_out));
	CHECK_EQ(LCD300_OTYPE_HDMI_1280x1024x60, 12);
	CHECK_EQ(LCD300_OTYPE_HDMI_1920x1080x60, 14);
	for (o = 0; o < LCD300_OTYPE_MAX; o++) {
		const struct l3_timing *t = l3_otype_timing(o, &out);

		if (!t || out == L3_OUT_BT1120)
			continue;
		l3_codec_ids(t, &hd, &vg);
		if (o == LCD300_OTYPE_VGA_1440x900x60 || o == LCD300_OTYPE_VGA_1680x1050x60 ||
		    o == LCD300_OTYPE_VGA_1920x1200x60)
			CHECK_EQ(vg, -1);
		else
			CHECK_EQ(out == L3_OUT_VGA ? vg : hd, vendor_out[o]);
		n++;
	}
	CHECK_EQ(n, 29);
}

int main(void)
{
	test_otype_numbers();

	/* /dev/fbN of LCD310 */
	CHECK_EQ(LCD300_IOC_GET_EDID, 0x80546701);
	CHECK_EQ(LCD300_IOC_SET_EDID, 0x40046702);
	CHECK_EQ(LCD300_IOC_GET_FBPADDR, 0x80046703);
	CHECK_EQ(LCD300_IOC_GET_INDIM_OTYPE, 0x80086704);
	CHECK_EQ(LCD300_IOC_SET_INDIM_OTYPE, 0x40086705);
	CHECK_EQ(LCD300_IOC_SET_IOCURSOR, 0x40046707);		/* in Sofia */
	CHECK_EQ(LCD300_IOC_RLE_FORCE_REFRESH, 0x40046708);
	CHECK_EQ(LCD300_IOC_RLE_SET_INTVAL, 0x40046709);
	CHECK_EQ(LCD300_IOC_RLE_GET_INTVAL, 0x8004670a);
	CHECK_EQ(LCD300_IOC_SET_COLOR_KEY, 0x4014670c);
	CHECK_EQ(LCD300_IOC_GET_INFMT, 0x8004670e);
	CHECK_EQ(LCD300_IOC_SET_INFMT, 0x4004670f);
	CHECK_EQ(LCD300_IOC_GET_ALPHA_ARGB1555, 0x80086710);
	CHECK_EQ(LCD300_IOC_SET_ALPHA_ARGB1555, 0x80086711);
	CHECK_EQ(LCD300_IOC_GET_PLANE_STATE, 0x800c6714);
	CHECK_EQ(LCD300_IOC_SET_PLANE_STATE, 0x400c6715);
	CHECK_EQ(LCD300_IOC_SET_WRITEBACK16, 0x40106716);	/* NA51068: 16 bytes */
	CHECK_EQ(LCD300_IOC_GET_LAYER_MAPPING, 0x800c6718);
	CHECK_EQ(LCD300_IOC_SET_LAYER_MAPPING, 0x400c6719);
	CHECK_EQ(LCD300_IOC_GET_BLENDING, 0x800c671c);
	CHECK_EQ(LCD300_IOC_SET_BLENDING, 0x400c671d);
	CHECK_EQ(LCD300_IOC_SET_PALETTE, 0x4008671e);
	CHECK_EQ(LCD300_IOC_GET_INFO, 0x8014671f);
	CHECK_EQ(LCD300_IOC_SET_DISPDEV, 0x40046720);
	CHECK_EQ(LCD300_IOC_GET_CHSCALE, 0xc01c6726);
	CHECK_EQ(LCD300_IOC_SET_CHSCALE, 0x401c6727);
	CHECK_EQ(LCD300_IOC_GET_IQ, 0x80546728);
	CHECK_EQ(LCD300_IOC_SET_IQ, 0x40546729);
	CHECK_EQ(LCD300_IOC_GET_FHD_WB, NVT_ABI(0x8020672a, 0x8028672a));
	CHECK_EQ(LCD300_IOC_SET_FHD_WB, NVT_ABI(0x4020672b, 0x4028672b));		/* in Sofia */
	CHECK_EQ(LCD300_IOC_GET_HUESAT, 0x801c672c);
	CHECK_EQ(LCD300_IOC_SET_HUESAT, 0x401c672d);
	CHECK_EQ(LCD300_IOC_GET_YGAMMA, 0x80c4672e);
	CHECK_EQ(LCD300_IOC_SET_YGAMMA, 0x40c4672f);
	CHECK_EQ(LCD300_IOC_SET_VGADAC_STATE, 0x40046730);
	CHECK_EQ(LCD300_IOC_GET_DEVICE_CAPABILITY, 0x94086731);
	CHECK_EQ(LCD300_IOC_SET_WBADDR_EX, NVT_ABI(0x40406732, 0x40606732));
	CHECK_EQ(LCD300_IOC_GET_WBADDR_EX, NVT_ABI(0x80406733, 0x80606733));
	/* /dev/hdal_lcd300_0 (the second number: the NA51103 AArch64 vendor's; NA51068 is AArch32 only) */
	CHECK_EQ(LCD300_IOC_SET_MP_INIT, NVT_ABI(0x40d06723, 0x41106723));
	CHECK_EQ(LCD300_IOC_SET_MP_UNINIT, 0x40046724);
	CHECK_EQ(LCD300_IOC_GET_MP, NVT_ABI(0x80d06725, 0x81106725));
	CHECK_EQ(LCD300_IOC_GET_MP_INIT_DONE, 0x80046726);
	CHECK_EQ(sizeof(struct lcd300_mp), NVT_ABI(208, 272));
	CHECK_EQ(sizeof(struct edid_info), 0x1408);
	/* /dev/hdal_lcd200_0 */
	CHECK_EQ(LCD200_IOC_SET_MP_INIT, NVT_ABI(0x40a86823, 0x40b86823));
	CHECK_EQ(LCD200_IOC_SET_MP_UNINIT, 0x40046824);
	CHECK_EQ(LCD200_IOC_GET_MP_INIT_DONE, 0x80046825);
	CHECK_EQ(LCD200_IOC_GET_MP, 0x80046826);
	CHECK_EQ(sizeof(struct lcd200_mp), NVT_ABI(168, 184));
	TEST_DONE();
}
