/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The hardware-independent part of a channel: sequence set-up, memory
 * layout, picture order, the headers and the register image of a
 * picture, the link-list commands, the report.  No kernel calls: it
 * builds on the host for tests/kdrv_venc_test.c.
 */
#ifndef _VENC_CODEC_H_
#define _VENC_CODEC_H_

#include "venc_hdr.h"
#include "venc_reg.h"

/* the report (VENC_REPORT, or the link list's dump), word indexes */
#define RPT_CYCLES		0
#define RPT_SCD			5	/* [31:16] blocks with motion */
#define RPT_BS_LEN		6
#define RPT_BS_CHKSUM		7
#define RPT_RRC_BITS		10
#define RPT_FRM_COST_LSB	14	/* row RC: cost, complexity (4 words) */
#define RPT_QP_SUM		20
#define RPT_RRC_COEFF		21	/* row RC reference coefficients */
#define RPT_AQ_ACT		23
#define RPT_INTER		59
#define RPT_SKIP		60
#define RPT_MERGE		61
#define RPT_INTRA4		62
#define RPT_INTRA8		63
#define RPT_INTRA16		64
#define RPT_INTRA32		65
#define RPT_CU64		66
#define RPT_CU32		67
#define RPT_CU16		68

/* what SET_INIT asks for, in this driver's terms */
struct venc_cfg {
	u32 codec;		/* VENC_CODEC_H264 / VENC_CODEC_H265 */
	u32 width, height;	/* source size; width a multiple of 16 is coded as is */
	u32 gop;		/* 0: one IDR, then P only */
	u32 profile_idc, level_idc, cabac;
	u32 init_i_qp, init_p_qp, min_i_qp, max_i_qp, min_p_qp, max_p_qp;
	s32 cb_qp_ofs, cr_qp_ofs;
	u32 disable_db;
	s32 db_alpha, db_beta;
	u32 sao_en, sao_luma, sao_chroma;
	u32 fast_search, gray, hw_padding;
	u32 frame_rate;		/* frames / 1000 s */
	u32 vui_en, sar_w, sar_h, video_format, full_range;
	u32 colour_primaries, transfer, matrix, timing_en;
	/* temporal layers and the long-term reference (as h26x*enc_set_feature leaves them) */
	u32 svc;		/* 0 off, 1 two layers, 2 three */
	u32 ltr_interval;	/* 0 off, else < gop */
	u32 ltr_pre_ref;	/* 1: key P pictures refresh the long-term picture */
	u32 multi_layer;	/* H.265: temporal sub-layers in the VPS/SPS and NAL headers */
	/*
	 * Rotation (FUNC_CFG0 [10:9]): 1 counter-clockwise, 2 clockwise, 3 as
	 * the vendor accepts it (size not transposed).  width / height above
	 * are the coded picture's: for 1 and 2 the source's transposed.
	 */
	u32 rotate;
};

/* the source's width / height of a set-up (the coded size transposed back) */
static inline u32 venc_src_width(const struct venc_cfg *c)
{
	return c->rotate == 1 || c->rotate == 2 ? c->height : c->width;
}

static inline u32 venc_src_height(const struct venc_cfg *c)
{
	return c->rotate == 1 || c->rotate == 2 ? c->width : c->height;
}

/*
 * A compressed (SCE) source line: 3 bytes for every 4 pixels of the
 * width rounded up to 32 (the capture's DMA_CW).  HDAL sizes the line
 * offset of a YUV420 SCE buffer to it, rounded up to 16.
 */
static inline u32 venc_sce_line(u32 width)
{
	return ((width + 31) & ~31u) * 3 / 4;
}

/*
 * Frame buffer indexes, the vendor's (h264/h265Enc_modifyRefFrm): the
 * short-term buffer, the long-term one, the second short-term one (three
 * layers), and "not a reference" (no reconstruction written; it aliases
 * ST0 as in the vendor's layout).
 */
#define VENC_FB_ST0		0
#define VENC_FB_LT		1
#define VENC_FB_ST1		2
#define VENC_FB_NONREF		3
#define VENC_FB_IDX		4
#define VENC_FB_MAX		3	/* frame buffers at most */

/* frame buffers a set-up takes: 1 + (3 layers) + (long-term) */
static inline u32 venc_fb_count(u32 svc, u32 ltr)
{
	return 1 + (svc == 2) + (ltr != 0);
}

#define VENC_RRC_LEVELS		6

/* the channel's working memory (frame buffers and the engine's side buffers) */
/*
 * A channel's working memory: nfb frame-buffer blocks of fb_stride bytes
 * (each its reconstruction, side info and co-located MVs, fb_size bytes
 * used: what the vendor takes a reference-pool buffer for), then the
 * channel's own buffers (H.265 aux, row RC) from ext_off.  Offsets as
 * one allocation of total bytes; the blocks may live apart (venc_ctx).
 */
struct venc_layout {
	u32 nfb;		/* frame buffers */
	u32 rec_y[VENC_FB_MAX], rec_c[VENC_FB_MAX];	/* reconstruction / reference */
	u32 side[VENC_FB_MAX];	/* side info of each */
	u32 colmv[VENC_FB_MAX];	/* co-located MVs of each (H.264 uses [0]'s) */
	u32 rec_lofs;		/* bytes */
	u32 fb_size, fb_stride;
	u32 ext_off, ext_size;
	u32 aux;
	u32 rrc[VENC_RRC_LEVELS][2];	/* [frame level][write/read] */
	u32 total;
};

/* the small control block (driver-written, DMA-coherent) */
#define VENC_CTL_HDR		0x0000	/* seq + slice headers */
#define VENC_CTL_HDR_SIZE	0x1000
#define VENC_CTL_BSDMA		0x1000	/* the BSDMA list, 1 + 2 * (slices + 1) words */
#define VENC_CTL_NAL_LEN	0x1400	/* the engine's NAL length report */
#define VENC_CTL_REPORT		0x1800	/* link-list report dump, 85 words */
#define VENC_CTL_LL		0x1a00	/* the link list, <= 0xc00 */
#define VENC_LL_WORDS		768
#define VENC_CTL_IMG		0x2600	/* the register image */
#define VENC_CTL_SIZE		(VENC_CTL_IMG + VENC_IMG_WORDS * 4)

/* an OSG window, as the vendor keeps it (h26xenc_set_osg_win_param) */
struct venc_osg_win {
	u8 enable, type, mode, uv_type;
	u16 width, height, lofs_words;	/* line offset in words */
	u32 addr;			/* the graphic, physical */
	u16 x, y;
	u8 bg_alpha, fg_alpha, mask_type, mask_bd;
	u8 mask_y0, mask_y1, mask_cb, mask_cr;
	s8 qp;
	u8 key_en, key_alpha_en, key_a, key_r, key_g, key_b;
};

/* a mask window (h26xenc_set_mask_win_param) */
struct venc_mask_win {
	u8 enable, mosaic, pal_sel, line_hit;
	u16 alpha;			/* 256 for 0, else 255 - alpha */
	u16 pt[8];			/* x0 y0 x1 y1 x2 y2 x3 y3 */
};

#define VENC_OSG_WINS		8
#define VENC_MASK_WINS		8

struct venc_overlay {
	int osg_used, mask_used;	/* programmed once something was set */
	u8 chroma_alpha;		/* OSG init: ChromaAlpha */
	u8 rgb2yuv[9];
	struct venc_osg_win osg[VENC_OSG_WINS];
	u8 mosaic_w, mosaic_h;
	u8 pal_y[8], pal_cb[8], pal_cr[8];
	struct venc_mask_win mask[VENC_MASK_WINS];
};

/* row-level rate control (h26xEnc_setRowRcCfg / wrapRowRcPicUpdate) */
struct venc_rowrc {
	u32 enable;
	u8 pred_wt[2], scale, qp_range[2], qp_step[2];	/* [I/P] */
	u8 min_qp[2], max_qp[2], nd_range, nd_step;
	u8 min_cost_th, zero_bit;
	u16 idx_start;
	/* per frame level, from the last report */
	u32 cost[VENC_RRC_LEVELS][4];
	u16 coeff[VENC_RRC_LEVELS][2];
	s32 bias[VENC_RRC_LEVELS];
};

/* adaptive quantisation (h26xEnc_setAqCfg) */
struct venc_aq {
	u32 enable, mode;
	u8 ic2, i_str, i_str32, i_str16, p_str, p_str32, p_str16;
	s8 max_dqp, min_dqp;
	u8 aslog2, depth, plane_x, plane_y;
	s16 th[30];
};

/* ROI windows (h26xEnc_wrapRoiCfg), in 16x16 blocks */
#define VENC_ROI_WINS		10
struct venc_roi {
	u8 enable, mode;
	s8 qp;
	u16 x, y, x_end, y_end;
};

/* user QP map (h26xEnc_wrapUsrQpCfg) */
struct venc_qpmap {
	u32 enable, addr, lofs;	/* physical address, line offset in bytes */
};

/* gradual decoder refresh: intra rows swept over the pictures (h26xEnc_wrapGdrCfg) */
struct venc_gdr {
	u32 enable, next;	/* next: the picture the next sweep starts at */
	u16 period, number, start;
	u8 qp_en, qp;
};

/*
 * Picture order state, the vendor's: H.264 h264Enc_encSliceHeader /
 * modifyRefFrm / updatePicCfg, H.265 h265Enc_preparePicCfg / modifyRefFrm /
 * updateLtPOC / updatePicCnt (port of the NS02501 SDK's h264enc_int.c and
 * h265enc_int.c, as NA51103's binary has them).
 */
struct venc_order {
	u32 fb[VENC_FB_IDX];	/* index to frame buffer */
	u32 rec, ref;		/* this picture's VENC_FB_* */
	u32 label;		/* SVC label (0 the base layer) */
	u32 last_rec_lt;
	u32 kp;			/* a key P picture (refers to the long-term one) */
	/* H.264 */
	s32 poc, ref_poc;	/* sPoc (masked to log2_max_poc), sPoc % ltr_interval */
	u32 frame_num, idr_id, nri;
	/* H.265 */
	s32 ipoc;		/* POC, not masked */
	u32 nth, layer_cnt, tid, rps_idx, used_lt, layers;
	s32 poc_lt;		/* the long-term picture's POC, -1 none */
	s32 tid1x, tid2x, tid4x, tidlt;
	u32 en2x, en4x, enlt, lt_refresh;
	s32 fb_poc[VENC_FB_IDX], fb_colpoc[VENC_FB_IDX];
	u32 fb_lt[VENC_FB_IDX], fb_intra[VENC_FB_IDX], col_ref_lt;
	s32 dist;		/* co-located MV distance scale */
};

/*
 * TMNR, the engine's temporal / spatial noise reduction of the source
 * (h26xEnc_wrapTmnrCfg / wrapTmnrInitCfg / wrapTmnrFirstFrame /
 * wrapDitherCfg): the vendor's parameter block (its enc tmnr defaults,
 * `gTMNRDefaultParamSet` 1), its reference compression tables and the
 * dithering.  Fields the KDRV parameters do not reach keep the vendor's
 * names-less defaults and are named after their register bits.
 */
struct venc_tmnr {
	u32 given;		/* programmed once VDOENC_SET_TMNR_* was called */
	u32 enable;
	u32 cnt;		/* pictures since the last set: 0 is the first frame */
	u32 mot, y, c;		/* buffers, physical (0: none) */
	/* 0x1000 */
	u8 luma_dn, chroma_dn, small_vib, cw2d, cw3d, blur, avoid_y, avoid_c;
	u8 r1000_16, r1000_24;
	/* 0x1004, 0x1094 */
	u8 y_k1, y_k2, c_k1, c_k2, y_th2_k1, y_th2_k2, r1098[2];
	/* 0x1008 */
	u8 r1008_1, r1008_2, r1008_3, r1008_4, r1008_6, r1008_7, r1008_8, r1008_9;
	u8 cmpr16, cmpr17, ref_cmpr;
	/* 0x100c */
	u8 y3d, c3d, y2d, c2d;
	u16 y_base[8], y_std[8], y_coefb[8];
	u8 y_coefa[8];
	u16 cb_mean[8], cb_std[8], cr_mean[8], cr_std[8];
	u8 lut_y_2d[4], lut_y_3d1[4], lut_y_3d2[4], lut_c_2d[4], lut_c_3d[4];
	/* 0x10cc, 0x10ec, 0x10f0 */
	u8 fcs_en, fcs_str, fcs_th;
	u8 init[4];
	u8 r10f0_14, r10f0_15, err_comp;
	/* reference compression (gEncTmnrYccCfg) */
	u8 ycc_q[8], ycc_t[16];
	u16 ycc_a, ycc_b;
	u8 ycc_c, ycc_d, ycc_e;
	/* dithering (gEncTmnrDitheringCfg) */
	u8 dith_en, dith_y, dith_cb, dith_cr;
	u32 dith_seed[2];
#ifdef VENC_TMNR_CHIP_FIELDS	/* another chip's TMNR block (VENC_CHIP_HDR) */
	VENC_TMNR_CHIP_FIELDS
#endif
};

/* bytes of TMNR buffers (h26xEnc_queryTmnrPaBufSize) */
u32 venc_tmnr_size(u32 codec, u32 width, u32 height, u32 ycc, u32 gray);
/* the vendor's defaults; keeps given/enable/buffers */
void venc_tmnr_defaults(struct venc_tmnr *t);
/* the buffers in one block at pa */
void venc_tmnr_place(struct venc_tmnr *t, u32 codec, u32 width, u32 height,
		     u32 gray, u32 pa);

struct venc_ctx {
	struct venc_order ord;
	struct venc_tmnr *tmnr;	/* the channel's, or NULL */
	struct venc_gdr gdr;
	u32 slice_rows;		/* MB / CTB rows a slice, 0: one slice */
	struct venc_roi roi[VENC_ROI_WINS];
	struct venc_qpmap qpmap;
	struct venc_rowrc rrc;
	struct venc_aq aq;
	u32 rc_pred_bits;	/* this picture's target from rate control, 0 none */
	u32 rc_level;		/* its frame level (0 I, 1 key P, 2 P) */
	struct venc_cfg cfg;
	const struct venc_overlay *ov;	/* the channel's, or NULL */
	u32 cbcr_iv;		/* the vendor's SourceCbCrIv (1) */
	struct venc_seq seq;
	struct venc_layout lay;
	u32 work_pa;		/* base of the layout, as one allocation */
	/* or, with split, where each frame-buffer block and the rest are */
	bool split;
	u32 fb_pa[VENC_FB_MAX], ext_pa;
	u8 seq_hdr[VENC_SEQ_HDR_MAX];
	u32 seq_len, vps_len, sps_len, pps_len;
	/* picture order */
	u32 pic_cnt;		/* pictures coded since set-up */
	u32 gop_pos;		/* pictures since the last IDR */
	u32 idr_cnt;
	u32 force_idr;
	u32 rrc_flip[VENC_RRC_LEVELS];	/* the RRC buffer pair each frame level writes next */
};

/* a picture's buffers, physical */
struct venc_io {
	u32 src_y, src_c, src_y_lofs, src_c_lofs;	/* bytes */
	u32 src_cmpr;		/* SCE: both planes compressed (FUNC_CFG0 bits 2, 3) */
	u32 bs, bs_size;
	u32 ctl_pa;		/* the control block */
	u8 *ctl_va;
};

struct venc_picinfo {
	u32 type, qp, slices;
	u32 kp;			/* key P: KDRV_VODENC_KP_SLICE */
	u32 svc_label;
	u32 hdr_len;		/* bytes ahead of the slice data */
	u32 seq_len, vps_len, sps_len, pps_len;	/* 0 unless IDR */
};

struct venc_result {
	u32 bs_len;
	u32 avg_qp;
	u32 motion_ratio;	/* % */
	u32 inter, skip, merge, intra4, intra8, intra16, intra32;
	u32 cu64, cu32, cu16;
	u32 cycles;
};

/* checks cfg, fills ctx->seq and the parameter sets; 0 or -errno-like < 0 */
int venc_ctx_init(struct venc_ctx *c, const struct venc_cfg *cfg);
/* the layout for a size, and the memory it takes (both codecs' maximum) */
void venc_layout(struct venc_layout *l, u32 codec, u32 width, u32 height, u32 nfb);
/*
 * The vendor's sizes (h264/h265Enc_queryPaMemSize of the chip's driver):
 * a reference frame buffer of a channel coding width x height, as
 * h26xenc_start_job takes it from the reference pool, and
 * VDOENC_GET_MEM_SIZE's answer (h26xenc_get_mem_size; tile: its
 * tile_mode_en, NA51103 only).
 */
u32 venc_ref_size(u32 codec, u32 width, u32 height);
/* frame-buffer block k's address (k == nfb: the rest's) */
u32 venc_fb_addr(const struct venc_ctx *c, u32 k);
u32 venc_vendor_mem_size(u32 width, u32 height, u32 tile);
/*
 * VDOENC_GET_MEM_SIZE: the vendor's for one frame buffer, times the
 * frame buffers of svc / ltr, at least what this driver's blocks take
 * (either codec, either orientation).
 */
u32 venc_mem_size(u32 width, u32 height, u32 svc, u32 ltr, u32 tile);

/*
 * The reference pool's choices (the driver keeps the pool and its locks):
 * an entry's size, its user (channel id + 1, 0 free) and the size that
 * user took it for.
 */
struct venc_pool_ent {
	u32 size, need;
	u8 owner;
};
/* the smallest free entry of at least need bytes, or -1 */
int venc_pool_pick(const struct venc_pool_ent *e, int n, u32 need);
/*
 * When none is free: the users holding an entry of at least need bytes
 * that they took for less than need (allocate_buffer_from_mem_pool's
 * second pass forces those whose entry is larger than what they took it
 * for to give theirs back; a user that needs as much keeps it here, or
 * two would take turns), not self (id + 1), each once, the one wasting
 * most (entry size over its need) first. Returns how many were put in
 * users[] (ids + 1, at most max).
 */
int venc_pool_victims(const struct venc_pool_ent *e, int n, u32 need, u8 self,
		      u8 *users, int max);
/*
 * A picture's source against the set-up, as kdrv_videoenc_trigger takes
 * it: line offsets a multiple of 4, the luma one at least a source line
 * (a compressed one with cmpr).  0, or < 0.
 */
int venc_src_check(const struct venc_cfg *cfg, u32 y_lofs, u32 c_lofs, u32 cmpr);
/* the next picture's type; force_idr makes it an IDR */
u32 venc_next_type(const struct venc_ctx *c);
/*
 * What rate control is told about the next picture (h26xEnc_getRcQuant):
 * a long-term (key) picture, and the SVC label of a P picture.
 */
void venc_rc_hint(const struct venc_ctx *c, u32 type, u32 *ltr_frame, u32 *svc_label);
/*
 * Headers, BSDMA list and register image of the next picture into the
 * control block.  Returns 0, or < 0 if the headers do not fit.
 */
int venc_prepare(struct venc_ctx *c, const struct venc_io *io, u32 type,
		 u32 qp, struct venc_picinfo *pi);
/* the picture is done (or failed): advance the picture order */
void venc_done(struct venc_ctx *c, u32 type, int ok);
/* the link list of one job from the image; returns its length in words */
u32 venc_ll_build(u32 *ll, const u32 *img, u32 job, u32 report_pa, u32 next_pa);
void venc_report_update(struct venc_ctx *c, const u32 *rpt, u32 type);
void venc_report(const struct venc_ctx *c, const u32 *rpt, u32 qp,
		 struct venc_result *r);

/* a window in pixels; 0, or < 0 if it does not fit */
int venc_roi_set(struct venc_ctx *c, u32 idx, u32 enable, u32 x, u32 y,
		 u32 w, u32 h, s32 qp, u32 mode);
void venc_gdr_set(struct venc_ctx *c, u32 enable, u32 period, u32 number);
void venc_rowrc_defaults(struct venc_rowrc *r, u32 codec);
void venc_rowrc_vendor(struct venc_rowrc *r);
void venc_aq_defaults(struct venc_aq *a);

/* OSG and mask, kept in the context and programmed with every picture */
void venc_overlay_defaults(struct venc_overlay *ov);
int venc_osg_set(struct venc_overlay *ov, u32 idx, const struct venc_osg_win *w);
void venc_osg_rgb_set(struct venc_overlay *ov, const u8 *rgb2yuv);
int venc_mosaic_set(struct venc_overlay *ov, u32 w, u32 h);
void venc_mask_pal_set(struct venc_overlay *ov, const u8 *y, const u8 *cb,
		       const u8 *cr);
int venc_mask_set(struct venc_overlay *ov, u32 idx, u32 enable, u32 mosaic,
		  u32 line_hit, u32 alpha, u32 pal_sel, const u32 *pt);
void venc_img_overlay(const struct venc_ctx *c, u32 *img);

/* register image helpers */
static inline u32 *venc_img_reg(u32 *img, u32 off)
{
	return &img[(off - VENC_IMG_START) / 4];
}
void venc_setf(u32 *img, u32 off, u32 val, u32 shift, u32 width);

#endif
