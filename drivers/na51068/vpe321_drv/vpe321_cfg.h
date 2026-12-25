/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The VPE321 driver's register image: one int per register field, grouped
 * by block. From the NT9832x SDK v1.02.024 (GPL, Novatek / GM Technology),
 * k_driver/source/kdrv_videoprocess/vpe321/vpe321_drv_config.h, structure
 * part only, whitespace and the commented-out members cleaned. The vendor
 * module's register-definition tables index these members (vpe321_regs.c).
 */
#ifndef VPE321_CFG_H
#define VPE321_CFG_H

struct glo_ctl_cfg_s {
	int rot_en;
	int edge_smooth_en;
	int sharpen_en;
	int mrnr_en;
	int tmnr_en;
	int md_en;
	int mask_bitmap_en;
	int mask_en;
	int md_evt_duplicate;
	int debug_type;
	int col_num;
	int early_terminate;
	int fire;
	int ll_fire;
	int tmnr_rlt_w;
	int tmnr_info_w;
	int tmnr_rlt_r;
	int refr_h_flip;
	int refr_v_flip;
	int rot_dir;
	int tmnr_refr_dec_en;
	int tmnr_refw_enc_en;
	int src_sced_en;
	int src_format;
	int ref_format;
	int mrnr_layer_mode;
	int sharpen_out_sel;
	int display_motion_map_en;
	int edge_smooth_out_sel;
	int src_drt;
	int md_clr;
	int src_uv_swap;
	int refr_uv_swap;
	int refw_uv_swap;
	int src_v_flip;
	int src_h_flip;
	int motion_map_channel;
	int luma_msk_shrink_lv;
	int refr_near_empt_th;
	int refw_near_full_th;
	vpe321_src_type_t src_type;
};
struct glo_sz_cfg_s {
	int frm_start;
	int frm_end;
	int src_width;
	int src_height;
	int refr_width;
	int refr_height;
	int refw_width;
	int refw_height;
	int proc_height;
	int presca_merge_width;
	int col_height;
	int proc_y_start;
	int refr_y_start;
	int refw_y_start;
	int md_win_width_num;
	int md_win_y;
	int md_win_y_num;
	int tmnr_info_ynum;
	int tmnr_info_yoft;
};
struct col_sz_cfg_s {
	int proc_width;
	int proc_x_start;
	int refr_x_start;
	int refw_x_start;
	int refw_crop_x_start;
	int refw_crop_width;
	int md_win_x;
	int md_win_x_num;
	int md_win_x_start_num;
	int tmnr_info_xnum;
	int tmnr_info_xoft;
	int col_x_start;
};

struct mrnr_cfg_s {
	int t_y_edge_detection_l1[8];
	int t_y_edge_detection_l2[8];
	int t_cb_edge_detection_l2_1;
	int t_cr_edge_detection_l2_1;
	int t_y_edge_smoothing_l1[8];
	int t_y_edge_smoothing_l2[8];
	int t_cb_edge_smoothing_1;
	int t_cr_edge_smoothing_1;
	int nr_strength_y[2];
	int nr_strength_c_1;
};

struct y_channel_cfg_s {
	int base;
	int std;
	int coefa;
	int coefb;
};
struct cb_channel_cfg_s {
	int mean;
	int std;
};
struct cr_channel_cfg_s {
	int mean;
	int std;
};
struct tmnr_cfg_s {
	int luma_dn_en;
	int chroma_dn_en;
	int small_vibrat_supp_y_en;
	int center_wzero_y_2d_en;
	int center_wzero_y_3d_en;
	int blur_str_y;
	int avoid_residue_th_y;
	int avoid_residue_th_c;
	int ne_blk_sample_step;
	int max_blk_edgvar_y;
	int motion_level_th_y_k1;
	int motion_level_th_y_k2;
	int motion_level_th_c_k1;
	int motion_level_th_c_k2;
	int tmnr_3d_out;
	int tmnr_2d_out;
	int tmnr_dithering_en;
	int tmnr_dithering_bit_y;
	int tmnr_dithering_bit_u;
	int tmnr_dithering_bit_v;
	int nr_str_y_3d;
	int nr_str_c_3d;
	int nr_str_y_2d;
	int nr_str_c_2d;
	struct y_channel_cfg_s y_channel[8];
	struct cb_channel_cfg_s cb_channel[8];
	struct cr_channel_cfg_s cr_channel[8];
	int lut_y_2d_th[4];
	int lut_y_3d1_th[4];
	int lut_y_3d2_th[4];
	int lut_c_2d_th[4];
	int tmnr_seed_y_odd;
	int tmnr_seed_y_even;
	int lut_c_3d_th[4];
	int tmnr_fcs_en;
	int tmnr_fcs_str;
	int tmnr_fcs_th;
	int tmnr_ref_as_src;
	int tmnr_status_ctrl;
	int tmnr_err_compensate;
	u32 tmnr_seed_c;
	int tmnr_ycc_qtbl_enc[16][3];
	int tmnr_ycc_qtbl_dec[16][3];
	int tmnr_ycc_dct_dcmax[16];
};

struct sharpen_cfg_s {
	int edge_weight_src_sel;
	int edge_weight_th;
	int edge_weight_gain;
	int noise_level;
	int edge_sharp_str1;
	int edge_sharp_str2;
	int flat_sharp_str;
	int coring_th;
	int blend_inv_gamma;
	int bright_halo_clip;
	int dark_halo_clip;
	int noise_curve[17];
};

struct edge_smooth_cfg_s {
	int edeng_th_lo;
	int edeng_th_hi;
	int ew_lo;
	int ew_hi;
	int ew_slope;
	int edi_th;
	int mask_th_cnt;
	int ds_fa;
	int ds_fb;
	int ds_fc;
};

struct palette_cfg_s {
	int pal_y;
	int pal_cb;
	int pal_cr;
};

struct md_lv_cfg_s {
	int alpha;
	int one_min_alpha;
	int model_update;
	int init_weight;
	int init_val;
	int tb;
	int sigma;
	int tg;
	int prune;
	int lum_diff_th;
	int tex_diff_th;
	int tex_ratio_th;
	int gm_md2_th;
	int tex_th;
};
struct motion_detection_cfg_s {
	int md_dxdy;
	int md_tbg;
	int md_win_size;
	int md2_upd_type;
	int md2_upd_on;
	int md_time_period;
	int md_tamper_type;
	int md_scene_change_th;
	int md_tamper_edg_tex;
	int md_tamper_edg_th;
	int md_tamper_avg_tex;
	int md_tamper_avg_th;
	struct md_lv_cfg_s         md_lv[4];
};

struct dma_cfg_s {
	unsigned int llc_addr;
	unsigned int src_addr;
	unsigned int refr_addr;
	unsigned int refw_addr;
	unsigned int tmnr_info_addr;
	unsigned int tmnr_motr_addr;
	unsigned int tmnr_motw_addr;
	unsigned int md_evt_dp_addr[2];
	unsigned int md_star_addr;
	unsigned int md_staw_addr;
	unsigned int md_lv_addr;
	unsigned int mask_map_addr;
	unsigned int des_res_dp_addr[4][3];
	unsigned int dma0_wcmd_wait_value;
	unsigned int dma0_rcmd_wait_value;
	unsigned int dma1_wcmd_wait_value;
	unsigned int dma1_rcmd_wait_value;
};
struct mask_line_cfg_s {
	int mask_line_coeffa;
	int mask_line_coeffb;
	int mask_line_coeffc;
	int mask_line_comp;
};

struct mask_num_cfg_s {
	int mask_did;
	int mask_bitmap;
	int mask_pal_sel;
	int mask_line_hit_op;
	int mask_alpha;
	struct mask_line_cfg_s mask_line[4];
};

struct mask_cfg_s {
	unsigned int mask_bitmap_did;
	unsigned int bitmap_step;
	unsigned int mosaic_blkw;
	unsigned int mosaic_blkh;
	unsigned int bitmap_width;
	unsigned int bitmap_height;
	struct mask_num_cfg_s mask_num[8];
};

struct pip_ctl_cfg_s {
	int shp_ppi_idx;
	int shp_ppo_idx;
	int mrnr_ppi_idx;
	int mrnr_ppo_idx;
	int tmnr_ppi_idx;
	int tmnr_ppo_idx;
	int src_ppo_idx;
	int sca_ppi_idx;
	int res0_sca_ppo_idx;
	int res0_des_ppi_idx;
	int res1_sca_ppo_idx;
	int res1_des_ppi_idx;
	int res2_sca_ppo_idx;
	int res2_des_ppi_idx;
	int res3_sca_ppo_idx;
	int res3_des_ppi_idx;
};

struct status_cfg_s {
	int dma0_dis;
	int dma1_dis;
	int sw_rst;
	int frame_done;
	int vpe_mode;
	int ll_err;
	int ll_done;
	int dma0_shut_down_done;
	int dma1_shut_down_done;
	int hw_idle;
	int dma0_err;
	int dma1_err;
	int md_rc_jam;
	int md_wc_jam;
	int md_job_ovf;
	int md_tamper;
	int md_scene_change;
	int res0_near_frm_done;
	int res1_near_frm_done;
	int res2_near_frm_done;
	int res3_near_frm_done;
	int frame_done_mask;
	int ll_err_mask;
	int ll_done_mask;
	int dma0_err_mask;
	int dma1_err_mask;
	int md_rc_jam_mask;
	int md_wc_jam_mask;
	int md_job_ovf_mask;
	int md_tamper_mask;
	int md_scene_change_mask;
	int res0_near_frm_done_mask;
	int res1_near_frm_done_mask;
	int res2_near_frm_done_mask;
	int res3_near_frm_done_mask;
	int res0_near_frm_done_th;
	int res1_near_frm_done_th;
	int res2_near_frm_done_th;
	int res3_near_frm_done_th;
	int ip_version;
	int ip_info;
	int dma0_dbg_info0;
	int dma0_dbg_info1;
	int dma0_dbg_info2;
	int dma1_dbg_info0;
	int dma1_dbg_info1;
	int dma1_dbg_info2;
	int sys_dbg_info;
	int cmg0_dbg_info;
	int cmg1_dbg_info0;
	int cmg1_dbg_info1;
	int cmg1_dbg_info2;
	int cmg1_dbg_info3;
	int cmg1_dbg_info4;
	int cmg1_dbg_info5;
	int vcache_dbg_info0;
	int vcache_dbg_info1;
	int dce_dbg_info;
	int shp_dbg_info;
	int mrnr_dbg_info;
	int tmnr_dbg_info;
	int sd_dbg_info0;
	int sd_dbg_info1;
	int md_dbg_info;
	int tc_dbg_info;
};

struct res_ctl_cfg_s {
	int sca_en;
	int sca_bypass_en;
	int sca_crop_en;
	int tc_en;
	int des_drt;
	int des_fast_mb;
	int des_yuv420;
	int des_duplicate;
	int out_bg_sel;

	int des_dp_scee_en[3];
	int des_dp_chrw[3];
	int des_dp_format[3];
};
struct res_size_cfg_s {
	int sca_height;
	int cmg_buf_base;
	int des_width;
	int des_height;
	int out_y_start;
	int out_height;
	int rlt_y_start;
	int rlt_height;
	int pip_y_start;
	int pip_height;
};
struct res_col_size_cfg_s {
	int sca_width;
	int sca_hstep_oft;
	int out_x_start;
	int out_width;
	int rlt_x_start;
	int rlt_width;
	int pip_x_start;
	int pip_width;
	int sca_crop_x_start;
	int sca_crop_width;
	int tc_crop_x_start;
	int tc_crop_width;
	int tc_crop_skip;
};
struct res_sca_crop_cfg_s {
	int sca_crop_y_start;
	int sca_crop_height;
};
struct res_sca_cfg_s {
	u8  sca_iq_en;
	int sca_y_luma_algo_en;
	int sca_x_luma_algo_en;
	int sca_y_chroma_algo_en;
	int sca_x_chroma_algo_en;
	int sca_map_sel;
	int sca_hstep;
	int sca_vstep;
	int sca_hsca_divisor;
	int sca_havg_pxl_msk;
	int sca_vsca_divisor;
	int sca_vavg_pxl_msk;
	int coeffHorizontal[4];
	int coeffVertical[4];
};
struct res_tc_cfg_s {
	int tc_crop_y_start;
	int tc_crop_height;
};
struct res_cfg_s {
	struct res_ctl_cfg_s       res_ctl;
	struct res_size_cfg_s      res_size;
	struct res_col_size_cfg_s  res_col_size[8];
	struct res_sca_crop_cfg_s  res_sca_crop;
	struct res_sca_cfg_s       res_sca;
	struct res_tc_cfg_s        res_tc;
};

struct vpe321_cfg {
	struct glo_ctl_cfg_s           glo_ctl;
	struct glo_sz_cfg_s            glo_sz;
	struct col_sz_cfg_s            col_sz[8];
	struct mrnr_cfg_s              mrnr;
	struct tmnr_cfg_s              tmnr;
	struct sharpen_cfg_s           sharpen;
	struct palette_cfg_s           palette[8];
	struct motion_detection_cfg_s  motion_detection;
	struct dma_cfg_s               dma;
	struct mask_cfg_s              mask;
	struct pip_ctl_cfg_s           pip_ctl;
	struct status_cfg_s            status;
	struct res_cfg_s               res[4];
	struct edge_smooth_cfg_s       edge_smooth;
};
#endif
