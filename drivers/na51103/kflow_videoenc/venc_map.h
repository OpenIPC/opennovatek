/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_videoenc: the hardware- and kernel-independent part -- em job
 * properties and the H.26x parameter set (h26x_param_set) turned into
 * kdrv settings, kdrv results turned into em properties. Builds on the
 * host for tests/kflow_videoenc_test.c.
 */
#ifndef _VENC_MAP_H_
#define _VENC_MAP_H_

#include <kflow_common/em.h>
#include <kflow_common/h26x_param.h>
#include <nvt_abi.h>
#include <kdrv_videoenc/kdrv_videoenc.h>
#include <kdrv_videojpeg/kdrv_videoenc_jpeg.h>

/* source formats the encoders take (em src_fmt, vpd buffer types) */
#define VENC_FMT_YUV420		0x10	/* NV12 */
#define VENC_FMT_YUV420_SCE	0x11	/* NA51103's compressed 4:2:0 */
#define VENC_FMT_YUV420_MB	0x12	/* 16x16 tiles (NA51068's JPEG source) */

/* a YUV420 SCE buffer's line offset for a width (HDAL's FORMAT_SIZE_YUV420_SCE) */
static inline unsigned int venc_sce_lofs(unsigned int w)
{
	return (((w + 31) / 32 * 3 + 1) / 2) * 16;
}

/* em property ids the encoders read */
#define VENC_PROP_SRC_FMT	0x001
#define VENC_PROP_SRC_DIM	0x003	/* w << 16 | h */
#define VENC_PROP_SRC_BG_DIM	0x004	/* the buffer's w << 16 | h: line offset, chroma */
#define VENC_PROP_SRC_FRM_RATE	0x008
#define VENC_PROP_FPS_RATIO	0x401
#define VENC_PROP_FLIP_ROT	0x403
#define VENC_PROP_SLICE_TYPE	0x809	/* in: 2 asks for an I picture */
#define VENC_PROP_FORCE_INTRA	0x80c	/* from a preprocess hook: 1 forces an IDR */
#define VENC_PROP_H26X_PARAM	0x810	/* address of an h26x_param_set (low 32 bits) */
#define VENC_PROP_H26X_PARAM_HI	0x811	/* its high 32 bits (the AArch64 build) */
#define VENC_PROP_RESTART	0x801
#define VENC_PROP_IMG_QUALITY	0x802	/* JPEG: quality 1..100 */
#define VENC_PROP_QUALITY	0x853	/* JPEG: rate control base quality (qp_value) */
#define VENC_PROP_BITRATE	0x907
#define VENC_PROP_VBR_MODE	0x908
#define VENC_PROP_MIN_QUALITY	0x909
#define VENC_PROP_MAX_QUALITY	0x90a
#define VENC_PROP_FR_BASE	0x90b
#define VENC_PROP_FR_INCR	0x90c
#define VENC_PROP_STREAM_SZ	0x700
#define VENC_PROP_STREAM_OFS	0x701

/*
 * The rate control block of this build's parameter set (80 bytes:
 * rc_mode, then 76), from what the vendor's kflow reads and logs: the
 * NA51068 SDK layouts with words added -- CBR and VBR: key P period, key
 * P / SVC layer 2, 3 / long-term weights, motion AQ, largest frame; EVBR
 * (which fills all 76 bytes): the SVC and long-term weights and largest
 * frame.
 */
struct venc_rc_common {
	unsigned int bitrate;		/* bits per second */
	unsigned int frame_rate_base;
	unsigned int frame_rate_incr;
	unsigned char init_i_qp, max_i_qp, min_i_qp;
	unsigned char init_p_qp, max_p_qp, min_p_qp;
	unsigned char pad[2];
	unsigned int static_time;
	int ip_weight;
};

struct venc_rc_cbr {			/* rc_mode 1 */
	struct venc_rc_common c;
	unsigned int key_p_period;
	int kp_weight, p2_weight, p3_weight, lt_weight;
	int motion_aq_str;
	unsigned int max_frame_size;
};

struct venc_rc_vbr {			/* rc_mode 2 */
	struct venc_rc_common c;
	unsigned int change_pos;
	unsigned int key_p_period;
	int kp_weight, p2_weight, p3_weight, lt_weight;
	int motion_aq_str;
	unsigned int max_frame_size;
};

struct venc_rc_fixqp {			/* rc_mode 3 */
	unsigned int frame_rate_base;
	unsigned int frame_rate_incr;
	unsigned char fix_i_qp, fix_p_qp;
};

struct venc_rc_evbr {			/* rc_mode 4 */
	struct venc_rc_common c;
	unsigned int key_p_period;
	int kp_weight;
	unsigned int still_frame_cnd;
	unsigned int motion_ratio_thd;
	int motion_aq_str;
	unsigned int still_i_qp, still_p_qp, still_kp_qp;
	int p2_weight, p3_weight, lt_weight;
	unsigned int max_frame_size;
};

#define VENC_RC_CBR		1
#define VENC_RC_VBR		2
#define VENC_RC_FIXQP		3
#define VENC_RC_EVBR		4

/* what a job's input properties say */
struct venc_h26x_in {
	unsigned int src_fmt;
	unsigned int src_dim;
	unsigned int src_frm_rate;
	unsigned int fps_ratio;
	uintptr_t param_addr;		/* kernel address: 0x810 | 0x811 << 32 */
	unsigned int force_idr;		/* the job asks for slice type I (usr_proc) */
};

/* changed[] bits: what needs setting again */
#define VENC_CHG_SRC		(1u << 0)	/* source format or size: full init */
#define VENC_CHG_PARAM		(1u << 1)	/* parameter set or rate: by update_mask */

/* a channel's view of its configuration */
struct venc_h26x_cfg {
	struct venc_h26x_in in;
	h26x_param_set ps;		/* the last parameter set applied */
	int have_ps;
	unsigned int changed;
	/* enc_buf_param, or derived from the size */
	unsigned int y_lofs, c_lofs, c_ofs;
	/* from the last init */
	unsigned int frame_rate;	/* fps x 1000 */
	unsigned int gop;
};

void venc_h26x_parse_props(struct venc_h26x_cfg *cfg, const struct video_property_t *p,
			   unsigned int max);
int venc_h26x_check(const struct venc_h26x_cfg *cfg, const h26x_param_set *ps,
		    const char **why);
unsigned int venc_h26x_update(struct venc_h26x_cfg *cfg, const h26x_param_set *ps);

/* parameter set -> kdrv; return 0 or -1 */
int venc_h26x_init(struct venc_h26x_cfg *cfg, KDRV_VDOENC_INIT *init);
int venc_h26x_rc(const struct venc_h26x_cfg *cfg, KDRV_VDOENC_SET_PARAM_ID *id,
		 void *buf, unsigned int size);
void venc_h26x_row_rc(const h26x_param_set *ps, KDRV_VDOENC_ROW_RC *r);
void venc_h26x_aq(const h26x_param_set *ps, KDRV_VDOENC_AQ *a);
void venc_h26x_roi(const h26x_param_set *ps, KDRV_VDOENC_ROI *r);
void venc_h26x_frame(const struct venc_h26x_cfg *cfg, const struct video_entity_job_t *job,
		     KDRV_VDOENC_PARAM *p);

/* kdrv result -> em output properties; returns the count (end mark not counted) */
unsigned int venc_h26x_result_props(const KDRV_VDOENC_RESULT *r, struct video_property_t *p,
				    unsigned int max);

/* JPEG */
struct venc_jpeg_rc {
	unsigned int enable;
	unsigned int bitrate;
	unsigned int base_qp;
	unsigned int max_quality;
	unsigned int min_quality;
	unsigned int vbr_mode;
	unsigned int frame_rate_base;
	unsigned int frame_rate_incr;
};

struct venc_jpeg_in {
	unsigned int src_fmt, src_dim, src_bg_dim, restart, quality, qp_value, rotate;
	struct venc_jpeg_rc rc;
};

void venc_jpeg_parse_props(struct venc_jpeg_in *in, const struct video_property_t *p,
			   unsigned int max);
int venc_jpeg_param(const struct venc_jpeg_in *in, const struct video_entity_job_t *job,
		    KDRV_VDOJPGE_PARAM *p, const char **why);
#ifdef VENC_OSG_ALPHA_8BIT
#define VENC_OSG_ALPHA_MAX	255
#else
#define VENC_OSG_ALPHA_MAX	7
#endif
unsigned char venc_osg_alpha(unsigned int a, int *clamped);
/*
 * The bytes an OSG window's picture spans from its address: height lines of
 * line_offset bytes, or of the picture's own width if that is wider (type:
 * 0 ARGB1555, 1 ARGB8888, 2 ARGB4444, 3 RGB565, 4..6 I1 / I2 / I4; any
 * other as four bytes a pixel). 0 for a picture the engine cannot take:
 * no width or height, or one past its 13-bit fields (VENC_OSG_DIM_MAX).
 */
#define VENC_OSG_DIM_MAX	8191
unsigned long long venc_osg_graph_bytes(unsigned int type, unsigned int width,
					unsigned int height, unsigned int line_offset);
void venc_jpeg_rc(const struct venc_jpeg_in *in, KDRV_VDOJPGE_RC *rc);
unsigned int venc_jpeg_result_props(const KDRV_VDOJPGE_RESULT *r, struct video_property_t *p,
				    unsigned int max);

#endif
