// SPDX-License-Identifier: GPL-2.0
/*
 * NA51068's H.265 picture list and reduced copy for open_h26xdec: the
 * vendor h26xdec.ko 0x00102b00's default flow, AD and BIN of a picture
 * started together (FIFO), from the description in docs/h26xdec.md here.
 * The register image is NA51103's (h265_hw.c) with NA51068's words
 * changed. Hardware independent: also built on the host
 * (tests/h26xdec68_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "../../na51103/h26xdec/h265_hw.h"

#define W(off)	img[(off) / 4]

/*
 * kflow's ratio -> the vendor's code (0x120 [30:29]) and 0x1d0 [17:16]
 * (bit 16 a quarter of the width, bit 17 of the height; else a half)
 */
int h265d_sub_layout(u32 ratio, u32 w, u32 h, u32 ctb, u32 *word, u32 *out_fmt,
		     u32 *stride, u32 *lines)
{
	u32 code, mode, aw = (w + 63) & ~63u, ah = (h + 63) & ~63u;

	(void)ctb;
	switch (ratio) {
	case 2:
		code = 1;
		mode = 0;
		break;
	case 4:
		code = 2;
		mode = 3;
		break;
	case 8:		/* half the width, a quarter of the height */
		code = 0;
		mode = 2;
		break;
	case 16:	/* a quarter of the width, half the height */
		code = 3;
		mode = 1;
		break;
	default:
		return 0;
	}
	*stride = ((aw >> (mode & 1 ? 2 : 1)) + 15) & ~15u;
	*lines = ((ah >> (mode & 2 ? 2 : 1)) + 15) & ~15u;
	*out_fmt = 1u << 31 | code << 29;
	*word = 1 | mode << 16;
	return 1;
}

/* NA51103's image, then the words NA51068 sets otherwise */
static void h265_build_image68(u32 img[H265_IMG_WORDS], const struct h265_pic_cfg *c, int bin)
{
	int i;

	h265_build_image(img, c, bin);
	/* [30] AD/BIN FIFO without tiles, [31] slice NAL detection */
	W(0x010) = (W(0x010) & ~(3u << 30)) | (c->pps->tiles_enabled ? 0 : 1u << 30) | 1u << 31;
	/* column boundaries: 9 bits, no bit 9 words (0x01c [29:27], 0x208) */
	for (i = 0; i < 11; i++)
		W(0x01c + 4 * i) &= 0x07ffffff;
	W(0x0a0) = c->mbs_pa;
	W(0x0c4) = c->scaling_pa;
	W(0x0c8) = c->qp_pa;
	W(0x110) = c->mbs4_pa;
	if (!bin) {
		W(0x0dc) = 0;		/* only BIN interrupts */
		W(0x140) = W(0x144) = 0;
	} else {
		W(0x0dc) = 1;		/* done, no watchdog interrupt */
		W(0x124) = W(0x128) = W(0x12c) = 0;	/* no line cache */
		W(0x130) = 0x14000;
		W(0x134) = 0x16000;
		W(0x140) = W(0x144) = W(0x148) = W(0x14c) = 0;
		W(0x1e0) = 0;
		W(0x208) = W(0x20c) = W(0x210) = 0;
	}
}

/* the words each stage's part of the list writes, [first, last] */
static const u16 ad_words68[][2] = {
	{ 0x004, 0x094 }, { 0x0a0, 0x0a0 }, { 0x0c8, 0x0e0 }, { 0x0ec, 0x0ec },
	{ 0x0f4, 0x0fc }, { 0x104, 0x104 }, { 0x110, 0x114 }, { 0x120, 0x12c },
};
static const u16 bin_words68[][2] = {
	{ 0x004, 0x0d4 }, { 0x0dc, 0x0e0 }, { 0x0ec, 0x0ec }, { 0x0f4, 0x0fc },
	{ 0x104, 0x114 }, { 0x120, 0x150 }, { 0x1d0, 0x1dc }, { 0x1fc, 0x200 },
};

void h265_build_ll(struct h26xd_ll *ll, const struct h265_pic_cfg *c, u32 cache_word, u8 slot)
{
	u32 img[H265_IMG_WORDS];
	int tiles = c->pps->tiles_enabled;
	unsigned int i;
	u32 off;

	(void)slot;		/* one read-back slot: 0 */
	h26xd_ll_write(ll, H26XD_CORE_CTRL, 0x300000);
	h26xd_ll_write(ll, H26XD_AUX_MODE, 0);
	h26xd_ll_write(ll, H265_BIN_BASE, H265_STS_MASK);
	h26xd_ll_write(ll, H265_AD_BASE, H265_STS_MASK);
	h26xd_ll_write(ll, H265_AD_BASE + 0x130, 0x30080);	/* SRAM sleep control */
	h26xd_ll_write(ll, H265_BIN_BASE + 0x204, 0x30080);
	h265_build_image68(img, c, 0);
	for (i = 0; i < sizeof(ad_words68) / sizeof(ad_words68[0]); i++)
		for (off = ad_words68[i][0]; off <= ad_words68[i][1]; off += 4)
			h26xd_ll_write(ll, H265_AD_BASE + off, W(off));
	if (tiles) {
		/* in sequence: AD, its bin length, then BIN */
		h26xd_ll_write(ll, H265_AD_BASE, 1);
		h26xd_ll_poll_clear(ll, H265_AD_BASE, 1);
		h26xd_ll_write(ll, H265_AD_BASE, 0xe);
		h26xd_ll_link_next(ll);
		h26xd_ll_special(ll, H26XD_LL_OP_SPECIAL_READ, H265_AD_BIN_LEN, 0);
	}
	h265_build_image68(img, c, 1);
	for (i = 0; i < sizeof(bin_words68) / sizeof(bin_words68[0]); i++)
		for (off = bin_words68[i][0]; off <= bin_words68[i][1]; off += 4) {
			if (off == 0x0ec) {
				if (tiles)
					h26xd_ll_special(ll, H26XD_LL_OP_SPECIAL_WRITE,
							 H265_BIN_BASE + off, 0);
				continue;
			}
			h26xd_ll_write(ll, H265_BIN_BASE + off, W(off));
		}
	h26xd_ll_write(ll, 0x001c, cache_word);
	h26xd_ll_write(ll, 0x0020, cache_word);
	h26xd_ll_write(ll, 0x0010, 0x3302f);
	h26xd_ll_write(ll, 0x0014, 0x3302f);
	h26xd_ll_write(ll, H265_BIN_BASE, 1);
	h26xd_ll_poll_clear(ll, H265_BIN_BASE, 1);
	if (!tiles) {
		/* together: AD feeds BIN through the FIFO */
		h26xd_ll_write(ll, H265_AD_BASE, 1);
		h26xd_ll_poll_clear(ll, H265_AD_BASE, 1);
		h26xd_ll_write(ll, H265_AD_BASE, 0xe);
	}
	h26xd_ll_write(ll, H265_BIN_BASE, 6);
	h26xd_ll_end(ll);
}
