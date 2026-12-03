/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The job interface of the NA51068 DEI321 deinterlacer driver
 * (open_dei321_drv.ko, vendor kdrv_videoprocess/dei321/dei321_drv.ko
 * 0.3.7), used by kflow_di.
 *
 * Ported from the NA51068 HDAL SDK's GPL header
 * k_driver/include/kdrv_videoprocess/dei321/dei321_drv.h (Novatek). The
 * layout is the vendor's ABI: the offsets noted below were checked against
 * the field loads of the vendor driver's register writers
 * (dei321_drv_*_trans_regtable_to_cmdlist) and kdrv_dei321_trigger().
 * sizeof(struct dei321_config_s) is 276, sizeof(struct dei321_job_list_s)
 * 28.
 */
#ifndef _KDRV_VIDEOPROCESS_DEI321_DRV_H_
#define _KDRV_VIDEOPROCESS_DEI321_DRV_H_

#ifndef HOST_TEST
#include <linux/types.h>
#endif
#include <kwrap/list.h>

struct kmem_cache;

typedef enum {
	SRC_TYPE_YUV422_PRO = 0,	/* fields in two planes (top, bottom) */
	SRC_TYPE_YUV422_INTER,		/* fields on alternate lines */
	SRC_TYPE_MAX
} dei321_src_type_t;

typedef enum {
	DES_TYPE_YUV422_PRO = 0,
	DES_TYPE_YUV422_MB,
	DES_TYPE_YUV422_YC,
	DES_TYPE_YUV420_PRO,
	DES_TYPE_YUV420_MB,
	DES_TYPE_YUV420_YC,
	DES_TYPE_MAX
} dei321_des_type_t;

typedef enum {
	REF_TYPE_YUV422_PRO = 0,
	REF_TYPE_YUV422_INTER,
	REF_TYPE_MAX
} dei321_ref_type_t;

typedef enum {
	STATUS_NONE = 0x0,
	STATUS_READY,			/* in a fired list */
	STATUS_PARAM_FAIL,
	STATUS_FIRE_FAIL,
	STATUS_DONE,
} dei321_job_status_t;

struct glb_ctl_s {			/* config offset 12; register 0x004 [10:0], 0x008 */
	u8 tmnr_en;
	u8 spdi_en;
	u8 tmndi_en;
	u8 ch0_en;
	u8 ch1_en;
	u8 tmnr_learn_en;
	u8 gmm_en;
	u8 gmm_scene_change_en;
	u8 pmmb_en;
	u8 color_key_en;
	u8 fcs_en;
	u8 tmnr_rlt_w;
	u8 dst_yc_compression_en;	/* set by the driver from des_type */
	u8 src_format;			/* set by the driver from src_type */
	u8 ref_format;			/* set by the driver from ref_type */
	u8 des_format;			/* set by the driver from des_type */
	u8 des_yuv420;			/* set by the driver from des_type */
};

struct gmm_param_t {			/* offset 32; registers 0x030..0x058 */
	u16 gmm_scene_change_th;
	u32 gmm_scene_change_w0;
	u32 gmm_scene_change_w1;
	u32 pre_gmm_scene_change_w0;
	u32 pre_gmm_scene_change_w1;
	u32 pmmb_scene_change_w0;
	u32 pmmb_scene_change_w1;
	u16 gmm_alpha;
	u16 gmm_one_min_alpha;
	u8 gmm_init_val;
	u8 gmm_tb;
	u8 gmm_sigma;
	u32 gmm_alpha_accuracy;
	u8 gmm_tg;
	int gmm_prune;
};

struct tmnr_param_t {			/* offset 80; registers 0x070..0x08c */
	u8 y_var;
	u8 cb_var;
	u8 cr_var;
	u8 k;
	u8 td_gmm_motion_en;
	u8 auto_recover;
	u8 rapid_recover;
	u8 trade_thres;
	u8 suppress_strength;
	u8 nf;
	u8 var_offset;
	u8 td_gmm_motion_th;
	u8 motion_var;
	u8 tmnr_fcs_th;
	u8 tmnr_fcs_weight;
	u8 tmnr_fcs_en;
	u16 motion_top_lft_th;
	u16 motion_top_nrm_th;
	u16 motion_top_rgt_th;
	u16 motion_nrm_lft_th;
	u16 motion_nrm_nrm_th;
	u16 motion_nrm_rgt_th;
	u16 motion_bot_lft_th;
	u16 motion_bot_nrm_th;
	u16 motion_bot_rgt_th;
	u8 dpr_motion_th;
	u8 dpr_cnt_th;
	u8 dpr_mode;
	u8 dpr_en;
};

struct di_param_t {			/* offset 118; registers 0x0a0..0x0c8 */
	u8 colorkey_y_pat;
	u8 top_motion_en;
	u8 bot_motion_en;
	u8 auto_th_en;
	u8 strong_md_en;
	u8 mmb_en;
	u8 smb_en;
	u8 emb_en;
	u8 lmb_en;
	u8 corner_detect_en;
	u8 di_gmm_motion_en;
	u8 all_motion;
	u8 all_static;
	u8 strong_edge;
	u8 strong_md_th;
	u8 md_th;
	u8 line_admit;
	u8 lmb_th;
	u8 mmb_th;
	u8 smb_th;
	u8 emb_th;
	u8 ela_h_th;
	u8 ela_l_th;
	u8 osg_top_en;
	u8 osg_bot_en;
	u8 mmb_scene_change_en;
	u16 mmb_scene_change_th;
	u8 osg_ct;
	u8 osg_nw;
	u16 osg_cs;
	u8 osg_edge;
	u8 osg_a;
	u8 osg_logo_th;
	u8 osg_nl;
	u8 osg_nh;
	u8 fcs_ymotion_en;
	u8 fcs_cmp_rej_en;
	u8 fcs_polar_judge_en;
	u8 fcs_cmp_rej_th;
	u8 fcs_rej_en;
};

struct roi_param_t {			/* offset 160; registers 0x110..0x13c */
	u16 src_width;
	u16 src_height;
	u16 src_in_width;
	u16 src_in_height;
	u16 src_in_stx;
	u16 src_in_sty;
	u16 refr_width;
	u16 refr_height;
	u16 refr_in_width;
	u16 refr_in_height;
	u16 refr_in_stx;
	u16 refr_in_sty;
	u16 refw_width;
	u16 refw_height;
	u16 refw_in_width;
	u16 refw_in_height;
	u16 refw_in_stx;
	u16 refw_in_sty;
	u16 des_width;
	u16 des_height;
	u16 out_width;
	u16 out_height;
	u16 out_stx;
	u16 out_sty;
};

struct dma_param_t {			/* offset 208; registers 0x150..0x17c */
	u32 top_src_addr;
	u32 bot_src_addr;
	u32 top_ref_r_addr;
	u32 bot_ref_r_addr;
	u32 top_ref_w_addr;
	u32 bot_ref_w_addr;
	u32 var_addr;
	u32 motion_addr;
	u32 pmmb_addr;
	u32 gmm_addr;
	u32 des_ch0_res0_dp0_addr;
	u32 des_ch1_res0_dp0_addr;
};

struct boundary_param_t {		/* offset 256; register 0x190 */
	u8 ch0_row1_status_ctrl;
	u8 ch1_row1_status_ctrl;
	u8 ch0_last_status_ctrl;
	u8 ch1_last_status_ctrl;
};

struct dei321_config_s {
	dei321_src_type_t src_type;
	dei321_des_type_t des_type;
	dei321_ref_type_t ref_type;
	struct glb_ctl_s glb_ctl;
	struct gmm_param_t gmm_param;
	struct tmnr_param_t tmnr_param;
	struct di_param_t di_param;
	struct roi_param_t roi_param;
	struct dma_param_t dma_param;
	struct boundary_param_t boundary_param;
	dei321_job_status_t job_status;	/* offset 260 */
	struct vos_list_head config_list;	/* offset 264: on job_list */
	int chipnum;
};

struct dei321_job_list_s {
	struct vos_list_head job_list;	/* the configs (config_list) */
	void (*callback)(void *param);	/* called with this list when done */
	u32 job_num;
	struct kmem_cache *job_cache;
	struct vos_list_head drv_job_list;	/* for the driver: its queue */
};

/*
 * Queue a list of jobs; returns 0. The jobs run as one link list; when it
 * is done each config's job_status is STATUS_DONE (STATUS_FIRE_FAIL in the
 * open driver if the engine reported an error) and callback(job_list)
 * runs, from the interrupt handler or a tasklet. The vendor exports only
 * this function of the SDK's five.
 */
int kdrv_dei321_trigger(u32 handle, struct dei321_job_list_s *job_list);

#endif /* _KDRV_VIDEOPROCESS_DEI321_DRV_H_ */
