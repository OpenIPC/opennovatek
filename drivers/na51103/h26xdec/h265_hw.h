/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 H.265 decoder hardware interface of open_h26xdec: the per-picture
 * register image (ST_HEVC_REG of the NA51068 SDK's GPL hevc_resmgr.h, the
 * same layout for the AD stage at 0x2000 and the BIN stage at 0x2800),
 * the tables it points at and the picture's link list. Description in
 * docs/h26xdec.md. Hardware independent; built on the host by
 * tests/h26xdec_test.c.
 */
#ifndef _H26XDEC_H265_HW_H_
#define _H26XDEC_H265_HW_H_

#include "h265_ps.h"
#include "h26xd_hw.h"

#define H265_AD_BASE		0x2000
#define H265_BIN_BASE		0x2800
#define H265_IMG_WORDS		(0x214 / 4)
#define H265_STS_MASK		0x01530000	/* status bits, write 1 to clear */
#define H265_STS_DONE		(1u << 16)
#define H265_STS_BIN_END	(1u << 20)
#define H265_STS_TIMEOUT	(1u << 22)
#define H265_AD_ERR		0x211c
#define H265_AD_BIN_LEN		0x20e4

/* in-memory tables */
#define H265_BS_TABLE_SIZE	0x204
#define H265_SCALING_SIZE	1000
#define H265_RPIC_SIZE		0x100
#define H265_MCINFO_SIZE	0x140
#define H265_RLIST_SIZE		0x18
#define H265_BS_CHUNK		0x80000

struct h265_ref {
	s32 poc;
	u32 mv, y, uv;
	u32 stride;
	u8 long_term;
};

/* everything one picture needs */
struct h265_pic_cfg {
	const struct h265_sps *sps;
	const struct h265_pps *pps;
	const struct h265_slice *sh;
	s32 poc;
	/* buffers */
	u32 y, uv, mv, stride;		/* stride: the hardware line offset */
	u32 bs_table_pa, scaling_pa, rpic_pa, mcinfo_pa, rlist_pa;
	u32 cmd_pa;			/* AD -> BIN command area (CABAC buffer start) */
	/* NA51068 (H26XD_CHIP_H265_FIFO): its work areas, 0x0a0, 0x110, 0x0c8 */
	u32 mbs_pa, mbs4_pa, qp_pa;
	u32 bin_pa, bin_size;		/* CABAC data */
	u32 au_size;			/* eced_max_dec_len */
	u32 ad_dma_conf;		/* the previous picture's BIN dma_conf (bit 19 cleared) */
	u32 wd_load;
	/* references, in rpic order, and the lists as rpic indices */
	const struct h265_ref *refs;
	int n_refs;
	const int *temp0, *temp1;	/* RefPicListTemp0/1 (NumPicTotalCurr entries) */
	int n_temp;
	s32 best;			/* rpic index of the nearest reference, -1 none */
	/* reduced copy */
	u32 sub_word, sub_y, sub_uv, sub_stride;	/* sub_word: 0x1d0 */
	u32 out_fmt;			/* 0x120 */
};

/* the register image words software sets (index = offset / 4) */
void h265_build_image(u32 img[H265_IMG_WORDS], const struct h265_pic_cfg *c, int bin);
u32 h265_dma_conf_bin(const struct h265_sps *sps, const struct h265_pps *pps);
/* the reference picture table, MC info, lists; returns the cache-index word */
u32 h265_build_rpic(u8 *rpic, u8 *mcinfo, u32 *rlist, const struct h265_pic_cfg *c);
/* the bitstream table: from slice_pa, size bytes; a second piece (wrap) with pa2/len2 */
void h265_build_bs_table(u32 *tbl, u32 slice_pa, u32 size, u32 pa2, u32 len2);
/* scaling lists, 1000 bytes (only used with scaling_list_enabled) */
void h265_build_scaling(u8 *tbl, const struct h265_sps *sps, const struct h265_pps *pps);
/* one picture: AD, wait, bin length read-back, BIN, start, end */
void h265_build_ll(struct h26xd_ll *ll, const struct h265_pic_cfg *c, u32 cache_word, u8 slot);
/*
 * the reduced copy for kflow's ratio of a w x h picture (CTBs of ctb
 * samples): 0x1d0, the 0x120 bits, its line offset and lines; 0 when the
 * chip has no copy for that ratio
 */
int h265d_sub_layout(u32 ratio, u32 w, u32 h, u32 ctb, u32 *word, u32 *out_fmt,
		     u32 *stride, u32 *lines);

#endif
