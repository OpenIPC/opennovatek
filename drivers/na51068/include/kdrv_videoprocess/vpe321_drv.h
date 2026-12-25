/* SPDX-License-Identifier: GPL-2.0 */
/*
 * From the NT9832x SDK v1.02.024 (GPL, Novatek / GM Technology):
 * k_driver/include/kdrv_videoprocess/vpe321/vpe321_drv.h, unchanged but for
 * whitespace: the interface between kflow_vpe and vpe321_drv.
 */
#ifndef __VPE321_DRV_H__
#define __VPE321_DRV_H__
#include <kwrap/list.h>

#define VPE321_MAX_IMG                4
typedef enum{
    SRC_TYPE_YUV422  = 0,
    SRC_TYPE_YUV422_MB,
    SRC_TYPE_YUV420 = 4,
    SRC_TYPE_YUV420_MB,
    SRC_TYPE_HEVC,
    SRC_TYPE_MCP100,
    SRC_TYPE_SCE_YUV422 = 8,
    SRC_TYPE_SCE_YUV420 = 12,
    SRC_TYPE_MAX
}vpe321_src_type_t;

typedef enum{
    ROTATION_ROT_BYPASS  = 0,
    ROTATION_ROT_CLOCKWISE,
    ROTATION_ROT_COUNTERCLOCKWISE,
    ROTATION_ROT_VFLIP,
    ROTATION_ROT_HFLIP,
    ROTATION_ROT_VFLIP_HFLIP,
    ROTATION_MAX
}vpe321_rotation_t;

typedef enum{
    DES_TYPE_YUV422  = 0,
    DES_TYPE_YUV422_MB,
    DES_TYPE_YUV420,
    DES_TYPE_YUV420_MB,
    //DES_TYPE_HEVC,
    DES_TYPE_SCE_YUV422,
    DES_TYPE_SCE_YUV420,
    DES_TYPE_MAX
}vpe321_des_type_t;

typedef enum {
    FUNC_NONE_EN =  0x0,
    FUNC_TMNR_EN =  0x1,
    FUNC_TMNR_RLT_EN =  0x2,
    FUNC_TMNR_INFO_EN =  0x4,
    FUNC_TMNR_REF_SCE_EN =  0x8,
    FUNC_MRNR_EN =  0x10,
    FUNC_SHP_EN =   0x20,
    FUNC_MD_EN =    0x40,
	FUNC_EDGE_SMOOTH_EN =    0x80,
}vpe321_func_t;

typedef enum {
    STATUS_NONE =  0x0,
    STATUS_READY,
    STATUS_PARAM_FAIL,
    STATUS_FIRE_FAIL,
    STATUS_DONE,
}vpe321_job_status_t;
struct glb_img_info_s{
    vpe321_src_type_t	        src_type;
    vpe321_rotation_t           rotation;
    u8                          src_uv_swap;
    u16                         src_width;
	u16                         src_height;
    u16                         src_in_w;
	u16                         src_in_h;
    u16                         src_in_x;
	u16                         src_in_y;
    u32                         src_addr;
    u8                          src_chip_id;
};
struct out_dup_info_s{
    vpe321_des_type_t	        des_type;
    u32                         out_addr;
    u8                          des_chip_id;
};
#if 0
struct column_dim_info_s{
	u16                         src_in_w;
    u16                         src_in_x;

    u16                         des_out_w;
    u16                         des_out_x;

    u16                         hole_w;
    u16                         hole_x;
};
#endif
struct res_dim_info_s{
    u16                         des_width;
    u16                         des_height;

    u16                         des_out_w;
	u16                         des_out_h;
    u16                         des_out_x;
	u16                         des_out_y;

    u16                         des_rlt_w;
	u16                         des_rlt_h;
    u16                         des_rlt_x;
	u16                         des_rlt_y;

    u16                         hole_w;
	u16                         hole_h;
    u16                         hole_x;
	u16                         hole_y;

    u16                         sca_crop_w;
	u16                         sca_crop_h;
    u16                         sca_crop_x;
	u16                         sca_crop_y;
};

struct column_size_info_s{
    u16                         proc_width;
    u16                         proc_x_start;
	/* TMNR */
	u16                         refr_x_start;
	u16                         refw_x_start;

	u16                         refw_crop_x_start;
	u16                         refw_crop_width;

	u16							tmnr_info_xnum;
	u16							tmnr_info_xoft;

	/* MD */
	u16                         md_win_x;
	u16                         md_win_x_num;
	u16                         md_win_x_start_num;

	u16							vc_idx_mode;
	/* MASK & DCE */
	u16							col_x_start;

};
struct res_sca_info_s{
    u8                          sca_iq_en;//0: driver config, 1: IQ config
    u8                          sca_y_luma_algo_en;
    u8                          sca_x_luma_algo_en;
    u8                          sca_y_chroma_algo_en;
    u8                          sca_x_chroma_algo_en;
    u8                          sca_map_sel;
    u16                         sca_ceffH[4];
    u16                         sca_ceffV[4];
};



struct col_info_s{
    u16 							col_num; // 0: one column
	struct column_size_info_s		col_size_info[8];

};

struct out_img_info_s{
    u8                              out_dup_num;
    struct out_dup_info_s       	out_dup_info[3];
    struct res_dim_info_s		    res_dim_info;
    struct res_sca_info_s		    res_sca_info;
    u8                              out_bg_sel;
    u8                              res_des_drt;
};


struct col_info_get_s {
    /* information from LIB*/
    u16 src_width;
    u16 src_height;
    u16 src_in_width; // src in width
    u16 src_in_height;
    u16 src_in_x;
    u16 src_in_y;
    u16 out_width[VPE321_MAX_IMG];
    u8  des_dup_num[VPE321_MAX_IMG];
    vpe321_des_type_t des_type[VPE321_MAX_IMG][3];
    u8  md_win_size; // 16 or 32
    vpe321_rotation_t rotation;
    vpe321_src_type_t src_type;
    u8  ne_blk_sample_step;
    /* information to LIB */
    u8  col_num; // 0: one column, 1~7: column 2~8, 99: column num fail
    struct column_size_info_s col_size_info[8];

};


typedef enum{
    PIPE_MRNR_TMNR_SHP  = 0,
    PIPE_MRNR_SHP_TMNR,
    PIPE_SHP_MRNR_TMNR,
    PIPE_SHP_TMNR_MRNR,
    PIPE_TMNR_MRNR_SHP,
    PIPE_TMNR_SHP_MRNR,
    PIPE_NULL
}vpe321_pipe_mode_t;


struct pipe_mode_s{
    vpe321_pipe_mode_t mode; //Pipe mode. 0: MRNR->TMNR->SHP 1: MRNR->SHP->TMNR 2:SHP->TMNR->MRNR 3:SHP->MRNR->TMNR 4:TMNR->SHP->MRNR 5:TMNR->MRNR->SHP
};


struct tmnr_param_t {
    u8   luma_dn_en;  //Y channel 3DNR ON/OFF
    u8   chroma_dn_en;  //CbCr channel 3DNR ON/OFF
    u8   tmnr_fcs_en;  // TMNR False Color Supression enable, **chroma_dn_en shoulde be 1
    u8   nr_str_y_3d; //Y channel temporal NR strength, 0~32
    u8   nr_str_y_2d; //Y channel spatial NR strength, 0~32
    u8   nr_str_c_3d; //CbCr channel temporal NR strength, 0~32
    u8   nr_str_c_2d; //CbCr channel spatial NR strength, 0~32
    u8   blur_str_y; //Difference Y image blurred strength (0: No blur, 1: low-strength blur, 2: high-strength blur)
    u8   center_wzero_y_2d_en; //Apply zero to center weight of Y spatial Bilateral filter
    u8   center_wzero_y_3d_en; //Apply zero to center weight of Y temporal Bilateral filter
    u8   small_vibrat_supp_y_en; //Y channel small vibration suppression ON/OF
    u8   avoid_residue_th_y; // 1~4
    u8   avoid_residue_th_c; // 1~4
    u32  y_base[8]; //Y channel noise model parameter: base noise level, 0 ~16320
    u32  motion_level_th_y_k1; //Y channel match level threshold 1 adjustment, 0~32
    u32  motion_level_th_y_k2; //Y channel match level threshold 2 adjustment, 0~32 AND K2 > K1
    u32  motion_level_th_c_k1; // CbCr channel match level threshold 1 adjustment, 0~32
    u32  motion_level_th_c_k2; // CbCr channel match level threshold 2 adjustment, 0~32 AND K2 > K1
    u32  y_coefa[8]; //Y channel noise model parameter: slope of line, 0~48, Regard 16 as slope 1.0
    u32  y_coefb[8]; //Y channel noise model parameter: intercept of line, 0 ~16320
    u32  y_std[8]; // Y channel noise model parameter: noise standard deviation, 0 ~16320
    u32  cb_mean[8]; // Cb channel noise model parameter: noise mean, 0 ~6375
    u32  cb_std[8]; // Cb channel nosie model parameter: noise standard deviation, 0 ~6375
    u32  cr_mean[8]; // Cr channel noise model parameter: noise mean, 0 ~6375
    u32  cr_std[8]; // Cr channel nosie model parameter: noise standard deviation, 0 ~6375
    u8   lut_y_3d_1_th[4]; // LUT of Y channel 3d_1 filter, 0~127
    u8   lut_y_3d_2_th[4]; // LUT of CbCr channel 3d filter, 0~127
    u8   lut_y_2d_th[4]; // LUT of Y channel 2d filter, 0~127
    u8   lut_c_3d_th[4]; // LUT of CbCr channel 3d filter, 0~127
    u8   lut_c_2d_th[4]; // LUT of CbCr channel 2d filter, 0~127
    u8   tmnr_fcs_str;   // TMNR_False Color Supression strength
    u8   tmnr_fcs_th;         // TMNR False Color Supression threshold
    u8   dithering_en;   // source dithering switch. 0~1. default  0
	u8   dithering_bit_y;// Y-channel dithering range. 0~7. default 2
	u8   dithering_bit_u;// U-channel dithering range. 0~7. default 1
	u8   dithering_bit_v;// V-channel dithering range. 0~7. default 1
	u8   err_compensate;
    u8   ne_blk_sample_step;
    u16  max_tmnr_info_xnum;
    u8   max_blk_edgvar_y;
    u16  refr_width;
	u16  refr_height;
    u16  refw_width;
	u16  refw_height;
    u16  tmnr_info_ynum;
    u16  tmnr_info_yoft;
    u8   display_motion_map_en;
    u8   motion_map_channel;
    u8   ref_as_src;
    u8   status_ctrl;
} ;
struct tmnr_dma_t {
    u8   tmnr_refrw_chip_id;
	u8   tmnr_refr_chip_id;
	u8   tmnr_refw_chip_id;
    u8   tmnr_motrw_chip_id;
    u8   tmnr_info_chip_id;
    u32  refr_addr;
    u32  refw_addr;
    u32  tmnr_info_addr;
    u32  tmnr_motr_addr;
    u32  tmnr_motw_addr;
};

struct tmnr_glb_param_s{
	struct tmnr_dma_t dma;
	struct tmnr_param_t param;
};

struct mrnr_param_s {
    u32  t_y_edge_detection_l1[8];
    u32  t_y_edge_detection_l2[8];
    u32  t_cb_edge_detection_l2_1;
    u32  t_cr_edge_detection_l2_1;
    u8  t_y_edge_smoothing_l1[8];
    u8  t_y_edge_smoothing_l2[8];
    u8  t_cb_edge_smoothing_1;
    u8  t_cr_edge_smoothing_1;
    u8   nr_strength_y[2];
    u8   nr_strength_c_1;
};

struct sharpen_param_s {
    u8  edge_weight_src_sel; // Select source of edge weight calculation, 0~1
    u8  edge_weight_th; // Edge weight coring threshold, 0~255
    u8  edge_weight_gain; // Edge weight gain, 0~255
    u8  noise_level; // Noise Level, 0~255
    u8  noise_curve[17]; // 17 control points of noise modulation curve, 0~255
    u8  blend_inv_gamma; // Blending ratio of HPF results, 0~128
    u8  edge_sharp_str1; // Sharpen strength1 of edge region, 0~255
    u8  edge_sharp_str2; // Sharpen strength2 of edge region, 0~255
    u8  flat_sharp_str; // Sharpen strength of flat region,0~255
    u8  coring_th; // Coring threshold, 0~255
    u8  bright_halo_clip; // Bright halo clip ratio, 0~255
    u8  dark_halo_clip; // Dark halo clip ratio, 0~255
    u8  sharpen_out_sel;
} ;

struct edge_smooth_param_s {
    u8 edge_smooth_out_sel;
    u8 edeng_th_lo;
    u8 edeng_th_hi;
    u8 ew_lo;
    u8 ew_hi;
    u8 ew_slope;
    u8 edi_th;
    u8 mask_th_cnt;
    u8 ds_fa;
    u8 ds_fb;
    u8 ds_fc;
} ;

struct md_dma_s{
    u8   md_evt_dp0_chip_id;
    u8   md_evt_dp1_chip_id;
    u8   md_starw_chip_id;
    u8   md_lv_chip_id;
    u32                         md_evt_dp0_addr;
	u32                         md_evt_dp1_addr;
	u32                         md_star_addr;
	u32                         md_staw_addr;
	u32                         md_lv_addr;
};
struct md_lv_s {
    u16 alpha;
    u16 one_min_alpha;
    u8 	model_update;
    u8 	tb;
    u8 	sigma;
    u8 	tg;
    u16 prune;
    u8 	lum_diff_th;
    u16 tex_diff_th;
    u8 	tex_ratio_th;
    u16 gm_md2_th;
    u16 tex_th;
	u16 init_weight;
} ;

struct md_param_s {
	u8 	md_clr;
	u8 	md_win_width_num;
	u16 md_win_y;
	u8 	md_win_y_num;
	u16 md_dxdy;
	u16 md_tbg;
    u8	md_win_size;
	u8 	md2_upd_type;
	u8 	md2_upd_on;
	u8	md_time_period;
	u8	md_tamper_type;
	u8	md_scene_change_th;
	u8	md_tamper_edg_tex;
	u8	md_tamper_edg_th;
	u8	md_tamper_avg_tex;
	u8	md_tamper_avg_th;
    u8  md_evt_duplicate;
	struct md_lv_s md_lv[4];
	struct md_dma_s	md_dma;
    u8  md_scene_status;
    u8  md_tamper_status;
} ;

struct mask_line_s {
    u16 mask_line_coeffa;
    u16 mask_line_coeffb;
    u32 mask_line_coeffc;
    u8 mask_line_comp;
};

struct mask_num_s {
    u8 mask_did;
    u8 mask_bitmap;
    u8 mask_pal_sel;
    u8 mask_line_hit_op;
    u16 mask_alpha;
    struct mask_line_s mask_line[4];
};

struct mask_param_s {
    u8   mask_chip_id;
    u8 mask_en;
    u8 mask_bitmap_en;
    u8 mask_bitmap_did;
    u8 bitmap_step;
    u8 mosaic_blkw;
    u8 mosaic_blkh;
    u16 bitmap_width;
    u16 bitmap_height;
	u32 mask_map_addr;
    struct mask_num_s mask_num[8];
};

struct palette_param_s {
    int pal_y;
    int pal_cb;
    int pal_cr;
} ;

struct vpe321_config_s{
    vpe321_func_t               func_mode;
    struct glb_img_info_s       glb_img_info;
    struct out_img_info_s       out_img_info[VPE321_MAX_IMG];
    struct col_info_s           col_info;
    struct pipe_mode_s          pipe_mode;
    struct tmnr_glb_param_s     tmnr_glb_param;
    struct mrnr_param_s         mrnr_param;
    struct sharpen_param_s      sharpen_param;
    struct edge_smooth_param_s  edge_smooth_param;
	struct md_param_s       	md_param;
	struct mask_param_s         mask_param;
	struct palette_param_s      palette[8];
    struct vos_list_head            config_list;
    vpe321_job_status_t         job_status;
    int chipnum;

};
struct vpe321_job_list_s{
    struct vos_list_head	    job_list;
    void (*callback)(void *param);
    u32                     job_num;
    //spinlock_t	            job_lock;
    struct kmem_cache	    *job_cache;
    struct vos_list_head	    drv_job_list; //for drv
};

//extern int vpe321_drv_get(struct col_info_get_s *col_info_get);
//extern int vpe321_drv_config(struct vpe321_job_list_s *job_list);

extern int kdrv_vpe321_trigger(u32 handle, struct vpe321_job_list_s *job_list);
extern int kdrv_vpe321_get(u32 handle, u32 parm_id, struct col_info_get_s *col_info_get);
extern int kdrv_vpe321_set(u32 handle, u32 parm_id, void *p_param);
extern int kdrv_vpe321_open(u32 chip, u32 engine);
extern int kdrv_vpe321_close(u32 handle);


#endif
