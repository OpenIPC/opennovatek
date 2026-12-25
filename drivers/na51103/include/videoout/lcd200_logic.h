/* SPDX-License-Identifier: GPL-2.0 */
/*
 * LCD210 (Faraday FTLCDC210 derivative, the SDK's "lcd200"): register
 * layout and the hardware-independent arithmetic of open_flcd200-drv and
 * open_flcd200-pip -- output timings, the register words for a mode, the
 * plane format codes. Plain C: also built on the host
 * (tests/flcd200_test.c). Registers: docs/videoout-lcd210-tve.md.
 */
#ifndef _VIDEOOUT_LCD200_LOGIC_H_
#define _VIDEOOUT_LCD200_LOGIC_H_

#include <videoout/lcd200.h>

/* ---- registers ---- */
#define LCD200_FEATURE		0x000
#define  LCD200_FEAT_EN		(1u << 0)	/* controller enable */
#define  LCD200_FEAT_ON		(1u << 1)	/* panel (RGB output) on */
#define  LCD200_FEAT_YUV420	(1u << 2)
#define  LCD200_FEAT_YUV	(1u << 3)
#define  LCD200_FEAT_SCALER	(1u << 5)	/* NA51103: no scaler, kept clear */
#define  LCD200_FEAT_BLEND_SHIFT 8		/* [9:8] blend planes */
#define  LCD200_FEAT_PIP_SHIFT	10		/* [11:10] 0 none, 1 or 2 sub pictures */
#define  LCD200_FEAT_CURSOR	(1u << 12)
#define  LCD200_FEAT_CCIR	(1u << 13)
#define  LCD200_FEAT_PATGEN	(1u << 14)
#define  LCD200_FEAT_AXI	(1u << 17)	/* dev.h's AXI_En; the vendor keeps it set */
#define LCD200_PANEL_PARAM	0x004		/* [10:9] fifo setting, [11] ... */
#define  LCD200_PP_BPP16	4u		/* [2:0] 16 bits a pixel, as the vendor sets it */
#define  LCD200_PP_UPDATE	(1u << 19)	/* the vendor sets and clears it after a change */
#define LCD200_INT_MASK		0x008
#define LCD200_INT_CLEAR	0x00c
#define LCD200_INT_STATUS	0x010
#define  LCD200_INT_VSTATUS	(1u << 2)	/* frame (vertical) done */
#define LCD200_FB_BASE(p)	(0x018 + 0x0c * (p))	/* planes 0..3 */
#define LCD200_PATTERN_GEN	0x048
#define LCD200_GPIO_CTRL	0x050
#define LCD200_HTIMING		0x100
#define LCD200_VTIMING0		0x104
#define LCD200_VTIMING1		0x108
#define LCD200_POLARITY		0x10c
#define LCD200_HVTIMING_EX	0x138
#define LCD200_SPANEL_PARAM	0x200
#define LCD200_CCIR_PARAM	0x204
#define LCD200_CCIR_RES		0x208		/* [23:12] lines, [11:0] cycles a line */
#define LCD200_CCIR_FIELD	0x20c		/* [23:12] field 1 starts, [11:0] field 0 */
#define LCD200_CCIR_VBLK01	0x210
#define LCD200_CCIR_VBLK23	0x214
#define LCD200_CCIR_VACT	0x218
#define LCD200_CCIR_HBLK01	0x21c
#define LCD200_CCIR_HBLK2	0x220
#define LCD200_CCIR_HACT	0x224
#define LCD200_PIP_BLEND	0x300		/* [7:0] low, [15:8] high */
#define LCD200_PIP_POS(n)	(0x304 + 8 * ((n) - 1))	/* sub picture 1/2: x << 16 | y */
#define LCD200_PIP_DIM(n)	(0x308 + 8 * ((n) - 1))	/* w << 16 | h */
#define LCD200_PIP_PRI		0x314		/* layer order */
#define  LCD200_PIP_PRI_LOAD	0xd8		/* the vendor's at load: 0, then 2, 1 (and 3) */
#define LCD200_IMG_FMT		0x318		/* plane formats, below */
#define LCD200_COLOR_KEY	0x320
#define LCD200_COLOR_KEY2	0x324		/* bit 24 on, black at load (the vendor's) */
#define LCD200_COLOR_MP(n)	(0x400 + 4 * (n))	/* colour management 0..3 */
#define LCD200_PALETTE		0xa00		/* 0xa00..0xbfc, two RGB565 a word */
#define LCD200_CURSOR_POS	0x1200
#define LCD200_REG_SIZE		0x10000

#define LCD200_PLANES		3

/* ---- output timings ---- */

struct lcd200_timing {
	unsigned int pixclk_khz;
	unsigned short xres, yres;
	/*
	 * RGB (VGA) modes: hsync, h back porch, h front porch, vsync,
	 * v back porch, v front porch. TV (BT.656) modes: field 0 and
	 * field 1 start lines, h blank (pixels, without EAV/SAV), and the
	 * three v blanking lengths.
	 */
	unsigned short a, b, c, d, e, f;
	unsigned short polarity;	/* RGB: POLARITY register (bit 0 VS, 1 HS active low) */
	unsigned char tv;		/* BT.656 to the TV encoder */
	unsigned char fps;
};

/* the outputs this controller drives on NA51103: the TV encoder and the VGA DAC */
static const struct lcd200_timing lcd200_timings[] = {
	[LCD200_OTYPE_CVBS_NTSC] = { 27000, 720, 480, 4, 266, 134, 22, 23, 0, 0, 1, 30 },
	[LCD200_OTYPE_CVBS_PAL] = { 27000, 720, 576, 1, 313, 140, 22, 25, 2, 0, 1, 25 },
	[LCD200_OTYPE_VGA_1024x768x60] = { 65000, 1024, 768, 136, 160, 24, 6, 29, 3, 3, 0, 60 },
	[LCD200_OTYPE_VGA_1280x720x60] = { 74250, 1280, 720, 40, 220, 110, 5, 20, 5, 0, 0, 60 },
	[LCD200_OTYPE_VGA_1280x1024x60] = { 108000, 1280, 1024, 112, 248, 48, 3, 38, 1, 0, 0, 60 },
	[LCD200_OTYPE_VGA_1600x1200x60] = { 162000, 1600, 1200, 192, 304, 64, 3, 46, 1, 0, 0, 60 },
	[LCD200_OTYPE_VGA_1920x1080x60] = { 148500, 1920, 1080, 44, 148, 88, 5, 36, 4, 0, 0, 60 },
};

static inline const struct lcd200_timing *lcd200_timing_of(int otype)
{
	if (otype < 0 || otype > LCD200_OTYPE_VGA_1920x1080x60)
		return 0;
	return &lcd200_timings[otype];
}

/* lcd_codec output_type (codec id) of an otype: the TV / VGA codecs of open_nvt_tve100 */
static inline int lcd200_otype_codec(int otype)
{
	static const int id[] = { 0, 1, 8, 18, 13, 16, 11 };

	if (otype < 0 || otype > LCD200_OTYPE_VGA_1920x1080x60)
		return -1;
	return id[otype];
}

/* desk (input) size of an indim */
static inline int lcd200_indim_size(int indim, unsigned int *w, unsigned int *h)
{
	static const unsigned short sz[LCD200_INDIM_MAX][2] = {
		{ 720, 480 }, { 720, 576 }, { 640, 480 }, { 1024, 768 }, { 1280, 1024 },
		{ 1280, 720 }, { 1600, 1200 }, { 1920, 1080 }, { 2560, 1440 }, { 64, 64 },
	};

	if (indim < 0 || indim >= LCD200_INDIM_MAX)
		return -1;
	*w = sz[indim][0];
	*h = sz[indim][1];
	return 0;
}

/* the register words of a mode */
struct lcd200_mode_regs {
	unsigned int htiming, vtiming0, vtiming1, polarity, hv_ex, spanel;
	/* TV only */
	unsigned int ccir_param, ccir_res, field, vblk01, vblk23, vact, hblk01, hblk2, hact;
};

/*
 * BT.656 8-bit (two cycles a pixel): a line is (h blank + width) * 2 +
 * 8 cycles (EAV and SAV), a frame the active lines plus the three v
 * blanks; interlaced fields have half the lines active each.
 */
static inline void lcd200_tv_regs(const struct lcd200_timing *t, struct lcd200_mode_regs *r)
{
	unsigned int cycles = (t->c + t->xres) * 2 + 8;
	unsigned int lines = t->yres + t->d + t->e + t->f;
	unsigned int half = t->yres / 2;

	r->ccir_param = 2;				/* interlaced, 8 bit */
	r->ccir_res = (lines & 0xfff) << 12 | (cycles & 0xfff);
	r->field = (t->b & 0xfff) << 12 | (t->a & 0xfff);
	r->vblk01 = (t->e & 0x3ff) << 12 | (t->d & 0x3ff);
	r->vblk23 = t->f & 0x3ff;
	r->vact = (half & 0xfff) << 12 | (half & 0xfff);
	r->hblk01 = (t->c * 2) & 0x3ff;
	r->hblk2 = 0;
	r->hact = (t->xres * 2) & 0xfff;
	/* the RGB timing words carry the size only */
	r->htiming = 0xffffff00u | (((t->xres >> 4) - 1) & 0xff);
	r->vtiming0 = 0x3f0000u | ((t->yres - 1) & 0xfff);
	r->vtiming1 = 0;
	r->polarity = 0;
	r->hv_ex = 0;
	r->spanel = 0;
}

/* Parallel RGB to the VGA DAC: Faraday's LCDHTIMING / LCDVTIMING layout, plus the high bits */
static inline void lcd200_rgb_regs(const struct lcd200_timing *t, struct lcd200_mode_regs *r)
{
	unsigned int hw = t->a - 1, hbp = t->b - 1, hfp = t->c - 1;
	unsigned int vw = t->d - 1, vbp = t->e, vfp = t->f;

	r->htiming = (hbp & 0xff) << 24 | (hfp & 0xff) << 16 | (hw & 0xff) << 8 |
		     (((t->xres >> 4) - 1) & 0xff);
	r->vtiming0 = (vfp & 0xff) << 24 | (vw & 0x3f) << 16 | ((t->yres - 1) & 0xfff);
	r->vtiming1 = vbp & 0xff;
	r->polarity = t->polarity;
	r->hv_ex = ((hw >> 8) & 3) | ((hfp >> 4) & 0x30) | (hbp & 0x300) |
		   ((vw << 4) & 0x3000) | ((vfp << 8) & 0x30000) | (((vbp - 1) << 12) & 0x300000);
	r->spanel = 0;
	r->ccir_param = r->ccir_res = r->field = r->vblk01 = r->vblk23 = 0;
	r->vact = r->hblk01 = r->hblk2 = r->hact = 0;
}

static inline void lcd200_mode_regs(const struct lcd200_timing *t, struct lcd200_mode_regs *r)
{
	if (t->tv)
		lcd200_tv_regs(t, r);
	else
		lcd200_rgb_regs(t, r);
}

/* ---- plane formats ---- */

/* the input modes of the vendor's ffb (VIM_*), what the framebuffers report */
enum lcd200_vim {
	LCD200_VIM_YUV422 = 0,
	LCD200_VIM_YUV420 = 1,
	LCD200_VIM_ARGB8888 = 16,
	LCD200_VIM_RGB888 = 17,
	LCD200_VIM_RGB565 = 18,
	LCD200_VIM_RGB555 = 19,
	LCD200_VIM_RGB444 = 20,
	LCD200_VIM_RGB8 = 21,
	LCD200_VIM_ARGB1555 = 22,
	LCD200_VIM_RGB1BPP = 23,
	LCD200_VIM_RGB2BPP = 24,
	LCD200_VIM_RGB4BPP = 25,
};

/* the API's infmt as a VIM */
static inline int lcd200_infmt_vim(int infmt)
{
	static const signed char v[LCD200_INFMT_MAX] = {
		LCD200_VIM_YUV422, LCD200_VIM_ARGB8888, LCD200_VIM_RGB888, LCD200_VIM_RGB565,
		LCD200_VIM_ARGB1555, LCD200_VIM_RGB1BPP, LCD200_VIM_RGB2BPP, LCD200_VIM_RGB4BPP,
		LCD200_VIM_RGB8,
	};

	return infmt >= 0 && infmt < LCD200_INFMT_MAX ? v[infmt] : -1;
}

static inline int lcd200_vim_infmt(int vim)
{
	int i;

	for (i = 0; i < LCD200_INFMT_MAX; i++)
		if (lcd200_infmt_vim(i) == vim)
			return i;
	return -1;
}

static inline unsigned int lcd200_vim_bpp(int vim)
{
	switch (vim) {
	case LCD200_VIM_ARGB8888:
	case LCD200_VIM_RGB888:
		return 32;
	case LCD200_VIM_YUV422:
	case LCD200_VIM_RGB565:
	case LCD200_VIM_ARGB1555:
		return 16;
	case LCD200_VIM_RGB8:
		return 8;
	case LCD200_VIM_RGB4BPP:
		return 4;
	case LCD200_VIM_RGB2BPP:
		return 2;
	case LCD200_VIM_RGB1BPP:
		return 1;
	default:
		return 0;
	}
}

/*
 * IMG_FMT (0x318): plane p's format code in [4p+3:4p], and for ARGB1555
 * 1 in [25+2p:24+2p]. Returns the new word, or ~0 for a format the
 * controller does not have (YUV420, RGB555, RGB444).
 */
static inline unsigned int lcd200_img_fmt(unsigned int word, int plane, int vim)
{
	int code, ext = 0;

	switch (vim) {
	case LCD200_VIM_YUV422:		code = 8; break;
	case LCD200_VIM_ARGB8888:	code = 6; break;
	case LCD200_VIM_RGB888:		code = 5; break;
	case LCD200_VIM_RGB565:		code = 4; break;
	case LCD200_VIM_RGB8:		code = 3; break;
	case LCD200_VIM_ARGB1555:	code = 7; ext = 1; break;
	case LCD200_VIM_RGB1BPP:	code = 0; break;
	case LCD200_VIM_RGB2BPP:	code = 1; break;
	case LCD200_VIM_RGB4BPP:	code = 2; break;
	default:			return ~0u;
	}
	word &= ~(0xfu << (4 * plane) | 3u << (24 + 2 * plane));
	return word | (unsigned int)code << (4 * plane) | (unsigned int)ext << (24 + 2 * plane);
}

/*
 * Colour management (0x400..0x40c), as the vendor's flcd200 writes it
 * (flcd200-pip pip_set_iq(), flcd200-drv's brightness / saturation / hue /
 * sharpness / contrast proc files):
 *   0x400  [7:0] brightness, sign (bit 7) and magnitude (-127..127);
 *          [13:8] saturation 0..63, 32 unchanged
 *   0x404  hue: [13:8] |cos| and bit 14 its sign, [5:0] |sin| and bit 6
 *          its sign, in 32nds (32, 0: unchanged)
 *   0x408  sharpness: [19:16] K0, [23:20] K1, [7:0] threshold 0, [15:8]
 *          threshold 1
 *   0x40c  contrast: [20:16] slope 1..31 in quarters (4 unchanged), [11:0]
 *          |slope * 128 - 512| and bit 12 set when it is positive: the
 *          offset that keeps mid grey (128) where it is
 * Each comes with the mask the vendor writes it through.
 */
#define LCD200_CM0_BRIGHT_MASK	0xffu
#define LCD200_CM0_SAT_MASK	0x3f00u
#define LCD200_CM1_MASK		0x7fffu
#define LCD200_CM2_MASK		0xffffffu
#define LCD200_CM3_MASK		0x1fffffu

static inline unsigned int lcd200_sign_mag(int v, unsigned int bits)
{
	unsigned int m = v < 0 ? -v : v;

	return (m & ((1u << bits) - 1)) | (v < 0 ? 1u << bits : 0);
}

static inline unsigned int lcd200_cm0(int brightness, unsigned int saturation)
{
	return (saturation & 0x3f) << 8 | lcd200_sign_mag(brightness, 7);
}

static inline unsigned int lcd200_cm1(int cos_val, int sin_val)
{
	return lcd200_sign_mag(cos_val, 6) << 8 | lcd200_sign_mag(sin_val, 6);
}

static inline unsigned int lcd200_cm2(unsigned int k0, unsigned int k1, unsigned int th0,
				      unsigned int th1)
{
	return (k1 & 0xf) << 20 | (k0 & 0xf) << 16 | (th1 & 0xff) << 8 | (th0 & 0xff);
}

static inline unsigned int lcd200_cm3(unsigned int contrast)
{
	int off = (int)(contrast & 0x1f) * 128 - 512;

	return (contrast & 0x1f) << 16 | (off > 0 ? 1u << 12 : 0) |
	       ((off < 0 ? -off : off) & 0xfff);
}

/* the fields back, as the vendor's pip_get_iq() and proc files read them */
static inline int lcd200_cm_brightness(unsigned int cm0)
{
	return cm0 & 0x80 ? -(int)(cm0 & 0x7f) : (int)(cm0 & 0x7f);
}

static inline unsigned int lcd200_cm_saturation(unsigned int cm0)
{
	return (cm0 >> 8) & 0x3f;
}

static inline int lcd200_cm_cos(unsigned int cm1)
{
	int m = (cm1 >> 8) & 0x3f;

	return cm1 & (1u << 14) ? -m : m;
}

static inline int lcd200_cm_sin(unsigned int cm1)
{
	int m = cm1 & 0x3f;

	return cm1 & (1u << 6) ? -m : m;
}

#define LCD200_GAMMA(c)		(0x600 + 0x100 * (c))	/* R, G, B: 256 entries, four a word */
#define LCD200_CURSOR_COL(k)	(0x1200 + 4 * (k))	/* k 1..3: Y << 16 | Cb << 8 | Cr */
#define LCD200_CURSOR_DATA	0x1300			/* the 32x32 image, 64 words */
#define  LCD200_CURSOR_32	(1u << 29)		/* in LCD200_CURSOR_POS */
#define  LCD200_CURSOR_POS_ON	(1u << 28)		/* the vendor always sets it */
#define LCD200_CURSOR_SIZE	32

/*
 * The vendor's LCD210 gamma tables (R, G, B), its dev200_construct()'s
 * GammaTable: written on the RGB / VGA outputs (lcd200_ctrl_enable()).
 */
static const unsigned char lcd200_gamma_default[3][256] = {
	{
		0, 1, 3, 4, 6, 7, 8, 10, 11, 12, 13, 14, 15, 16, 17, 18,
		19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 32, 33,
		34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49,
		50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65,
		66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81,
		82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97,
		98, 99, 100, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112,
		113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128,
		129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144,
		145, 146, 147, 148, 149, 150, 151, 152, 153, 155, 156, 157, 158, 159, 160, 161,
		162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175, 176, 177,
		178, 179, 180, 181, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194,
		195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210,
		211, 212, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 223, 224, 225, 226,
		227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 238, 239, 240, 241,
		242, 243, 244, 245, 246, 247, 247, 248, 249, 250, 251, 252, 252, 253, 254, 255,
	},
	{
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
		16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 29, 30,
		31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46,
		47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62,
		63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78,
		79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94,
		95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110,
		111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126,
		127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142,
		143, 144, 145, 146, 147, 148, 149, 150, 151, 152, 153, 154, 155, 156, 157, 158,
		159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174,
		175, 176, 177, 178, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191,
		192, 193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207,
		208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 223,
		224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 235, 236, 237, 238,
		239, 240, 241, 242, 243, 244, 245, 246, 247, 249, 250, 251, 252, 253, 254, 255,
	},
	{
		0, 1, 3, 4, 6, 7, 8, 10, 11, 12, 13, 14, 15, 16, 17, 18,
		19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 32, 33,
		34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49,
		50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65,
		66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81,
		82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97,
		98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113,
		114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129,
		130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145,
		146, 147, 148, 149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 161,
		162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175, 176, 177,
		178, 179, 180, 181, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194,
		195, 196, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211,
		211, 212, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 223, 224, 225, 226,
		227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 238, 239, 240, 241,
		242, 243, 244, 245, 246, 247, 247, 248, 249, 250, 251, 252, 253, 253, 254, 255,
	},
};

/* four gamma entries from k as the register word (entry k in [7:0]) */
static inline unsigned int lcd200_gamma_word(const unsigned char *t, int k)
{
	return t[k] | t[k + 1] << 8 | t[k + 2] << 16 | (unsigned int)t[k + 3] << 24;
}

/* the cursor's place register, as the vendor's frame interrupt writes it */
static inline unsigned int lcd200_cursor_pos(int x, int y, int big)
{
	return ((unsigned int)x & 0xfff) << 16 | ((unsigned int)y & 0xfff) | LCD200_CURSOR_POS_ON |
	       (big ? LCD200_CURSOR_32 : 0);
}

/*
 * The 32x32 cursor image at 2 bits a pixel (8 bytes a line, the first pixel
 * in the first byte's top bits) as the 64 words of 0x1300.. the vendor
 * writes: the bytes taken big-endian, the left 16 pixels of lines 0..15 at
 * word r, their right 16 at 16 + r, lines 16..31 at 32 + r / 48 + r.
 */
static inline void lcd200_cursor_words(const unsigned char *img, unsigned int w[64])
{
	int r, h;

	for (r = 0; r < 32; r++)
		for (h = 0; h < 2; h++) {
			const unsigned char *b = img + r * 8 + h * 4;

			w[(r >= 16 ? 32 : 0) + h * 16 + (r & 15)] =
				(unsigned int)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
		}
}

/* palette RAM: entries 2n and 2n+1 share a word, the odd one in the high half */
static inline unsigned int lcd200_palette_word(unsigned int word, int index, unsigned int rgb565)
{
	int sh = (index & 1) * 16;

	return (word & ~(0xffffu << sh)) | (rgb565 & 0xffff) << sh;
}

#endif /* _VIDEOOUT_LCD200_LOGIC_H_ */
