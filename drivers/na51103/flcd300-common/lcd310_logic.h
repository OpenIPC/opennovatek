/* SPDX-License-Identifier: GPL-2.0 */
/*
 * LCD310 register programming that does not touch the hardware: the
 * output timings, the formats, the per-plane and scaler register values,
 * the mode sequence. Built into open_flcd300-common and, on the host, into
 * tests/flcd300_test.c, which runs it against a fake register file.
 *
 * Register map: docs/videoout-lcd310-hdmi.md. The mode sequence follows
 * what the vendor's boot logo code programs (NT9832x SDK U-Boot
 * common/cmd_bootlogo.c, GPL-2.0+, as ported to OpenIPC U-Boot's
 * drivers/video/novatek/nvt_disp.c), with the per-plane layout, the
 * scaler coefficients and the format codes of the NA51103 kernel driver.
 */
#ifndef _FLCD300_LCD310_LOGIC_H_
#define _FLCD300_LCD310_LOGIC_H_

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/errno.h>
#endif
#include <videoout/lcd300.h>

/* ---- registers ---- */
#define L3_CTRL		0x000
#define  L3_UPDATE	(1u << 31)	/* latch the shadow registers at the next frame */
#define L3_BG_SIZE	0x004		/* h << 16 | w */
#define L3_BG_Y		0x008
#define L3_BG_CBCR	0x00C
#define L3_CH(n)	(0x010 + 0x28 * (n))
#define  CH_ADDR0	0x00		/* luma, or the packed picture */
#define  CH_ADDR1	0x04		/* chroma (4:2:0) */
#define  CH_SIZE	0x08		/* shown part: h << 16 | w */
#define  CH_Y_XY	0x0C		/* byte offset of the shown part */
#define  CH_CBR_XY	0x10
#define  CH_Y_OFS	0x14		/* bytes skipped at each line end */
#define  CH_CBR_OFS	0x18
#define  CH_SC_SIZE	0x1C		/* after the input scaler: h << 16 | w */
#define  CH_ALPHA	0x20		/* [31:24] alpha1 [23:16] alpha0 [15:8] global */
#define  CH_CTRL	0x24
#define   CH_EN		(1u << 31)
#define   CH_CTRL_FIXED	(4u << 20 | 1u << 18 | 0xC000u | 32u << 4)
#define L3_CH_CSC(n)	(0x0B0 + 0x28 * (n))	/* nine words + clip at +0x24 */
#define L3_CKEY(n)	(0x150 + 8 * (n))
#define L3_PRELOAD(n)	(0x170 + 8 * (n))
#define L3_MIXER	0x190		/* plane of layer 0/1/2 at [1:0] [3:2] [5:4] */
#define L3_BLEND(n)	(0x194 + 4 * (n))
#define L3_INT_STS	0x1A4
#define L3_INT_EN	0x1A8
#define L3_INT_CLR	0x1AC
#define  L3_INT_FRAME	(1u << 5)
#define L3_CBAR		0x1D0
#define L3_CH_XY(n)	(0x1E4 + 4 * (n))	/* y << 16 | x on the desktop */
#define L3_SDI_BYPASS	0x400		/* bit n: channel n's input scaler off */
#define L3_SDI_ALG0	0x404
#define L3_SDI(n)	(0x40C + 0x14 * (n))
#define  SDI_SRC	0x00
#define  SDI_DST	0x04
#define  SDI_STEP	0x08
#define  SDI_DIV	0x0C
#define  SDI_AVG	0x10
#define L3_SDI_CROP(n)	(0x45C + 8 * (n))
#define L3_SDO_BYPASS	0x500
#define L3_SDO_ALG	0x504
#define L3_SDO_SRC	0x508
#define L3_SDO_DST	0x50C
#define L3_SDO_STEP	0x510
#define L3_SDO_DIV	0x514
#define L3_SDO_AVG	0x518
#define L3_SDO1_DST	0x51C		/* the second output scaler (write-back) */
#define L3_SDO1_STEP	0x520
#define L3_SDO1_DIV	0x524
#define L3_SDO1_AVG	0x528
#define L3_SDO_CROP(n)	(0x52C + 8 * (n))	/* x | w << 16, then y | h << 16 */
#define  SDO1_BYPASS	(1u << 1)	/* L3_SDO_BYPASS: SDO1 does not scale */
#define  SDO1_CROP_EN	(1u << 5)
#define  SDO1_EN	(1u << 9)
#define L3_WB_CTRL	0x53C		/* write-back, see struct l3_wb */
#define  WB_EN		(1u << 0)
#define  WB_CBR_DMA	(1u << 2)	/* NA51103: the second DMA (4:2:0) */
#define  WB_NA51068_CH	(1u << 3)	/* NA51068: wb_ch */
#define  WB_FROM_VTC	(1u << 4)	/* the screen, not SDO1 */
#define  WB_FIFO_TH(n)	((n) << 8)	/* 1..31; both vendors write 16 */
/*
 * NA51068 at 16: one frame in ~250 (a 1080p50 desktop, 720x576 4:2:2 out,
 * the only mode measured) underruns from its fifth line to its end, the
 * line buffer full and no high-priority DDR request raised, whatever the
 * DDR load: 14 to 25 events in 120 s. At 4, 8, 24 and 31: 0 or 1 in 120 s
 * (8: 0 in 540 s), the write-back still writing every frame; 8, inside
 * that range, is used. NA51103 keeps 16.
 */
#define  WB_FIFO_TH_NA51068	8
#define L3_WB_XY	0x540		/* the picture in the buffer: y << 16 | x */
#define L3_WB_SIZE	0x544		/* the buffer: h << 16 | w */
#define L3_WB_ADDR	0x548
#define L3_WB_CADDR	0x550		/* NA51103 only, from here on */
#define L3_WB_FMT	0x558
#define L3_WB_LOFS	0x564		/* line offsets, 32-bit words */
#define L3_WB_CLOFS	0x568
/*
 * DDR requests at high priority (struct l3_ddr_req): while a plane's share
 * of the line buffer holds fewer than its low level of entries, the
 * controller asks the DDR arbiter at high priority, until it holds the
 * high level again
 */
#define L3_DDR_REQ	0x744
#define  DDR_REQ_EN	(1u << 31)
#define  DDR_REQ_ONE	(1u << 0)	/* both vendors write it with the enable */
#define L3_DDR_REQ_TH(n)	(0x748 + 8 * (n))	/* luma pair(high, low), +4 chroma */
#define L3_DDR_REQ_CNT	0x760		/* high-priority requests (read) */
#define L3_DDR_REQ_MAX	0x764		/* their maximum (read) */
#define L3_VTC_CTRL	0x800
#define  VTC_EN		(1u << 0)
#define  VTC_MODE	(1u << 19 | 1u << 16 | 1u << 7 | 1u << 1)
#define L3_VTC_H1	0x804		/* back porch << 16 | front porch */
#define L3_VTC_H2	0x808		/* sync << 16 | active */
#define L3_VTC_V1	0x80C
#define L3_VTC_V2	0x810
#define L3_VTC_CSC	0x814		/* YUV to RGB, nine words */
#define L3_VTC_CSC_EN	0x838
#define L3_TV_SIZE	0x840
#define L3_TV_ACTIVE	0x844
#define L3_TV_VBLK	0x848
#define L3_TV_HBLK	0x84C
#define L3_FRAME_RST	0x854

/*
 * hardware format codes (CH_CTRL [3:0]), as both chips' vendor
 * flcd300-drv/dev_channel_cfg() map the HDAL's LCD300_INFMT_*:
 * 0 RGB565, 1 ARGB1555, 2 RGB888, 3 ARGB8888, 4..7 1/2/4/8 bits a pixel
 * through the palette, 8 YUV422, 9 YUV420.
 */
#define L3_FMT_RGB565	0
#define L3_FMT_ARGB1555	1
#define L3_FMT_RGB888	2		/* 32 bits a pixel, top byte ignored */
#define L3_FMT_ARGB8888	3
#define L3_FMT_PAL1	4		/* palette indexes, 1 bit a pixel */
#define L3_FMT_PAL2	5
#define L3_FMT_PAL4	6
#define L3_FMT_PAL8	7
#define L3_FMT_YUV422	8		/* packed, 16 bits a pixel */
#define L3_FMT_YUV420	9		/* luma plane, then CbCr interleaved */

/*
 * The palette RAM: 256 RGB565 entries, two a word from 0xF000 (entry 2k
 * in [15:0], 2k + 1 in [31:16]), shared by the planes in palette
 * formats. The vendor's reset values for entries 0..7.
 */
#define L3_PALETTE	0xF000
#define L3_PALETTE_N	256
static const unsigned short l3_palette_default[8] = {
	0xFFFF, 0xFFE0, 0x07FF, 0x07E0, 0xF81F, 0xF800, 0x001F, 0x0000,
};

/* the palette word holding entry idx, with entry idx set to rgb565 */
static inline unsigned int l3_palette_word(unsigned int old, int idx, unsigned int rgb565)
{
	return idx & 1 ? (old & 0xFFFF) | (rgb565 & 0xFFFF) << 16 :
			 (old & 0xFFFF0000u) | (rgb565 & 0xFFFF);
}
#define L3_PALETTE_OFF(idx)	(L3_PALETTE + ((idx) >> 1) * 4)

enum l3_out { L3_OUT_NONE, L3_OUT_VGA, L3_OUT_HDMI, L3_OUT_BT1120 };

struct l3_timing {
	unsigned short w, h;
	unsigned int pclk_khz;
	unsigned short hsync, hbp, hfp;
	unsigned char vsync, vbp, vfp;
	unsigned char fps;
	unsigned char vic;		/* CEA-861 VIC, 0 for VESA timings */
	unsigned char aspect;		/* AVI picture aspect: 1 4:3, 2 16:9 */
};

struct l3_otype_info {
	enum l3_out out;
	struct l3_timing t;
};

/*
 * CEA-861 and VESA DMT/CVT timings. 2560x1440 runs the CVT reduced-blanking
 * timing (241.5 MHz at 60 Hz, half at 30).
 */
#define T(w, h, p, hs, hb, hf, vs, vb, vf, fps, vic, a) \
	{ w, h, p, hs, hb, hf, vs, vb, vf, fps, vic, a }
static const struct l3_timing l3_t_800x600   = T(800, 600, 40000, 128, 88, 40, 4, 23, 1, 60, 0, 0);
static const struct l3_timing l3_t_1024x768  = T(1024, 768, 65000, 136, 160, 24, 6, 29, 3, 60, 0, 0);
static const struct l3_timing l3_t_720p60    = T(1280, 720, 74250, 40, 220, 110, 5, 20, 5, 60, 4, 2);
static const struct l3_timing l3_t_720p50    = T(1280, 720, 74250, 40, 220, 440, 5, 20, 5, 50, 19, 2);
static const struct l3_timing l3_t_1280x1024 = T(1280, 1024, 108000, 112, 248, 48, 3, 38, 1, 60, 0, 0);
static const struct l3_timing l3_t_1600x1200 = T(1600, 1200, 162000, 192, 304, 64, 3, 46, 1, 60, 0, 0);
static const struct l3_timing l3_t_1080p60   = T(1920, 1080, 148500, 44, 148, 88, 5, 36, 4, 60, 16, 2);
static const struct l3_timing l3_t_1080p50   = T(1920, 1080, 148500, 44, 148, 528, 5, 36, 4, 50, 31, 2);
static const struct l3_timing l3_t_1080p30   = T(1920, 1080, 74250, 44, 148, 88, 5, 36, 4, 30, 34, 2);
static const struct l3_timing l3_t_1080p25   = T(1920, 1080, 74250, 44, 148, 528, 5, 36, 4, 25, 33, 2);
static const struct l3_timing l3_t_1080p24   = T(1920, 1080, 74250, 44, 148, 638, 5, 36, 4, 24, 32, 2);
static const struct l3_timing l3_t_480p      = T(720, 480, 27000, 62, 60, 16, 6, 30, 9, 60, 2, 1);
static const struct l3_timing l3_t_576p      = T(720, 576, 27000, 64, 68, 12, 5, 39, 5, 50, 17, 1);
static const struct l3_timing l3_t_1440p30   = T(2560, 1440, 120750, 32, 80, 48, 5, 33, 3, 30, 0, 0);
static const struct l3_timing l3_t_1440p60   = T(2560, 1440, 241500, 32, 80, 48, 5, 33, 3, 60, 0, 0);
static const struct l3_timing l3_t_2160p30   = T(3840, 2160, 297000, 88, 296, 176, 10, 72, 8, 30, 95, 2);
static const struct l3_timing l3_t_2160p25   = T(3840, 2160, 297000, 88, 296, 1056, 10, 72, 8, 25, 94, 2);
static const struct l3_timing l3_t_2160p60   = T(3840, 2160, 594000, 88, 296, 176, 10, 72, 8, 60, 97, 2);
static const struct l3_timing l3_t_1440x900  = T(1440, 900, 106500, 152, 232, 80, 6, 25, 3, 60, 0, 0);
static const struct l3_timing l3_t_1680x1050 = T(1680, 1050, 146250, 176, 280, 104, 6, 30, 3, 60, 0, 0);
static const struct l3_timing l3_t_1920x1200 = T(1920, 1200, 154000, 32, 80, 48, 6, 26, 3, 60, 0, 0);
#undef T

/* the timing an output type runs; NULL for the ones LCD310 cannot drive */
static inline const struct l3_timing *l3_otype_timing(int otype, enum l3_out *out)
{
	enum l3_out o = L3_OUT_HDMI;
	const struct l3_timing *t;

	switch (otype) {
#ifndef CHIP_NA51068
	case LCD300_OTYPE_VGA_720x480x60:	o = L3_OUT_VGA; t = &l3_t_480p; break;
#endif
	case LCD300_OTYPE_VGA_800x600x60:	o = L3_OUT_VGA; t = &l3_t_800x600; break;
	case LCD300_OTYPE_VGA_1024x768x60:	o = L3_OUT_VGA; t = &l3_t_1024x768; break;
	case LCD300_OTYPE_VGA_1280x720x60:	o = L3_OUT_VGA; t = &l3_t_720p60; break;
	case LCD300_OTYPE_VGA_1280x1024x60:	o = L3_OUT_VGA; t = &l3_t_1280x1024; break;
	case LCD300_OTYPE_VGA_1600x1200x60:	o = L3_OUT_VGA; t = &l3_t_1600x1200; break;
	case LCD300_OTYPE_VGA_1920x1080x60:	o = L3_OUT_VGA; t = &l3_t_1080p60; break;
	case LCD300_OTYPE_VGA_1440x900x60:	o = L3_OUT_VGA; t = &l3_t_1440x900; break;
	case LCD300_OTYPE_VGA_1680x1050x60:	o = L3_OUT_VGA; t = &l3_t_1680x1050; break;
	case LCD300_OTYPE_VGA_1920x1200x60:	o = L3_OUT_VGA; t = &l3_t_1920x1200; break;
	case LCD300_OTYPE_HDMI_720x480x60:	t = &l3_t_480p; break;
	case LCD300_OTYPE_HDMI_720x576x50:	t = &l3_t_576p; break;
	case LCD300_OTYPE_HDMI_1024x768x60:	t = &l3_t_1024x768; break;
	case LCD300_OTYPE_HDMI_1280x720x60:	t = &l3_t_720p60; break;
	case LCD300_OTYPE_HDMI_1280x720x50:	t = &l3_t_720p50; break;
	case LCD300_OTYPE_HDMI_1280x1024x60:	t = &l3_t_1280x1024; break;
	case LCD300_OTYPE_HDMI_1600x1200x60:	t = &l3_t_1600x1200; break;
	case LCD300_OTYPE_HDMI_1920x1080x60:	t = &l3_t_1080p60; break;
	case LCD300_OTYPE_HDMI_1920x1080x50:	t = &l3_t_1080p50; break;
	case LCD300_OTYPE_HDMI_1920x1080x30:	t = &l3_t_1080p30; break;
	case LCD300_OTYPE_HDMI_1920x1080x25:	t = &l3_t_1080p25; break;
	case LCD300_OTYPE_HDMI_1920x1080x24:	t = &l3_t_1080p24; break;
	case LCD300_OTYPE_HDMI_2560x1440x30:	t = &l3_t_1440p30; break;
	case LCD300_OTYPE_HDMI_2560x1440x60:	t = &l3_t_1440p60; break;
	case LCD300_OTYPE_HDMI_3840x2160x30:	t = &l3_t_2160p30; break;
	case LCD300_OTYPE_HDMI_3840x2160x25:	t = &l3_t_2160p25; break;
#ifndef CHIP_NA51068
	case LCD300_OTYPE_HDMI_3840x2160x60:	t = &l3_t_2160p60; break;
#endif
	case LCD300_OTYPE_HDMI_1440x900x60:	t = &l3_t_1440x900; break;
	case LCD300_OTYPE_HDMI_1680x1050x60:	t = &l3_t_1680x1050; break;
	case LCD300_OTYPE_HDMI_1920x1200x60:	t = &l3_t_1920x1200; break;
	case LCD300_OTYPE_HDMI_800x600x60:	t = &l3_t_800x600; break;
	case LCD300_OTYPE_1080P:		o = L3_OUT_BT1120; t = &l3_t_1080p60; break;
	default:
		/* CVBS is LCD210's; BT.656 720p, the external BT.1120 encoders and
		 * the vendor's 1024x600 panel output are not wired on these boards */
		return NULL;
	}
	if (out)
		*out = o;
	return t;
}

/*
 * The lcd_codec ids (the vendor's output_type_t numbers) of the HDMI and
 * VGA encoders for a timing: what open_nvt_hdmi20 and open_nvt_tve100
 * register. -1 where there is none (the TVE has no VGA codec past
 * 2560x1440, nor for 1440x900, 1680x1050, 1920x1200).
 */
static inline void l3_codec_ids(const struct l3_timing *t, int *hdmi, int *vga)
{
	static const struct { unsigned short w, h; unsigned char fps; signed char hdmi, vga; } ids[] = {
		{ 800, 600, 60, 97, 7 },	{ 1024, 768, 60, 46, 8 },
		{ 1280, 720, 60, 53, 18 },	{ 1280, 720, 50, 81, -1 },
		{ 1280, 1024, 60, 50, 13 },	{ 1600, 1200, 60, 57, 16 },
		{ 1920, 1080, 60, 51, 11 },	{ 1920, 1080, 50, 92, -1 },
		{ 1920, 1080, 30, 82, -1 },	{ 1920, 1080, 25, 83, -1 },
		{ 1920, 1080, 24, 94, -1 },	{ 720, 480, 60, 42, 31 },
		{ 720, 576, 50, 43, -1 },	{ 2560, 1440, 60, 52, 19 },
		{ 2560, 1440, 30, 56, -1 },	{ 3840, 2160, 30, 54, -1 },
		{ 3840, 2160, 25, 93, -1 },	{ 3840, 2160, 60, 98, -1 },
		{ 1440, 900, 60, 40, -1 },
		{ 1680, 1050, 60, 49, -1 },	{ 1920, 1200, 60, 41, -1 },
	};
	unsigned int i;

	*hdmi = *vga = -1;
	for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
		if (ids[i].w == t->w && ids[i].h == t->h && ids[i].fps == t->fps) {
			*hdmi = ids[i].hdmi;
			*vga = ids[i].vga;
			return;
		}
}

/* the desktop size of an input dimension; 0 if unknown */
static inline int l3_indim_size(int indim, unsigned int *w, unsigned int *h)
{
	static const unsigned short dims[LCD300_INDIM_MAX][2] = {
		{ 720, 480 }, { 720, 576 }, { 640, 480 }, { 1024, 768 },
		{ 1280, 1024 }, { 1280, 720 }, { 1600, 1200 }, { 2560, 720 },
		{ 1920, 1080 }, { 2560, 1440 }, { 3840, 1080 }, { 3840, 2160 },
		{ 1440, 900 }, { 1680, 1050 }, { 1920, 1200 }, { 800, 600 },
	};

	if (indim < 0 || indim >= LCD300_INDIM_MAX)
		return 0;
	*w = dims[indim][0];
	*h = dims[indim][1];
	return 1;
}

/* LCD300_INFMT_* to the hardware code and bits per pixel; -EINVAL if unsupported */
static inline int l3_infmt(int infmt, unsigned int *bpp)
{
	switch (infmt) {
	case LCD300_INFMT_YUV422:	*bpp = 16; return L3_FMT_YUV422;
	case LCD300_INFMT_YUV420:	*bpp = 12; return L3_FMT_YUV420;
	case LCD300_INFMT_ARGB8888:	*bpp = 32; return L3_FMT_ARGB8888;
	case LCD300_INFMT_RGB888:	*bpp = 32; return L3_FMT_RGB888;
	case LCD300_INFMT_RGB565:	*bpp = 16; return L3_FMT_RGB565;
	case LCD300_INFMT_ARGB1555:	*bpp = 16; return L3_FMT_ARGB1555;
	case LCD300_INFMT_RGB1BPP:	*bpp = 1; return L3_FMT_PAL1;
	case LCD300_INFMT_RGB2BPP:	*bpp = 2; return L3_FMT_PAL2;
	case LCD300_INFMT_RGB4BPP:	*bpp = 4; return L3_FMT_PAL4;
	case LCD300_INFMT_RGB8BPP:	*bpp = 8; return L3_FMT_PAL8;
	default:			return -EINVAL;	/* compressed, RLE, ARGB5551 */
	}
}

static inline unsigned int l3_pair(unsigned int hi, unsigned int lo)
{
	return (hi & 0xFFFF) << 16 | (lo & 0xFFFF);
}

/* ---- input scaler coefficients (per direction, src -> dst) ---- */

/* 4096 / ceil(src / dst), rounded; 0x1000 for no scaling or up-scaling; -1 past 1/8 */
static inline int l3_hdiv(unsigned int src, unsigned int dst)
{
	unsigned int k;

	if (!dst || src <= dst)
		return 0x1000;
	k = (src + dst - 1) / dst;
	if (k > 8)
		return -1;
	return (4096 + k / 2) / k;
}

/* horizontal averaging window mask, by the ratio (exact multiples differ) */
static inline int l3_havg(unsigned int src, unsigned int dst)
{
	/* [k][0]: src/dst between k-1 and k, [k][1]: exactly k */
	static const unsigned char msk[9][2] = {
		{ 8, 8 }, { 8, 8 }, { 0x18, 0x18 }, { 0x38, 0x1C }, { 0x3C, 0x3C },
		{ 0x7C, 0x3E }, { 0x7E, 0x7E }, { 0xFE, 0x7F }, { 0xFF, 0xFF },
	};
	unsigned int k;

	if (!dst || src <= dst)
		return 8;
	k = (src + dst - 1) / dst;
	if (k > 8)
		return -1;
	return msk[k][src == k * dst];
}

/* the vertical filter has three settings: 1/2, 1/3 and 1/4 and below */
static inline int l3_vdiv(unsigned int src, unsigned int dst)
{
	unsigned int k;

	if (!dst || src <= dst)
		return 0x1000;
	k = (src + dst - 1) / dst;
	if (k > 8)
		return -1;
	if (k == 2)
		return 0x800;
	if (k == 3)
		return src == 3 * dst ? 0x555 : 0x400;
	return 0x400;
}

static inline int l3_vavg(unsigned int src, unsigned int dst)
{
	unsigned int k;

	if (!dst || src <= dst)
		return 2;
	k = (src + dst - 1) / dst;
	if (k > 8)
		return -1;
	if (k == 2)
		return 6;
	if (k == 3)
		return src == 3 * dst ? 7 : 0xF;
	return 0xF;
}

/* ---- planes ---- */

struct l3_plane {
	int enable;
	int fmt;			/* L3_FMT_* */
	unsigned int bpp;		/* 12 for 4:2:0 */
	unsigned int pa;		/* buffer (luma) */
	unsigned int bg_w, bg_h;	/* buffer size in pixels (stride = bg_w) */
	unsigned int x, y, w, h;	/* the part of the buffer shown */
	unsigned int dst_x, dst_y;	/* where on the desktop */
	unsigned int dst_w, dst_h;	/* and how big (the input scaler) */
	unsigned int alpha0, alpha1, global_alpha;
};

/* what one channel's registers get */
struct l3_plane_regs {
	unsigned int addr0, addr1, size, y_xy, cbr_xy, y_ofs, cbr_ofs, sc_size;
	unsigned int alpha, ctrl, ch_xy;
	unsigned int sdi_src, sdi_dst, sdi_step, sdi_div, sdi_avg;
	unsigned int crop0, crop1;
	int bypass;
};

/*
 * The scalers' step (the planes' input scalers, SDO, SDO1): source over
 * destination in fixed point, 10 fraction bits on NA51068 (its vendor's
 * dev_output_scaler1(): (src << 10) / dst; with 12, an NT98321's
 * write-back held the desktop at a quarter of its size), 12 on NA51103.
 */
#ifdef CHIP_NA51068
#define L3_STEP_FRAC	10
#else
#define L3_STEP_FRAC	12
#endif

/* 0, or -EINVAL for a window the hardware cannot show */
static inline int l3_plane_regs(const struct l3_plane *p, struct l3_plane_regs *r)
{
	unsigned int dw = p->dst_w ? p->dst_w : p->w, dh = p->dst_h ? p->dst_h : p->h;
	int hd, vd, ha, va;

	memset(r, 0, sizeof(*r));
	if (!p->enable) {
		r->bypass = 1;
		return 0;
	}
	if (!p->w || !p->h || p->x + p->w > p->bg_w || p->y + p->h > p->bg_h ||
	    p->w > 4095 || p->h > 4095 || dw > 4095 || dh > 4095)
		return -EINVAL;
	hd = l3_hdiv(p->w, dw);
	vd = l3_vdiv(p->h, dh);
	ha = l3_havg(p->w, dw);
	va = l3_vavg(p->h, dh);
	if (hd < 0 || vd < 0 || ha < 0 || va < 0 || dw > 4 * p->w || dh > 4 * p->h)
		return -EINVAL;	/* past 1/8 down or 4x up */

	r->addr0 = p->pa;
	if (p->fmt == L3_FMT_YUV420) {
		r->addr1 = p->pa + p->bg_w * p->bg_h;
		r->y_xy = p->y * p->bg_w + p->x;
		r->cbr_xy = (p->y / 2) * p->bg_w + p->x;
		r->y_ofs = p->bg_w - p->w;
		r->cbr_ofs = r->y_ofs;
	} else {
		r->y_xy = (p->bpp * (p->y * p->bg_w + p->x)) / 8;
		r->y_ofs = (p->bpp * (p->bg_w - p->w)) / 8;
	}
	/* the controller fetches 128 bits at a time */
	if ((r->y_xy | r->addr0) & 0xF)
		return -EINVAL;
	r->size = l3_pair(p->h, p->w);
	r->sc_size = l3_pair(dh, dw);
	r->alpha = (p->alpha1 & 0xFF) << 24 | (p->alpha0 & 0xFF) << 16 |
		   (p->global_alpha & 0xFF) << 8;
	r->ctrl = CH_EN | CH_CTRL_FIXED | (p->fmt & 0xF);
	r->ch_xy = l3_pair(p->dst_y, p->dst_x);
	r->bypass = (p->w == dw && p->h == dh);
	r->sdi_src = l3_pair(p->h, p->w);
	r->sdi_dst = l3_pair(dh, dw);
	r->sdi_step = l3_pair((p->h << L3_STEP_FRAC) / dh, (p->w << L3_STEP_FRAC) / dw);
	r->sdi_div = l3_pair(vd, hd);
	r->sdi_avg = 0x300u << 16 | (va & 0xFF) << 8 | (ha & 0xFF);
	r->crop0 = l3_pair(p->w, 0);
	r->crop1 = l3_pair(p->h, 0);
	return 0;
}

/* ---- writing ---- */

struct l3_io {
	void *ctx;
	void (*w)(void *ctx, unsigned int off, unsigned int val);
	unsigned int (*r)(void *ctx, unsigned int off);
};

static inline void l3_w(const struct l3_io *io, unsigned int off, unsigned int val)
{
	io->w(io->ctx, off, val);
}

static inline void l3_set(const struct l3_io *io, unsigned int off, unsigned int clr,
			  unsigned int set)
{
	io->w(io->ctx, off, (io->r(io->ctx, off) & ~clr) | set);
}

/* BT.601 colour conversions, the vendor's coefficients */
static const short l3_rgb2yuv[15] = { 0, 0, 0, 256, 2048, 2048,
				      1032, 201, 526, -596, 899, -303, -754, -145, 899 };
static const short l3_yuv2rgb[15] = { -256, -2048, -2048, 0, 0, 0,
				      2384, -803, -1665, 2384, 4131, 0, 2384, 0, 3269 };

static inline void l3_csc(const struct l3_io *io, unsigned int off, const short *c)
{
	l3_w(io, off + 0x00, l3_pair(c[1], c[0]));
	l3_w(io, off + 0x04, l3_pair(0, c[2]));
	l3_w(io, off + 0x08, l3_pair(c[4], c[3]));
	l3_w(io, off + 0x0C, l3_pair(0, c[5]));
	l3_w(io, off + 0x10, l3_pair(c[7], c[6]));
	l3_w(io, off + 0x14, l3_pair(c[9], c[8]));
	l3_w(io, off + 0x18, l3_pair(c[11], c[10]));
	l3_w(io, off + 0x1C, l3_pair(c[13], c[12]));
	l3_w(io, off + 0x20, l3_pair(0, c[14]));
}

static inline int l3_fmt_is_yuv(int fmt)
{
	return fmt == L3_FMT_YUV420 || fmt == L3_FMT_YUV422;
}

/*
 * The line buffer the planes are fetched into, 1536 entries, shared by
 * the enabled planes in proportion to their bits per pixel (8 at least),
 * a 4:2:0 plane's share half for luma and half for chroma: the vendor's
 * dev_set_preload_fifo(), redone whenever a plane changes. With all of it
 * given to plane 0 (the mode's default below) and the GUI plane's window
 * left at 0..0, an NT98332 at 1920x1080 showed the planes but its
 * write-back wrote nothing; with this split it writes each frame. The same
 * on an NT98321 (NA51068, whose vendor driver splits it too: 256 + 256 for
 * a 4:2:0 plane 0, 1024 for the GUI plane).
 * w0: start << 16 | end (luma, or the whole plane), w1: chroma's, or 0.
 */
#define L3_PRELOAD_FIFO	1536

/*
 * Whether plane p is fetched on a desk_w x desk_h desktop: a window that
 * starts past it is switched off (open_flcd300-drv's lcd310_set_plane),
 * and takes no share of the line buffer. desk_w 0: no desktop yet.
 */
static inline int l3_plane_shown(const struct l3_plane *p, unsigned int desk_w, unsigned int desk_h)
{
	return p->enable && !(desk_w && desk_h && (p->dst_x >= desk_w || p->dst_y >= desk_h));
}

static inline void l3_preload_split(const struct l3_plane p[LCD300_PLANES], unsigned int desk_w,
				    unsigned int desk_h, unsigned int w0[LCD300_PLANES],
				    unsigned int w1[LCD300_PLANES])
{
	unsigned int sum = 0, unit, at = 0;
	int i;

	for (i = 0; i < LCD300_PLANES; i++)
		if (l3_plane_shown(&p[i], desk_w, desk_h))
			sum += p[i].bpp < 8 ? 8 : p[i].bpp;
	unit = sum ? (L3_PRELOAD_FIFO / sum) & ~1u : L3_PRELOAD_FIFO;
	for (i = 0; i < LCD300_PLANES; i++) {
		unsigned int b = p[i].bpp < 8 ? 8 : p[i].bpp, n;

		w0[i] = w1[i] = 0;
		if (!l3_plane_shown(&p[i], desk_w, desk_h))
			continue;
		if (p[i].fmt == L3_FMT_YUV420) {
			n = (b >> 1) * unit;
			w0[i] = l3_pair(at, at + n - 1);
			w1[i] = l3_pair(at + n, at + 2 * n - 1);
			at += 2 * n;
		} else {
			n = b * unit;
			w0[i] = l3_pair(at, at + n - 1);
			at += n;
		}
	}
}

/* the split written, every plane's window (an unused one 0..0) */
static inline void l3_write_preload(const struct l3_io *io, const struct l3_plane p[LCD300_PLANES],
				    unsigned int desk_w, unsigned int desk_h)
{
	unsigned int w0[LCD300_PLANES], w1[LCD300_PLANES];
	int i;

	l3_preload_split(p, desk_w, desk_h, w0, w1);
	for (i = 0; i < LCD300_PLANES; i++) {
		l3_w(io, L3_PRELOAD(i), w0[i]);
		l3_w(io, L3_PRELOAD(i) + 4, w1[i]);
	}
}

/*
 * One plane's registers and its input scaler. The caller sets L3_UPDATE
 * afterwards; the controller takes the set at the next frame.
 */
static inline void l3_write_plane(const struct l3_io *io, int n, const struct l3_plane *p,
				  const struct l3_plane_regs *r)
{
	unsigned int b = L3_CH(n);

	if (!p->enable) {
		l3_set(io, b + CH_CTRL, CH_EN, 0);
		return;
	}
	l3_w(io, b + CH_ADDR0, r->addr0);
	l3_w(io, b + CH_ADDR1, r->addr1);
	l3_w(io, b + CH_SIZE, r->size);
	l3_w(io, b + CH_Y_XY, r->y_xy);
	l3_w(io, b + CH_CBR_XY, r->cbr_xy);
	l3_w(io, b + CH_Y_OFS, r->y_ofs);
	l3_w(io, b + CH_CBR_OFS, r->cbr_ofs);
	l3_w(io, b + CH_SC_SIZE, r->sc_size);
	l3_w(io, b + CH_ALPHA, r->alpha);
	/*
	 * the vendor loads RGB to YUV on every channel (a YUV format bypasses
	 * it); open_flcd300-drv then lowers plane 1's Y offset by its dark level
	 */
	l3_csc(io, L3_CH_CSC(n), l3_rgb2yuv);
	l3_set(io, L3_CH_CSC(n) + 0x24, 7, 0);
	l3_w(io, L3_CH_XY(n), r->ch_xy);
	l3_w(io, L3_SDI(n) + SDI_SRC, r->sdi_src);
	l3_w(io, L3_SDI(n) + SDI_DST, r->sdi_dst);
	l3_w(io, L3_SDI(n) + SDI_STEP, r->sdi_step);
	l3_w(io, L3_SDI(n) + SDI_DIV, r->sdi_div);
	l3_w(io, L3_SDI(n) + SDI_AVG, r->sdi_avg);
	l3_w(io, L3_SDI_CROP(n), r->crop0);
	l3_w(io, L3_SDI_CROP(n) + 4, r->crop1);
	l3_set(io, L3_SDI_BYPASS, 1u << n, r->bypass ? 1u << n : 0);
	l3_w(io, b + CH_CTRL, r->ctrl);
}

/*
 * The output: desktop (background) size, the output scaler from the
 * desktop to the screen, the timing generator, its colour conversion.
 * The planes are programmed separately; the generator starts last.
 * planes: the planes the caller shows (NA51103), whose line-buffer split
 * on the new desktop is written before the generator starts, so that it
 * never runs a frame with plane 0's default over another plane's window,
 * nor with a plane the new desktop leaves out still on, its window gone;
 * NULL: the vendor's default, all of it to plane 0 (NA51068).
 */
static inline int l3_write_mode(const struct l3_io *io, const struct l3_timing *t,
				unsigned int desk_w, unsigned int desk_h,
				const struct l3_plane *planes)
{
	unsigned int w = t->w, h = t->h, size = l3_pair(h, w);
	unsigned int htotal = w + t->hsync + t->hbp + t->hfp;
	unsigned int vblank = t->vsync + t->vbp + t->vfp;
	unsigned int vblk0 = t->vic ? t->vsync + t->vbp : vblank;
	unsigned int vblk2 = t->vic ? t->vfp : 0;
	unsigned int desk = l3_pair(desk_h, desk_w);
	int hd = l3_hdiv(desk_w, w), vd = l3_vdiv(desk_h, h);
	int ha = l3_havg(desk_w, w), va = l3_vavg(desk_h, h);

	if (hd < 0 || vd < 0 || ha < 0 || va < 0 || w > 4 * desk_w || h > 4 * desk_h)
		return -EINVAL;

	l3_w(io, L3_INT_EN, 0);
	l3_w(io, L3_INT_CLR, 0xFF);
	l3_set(io, L3_VTC_CTRL, VTC_EN, 0);

	l3_w(io, L3_BG_SIZE, desk);		/* black: Y 0, CbCr 2048 */
	l3_w(io, L3_BG_Y, 0);
	l3_w(io, L3_BG_CBCR, l3_pair(2048, 2048));
	l3_w(io, L3_CBAR, 0);
	if (planes) {
		int i;

		/* a plane the new desktop leaves out is off before its window goes */
		for (i = 0; i < LCD300_PLANES; i++)
			if (!l3_plane_shown(&planes[i], desk_w, desk_h))
				l3_set(io, L3_CH(i) + CH_CTRL, CH_EN, 0);
		l3_write_preload(io, planes, desk_w, desk_h);
	} else {
		l3_w(io, L3_PRELOAD(0), l3_pair(0, 511));
		l3_w(io, L3_PRELOAD(0) + 4, l3_pair(512, 1023));
	}
	l3_w(io, L3_SDI_ALG0, 0);
	l3_w(io, L3_SDI_ALG0 + 4, 0);

	l3_csc(io, L3_VTC_CSC, l3_yuv2rgb);
	l3_w(io, L3_VTC_CSC_EN, 3);		/* both clips, as the vendor */

	/* output scaler: desktop to screen (SDO1, the write-back's, off) */
	l3_w(io, L3_SDO_CROP(0), 0);
	l3_w(io, L3_SDO_CROP(0) + 4, 0);
	l3_w(io, L3_SDO_CROP(1), 0);
	l3_w(io, L3_SDO_ALG, 0);
	l3_w(io, L3_SDO_SRC, desk);
	l3_w(io, L3_SDO_BYPASS, 1u << 8 | (desk_w == w && desk_h == h ? 3 : 0));
	l3_w(io, L3_SDO_DST, size);
	l3_w(io, L3_SDO_STEP, l3_pair((desk_h << L3_STEP_FRAC) / h, (desk_w << L3_STEP_FRAC) / w));
	l3_w(io, L3_SDO_DIV, l3_pair(vd, hd));
	l3_w(io, L3_SDO_AVG, 0x300u << 16 | (va & 0xFF) << 8 | (ha & 0xFF));

	l3_w(io, L3_VTC_H1, l3_pair(t->hbp, t->hfp));
	l3_w(io, L3_VTC_H2, l3_pair(t->hsync, w));
	l3_w(io, L3_VTC_V1, l3_pair(t->vbp, t->vfp));
	l3_w(io, L3_VTC_V2, l3_pair(t->vsync, h));
	l3_w(io, L3_FRAME_RST, 0);
	l3_w(io, L3_TV_SIZE, l3_pair(h + vblank, htotal));
	l3_w(io, L3_TV_ACTIVE, size);
	l3_w(io, L3_TV_VBLK, l3_pair(vblk2, vblk0));
	l3_w(io, L3_TV_HBLK, htotal - w - 8);	/* less SAV and EAV */
	l3_w(io, L3_VTC_CTRL, VTC_MODE);
	l3_set(io, L3_CTRL, 0, L3_UPDATE);
	l3_w(io, L3_INT_CLR, 0xFF);
	l3_w(io, L3_INT_EN, L3_INT_FRAME);
	l3_set(io, L3_VTC_CTRL, 0, VTC_EN);
	return 0;
}

/*
 * The high-priority DDR requests, as the vendor's flcd300-pip sets them
 * (NA51068 2.1.24: dev_construct, then its /proc ddr_req; NA51103's stock
 * firmware leaves the same values in 0x744..0x75C): on, each plane's luma
 * and chroma asking at high priority below 32 entries, until 128. Without
 * them the controller only ever asks at its normal priority, and a busy
 * DDR (the decoders, the scalers, the AI engines) empties its line buffer:
 * an underrun (L3_INT_STS bit 4), a torn or lost picture on the monitor.
 */
#define L3_DDR_REQ_LEVEL_MAX	1023
#define L3_DDR_REQ_HIGH		128
#define L3_DDR_REQ_LOW		32

struct l3_ddr_req {
	int enable;
	/* per plane: luma high, luma low, chroma high, chroma low (entries) */
	unsigned int level[LCD300_PLANES][4];
};

static inline void l3_ddr_req_default(struct l3_ddr_req *q)
{
	int i;

	q->enable = 1;
	for (i = 0; i < LCD300_PLANES; i++) {
		q->level[i][0] = q->level[i][2] = L3_DDR_REQ_HIGH;
		q->level[i][1] = q->level[i][3] = L3_DDR_REQ_LOW;
	}
}

/* 0, or -EINVAL: a level past 1023, or a high level under its low one */
static inline int l3_ddr_req_check(const struct l3_ddr_req *q)
{
	int i, k;

	for (i = 0; i < LCD300_PLANES; i++)
		for (k = 0; k < 4; k += 2)
			if (q->level[i][k] > L3_DDR_REQ_LEVEL_MAX ||
			    q->level[i][k + 1] > q->level[i][k])
				return -EINVAL;
	return 0;
}

/* the levels first, then the enable, as the vendor writes them */
static inline void l3_write_ddr_req(const struct l3_io *io, const struct l3_ddr_req *q)
{
	int i;

	for (i = 0; i < LCD300_PLANES; i++) {
		l3_w(io, L3_DDR_REQ_TH(i), l3_pair(q->level[i][0], q->level[i][1]));
		l3_w(io, L3_DDR_REQ_TH(i) + 4, l3_pair(q->level[i][2], q->level[i][3]));
	}
	l3_w(io, L3_DDR_REQ, (q->enable ? DDR_REQ_EN : 0) | DDR_REQ_ONE);
}

/* layer n shows plane map[n], as the kernel driver writes it (three fields) */
static inline unsigned int l3_mixer(const int map[LCD300_PLANES])
{
	return (map[0] & 3) | (map[1] & 3) << 2 | (map[2] & 3) << 4;
}

/* colour key: RGB888 to the key registers (fields as the driver writes them) */
static inline void l3_ckey_regs(int enable, int r, int g, int b, unsigned int *k0, unsigned int *k1)
{
	*k0 = l3_pair(g & 0xFF, b & 0xFF);
	*k1 = (enable ? 1u << 31 : 0) | (unsigned int)(r & 0xFF);
}

/* ---- write-back ---- */

/*
 * The picture written to memory once a frame (the vendor flcd300-drv's
 * dev_output_scaler1() / dev_setting_write_back(), NA51068's flcd300-pip
 * tasklet): the desktop through the second output scaler (SDO1) into a
 * w x h buffer at (lx, ty), rx / by left over on the right / bottom, or
 * (from_vtc) the screen as sent. The vendor's FHD path: at most
 * 1920x1080, lx and rx even. 4:2:2 is U Y0 V Y1, 4:2:0 a Y plane then
 * CbCr (Cb first) at pa + w * h, as the vendor places it.
 */
#define L3_WB_YUV422	0
#define L3_WB_YUV420	1		/* NA51103 */
#define L3_WB_MAX_W	1920
#define L3_WB_MAX_H	1080

struct l3_wb {
	int enable;
	int fmt;			/* L3_WB_* */
	int from_vtc;
	unsigned int lx, ty, rx, by;
	unsigned int w, h;		/* the buffer */
	unsigned int pa;
};

struct l3_wb_regs {
	unsigned int ctrl, xy, size, addr, caddr, fmt, lofs, clofs;
	unsigned int sdo1_dst, sdo1_step, sdo1_div, sdo1_avg;
	int bypass;
};

/* the register values for wb on a desk_w x desk_h desktop; -EINVAL if impossible */
static inline int l3_wb_regs(const struct l3_wb *wb, unsigned int desk_w, unsigned int desk_h,
			     int na51068, struct l3_wb_regs *r)
{
	unsigned int lx = wb->lx & ~1u, rx = wb->rx & ~1u, dw, dh;
	int hd, vd, ha, va;

	memset(r, 0, sizeof(*r));
	if (!wb->enable)
		return 0;
	if (!wb->pa || (wb->pa & 7) || !wb->w || !wb->h ||
	    wb->w > L3_WB_MAX_W || wb->h > L3_WB_MAX_H ||
	    lx + rx >= wb->w || wb->ty + wb->by >= wb->h || !desk_w || !desk_h)
		return -EINVAL;
	if (wb->fmt == L3_WB_YUV422) {
		if (wb->w & 1)
			return -EINVAL;
	} else if (wb->fmt == L3_WB_YUV420 && !na51068) {
		if ((wb->w & 3) || (wb->h & 1))
			return -EINVAL;
	} else {
		return -EINVAL;
	}
	dw = wb->w - lx - rx;
	dh = wb->h - wb->ty - wb->by;
	if (!wb->from_vtc) {
		hd = l3_hdiv(desk_w, dw);
		vd = l3_vdiv(desk_h, dh);
		ha = l3_havg(desk_w, dw);
		va = l3_vavg(desk_h, dh);
		if (hd < 0 || vd < 0 || ha < 0 || va < 0 || dw > 4 * desk_w || dh > 4 * desk_h)
			return -EINVAL;	/* past 1/8 down or 4x up */
		r->sdo1_dst = l3_pair(dh, dw);
		r->sdo1_step = l3_pair((desk_h << L3_STEP_FRAC) / dh, (desk_w << L3_STEP_FRAC) / dw);
		r->sdo1_div = l3_pair(vd, hd);
		r->sdo1_avg = 0x300u << 16 | (va & 0xFF) << 8 | (ha & 0xFF);
		r->bypass = desk_w == dw && desk_h == dh;
	}
	r->ctrl = WB_EN | WB_FIFO_TH(na51068 ? WB_FIFO_TH_NA51068 : 16) |
		  (wb->from_vtc ? WB_FROM_VTC : 0);
	r->xy = l3_pair(wb->ty, lx);
	r->size = l3_pair(wb->h, wb->w);
	r->addr = wb->pa;
	if (!na51068) {
		r->fmt = wb->fmt;
		if (wb->fmt == L3_WB_YUV420) {
			r->ctrl |= WB_CBR_DMA;
			r->caddr = wb->pa + wb->w * wb->h;
			r->lofs = r->clofs = wb->w / 4;
		} else {
			r->lofs = wb->w / 2;
		}
	}
	return 0;
}

/* wb's registers; the caller sets L3_UPDATE */
static inline void l3_write_wb(const struct l3_io *io, const struct l3_wb_regs *r, int na51068)
{
	if (!(r->ctrl & WB_EN)) {
		l3_set(io, L3_WB_CTRL, WB_EN, 0);
		l3_set(io, L3_SDO_BYPASS, SDO1_EN | SDO1_CROP_EN, SDO1_BYPASS);
		return;
	}
	l3_w(io, L3_SDO1_DST, r->sdo1_dst);
	l3_w(io, L3_SDO1_STEP, r->sdo1_step);
	l3_w(io, L3_SDO1_DIV, r->sdo1_div);
	l3_w(io, L3_SDO1_AVG, r->sdo1_avg);
	l3_w(io, L3_SDO_CROP(1), 0);
	l3_w(io, L3_SDO_CROP(1) + 4, 0);
	l3_set(io, L3_SDO_BYPASS, SDO1_EN | SDO1_CROP_EN | SDO1_BYPASS,
	       (r->ctrl & WB_FROM_VTC ? 0 : SDO1_EN) | (r->bypass ? SDO1_BYPASS : 0));
	l3_w(io, L3_WB_XY, r->xy);
	l3_w(io, L3_WB_SIZE, r->size);
	l3_w(io, L3_WB_ADDR, r->addr);
	if (!na51068) {
		l3_w(io, L3_WB_FMT, r->fmt);
		l3_w(io, L3_WB_CADDR, r->caddr);
		l3_w(io, L3_WB_LOFS, r->lofs);
		l3_w(io, L3_WB_CLOFS, r->clofs);
	}
	l3_w(io, L3_WB_CTRL, r->ctrl);
}

/*
 * The colour blocks of planes 0 (video) and 1 (GUI), as the vendor's
 * flcd300 programs them (dev_construct(), its tasklet, the IQ proc files
 * and LCD300_IOC_SET_IQ / SET_HUESAT / SET_YGAMMA); plane 2 has none.
 * Field layouts and the defaults are the vendor's; docs/videoout-lcd310-hdmi.md.
 */
#define L3_IQ_PLANES	2
#define L3_CE(n)	(0x204 + 0x18 * (n))	/* contrast enhancement, five words */
#define L3_YUVADJ(n)	(0x300 + 0x14 * (n))	/* five words */
#define L3_GM_IDX(n)	(0x340 + 0x14 * (n))	/* four words of indexes, then the splits */
#define L3_GM_LUT(n)	(0x380 + 0x40 * (n))	/* 32 points, two a word */
#define L3_GM_EN	0x368			/* bit n: plane n's Y gamma */
#define L3_GSP		0x600			/* the sharpness filters, shared */
#define L3_SHARP_EN	0x6C4			/* bit n: plane n's sharpness */
#define L3_SHARP(n)	(0x6C8 + 0x18 * (n))	/* six words */
#define L3_CURSOR	0x700			/* the hardware cursor */
#define  L3_CURSOR_EN	(1u << 31)
#define L3_CURSOR_COLOR(k)	(0x704 + 4 * (k))	/* k 0..14: pixel value k + 1 */
#define L3_CURSOR_FONT	0xE000			/* 64 x 64, 4 bits a pixel */
#define L3_CURSOR_SIZE	64

struct l3_iq {
	int brightness;			/* -127..127 */
	unsigned int contrast;		/* 0..255, 128 unchanged */
	unsigned int contrast_mode;	/* 0 standard, 1 shadow, 2 highlight */
	unsigned int hue_sat_enable;
	unsigned int sat[6];		/* 0..255, 128 unchanged */
	int hue[6];			/* -45..45 degrees */
	int gamma_enable;
	unsigned int gamma_index[16];	/* split << 8 | first point */
	unsigned int gamma[32];		/* 12-bit points */
	int ce_enable;
	unsigned int ce_strength;	/* 0..1023 */
	int sharp_enable;
	unsigned int hpf0_gain, hpf1_gain;	/* 0..1023 */
};

/* the vendor's Y gamma curve (0x340.., 0x380..): identity, as 8-bit samples see it */
static const unsigned int l3_gamma_default_idx[5] = {
	0x0c0a0800, 0x100f0e0d, 0x14131211, 0x1c181615, 0xa4000017,
};
static const unsigned short l3_gamma_default[32] = {
	0x01f, 0x03f, 0x05f, 0x080, 0x0a1, 0x0c1, 0x0e1, 0x100, 0x180, 0x200, 0x280, 0x300,
	0x400, 0x500, 0x600, 0x700, 0x800, 0x900, 0xa00, 0xb00, 0xc00, 0xd00, 0xd80, 0xe00,
	0xe3f, 0xe80, 0xec1, 0xf00, 0xf3f, 0xf80, 0xfc1, 0xfff,
};

/* the vendor's defaults: adjustments off, gamma on (its curve), CE on at 20 */
static inline void l3_iq_default(struct l3_iq *q)
{
	int i;

	memset(q, 0, sizeof(*q));
	q->contrast = 128;
	for (i = 0; i < 6; i++)
		q->sat[i] = 128;
	q->gamma_enable = 1;
	for (i = 0; i < 16; i++)
		q->gamma_index[i] = ((l3_gamma_default_idx[4] >> (2 * i)) & 3) << 8 |
				    ((l3_gamma_default_idx[i / 4] >> (8 * (i & 3))) & 0xff);
	for (i = 0; i < 32; i++)
		q->gamma[i] = l3_gamma_default[i];
	q->ce_enable = 1;
	q->ce_strength = 20;
	q->hpf0_gain = 8;
	q->hpf1_gain = 16;
}

static inline int l3_iq_check(const struct l3_iq *q)
{
	int i;

	if (q->brightness < -127 || q->brightness > 127 || q->contrast > 255 ||
	    q->contrast_mode > 2 || q->ce_strength > 1023 || q->hpf0_gain > 1023 ||
	    q->hpf1_gain > 1023)
		return -EINVAL;
	for (i = 0; i < 6; i++)
		if (q->sat[i] > 255 || q->hue[i] < -45 || q->hue[i] > 45)
			return -EINVAL;
	for (i = 0; i < 16; i++)
		if ((q->gamma_index[i] & 0xff) > 31 || (q->gamma_index[i] >> 8) > 3)
			return -EINVAL;
	for (i = 0; i < 32; i++)
		if (q->gamma[i] > 0xfff)
			return -EINVAL;
	return 0;
}

/* YUV adjust (0x300 + 0x14n, five words) */
static inline void l3_yuvadj_regs(const struct l3_iq *q, unsigned int r[5])
{
	int i;

	r[0] = (q->brightness ? 1 : 0) | (q->contrast != 128 ? 2 : 0) |
	       (q->hue_sat_enable ? 4 : 0) | (q->contrast_mode & 3) << 4 |
	       ((unsigned int)q->brightness & 0xff) << 8 | (q->contrast & 0xff) << 16;
	r[1] = r[2] = r[3] = r[4] = 0;
	for (i = 0; i < 6; i++) {
		r[1 + i / 4] |= ((unsigned int)q->hue[i] & 0xff) << (8 * (i & 3));
		r[3 + i / 4] |= (q->sat[i] & 0xff) << (8 * (i & 3));
	}
}

/* Y gamma: four index words, the split word, 16 point words */
static inline void l3_gamma_regs(const struct l3_iq *q, unsigned int idx[5], unsigned int lut[16])
{
	int i;

	memset(idx, 0, 5 * sizeof(*idx));
	for (i = 0; i < 16; i++) {
		idx[i / 4] |= (q->gamma_index[i] & 0xff) << (8 * (i & 3));
		idx[4] |= ((q->gamma_index[i] >> 8) & 3) << (2 * i);
	}
	for (i = 0; i < 16; i++)
		lut[i] = (q->gamma[2 * i] & 0xfff) | (q->gamma[2 * i + 1] & 0xfff) << 16;
}

/*
 * Contrast enhancement for a plane of w x h (the vendor's
 * dev_setting_contrast_enhance()): the smallest s with both w / (16 << s)
 * and h / (9 << s) at most 256 for the first block set, likewise with 5
 * and 3 for the second; blend 128, threshold 3.
 */
static inline void l3_ce_regs(const struct l3_iq *q, unsigned int w, unsigned int h,
			      unsigned int r[5])
{
	static const unsigned char k[2][2] = { { 16, 9 }, { 5, 3 } };
	unsigned int bw[2], bh[2];
	int b, sh;

	for (b = 0; b < 2; b++) {
		for (sh = 0; sh < 8; sh++)
			if (w / (k[b][0] << sh) <= 256 && h / (k[b][1] << sh) <= 256)
				break;
		bw[b] = w / (k[b][0] << sh);
		bh[b] = h / (k[b][1] << sh);
		if (bw[b] < 4)
			bw[b] = 4;
		if (bh[b] < 2)
			bh[b] = 2;
	}
	r[0] = l3_pair((bh[0] & ~1u) - 1, (bw[0] & ~3u) - 1);
	r[1] = l3_pair((bh[1] & ~1u) - 1, (bw[1] & ~3u) - 1);
	r[2] = (1u << 27) / ((bw[0] & ~3u) * (bh[0] & ~1u));
	r[3] = (1u << 27) / ((bw[1] & ~3u) * (bh[1] & ~1u));
	r[4] = (q->ce_enable ? 1u << 31 : 0) | (q->ce_strength & 0x3ff) << 16 | 3 << 8 | 128;
}

/* sharpness of one plane (0x6C8 + 0x18n, six words): the vendor's fixed fields */
static inline void l3_sharp_regs(const struct l3_iq *q, unsigned int r[6])
{
	r[0] = 0x300;				/* both high-pass filters */
	r[1] = 0x80800000 | (q->hpf0_gain & 0x3ff);
	r[2] = 0x00100000;
	r[3] = 0x80800000 | (q->hpf1_gain & 0x3ff);
	r[4] = 0x00100000;
	r[5] = 0x00108080;
}

/* the shared sharpness filter tables at 0x600..0x6C0, the vendor's (others 0) */
static const struct { unsigned short off; unsigned int val; } l3_gsp_default[] = {
	{ 0x60c, 0x007e007f }, { 0x618, 0x0000000c }, { 0x630, 0x00040000 },
	{ 0x634, 0x0000007f }, { 0x638, 0x0000007f }, { 0x64c, 0x00000008 },
	{ 0x664, 0x00040000 }, { 0x668, 0xc8402005 }, { 0x66c, 0x80808010 },
	{ 0x670, 0x02120199 }, { 0x678, 0x0000ffaf }, { 0x688, 0x00020001 },
	{ 0x68c, 0x00000001 }, { 0x690, 0x00020000 }, { 0x694, 0x00020004 },
	{ 0x69c, 0x00020001 }, { 0x6a0, 0x00000001 }, { 0x6ac, 0x00080000 },
	{ 0x6b0, 0x71451c03 }, { 0x6b4, 0x1a6d805c }, { 0x6b8, 0x00b80f55 },
	{ 0x6bc, 0xff0fffc5 },
};

/*
 * The hardware cursor (the vendor's LCD300_IOC_SET_IOCURSOR handler):
 * position x [11:0], y [27:16], bit 30 the twin display's side, bit 31 on;
 * colours YCbCr from the RGB of a colour map, the vendor's integer
 * conversion (only the low byte of each 16-bit component).
 */
static inline unsigned int l3_cursor_pos(int enable, int x, int y)
{
	return (enable ? L3_CURSOR_EN : 0) | ((unsigned int)y & 0xfff) << 16 |
	       ((unsigned int)x & 0xfff);
}

static inline unsigned int l3_cursor_color(unsigned int r, unsigned int g, unsigned int b)
{
	int y, cb, cr;

	r &= 0xff;
	g &= 0xff;
	b &= 0xff;
	y = (int)(257 * r + 504 * g + 98 * b) / 1000 + 16;
	cb = (-148 * (int)r - 291 * (int)g + 439 * (int)b) / 1000 + 128;
	cr = (439 * (int)r - 368 * (int)g - 71 * (int)b) / 1000 + 128;
	return (unsigned int)y << 16 | (unsigned int)cb << 8 | (unsigned int)cr;
}

/*
 * The cursor image: 64 lines of 32 bytes at 4 bits a pixel, the first
 * pixel in a byte's high nibble (fb_cursor's), anded with a mask of the
 * same layout, nibbles swapped for the font RAM (its 512 words).
 */
static inline void l3_cursor_font(const unsigned char *img, const unsigned char *mask,
				  unsigned int font[512])
{
	int i;

	for (i = 0; i < 512; i++) {
		unsigned int w = 0;
		int k;

		for (k = 0; k < 4; k++) {
			unsigned char v = img[4 * i + k] & (mask ? mask[4 * i + k] : 0xff);

			w |= (unsigned int)((v >> 4) | (v & 0xf) << 4) << (8 * k);
		}
		font[i] = w;
	}
}

/*
 * The ring of write-back buffers (LCD300_IOC_SET_WBADDR_EX, the vendor's
 * lcd_vg_push_new_wbidx()): the shared memory's first half is LCD310's,
 * { magic, the index it writes next }, the second half LCD210's, { magic,
 * the index it reads }. At each frame end, once both halves carry the
 * magic, the buffer of the write index goes to the write-back and the
 * index moves on.
 */
#define L3_WB_MAGIC	0x35738968u
#define L3_WB_PIECES	5

#endif /* _FLCD300_LCD310_LOGIC_H_ */
