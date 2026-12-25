/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/vcap0 ioctl ABI of the NA51103 vcap316 capture driver (vendor
 * vcap316_common.ko 0.4.3, ioctl version 0.3.1), as the Xiongmai App and
 * the HDAL library use it. Names and the field order follow the NA51068
 * HDAL SDK's kflow_videocapture/vcap316/vcap_ioctl.h (shipped with the GPL
 * vcap316 modules); the layouts are this build's (docs/vcap316-sw.md,
 * section 4), which differ from the SDK in the version (0x301 against
 * 0x203), the HOST_INIT size (32 VIs) and a few new enumerators. Plain C
 * types: the header also builds on the host; sizes are pinned below.
 *
 * AArch64: there is no vendor vcap316 module for it (the NBD80N36RA-KL-V3
 * has no capture), but its App's HDAL issues these numbers on /dev/vcap0
 * and all of them keep their AArch32 sizes except the two MD commands
 * whose structures hold buffer addresses: MD_BUFFER_ASSIGN 0x58 -> 0x70
 * (the App fills each DMA buffer as {long paddr; size; ddr_id}) and
 * MD_GET_INFO 0x64 -> 0x80 (the event / level addresses are longs here;
 * the App reads only enable and the MB geometry, at their AArch32 offsets,
 * and sets the word at 0x70 to 1 before the call; the vendor's 64-bit
 * layout of the rest is not known: reserved is sized to make up 0x80).
 */
#ifndef _KFLOW_VIDEOCAPTURE_VCAP_IOCTL_H_
#define _KFLOW_VIDEOCAPTURE_VCAP_IOCTL_H_

#include <kflow_videocapture/vcap316_chip.h>	/* VCAP_IOC_VERSION and the chip's ABI choices */
#include <nvt_abi.h>

/* ioctl numbers: 'V', _IOR/_IOW with the structure size in [29:16] */
#define VCAP_IOC_VER			0x80045601
#define VCAP_IOC_HOST_UNINIT		0x40085603
#define VCAP_IOC_VG_FD_MAKE		0x80105604
#define VCAP_IOC_VG_FD_CONVERT		0x80105605
#define VCAP_IOC_VG_GET_INFO		0x810c5606
#define VCAP_IOC_HW_ABILITY		0x80585607
#define VCAP_IOC_HW_LIMIT		0x81245608
#define VCAP_IOC_VI_REGISTER		0x4074560a
#define VCAP_IOC_VI_DEREGISTER		0x4008560b
#define VCAP_IOC_VI_VPORT_GET_PARAM	0x8020560c
#define VCAP_IOC_VI_VPORT_SET_PARAM	0x4020560d
#define VCAP_IOC_VI_GET_INFO		0x8074560e
#define VCAP_IOC_VI_CH_GET_NORM		0x80505614
#define VCAP_IOC_VI_CH_SET_NORM		0x40505615
#define VCAP_IOC_VI_CH_GET_PARAM	0x80205616
#define VCAP_IOC_VI_CH_SET_PARAM	0x40205617
#define VCAP_IOC_VI_CH_PATH_GET_PARAM	0x80245618
#define VCAP_IOC_VI_CH_PATH_SET_PARAM	0x40245619
#define VCAP_IOC_DMA_GET_PARAM		0x8024561e
#define VCAP_IOC_DMA_SET_PARAM		0x4024561f
#define VCAP_IOC_PALETTE_GET_COLOR	0x80145620
#define VCAP_IOC_PALETTE_SET_COLOR	0x40145621
#define VCAP_IOC_SCALER_GET_PARAM	0x80245628
#define VCAP_IOC_SCALER_SET_PARAM	0x40245629
#define VCAP_IOC_MD_CTRL		0x401c5632
#define VCAP_IOC_MD_GET_INFO		NVT_ABI(0x80645633, 0x80805633)
#define VCAP_IOC_MD_GET_PARAM		0x80245634
#define VCAP_IOC_MD_SET_PARAM		0x40245635
#define VCAP_IOC_MD_SET_MB_LEVEL	0x402c5636
#define VCAP_IOC_MD_BUFFER_ASSIGN	NVT_ABI(0x40585637, 0x40705637)
#define VCAP_IOC_MD_BUFFER_RELEASE	0x40085638
#define VCAP_IOC_MD_RESET		0x401c5639
#define VCAP_IOC_MD_GET_MB_SIZE		0x8018563a
#define VCAP_IOC_MD_SET_MB_SIZE		0x4018563b
#define VCAP_IOC_TD_GET_INFO		0x8020563c
#define VCAP_IOC_TD_GET_PARAM		0x8020563d
#define VCAP_IOC_TD_SET_PARAM		0x4020563e
#define VCAP_IOC_MASK_CTRL		0x40245646
#define VCAP_IOC_MASK_GET_WIN		0x803c5647
#define VCAP_IOC_MASK_SET_WIN		0x403c5648
#define VCAP_IOC_HOST_GET_SCALER_RULE	0x817c5650
#define VCAP_IOC_HOST_SET_SCALER_RULE	0x417c5651
#define VCAP_IOC_HOST_GET_FRAME_FILTER	0x80105652
#define VCAP_IOC_HOST_SET_FRAME_FILTER	0x40105653
#define VCAP_IOC_PATGEN_GET_INFO	0x8038565a
#define VCAP_IOC_PATGEN_GET_PARAM	0x8020565b
#define VCAP_IOC_PATGEN_SET_PARAM	0x4020565c
#if VCAP_IOC_HAS_MISC
#define VCAP_IOC_MISC_GET_PARAM		0x80205664
#define VCAP_IOC_MISC_SET_PARAM		0x40205665
#endif

#define VCAP_IOC_SIZE(cmd)		(((cmd) >> 16) & 0x3fff)
#define VCAP_IOC_IS_READ(cmd)		(((cmd) >> 31) & 1)

/* limits of the index bytes */
#define VCAP_IOC_VI_MAX			4	/* VIs of one vcap (HOST_INIT takes VCAP_IOC_HOST_VI_MAX) */
#define VCAP_IOC_VI_CH_MAX		4
#define VCAP_IOC_VI_VPORT_MAX		2
#define VCAP_IOC_PATH_MAX		4
#define VCAP_IOC_MD_LEVEL_MAX		4
#define VCAP_IOC_PALETTE_MAX		8
#define VCAP_IOC_SCALER_RULE_MAX	17

/* VI mode (HOST_INIT vi[].mode, the host module's vi_mode) */
enum {
	VCAP_IOC_VI_MODE_DISABLE = 0,
	VCAP_IOC_VI_MODE_1CH,
	VCAP_IOC_VI_MODE_2CH,
	VCAP_IOC_VI_MODE_4CH,
	VCAP_IOC_VI_MODE_2CH_2P,
	VCAP_IOC_VI_MODE_4CH_2P,
	VCAP_IOC_VI_MODE_3CH_2P_MIX0,
	VCAP_IOC_VI_MODE_3CH_2P_MIX1,
	VCAP_IOC_VI_MODE_1CH_2P,
	VCAP_IOC_VI_MODE_MAX
};

/* VI source: XCAP0..7, the 16-bit pairs, CSI0..7 (new in this build) */
enum {
	VCAP_IOC_VI_SRC_XCAP0 = 0,
	VCAP_IOC_VI_SRC_XCAP0_1 = 8,
	VCAP_IOC_VI_SRC_XCAP2_3,
	VCAP_IOC_VI_SRC_XCAP4_5,
	VCAP_IOC_VI_SRC_XCAP6_7,
	VCAP_IOC_VI_SRC_CSI0 = 12,
};
#define VCAP_IOC_VI_SRC_MAX		(VCAP_IOC_HAS_CSI ? 20 : 12)

enum { VCAP_IOC_VI_FMT_BT656 = 0, VCAP_IOC_VI_FMT_BT1120, VCAP_IOC_VI_FMT_CSI };
#define VCAP_IOC_VI_FMT_MAX		(VCAP_IOC_HAS_CSI ? 3 : 2)

enum {
	VCAP_IOC_VI_TDM_1CH_BYPASS = 0,
	VCAP_IOC_VI_TDM_4CH_MUX,
	VCAP_IOC_VI_TDM_2CH_DUALEDGE,
	VCAP_IOC_VI_TDM_2CH_MUX,
	VCAP_IOC_VI_TDM_2CH_2P_BYPASS,
	VCAP_IOC_VI_TDM_4CH_2P_MUX,
	VCAP_IOC_VI_TDM_3CH_2P_MIX1,
	VCAP_IOC_VI_TDM_3CH_2P_MIX2,
	VCAP_IOC_VI_TDM_1CH_2P_DUP,
	VCAP_IOC_VI_TDM_MAX
};

enum { VCAP_IOC_VI_CHID_NONE = 0, VCAP_IOC_VI_CHID_EAV_SAV, VCAP_IOC_VI_CHID_HORIZ_ACTIVE,
       VCAP_IOC_VI_CHID_HORIZ_BLANK, VCAP_IOC_VI_CHID_MAX };

/* VI_CH_SET_NORM format values (the ioctl's own numbering) */
enum { VCAP_IOC_VI_CH_FMT_BT656 = 0, VCAP_IOC_VI_CH_FMT_BT1120, VCAP_IOC_VI_CH_FMT_BT656DH,
       VCAP_IOC_VI_CH_FMT_CSI_16BIT };
#define VCAP_IOC_VI_CH_FMT_MAX		(VCAP_IOC_HAS_CSI ? 4 : 3)

/* VI vport parameter ids */
enum { VCAP_IOC_VI_VPORT_PARAM_CLK_INV = 0, VCAP_IOC_VI_VPORT_PARAM_CLK_DELAY,
       VCAP_IOC_VI_VPORT_PARAM_CLK_PDELAY, VCAP_IOC_VI_VPORT_PARAM_DATA_SWAP,
       VCAP_IOC_VI_VPORT_PARAM_MAX };

/* VI channel parameter ids */
enum { VCAP_IOC_VI_CH_PARAM_DATA_RANGE = 0, VCAP_IOC_VI_CH_PARAM_YC_SWAP, VCAP_IOC_VI_CH_PARAM_FPS,
       VCAP_IOC_VI_CH_PARAM_TIMEOUT_MS, VCAP_IOC_VI_CH_PARAM_VCH_ID, VCAP_IOC_VI_CH_PARAM_VLOS,
       VCAP_IOC_VI_CH_PARAM_CSI_VC };
#define VCAP_IOC_VI_CH_PARAM_MAX	(VCAP_IOC_HAS_CSI ? 7 : 6)

/* pattern generator parameter ids */
enum { VCAP_IOC_PATGEN_PARAM_NORM = 0, VCAP_IOC_PATGEN_PARAM_ENABLE, VCAP_IOC_PATGEN_PARAM_MODE,
       VCAP_IOC_PATGEN_PARAM_FIX_PATTERN, VCAP_IOC_PATGEN_PARAM_LFSR_INIT_TAP,
       VCAP_IOC_PATGEN_PARAM_MAX };

/* every structure starts with the version */
struct vcap_ioc_hdr_t {
	unsigned int version;
};

struct vcap_ioc_hw_ability_t {			/* 0x58 */
	unsigned int version;
	unsigned int vi_max;
	unsigned int vi_ch_max;
	unsigned int scaler_max;
	unsigned int scaler_h_size_max;
	unsigned int scaler_h_ratio_max;
	unsigned int scaler_v_ratio_max;
	unsigned int scaler_h_ratio_qty_max;
	unsigned int scaler_v_ratio_qty_max;
	unsigned int scaler_ability;
	unsigned int mask_win_max;
	unsigned int palette_max;
	unsigned int md_mb_x_num_max;
	unsigned int md_mb_y_num_max;
	unsigned int patgen_ability;
	unsigned int dma_out_fmt_ability;
	unsigned int reserved[6];
};

struct vcap_ioc_limit_xywh_t {			/* 0x1c: x/y/w/h alignment, w/h range */
	unsigned char x_align, y_align, w_align, h_align;
	unsigned short w_min, h_min, w_max, h_max;
	unsigned int reserved[4];
};

struct vcap_ioc_hw_limit_t {			/* 0x124 */
	unsigned int version;
	struct {
		unsigned char w_align, h_align;
		unsigned short w_min, h_min, w_max, h_max;
		unsigned int reserved[4];
	} vi_ch;
	struct {
		unsigned char mb_x_align, mb_y_align, mb_x_size_align, mb_y_size_align;
		unsigned short mb_x_size_min, mb_y_size_min, mb_x_size_max, mb_y_size_max;
		unsigned int reserved[4];
	} md;
	struct vcap_ioc_limit_xywh_t mask_win;
	struct vcap_ioc_limit_xywh_t sc;
	struct {
		unsigned char w_align, h_align;
		unsigned short w_min, h_min, w_max, h_max;
		unsigned int reserved[4];
	} scaler;
	struct vcap_ioc_limit_xywh_t tc;
	struct {
		unsigned char md_addr_align, yuv_addr_align, ext_hori_align, ext_vert_align;
		unsigned short ext_hori_min, ext_vert_min, ext_hori_max, ext_vert_max;
		/* [0] YUV420, [1] YUV422 */
		unsigned char yuv_w_align[2], yuv_h_align[2];
		unsigned short yuv_w_min[2], yuv_h_min[2], yuv_w_max[2], yuv_h_max[2];
		unsigned char yuv_sce_w_align[2], yuv_sce_h_align[2];
		unsigned short yuv_sce_w_min[2], yuv_sce_h_min[2], yuv_sce_w_max[2], yuv_sce_h_max[2];
		unsigned char yuv_mb_w_align[2], yuv_mb_h_align[2];
		unsigned short yuv_mb_w_min[2], yuv_mb_h_min[2], yuv_mb_w_max[2], yuv_mb_h_max[2];
		unsigned int reserved[4];
	} dma;
	unsigned int reserved[8];
};

struct vcap_ioc_host_t {			/* 0x130 (0xb0 with 16 VIs) */
	unsigned int version;
	unsigned char host;
	unsigned int nr_of_vi;			/* 0x08, <= 32 */
	struct {
		unsigned char chip, vcap, vi, mode;	/* mode: VCAP_IOC_VI_MODE_* */
		unsigned int reserved;
	} vi[VCAP_IOC_HOST_VI_MAX];		/* 0x0c */
	unsigned int md;			/* 0x10c, VCAP_IOC_HOST_MD_* */
	unsigned int reserved[8];
};
#define VCAP_IOC_HOST_MD_ENABLE(md)	((md) & 1)
#define VCAP_IOC_HOST_MD_X_MAX(md)	(((md) >> 1) & 0xfff)
#define VCAP_IOC_HOST_MD_Y_MAX(md)	(((md) >> 13) & 0xfff)
#define VCAP_IOC_HOST_MD_BUF_SRC(md)	(((md) >> 25) & 1)

struct vcap_ioc_host_id_t {			/* 8 */
	unsigned int version;
	unsigned char host;
};

struct vcap_ioc_scaler_rule_t {			/* 0x16 */
	unsigned char map_select, h_luma_algo, v_luma_algo, h_chroma_algo, v_chroma_algo;
	short h_coef[4];			/* at 0x06 */
	short v_coef[4];
};

struct vcap_ioc_host_scaler_rule_t {		/* 0x17c */
	unsigned int version;
	unsigned char host;
	struct vcap_ioc_scaler_rule_t rule[VCAP_IOC_SCALER_RULE_MAX];	/* 0x06 */
};

struct vcap_ioc_host_frame_filter_t {		/* 0x10 */
	unsigned int version;
	unsigned char host;
	unsigned int filter;			/* bit index 0..7 */
	unsigned int mask;			/* 1: the frame stays good on that error */
};

struct vcap_ioc_vg_fd_t {			/* 0x10 */
	unsigned int version;
	unsigned int fd;
	unsigned char chip, vcap, vi, ch, path;
};

struct vcap_ioc_vg_info_t {			/* 0x10c */
	unsigned int version;
	unsigned char host;
	unsigned char nr_of_vch;
	unsigned char nr_of_path;		/* low nibble */
	unsigned int reserved;			/* 0x08 */
	struct {
		unsigned char vch_id;
		unsigned char chip_vcap;	/* chip [3:0], vcap [7:4] */
		unsigned char vi_ch;		/* vi [3:0], ch [7:4] */
		unsigned char fps;
		unsigned int info;		/* width [13:0], height [27:14], prog 28, vlos 29 */
	} vch[32];				/* 0x0c */
};

struct vcap_ioc_vi_vport_t {			/* 0x24 */
	unsigned int data_swap;
	unsigned int clk_pin;
	unsigned int clk_inv;
	unsigned int clk_dly;
	unsigned int clk_pdly;			/* ignored */
	unsigned int reserved[4];
};

struct vcap_ioc_vi_t {				/* 0x74 */
	unsigned int version;
	unsigned char chip, vcap, vi;
	unsigned int src;			/* 0x08 VCAP_IOC_VI_SRC_* */
	unsigned int format;			/* 0x0c VCAP_IOC_VI_FMT_* */
	unsigned int tdm;			/* 0x10 VCAP_IOC_VI_TDM_* */
	unsigned int id_extract;		/* 0x14 */
	unsigned int latch_edge;		/* 0x18 0 single, 1 dual */
	unsigned int reserved[4];
	struct vcap_ioc_vi_vport_t vport[VCAP_IOC_VI_VPORT_MAX];	/* 0x2c */
};

struct vcap_ioc_vi_id_t {			/* 8 */
	unsigned int version;
	unsigned char chip, vcap, vi;
};

struct vcap_ioc_vi_vport_param_t {		/* 0x20 */
	unsigned int version;
	unsigned char chip, vcap, vi, vport;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

struct vcap_ioc_vi_ch_norm_t {			/* 0x50 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int cap_width;
	unsigned int cap_height;
	unsigned int org_width;
	unsigned int org_height;
	unsigned int fps;
	unsigned int format;			/* SET: VCAP_IOC_VI_CH_FMT_*; GET: the internal code */
	unsigned int prog;
	unsigned int data_rate;
	unsigned int data_latch;
	unsigned int horiz_dup;
	unsigned int data_src;
	unsigned int reserved[7];
};

struct vcap_ioc_vi_ch_param_t {			/* 0x20 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

/* VI_CH_PATH_*, SCALER_* */
struct vcap_ioc_path_param_t {			/* 0x24 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned char path;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

struct vcap_ioc_dma_param_t {			/* 0x24 */
	unsigned int version;
	unsigned char chip, vcap;
	unsigned int dma_ch;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

struct vcap_ioc_palette_t {			/* 0x14 */
	unsigned int version;
	unsigned char chip, vcap;
	unsigned int p_id;
	unsigned int color_yuv;
	unsigned int reserved;
};

struct vcap_ioc_md_ctrl_t {			/* 0x1c; MD_RESET has the same shape */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int enable;
	unsigned int reserved[4];
};

struct vcap_ioc_md_info_t {			/* 0x64 (AArch64: 0x80) */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int enable;
	unsigned int mb_x_start, mb_y_start, mb_x_num, mb_y_num, mb_x_size, mb_y_size;
	unsigned long event_pa, event_va;	/* event_va: kernel virtual */
	unsigned int event_size, event_ddrid;
	unsigned long level_pa, level_va;
	unsigned int level_size, level_ddrid;
	unsigned int reserved[NVT_ABI(8, 10)];
};

struct vcap_ioc_md_param_t {			/* 0x24 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int level;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

struct vcap_ioc_md_mb_level_t {			/* 0x2c */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int x_start, y_start, x_num, y_num, level;
	unsigned int reserved[4];
};

struct vcap_ioc_md_buf_t {			/* 0x58 (AArch64: 0x70) */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int mb_x_num_max, mb_y_num_max;
	struct {
		unsigned long paddr;
		unsigned int size, ddr_id;
	} sta, event, level, ep_sta, ep_event, ep_level;
};

struct vcap_ioc_vi_ch_id_t {			/* 8 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
};

struct vcap_ioc_md_mb_size_t {			/* 0x18 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int x_size, y_size;
	unsigned int reserved[2];
};

struct vcap_ioc_td_info_t {			/* 0x20 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int type;
	unsigned int alarm;
	unsigned int reserved[4];
};

struct vcap_ioc_td_param_t {			/* 0x20 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

struct vcap_ioc_mask_ctrl_t {			/* 0x24 */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned char path;
	unsigned int win_idx;
	unsigned int win_enb;
	unsigned int reserved[4];
};

struct vcap_ioc_mask_win_t {			/* 0x3c */
	unsigned int version;
	unsigned char chip, vcap, vi, ch;
	unsigned int win_idx;
	unsigned int x_start, y_start, width, height;
	unsigned int bg_width, bg_height;
	unsigned int color;			/* palette index */
	unsigned int alpha;			/* 0..7 */
	unsigned int reserved[4];
};

struct vcap_ioc_patgen_info_t {			/* 0x38 */
	unsigned int version;
	unsigned char chip, vcap;
	unsigned int enable, norm, mode, width, height, frame_rate, fix_pattern, lfsr_init_tap;
	unsigned int reserved[4];
};

/* PATGEN_*_PARAM, MISC_*_PARAM */
struct vcap_ioc_chip_param_t {			/* 0x20 */
	unsigned int version;
	unsigned char chip, vcap;
	unsigned int pid;
	unsigned int value;
	unsigned int reserved[4];
};

#if defined(__KERNEL__) || defined(__STDC_VERSION__)
#define _VCAP_IOC_SZ(t, cmd) _Static_assert(sizeof(struct t) == VCAP_IOC_SIZE(cmd), #t)
_VCAP_IOC_SZ(vcap_ioc_hw_ability_t, VCAP_IOC_HW_ABILITY);
_VCAP_IOC_SZ(vcap_ioc_hw_limit_t, VCAP_IOC_HW_LIMIT);
_VCAP_IOC_SZ(vcap_ioc_host_t, VCAP_IOC_HOST_INIT);
_VCAP_IOC_SZ(vcap_ioc_host_id_t, VCAP_IOC_HOST_UNINIT);
_VCAP_IOC_SZ(vcap_ioc_host_scaler_rule_t, VCAP_IOC_HOST_SET_SCALER_RULE);
_VCAP_IOC_SZ(vcap_ioc_host_frame_filter_t, VCAP_IOC_HOST_SET_FRAME_FILTER);
_VCAP_IOC_SZ(vcap_ioc_vg_fd_t, VCAP_IOC_VG_FD_MAKE);
_VCAP_IOC_SZ(vcap_ioc_vg_info_t, VCAP_IOC_VG_GET_INFO);
_VCAP_IOC_SZ(vcap_ioc_vi_t, VCAP_IOC_VI_REGISTER);
_VCAP_IOC_SZ(vcap_ioc_vi_id_t, VCAP_IOC_VI_DEREGISTER);
_VCAP_IOC_SZ(vcap_ioc_vi_vport_param_t, VCAP_IOC_VI_VPORT_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_vi_ch_norm_t, VCAP_IOC_VI_CH_SET_NORM);
_VCAP_IOC_SZ(vcap_ioc_vi_ch_param_t, VCAP_IOC_VI_CH_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_path_param_t, VCAP_IOC_VI_CH_PATH_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_path_param_t, VCAP_IOC_SCALER_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_dma_param_t, VCAP_IOC_DMA_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_palette_t, VCAP_IOC_PALETTE_SET_COLOR);
_VCAP_IOC_SZ(vcap_ioc_md_ctrl_t, VCAP_IOC_MD_CTRL);
_VCAP_IOC_SZ(vcap_ioc_md_ctrl_t, VCAP_IOC_MD_RESET);
_VCAP_IOC_SZ(vcap_ioc_md_info_t, VCAP_IOC_MD_GET_INFO);
_VCAP_IOC_SZ(vcap_ioc_md_param_t, VCAP_IOC_MD_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_md_mb_level_t, VCAP_IOC_MD_SET_MB_LEVEL);
_VCAP_IOC_SZ(vcap_ioc_md_buf_t, VCAP_IOC_MD_BUFFER_ASSIGN);
_VCAP_IOC_SZ(vcap_ioc_vi_ch_id_t, VCAP_IOC_MD_BUFFER_RELEASE);
_VCAP_IOC_SZ(vcap_ioc_md_mb_size_t, VCAP_IOC_MD_SET_MB_SIZE);
_VCAP_IOC_SZ(vcap_ioc_td_info_t, VCAP_IOC_TD_GET_INFO);
_VCAP_IOC_SZ(vcap_ioc_td_param_t, VCAP_IOC_TD_SET_PARAM);
_VCAP_IOC_SZ(vcap_ioc_mask_ctrl_t, VCAP_IOC_MASK_CTRL);
_VCAP_IOC_SZ(vcap_ioc_mask_win_t, VCAP_IOC_MASK_SET_WIN);
_VCAP_IOC_SZ(vcap_ioc_patgen_info_t, VCAP_IOC_PATGEN_GET_INFO);
_VCAP_IOC_SZ(vcap_ioc_chip_param_t, VCAP_IOC_PATGEN_SET_PARAM);
#if VCAP_IOC_HAS_MISC
_VCAP_IOC_SZ(vcap_ioc_chip_param_t, VCAP_IOC_MISC_SET_PARAM);
#endif
#undef _VCAP_IOC_SZ
#endif

#endif /* _KFLOW_VIDEOCAPTURE_VCAP_IOCTL_H_ */
