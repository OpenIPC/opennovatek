/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The hardware-independent part of open_nvt_tve100: where each DAC
 * control lives, the e-fuse trim decoding, the TV encoder's register
 * values for NTSC / PAL and the output types it serves as a codec.
 * Builds in the kernel and on the host (tests/nvt_tve100_test.c).
 */
#ifndef _TVE100_LOGIC_H_
#define _TVE100_LOGIC_H_

#include <videoout/tve100.h>

/* registers (offsets in tve@f0840000); NA51068's tve100_reg.h names */
#define TVE_FORMAT_CTRL		0x00	/* [1:0] tvf: 0 NTSC, 2 PAL */
#define TVE_INPUT_CTRL		0x04
#define TVE_OUTPUT_CTRL		0x08
#define TVE_PD_CTRL		0x0c
#define TVE_AUTO_DET_EN		0x40	/* [2:0] detection enables, bit 4/5 plug in/out status clear */
#define TVE_DAC_PD_CTRL		0x44	/* CVBS DAC: bit 0/1 power, [11:4] trim, [13:12] comparator ref */
#define TVE_DAC_VAL		0x48	/* [9:0] fixed DAC value while detecting */
#define TVE_DET_INTEN		0x4c	/* bit 0 plug in, bit 1 plug out */
#define TVE_DET_INTSTS		0x50
#define TVE_DAC_COMP_INV	0x54
#define TVE_VGA_DAC_PD		0x58	/* bit 0 analog power down */
#define TVE_VGA_R_DAC		0x5c	/* bit 0 power down, [11:4] trim */
#define TVE_VGA_G_DAC		0x60
#define TVE_VGA_B_DAC		0x64
#define TVE_DAC_TOP_CTRL	0x68	/* [1:0] VGA DAC source */
#define TVE_TEST_CTRL		0x6c	/* [1:0] test mode */
#define TVE_REG_SIZE		0x1000

struct tve_field {
	unsigned int ofs;
	unsigned int shift;
	unsigned int width;
};

/* where platform_video_dac_config()'s items live (TVE_DAC_CVBS_DET is three single bits) */
static const struct tve_field tve_dac_fields[TVE_DAC_ITEMS] = {
	[TVE_DAC_CVBS_PDA]	= { TVE_DAC_PD_CTRL, 0, 1 },
	[TVE_DAC_CVBS_PDD]	= { TVE_DAC_PD_CTRL, 1, 1 },
	[TVE_DAC_CVBS_B14]	= { TVE_DAC_PD_CTRL, 14, 1 },
	[TVE_DAC_VGA_PDA]	= { TVE_VGA_DAC_PD, 0, 1 },
	[TVE_DAC_VGA_PDD_R]	= { TVE_VGA_R_DAC, 0, 1 },
	[TVE_DAC_VGA_PDD_G]	= { TVE_VGA_G_DAC, 0, 1 },
	[TVE_DAC_VGA_PDD_B]	= { TVE_VGA_B_DAC, 0, 1 },
	[TVE_DAC_CVBS_TRIM]	= { TVE_DAC_PD_CTRL, 4, 8 },
	[TVE_DAC_VGA_TRIM_R]	= { TVE_VGA_R_DAC, 4, 8 },
	[TVE_DAC_VGA_TRIM_G]	= { TVE_VGA_G_DAC, 4, 8 },
	[TVE_DAC_VGA_TRIM_B]	= { TVE_VGA_B_DAC, 4, 8 },
	[TVE_DAC_VGA_SRC]	= { TVE_DAC_TOP_CTRL, 0, 2 },
	[TVE_DAC_CVBS_DET]	= { TVE_AUTO_DET_EN, 0, 3 },
};

static inline unsigned int tve_field_mask(const struct tve_field *f)
{
	return ((1u << f->width) - 1) << f->shift;
}

/* the register value with item's field set to value (truncated to the field) */
static inline unsigned int tve_field_set(unsigned int reg, const struct tve_field *f,
					 unsigned int value)
{
	return (reg & ~tve_field_mask(f)) | ((value << f->shift) & tve_field_mask(f));
}

static inline unsigned int tve_field_get(unsigned int reg, const struct tve_field *f)
{
	return (reg & tve_field_mask(f)) >> f->shift;
}

/*
 * E-fuse EFUSE_CVBS_VGA_TRIM_DATA (0x10a): [6:0] the CVBS DAC trim, valid
 * from 26 to 59; [13:7] the VGA trim's low seven bits, the DAC field
 * being 0x80 | them, valid from 0xa8 to 0xe3. Out of range (or no e-fuse)
 * gives the defaults, 0x20 and 0xb4.
 */
#ifndef TVE_CVBS_TRIM_DEF
#define TVE_CVBS_TRIM_DEF	0x20	/* a sharing chip may have its own */
#endif
#define TVE_VGA_TRIM_DEF	0xb4

static inline int tve_efuse_cvbs_trim(unsigned int efuse, int valid)
{
	unsigned int t = efuse & 0x7f;

	return valid && t >= 26 && t <= 59 ? (int)t : -1;
}

static inline int tve_efuse_vga_trim(unsigned int efuse, int valid)
{
	unsigned int t = ((efuse >> 7) & 0x7f) | 0x80;

	return valid && t >= 0xa8 && t <= 0xe3 ? (int)t : -1;
}

/*
 * The TV encoder for an LCD210 feeding it: res 2 (NTSC) or 3 (PAL), mode
 * the input control word (2 or 6). Fills the four control registers;
 * 0, or -1 for anything else.
 */
struct tve_tv_regs {
	unsigned int format, input, output, pd;
};

static inline int tve_tv_config(int res, int mode, struct tve_tv_regs *r)
{
	if ((res != 2 && res != 3) || (mode & ~4) != 2)
		return -1;
	r->format = res == 2 ? 0 : 2;
	r->input = mode;
	r->output = 0;
	r->pd = 0;
	return 0;
}

/*
 * The codecs (lcd_codec output types) the DACs serve, as the vendor
 * registers them: the TV encoder for NTSC and PAL, the VGA DAC for the
 * VGA modes. Ids are the SDK's output_type_t values.
 */
struct tve_codec_desc {
	unsigned int id;
	const char *name;
	int vga;
};

static const struct tve_codec_desc tve_codecs[] = {
	{ 0, "TV_NTSC", 0 },
	{ 1, "TV_PAL", 0 },
	{ 8, "VGA-1024x768_RGB", 1 },
	{ 11, "VGA-1920x1080_RGB", 1 },
	{ 13, "VGA-1280x1024_RGB", 1 },
	{ 16, "VGA-1600x1200_RGB", 1 },
	{ 18, "VGA-1280x720_RGB", 1 },
	{ 19, "VGA-2560x1440_RGB", 1 },
	{ 7, "VGA-800x600x60_RGB", 1 },
};
#define TVE_N_CODECS	(sizeof(tve_codecs) / sizeof(tve_codecs[0]))

/*
 * What a display's tunnel data asks for (struct videoout_dev_info of
 * lcd_codec.h): the source of the picture as a VGA DAC source; -1 when
 * the source is no LCD the DAC can take.
 */
static inline int tve_vga_src_of(int videoout_source)
{
	switch (videoout_source) {
	case 0:			/* VOUT_SOURCE_LCD210_0 */
		return TVE_VGA_SRC_LCD210;
	case 2:			/* VOUT_SOURCE_LCD310_0 */
		return TVE_VGA_SRC_LCD310_0;
	case 3:			/* VOUT_SOURCE_LCD310_1 */
		return TVE_VGA_SRC_LCD310_1;
	default:
		return -1;
	}
}

/*
 * CVBS plug detection, from the counts the detection interrupt keeps:
 * returns the new plug state (1 in, 0 out) given the old one.
 */
static inline int tve_plug_state(int state, unsigned int in_cnt, unsigned int out_cnt,
				 unsigned int in_th, unsigned int out_th)
{
	if (!state && in_cnt >= in_th)
		return 1;
	if (state && out_cnt >= out_th)
		return 0;
	return state;
}

#endif /* _TVE100_LOGIC_H_ */
