/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kdrv_vpe: the NA51103 VPE (video process engine: scaler, sharpen,
 * MRNR/TMNR noise reduction, privacy mask) driver's job interface, used
 * only by open_kflow_vpe.
 *
 * The names follow the vendor's kdrv_vpe (exports vpe_drv_ctl_put_job,
 * vpe_drv_ctl_chk_col, vpe_drv_ctl_log, vpe_drv_eng_get_chip_num,
 * vpe_drv_eng_get_eng_num, vpe_drv_sca_get_src_align_tab,
 * vpe_drv_sca_get_dst_align_tab) and the layout of the job structures
 * follows the GPL header of the same driver family in the NS02501 SDK
 * (k_driver/include/kdrv_videoprocess/vpe/vpe_drv_ctl.h, Novatek), with
 * NA51103's differences: four outputs, no line offsets (the picture width
 * is the line offset, UV follows Y), scaler algorithm and filter
 * coefficients per output, and the IQ blocks of this VPE (sharpen, MRNR,
 * TMNR, privacy mask). The structures are this driver's own ABI between
 * open_kdrv_vpe and open_kflow_vpe; the vendor's two modules cannot be
 * mixed with these.
 *
 * Plain C types: the header also builds on the host (tests/).
 */
#ifndef _KDRV_VIDEOPROCESS_KDRV_VPE_H_
#define _KDRV_VIDEOPROCESS_KDRV_VPE_H_

/* job and head status */
enum vpe_drv_sts {
	VPE_DRV_STS_IDLE = 0,
	VPE_DRV_STS_QUEUE,		/* queued, not started */
	VPE_DRV_STS_PROC,		/* in the engine */
	VPE_DRV_STS_PROC_END,		/* engine done, callback pending */
	VPE_DRV_STS_DONE,		/* done by the hardware */
	VPE_DRV_STS_FLUSH,		/* dropped by the driver (unload, stop) */
	VPE_DRV_STS_ERROR,		/* bad job, or engine timeout */
	VPE_DRV_STS_OK,			/* put_job: accepted */
	VPE_DRV_STS_QFULL,		/* put_job: queue full, try later */
	VPE_DRV_STS_MAX,
};

struct vpe_drv_roi {
	unsigned short x;
	unsigned short y;
	unsigned short w;
	unsigned short h;
};

/*
 * Picture formats (the vendor's kdrv enum: "422", "420SP", "420SCE",
 * "Y_SCE", "420HEVC", the 16x2 tile format, and "none").
 */
enum vpe_drv_fmt {
	VPE_DRV_YUV422 = 0,		/* in, out: packed 4:2:2 */
	VPE_DRV_YUV420_SP,		/* in, out: NV12, UV after Y */
	VPE_DRV_YUV420_SCE,		/* in, out: the decoder's compressed 4:2:0 */
	VPE_DRV_Y_SCE,			/* out */
	VPE_DRV_YUV420_HEVC,		/* out */
	VPE_DRV_YUV420_16X2,		/* in */
	VPE_DRV_FMT_NONE,		/* in: no source, fill the window (see docs/vpe.md) */
	VPE_DRV_FMT_MAX,
};

enum vpe_drv_drt {			/* YUV range conversion */
	VPE_DRV_DRT_NONE = 0,
	VPE_DRV_DRT_PC2TV,
	VPE_DRV_DRT_TV2PC,
	VPE_DRV_DRT_MAX,
};

enum vpe_drv_rot {
	VPE_DRV_ROT_NONE = 0,
	VPE_DRV_ROT_CW,			/* 90 degrees clockwise */
	VPE_DRV_ROT_CCW,
	VPE_DRV_ROT_MAX,
};

#define VPE_DRV_FLIP_H		(1 << 0)
#define VPE_DRV_FLIP_V		(1 << 1)

struct vpe_drv_in_info {
	unsigned char ddr_id;
	unsigned char uv_swap;
	unsigned int y_addr;		/* physical; the UV plane follows at bg.w * bg.h */
	enum vpe_drv_fmt fmt;
	struct vpe_drv_roi bg;		/* w, h: the picture (w is its line offset) */
	struct vpe_drv_roi crop;	/* the part that is scaled */
	unsigned int flip;		/* VPE_DRV_FLIP_* */
	enum vpe_drv_rot rot;
	enum vpe_drv_drt drt;
};

#define VPE_DRV_LPF_TAPS	4

struct vpe_drv_out_info {
	unsigned char en;
	unsigned char ddr_id;
	unsigned int y_addr;		/* physical, of the frame (bg); UV follows */
	enum vpe_drv_fmt fmt;
	struct vpe_drv_roi sca_crop;	/* part of the scaled picture kept; w, h 0: all */
	struct vpe_drv_roi bg;		/* w, h: the destination frame */
	struct vpe_drv_roi win;		/* where the scaled picture goes in the frame */
	struct vpe_drv_roi rlt;		/* part of the frame written; w, h 0: win */
	struct vpe_drv_roi pip;		/* hole left unwritten inside rlt; w, h 0: none */
	unsigned char sca_y_luma_algo;	/* scaler algorithm selects, 0..3 */
	unsigned char sca_x_luma_algo;
	unsigned char sca_y_chroma_algo;
	unsigned char sca_x_chroma_algo;
	short lpf_h[VPE_DRV_LPF_TAPS];	/* scaler low-pass coefficients */
	short lpf_v[VPE_DRV_LPF_TAPS];
	unsigned char out_bg_sel;	/* palette index of the background */
	enum vpe_drv_drt drt;
};

struct vpe_drv_pal_color {
	unsigned char pal_y;
	unsigned char pal_cb;
	unsigned char pal_cr;
};

/* sharpen (register block 0x240..0x25c) */
struct vpe_drv_shp_param {
	unsigned char en;
	unsigned char tune_out;		/* output the sharpen weight map instead */
	unsigned char edge_weight_src_sel;
	unsigned char edge_weight_th;
	unsigned char edge_weight_gain;
	unsigned char noise_level;
	unsigned char noise_curve[17];
	unsigned char blend_inv_gamma;
	unsigned char edge_sharp_str1;
	unsigned char edge_sharp_str2;
	unsigned char flat_sharp_str;
	unsigned char coring_th;
	unsigned char bright_halo_clip;
	unsigned char dark_halo_clip;
};

/* multi-resolution noise reduction (block 0x100..0x16c) */
struct vpe_drv_mrnr_param {
	unsigned char en;
	unsigned short t_cb_edge_detection;
	unsigned short t_cr_edge_detection;
	unsigned char t_y_edge_smoothing[2][8];
	unsigned char nr_strength_y[2];
	unsigned char nr_strength_c;
};

/*
 * Temporal noise reduction (blocks 0x170..0x23c, 0xb88..): the job is
 * filtered against a reference picture of the same geometry (refr: the
 * previous source, or what refw wrote for the previous job) with a
 * per-block motion buffer that is read and written each job.
 */
struct vpe_drv_tmnr_param {
	unsigned char en;
	unsigned char refw_en;		/* write the filtered picture to refw_addr */
	unsigned char ref_compress;	/* reference read/written compressed (SCE sources) */
	unsigned char src_as_ref;	/* no reference yet: filter against the source */
	unsigned int refr_addr;		/* reference read (Y; UV follows) */
	unsigned int refw_addr;		/* reference write */
	unsigned int mtn_addr;		/* motion buffer, read and written */
	unsigned int mtn_size;		/* >= vpe_tmnr_mtn_size(crop.h, columns) */
	unsigned char luma_en, chroma_en, fcs_en;
	unsigned char nr_str_y_3d, nr_str_y_2d, nr_str_c_3d, nr_str_c_2d;
	unsigned char blur_str_y;
	unsigned char center_wzero_y_2d, center_wzero_y_3d;
	unsigned char small_vibrat_supp_y;
	unsigned char tsupp_th_y, tsupp_th_c;	/* the ioctl's avoid_residue_th_y/c */
	unsigned char mtn_th_y[2], mtn_th_c[2];	/* motion level k1, k2 */
	unsigned short y_base[8], y_std[8], y_coefa[8], y_coefb[8];
	unsigned short cb_mean[8], cb_std[8], cr_mean[8], cr_std[8];
	unsigned char lut_y_3d_1[4], lut_y_3d_2[4], lut_y_2d[4], lut_c_3d[4], lut_c_2d[4];
	unsigned char fcs_str, fcs_th;
	unsigned char map_en, map_ch;	/* motion map output, channel 0 Y 1 Cb 2 Cr */
	unsigned char dither_en, dither_y, dither_u, dither_v;
	unsigned char out_spec_filter;	/* 0..3 */
	unsigned char ycc_comp_mode;	/* the ioctl's err_compensate */
};

/* bytes of motion buffer a TMNR job needs: 32 per 8 source lines per column */
static inline unsigned int vpe_tmnr_mtn_size(unsigned int crop_h, int cols)
{
	return (unsigned int)cols * ((crop_h + 7) >> 3) * 32;
}

/* privacy mask: up to 8 convex quadrilaterals, each 4 lines a*x + b*y + c */
#define VPE_DRV_MASK_MAX	8

struct vpe_drv_mask_line {
	short a, b;
	int c;			/* 30 bits */
	unsigned char outside;	/* the window's area is outside the lines */
};

struct vpe_drv_mask_win {
	unsigned char en;
	unsigned char mosaic_en;	/* mosaic instead of the palette colour */
	unsigned char pal_sel;		/* 0..7 */
	unsigned char area;		/* 0 inside, 1 outside, 2 line */
	unsigned short alpha;		/* 0..256, 256 opaque */
	struct vpe_drv_mask_line line[4];
};

struct vpe_drv_mask_param {
	unsigned char mosaic_blk_w, mosaic_blk_h;
	struct vpe_drv_mask_win win[VPE_DRV_MASK_MAX];
};

#define VPE_DRV_OUT_MAX		4
#define VPE_DRV_PALETTE_MAX	8

struct vpe_drv_job_cfg {
	struct vpe_drv_in_info in;
	struct vpe_drv_out_info out[VPE_DRV_OUT_MAX];
	struct vpe_drv_pal_color palette[VPE_DRV_PALETTE_MAX];
	struct vpe_drv_shp_param shp;
	struct vpe_drv_mrnr_param mrnr;
	struct vpe_drv_tmnr_param tmnr;
	struct vpe_drv_mask_param mask;

	/* called (if set) when this job is done, before the head's callback */
	int (*flow_cb)(struct vpe_drv_job_cfg *job_cfg, void *p1, void *p2);
	void *priv;			/* the caller's */
	enum vpe_drv_sts sts;		/* set by the driver */
};

/*
 * A group of jobs run in order (the vendor chains them in a list; here
 * they are an array of num). The callback runs once all are done, from
 * the driver's interrupt thread; each job's sts says how it went.
 */
struct vpe_drv_job_head {
	unsigned int chip;
	unsigned int eng;
	unsigned int id;		/* the caller's, for logs */
	unsigned short num;
	struct vpe_drv_job_cfg *job;
	void (*callback)(struct vpe_drv_job_head *head);
	void *priv;			/* the caller's */
	enum vpe_drv_sts sts;		/* DONE, or ERROR/FLUSH if any job failed */

	/* driver private */
	struct vpe_drv_job_head *drv_next;
	unsigned short drv_cur;
	unsigned int drv_put_time;	/* jiffies */
};

/* alignment rules per format (the vendor's tables, see docs/vpe.md) */
struct vpe_drv_src_align_info {
	enum vpe_drv_fmt fmt;
	struct vpe_drv_roi bg;		/* x, y: unused (1); w, h: alignment */
	struct vpe_drv_roi crop;	/* alignment of x, y, w, h */
};

struct vpe_drv_dst_align_info {
	enum vpe_drv_fmt fmt;
	struct vpe_drv_roi bg;
	struct vpe_drv_roi dest;	/* window */
	struct vpe_drv_roi rlt;
	struct vpe_drv_roi hole;
};

/* the kflow/kdrv event log (vpe_drv_ctl_log) */
#define KFLOW_VPE		0x50
#define KDRV_VPE		0xA0

#ifdef __KERNEL__
/*
 * Queues the head; may be called in atomic context. Returns
 * VPE_DRV_STS_OK (the callback will run), VPE_DRV_STS_QFULL or
 * VPE_DRV_STS_ERROR (bad arguments; no callback).
 */
enum vpe_drv_sts vpe_drv_ctl_put_job(struct vpe_drv_job_head *head);
/* number of engine columns the job needs (1..32), or < 0 if it cannot run */
int vpe_drv_ctl_chk_col(struct vpe_drv_job_cfg *job_cfg);
void vpe_drv_ctl_log(unsigned char e0, unsigned char e1, unsigned char e2, unsigned char e3,
		     unsigned int p0, unsigned int p1);
int vpe_drv_eng_get_chip_num(void);
int vpe_drv_eng_get_eng_num(void);
const struct vpe_drv_src_align_info *vpe_drv_sca_get_src_align_tab(int *tab_num);
const struct vpe_drv_dst_align_info *vpe_drv_sca_get_dst_align_tab(int *tab_num);
#endif

#endif /* _KDRV_VIDEOPROCESS_KDRV_VPE_H_ */
