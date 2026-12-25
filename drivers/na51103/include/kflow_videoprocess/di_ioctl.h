/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_dei ioctls (open_kflow_dei.ko, vendor kflow_videoprocess/dei/
 * kflow_dei.ko v2.0.5): per-channel GMM, TMNR and deinterlace (DIE)
 * parameters, module init/uninit and the hardware limits.
 *
 * Ported from the NA51068 HDAL SDK's GPL header
 * k_flow/include/kflow_videoprocess/di_ioctl.h (Novatek). Checked against
 * the NA51103 kflow_dei.ko handlers (dei_flow_ioctl, dei_gmm_ioctl,
 * dei_tmnr_ioctl, dei_dif_ioctl, dei_module_ioctl): the numbers are
 * Linux _IOW/_IOWR on magic 'x' with the size of a pointer (the SDK
 * declares them with pointer types): 4 in AArch32, 8 in AArch64, as the
 * 64-bit NBD80N36RA-KL-V3 App's HDAL issues them (0xc0087864 ..
 * 0x40087868; GET_HW_SPEC_INFO stays 0xc02c78db) -- the
 * structures are copied with these sizes: fd_di_en_info_t 8,
 * fd_di_gmm_param_t 32, fd_di_tmnr_param_t 28, fd_di_die_param_t 120,
 * di_die_init_info_t 20 -- except DI_IOC_GET_HW_SPEC_INFO, which carries
 * the structure's size, 44: NA51103's di_hw_info_t has two bytes more
 * than NA51068's (src_valid, dst_valid) and two of padding.
 */
#ifndef _KFLOW_VIDEOPROCESS_DI_IOCTL_H_
#define _KFLOW_VIDEOPROCESS_DI_IOCTL_H_

#if defined(__KERNEL__)
#include <linux/types.h>
#else
#include <stdint.h>
#endif
#include <kwrap/ioctl.h>

typedef struct fd_di_en_info {
	int32_t fd;
	int32_t enable;		/* GMM: 0 off, else on; TMNR: 1 on, 0 the job's DIDN mode, else off */
} fd_di_en_info_t;

typedef struct di_gmm_param {
	uint32_t gmm_alpha;		/* update speed 0..65535, default 32 */
	uint32_t gmm_one_min_alpha;	/* 2^15 - gmm_alpha */
	uint32_t gmm_init_val;		/* 0..255, default 7 */
	uint32_t gmm_tb;		/* 0..15, default 9 */
	uint32_t gmm_sigma;		/* 0..31, default 11 */
	uint32_t gmm_tg;		/* 0..15, default 9 */
	int32_t gmm_prune;		/* -(alpha * 8) * 8191 / 256, default -8207 */
} di_gmm_param_t;

typedef struct fd_di_gmm_param {
	int32_t fd;
	di_gmm_param_t param;
} fd_di_gmm_param_t;

typedef struct di_tmnr_param {
	uint8_t tmnr_learn_en;		/* default 1 */
	uint8_t y_var;			/* 0..255, default 20 */
	uint8_t cb_var;			/* default 12 */
	uint8_t cr_var;			/* default 12 */
	uint8_t k;			/* 1..8, default 3 */
	uint8_t auto_k;			/* stored, not used by the NA51103 module */
	uint8_t auto_k_hi;
	uint8_t auto_k_lo;
	uint8_t trade_thres;		/* 0..128, default 64 */
	uint8_t suppress_strength;	/* 2..64, default 24 */
	uint8_t nf;			/* 1..6, default 5 */
	uint8_t var_offset;		/* 0..15, default 2 */
	uint8_t motion_var;		/* 1..20, default 8 */
	uint8_t motion_th_mult;		/* 1..100, default 3 */
	uint8_t tmnr_fcs_th;		/* default 16 */
	uint8_t tmnr_fcs_weight;	/* 0..16, default 8 */
	uint8_t tmnr_fcs_en;		/* default 0 */
	uint8_t dpr_motion_th;		/* default 64 */
	uint8_t dpr_cnt_th;		/* 0..15, default 1 */
	uint8_t dpr_mode;
	uint8_t dpr_en;
} di_tmnr_param_t;

typedef struct fd_di_tmnr_param {
	int32_t fd;
	di_tmnr_param_t param;
} fd_di_tmnr_param_t;

typedef struct di_die_param {
	uint32_t top_motion_en;		/* defaults: see kflow_dei/README.md */
	uint32_t bot_motion_en;
	uint32_t auto_th_en;
	uint32_t strong_md_en;
	uint32_t mmb_en;
	uint32_t smb_en;
	uint32_t emb_en;
	uint32_t lmb_en;
	uint32_t pmmb_en;
	uint32_t corner_detect_en;
	uint32_t di_gmm_motion_en;
	uint32_t mmb_scene_change_en;
	uint32_t mmb_scene_change_th;
	uint32_t all_motion;
	uint32_t all_static;
	uint32_t strong_edge;
	uint32_t strong_md_th;
	uint32_t md_th;
	uint32_t line_admit;
	uint32_t mmb_th;
	uint32_t smb_th;
	uint32_t emb_th;
	uint32_t lmb_th;
	uint32_t ela_h_th;
	uint32_t ela_l_th;
	uint32_t ch0_row1_status_ctrl;
	uint32_t ch1_row1_status_ctrl;
	uint32_t ch0_last_row_status_ctrl;
	uint32_t ch1_last_row_status_ctrl;
} di_die_param_t;

typedef struct fd_di_die_param {
	int32_t fd;
	di_die_param_t param;
} fd_di_die_param_t;

typedef struct di_pty_src_info {
	uint16_t min_w;
	uint16_t min_h;
	uint16_t max_w;
	uint16_t max_h;
	uint8_t bg_w;			/* alignments */
	uint8_t bg_h;
	uint8_t x;
	uint8_t y;
	uint8_t w;
	uint8_t h;
} di_pty_src_info_t;

typedef di_pty_src_info_t di_pty_dst_info_t;

#define DI_FEATURE_PRO		0x00000000	/* progressive input */
#define DI_FEATURE_INTER	0x00000001	/* interlaced input */

typedef struct di_hw_info {
	uint32_t feature;		/* in: DI_FEATURE_* (the ID_FRAME_INTERLACE value) */
	uint32_t src_fmt;		/* in: em buffer type (0x20) */
	uint32_t dst_fmt;		/* in: em buffer type (0x20, 0x21, 0x10, 0x11) */
	di_pty_src_info_t src;		/* out */
	di_pty_dst_info_t dst;		/* out */
	uint8_t src_valid;		/* out: 1 if src_fmt/feature are supported */
	uint8_t dst_valid;		/* out: 1 if dst_fmt is */
	uint8_t reserved[2];
} di_hw_info_t;

typedef struct di_die_init_info {
	uint32_t st_size;		/* sizeof(di_die_init_info_t) = 20 */
	uint32_t chip_num;
	uint32_t eng_num;
	uint32_t minor_num;
	uint32_t act_ch_num;
} di_die_init_info_t;

#define DI_IOC_MAGIC		'x'
#define DI_IOC_GET_GMM_ENABLE	_VOS_IOWR(DI_IOC_MAGIC, 100, void *)		/* 0xc0047864 */
#define DI_IOC_SET_GMM_ENABLE	_VOS_IOW(DI_IOC_MAGIC, 100, void *)		/* 0x40047864 */
#define DI_IOC_GET_GMM_INFO	_VOS_IOWR(DI_IOC_MAGIC, 101, void *)	/* 0xc0047865 */
#define DI_IOC_SET_GMM_INFO	_VOS_IOW(DI_IOC_MAGIC, 101, void *)	/* 0x40047865 */
#define DI_IOC_GET_TMNR_ENABLE	_VOS_IOWR(DI_IOC_MAGIC, 102, void *)		/* 0xc0047866 */
#define DI_IOC_SET_TMNR_ENABLE	_VOS_IOW(DI_IOC_MAGIC, 102, void *)		/* 0x40047866 */
#define DI_IOC_GET_TMNR_INFO	_VOS_IOWR(DI_IOC_MAGIC, 103, void *)	/* 0xc0047867 */
#define DI_IOC_SET_TMNR_INFO	_VOS_IOW(DI_IOC_MAGIC, 103, void *)	/* 0x40047867 */
#define DI_IOC_GET_DIE_INFO	_VOS_IOWR(DI_IOC_MAGIC, 104, void *)	/* 0xc0047868 */
#define DI_IOC_SET_DIE_INFO	_VOS_IOW(DI_IOC_MAGIC, 104, void *)	/* 0x40047868 */

#define DI_IOC_SET_INIT		_VOS_IOW(DI_IOC_MAGIC, 217, void *)	/* 0x400478d9 */
#define DI_IOC_SET_UNINIT	_VOS_IO(DI_IOC_MAGIC, 218)				/* 0x000078da */
#define DI_IOC_GET_HW_SPEC_INFO	_VOS_IOWR(DI_IOC_MAGIC, 219, di_hw_info_t)		/* 0xc02c78db */

#ifdef __KERNEL__
/* exported by open_kflow_dei (no user on the boards) */
int dei_module_init(di_die_init_info_t *info);
int dei_module_uninit(void);
int dei_module_set(unsigned int cmd, unsigned long arg);	/* kernel pointer arg */
int dei_module_get(unsigned int cmd, unsigned long arg);
#endif

#endif /* _KFLOW_VIDEOPROCESS_DI_IOCTL_H_ */
