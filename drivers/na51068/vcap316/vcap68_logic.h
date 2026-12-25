/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_vcap316_common on NA51068: the chip's own tables, also built on
 * the host (tests/vcap316_68_test.c): the TOP pinmux words a VI needs and
 * the byte a VI has in the input mux register 0x647C. docs/vcap316-68.md.
 */
#ifndef _VCAP68_LOGIC_H_
#define _VCAP68_LOGIC_H_

#ifndef HOST_TEST
#include <linux/bitops.h>
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kflow_videocapture/vcap316.h>

#define VI_INMUX_DLY	0x6478	/* clock delay: a nibble a VI */
#define VI_INMUX	0x647c	/* a byte a VI */
#define INMUX_CLK_INV	(1u << 0)
#define INMUX_SWAP0	(1u << 3)
#define INMUX_SWAP1	(1u << 4)
#define INMUX_DLY_ON	(1u << 7)
/*
 * port 1's sources, as the vendor's vcap_plat_vi_init sets them for the
 * VI's mode (vcap_plat_set_vi_clk_src ids 2 / 3, _data_src ids 5 / 7):
 * BT.656 from one pad: clock 1 (its own: bits 1, 6), data 2 (that pad's
 * byte on it: bit 5); BT.656 duplicated to port 1 (1CH_2P_DUP): port 0's
 * clock and data (0); BT.1120: port 0's clock, data 1 (the pair's high
 * byte: bits 2, 5)
 */
#define INMUX_P1_CLK	(1u << 1 | 1u << 6)
#define INMUX_P1_DAT2	(1u << 5)
#define INMUX_P1_HI8	(1u << 2 | 1u << 5)

struct vi_mux {
	u32 vcap_clr, vcap_set, int_clr, int_set;
};

/*
 * The TOP words a VI needs: vi 0..3, BT.1120 or BT.656, source
 * (VCAP_IOC_VI_SRC_*), clock pin (the VI's vport 0 clk_pin). Returns -1
 * for a combination the chip has no pads for.
 */
static inline int vcap68_vi_mux(int vi, bool bt1120, u32 src, u32 pin, struct vi_mux *m)
{
	/* BT.1120 pairs: pads and clock pin by pin for VI 2/3 (X_CAP2+3) */
	static const u32 pair23_vcap[5] = { 0x100000, 0x200000, 0x400000, 0x800000, 0x1000000 };
	static const u32 pair23_int2[5] = { 0x40000, 0x80000, 0x40000, 0x80000, 0x80000 };
	static const u32 pair23_int3[5] = { 0x4000000, 0x8000000, 0x4000000, 0x8000000, 0x8000000 };
	u32 p4 = pin <= 4 ? pin : 0;

	memset(m, 0, sizeof(*m));
	switch (vi) {
	case 0:
		if (!bt1120 && src == VCAP_IOC_VI_SRC_XCAP0) {
			*m = (struct vi_mux){ 0x70007, pin == 1 ? 2 : 1, 0xf, 0x1 };
			return 0;
		}
		if (bt1120 && src == VCAP_IOC_VI_SRC_XCAP0_1) {
			*m = (struct vi_mux){ 0x70037, pin == 1 ? 0x20000 : pin == 2 ? 0x40000 : 0x10000,
					      0xf, pin == 1 ? 4 : 2 };
			return 0;
		}
		return -1;
	case 1:
		if (!bt1120 && src == VCAP_IOC_VI_SRC_XCAP0 + 1) {
			*m = (struct vi_mux){ 0x70030, 0x10, 0xf00, 0x100 };
			return 0;
		}
		if (bt1120 && src == VCAP_IOC_VI_SRC_XCAP0_1) {
			*m = (struct vi_mux){ 0x70037, pin == 1 ? 0x20000 : pin == 2 ? 0x40000 : 0x10000,
					      0xf00, pin == 1 ? 0x400 : 0x200 };
			return 0;
		}
		return -1;
	case 2:
		if (!bt1120 && src == VCAP_IOC_VI_SRC_XCAP0 + 2) {
			*m = (struct vi_mux){ 0x1f00700, pin == 1 ? 0x200 : 0x100, 0x1f0000, 0x10000 };
			return 0;
		}
		if (!bt1120 && src == VCAP_IOC_VI_SRC_XCAP0) {
			*m = (struct vi_mux){ 0x70007, pin == 1 ? 2 : 1, 0x1f0000, 0x20000 };
			return 0;
		}
		if (bt1120 && src == VCAP_IOC_VI_SRC_XCAP2_3) {
			*m = (struct vi_mux){ 0x1f0f700, pair23_vcap[p4], 0x1f0000, pair23_int2[p4] };
			return 0;
		}
		return -1;
	case 3:
		if (!bt1120 && src == VCAP_IOC_VI_SRC_XCAP0 + 1) {
			*m = (struct vi_mux){ 0x70030, 0x10, 0x1f000000, 0x2000000 };
			return 0;
		}
		if (!bt1120 && src == VCAP_IOC_VI_SRC_XCAP0 + 3) {
			*m = (struct vi_mux){ 0x1f0f000, pin == 1 ? 0x2000 : pin == 2 ? 0x4000 : 0x1000,
					      0x1f000000, 0x1000000 };
			return 0;
		}
		if (bt1120 && src == VCAP_IOC_VI_SRC_XCAP2_3) {
			*m = (struct vi_mux){ 0x1f0f700, pair23_vcap[p4], 0x1f000000, pair23_int3[p4] };
			return 0;
		}
		return -1;
	}
	return -1;
}

static inline u8 vcap68_inmux_byte(const struct vcap_input_dev_t *in)
{
	u8 p1;

	if (in->vi_fmt == VCAP_IOC_VI_FMT_BT1120)
		p1 = INMUX_P1_HI8;
	else if (in->tdm == VCAP_IOC_VI_TDM_1CH_2P_DUP)
		p1 = 0;
	else
		p1 = INMUX_P1_CLK | INMUX_P1_DAT2;
	return (in->clk_inv[0] ? INMUX_CLK_INV : 0) | (in->data_swap[0] ? INMUX_SWAP0 : 0) |
	       (in->data_swap[1] ? INMUX_SWAP1 : 0) | ((in->clk_dly[0] & 0xf) ? INMUX_DLY_ON : 0) |
	       p1;
}


#endif /* _VCAP68_LOGIC_H_ */
