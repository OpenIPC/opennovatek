/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/vpd, the video pipe driver (vendor vpd.ko, kflow_common/vpd; open_vpd.ko
 * here): the kernel side of the HDAL library (libhdal, linked into the
 * vendor App). Through it user space describes graphs of em entities (capture,
 * scaler, encoders, display, audio, datain/dataout), sets up the buffer pools,
 * updates entity parameters and runs user-triggered jobs.
 *
 * This is the user ABI of the Xiongmai NA51103 build (vpd v2.133, AHB80N04R-MH-V3
 * firmware of 2023): ioctl numbers and structure sizes are the ones the vendor
 * module decodes and the vendor App issues (each size is pinned by a static
 * assert in vpd/vpd_abi.c). Layouts follow the NA51068 SDK's vpd_ioctl.h,
 * trig_ioctl.h, common_def.h and common_param.h where this build agrees with
 * them; the differences are marked "XM". The older NBD80N32RA build (vpd
 * v2.132) has a usr_buffer_info_t one word shorter, so its user-trigger and
 * VG-buffer structures are 8 bytes smaller each (see vpd/README.md).
 *
 * AArch64 (NBD80N36RA-KL-V3, vpd v2.136 aarch64 and its glibc App): the same
 * source compiled LP64. Fields that are pointers, longs or addresses in the
 * vendor build are unsigned long here, so the structures grow with them;
 * the packed ones (aligned(8)) keep no padding. Where v2.136 differs beyond
 * width (a field more, a field less, another order) the layout is chosen by
 * NVT_ABI_64 and marked "v2.136". Sizes in comments: AArch32 / AArch64.
 * All taken from the aarch64 vpd.ko's handlers (copy sizes, the offsets
 * they read and write); vpd/vpd_abi.c pins them.
 *
 * Plain C types (enums as unsigned int): the header builds in the kernel, in
 * user space (tools/vpd.c) and on the host (tests/vpd_test.c, LP64, so the
 * AArch64 layouts).
 */
#ifndef _KFLOW_COMMON_VPD_H_
#define _KFLOW_COMMON_VPD_H_

#include <kflow_common/usr.h>	/* dim_t, rect_t, usr_buffer_info_t, ... */
#include <kwrap/ioctl.h>
#include <nvt_abi.h>

#define VPD_DEV_NAME		"vpd"

/* VPD_GET_PLATFORM_VERSION: what this build reports (v2.133 / v2.136) */
#define VPD_VERSION_CODE	NVT_ABI(0x00020085, 0x00020088)

#define VPLIB_NULL_VALUE	0xFEFEFEFE	/* "not set" in entity data */

/* ---- graph ids ---- */

/* id = chip[31:24] cpu[23:16] graph[15:0]; graphs 1..VPD_MAX_GRAPH_ID */
#define VPD_GRAPH_ID(id)	((unsigned int)(id) & 0xffff)
#define VPD_MAX_GRAPH_ID	8
#define VPD_MAX_ENTITY_NUM	10
#define VPD_MAX_BUFFER_NUM	4
#define VPD_MAX_LINE_ENTITY_NUM	16
#define VPD_MAX_STRING_LEN	64

#define VPD_LINE_MAGIC_NUM	0x4c494e45	/* "LINE" */
#define VPD_ENTITY_MAGIC_NUM	0x454e5459	/* "ENTY" */

/* vpd_graph_t.type */
#define GRAPH_ENCODE		1
#define GRAPH_DISPLAY		2
#define GRAPH_AU_GRAB		3
#define GRAPH_AU_RENDER		4
#define GRAPH_AU_LIVESOUND	5
#define GRAPH_FILE_ENC		6

/* vpd_entity_t.type */
#define VPD_NONE_ENTITY_TYPE		0
#define VPD_CAP_ENTITY_TYPE		1
#define VPD_DEC_ENTITY_TYPE		2
#define VPD_VPE_1_ENTITY_TYPE		3
#define VPD_VPE_N_ENTITY_TYPE		4
#define VPD_H26X_ENC_ENTITY_TYPE	5
#define VPD_MJPEGE_ENTITY_TYPE		6
#define VPD_DISP_ENTITY_TYPE		7
#define VPD_DIN_ENTITY_TYPE		8
#define VPD_DOUT_ENTITY_TYPE		9
#define VPD_AU_GRAB_ENTITY_TYPE		10
#define VPD_AU_RENDER_ENTITY_TYPE	11
#define VPD_OSG_ENTITY_TYPE		12
#define VPD_3DNR_ENTITY_TYPE		13
#define VPD_DI_ENTITY_TYPE		14
#define VPD_TOTAL_ENTITY_CNT		15

/* vpd_entity_t.feature */
#define VPD_FLAG_OUTBUF_MAX_CNT		(1 << 0)
#define VPD_FLAG_INBUF_MAX_CNT		(1 << 1)
#define VPD_FLAG_HIGH_PRIORITY		(1 << 2)
#define VPD_FLAG_STOP_WHEN_APPLY	(1 << 3)
#define VPD_FLAG_NEED_INBUF		(1 << 4)
#define VPD_FLAG_FLOW_BY_TICK		(1 << 5)
#define VPD_FLAG_ONE_BY_TICK		(1 << 6)
#define VPD_FLAG_NO_PUTJOB		(1 << 7)
#define VPD_FLAG_REFERENCE_CLOCK	(1 << 8)
#define VPD_FLAG_NON_BLOCK		(1 << 9)
#define VPD_FLAG_GROUP			(1 << 10)
#define VPD_FLAG_DONT_CARE_CB_FAIL	(1 << 11)
#define VPD_FLAG_DIR_CB			(1 << 12)
#define VPD_FLAG_ENODE_ENABLE		(1 << 13)
#define VPD_FLAG_SYNC_TUNING		(1 << 14)
#define VPD_FLAG_JOB_SEQUENCE_FIRST	(1 << 15)
#define VPD_FLAG_JOB_SEQUENCE_LAST	(1 << 16)
#define VPD_FLAG_LOW_FRAMERATE		(1 << 17)
#define VPD_FLAG_NEED_TWO_JOB		(1 << 18)

/* pool types (vpbuf_pool_type_t); 0..34 are the vendor's named pools */
#define VPD_DISP0_IN_POOL		0
#define VPD_DISP0_CAP_OUT_POOL		6
#define VPD_DISP0_ENC_SCL_OUT_POOL	12
#define VPD_DISP0_ENC_OUT_POOL		18
#define VPD_DISP_DEC_IN_POOL		24
#define VPD_DISP_DEC_OUT_POOL		25
#define VPD_DISP_DEC_OUT_RATIO_POOL	26
#define VPD_ENC_CAP_OUT_POOL		27
#define VPD_ENC_SCL_OUT_POOL		28
#define VPD_ENC_OUT_POOL		29
#define VPD_FLOW_MD_POOL		30
#define VPD_AU_ENC_AU_GRAB_OUT_POOL	31
#define VPD_AU_DEC_AU_RENDER_IN_POOL	32
#define VPD_COMMON_POOL			33
#define VPD_USER_BLK			34
#define VPD_END_POOL			35	/* no pool / list end */
#define VPD_POOL_TYPE_COUNT		36

/* vpd_vpe_1_entity_t etc. "not set" values are VPLIB_NULL_VALUE */

/* ---- graph description (VPD_SET_GRAPH) ---- */

typedef struct {
	int line_idx;		/* line of the graph */
	int id;			/* graph id (chip/cpu/graph) */
	long entity_fd;		/* a long (8 bytes at 8) in v2.136 aarch64 */
	int gs_ver_id;
	int reserve[1];
} vpd_channel_fd_t;		/* 20 / 24 bytes */

typedef struct {
	unsigned int type;		/* pool type (VPD_*_POOL) */
	char name[VPD_MAX_STRING_LEN];	/* gs buffer name of the link */
	int width;
	int height;
	int fps;
	int vch;
	unsigned int dst_fmt;		/* vpd_buf_type_t */
	int gs_flow_rate;		/* in[15:0] out[31:16], 0: none */
	int is_duplicate;
	unsigned int ddr_id;
	unsigned int size;
	unsigned int win_size;
	unsigned int count_decuple;	/* buffer count * 10 */
	unsigned int max_counts;
	unsigned int min_counts;
	int enable;
} vpd_pool_t;			/* 124 bytes */

typedef struct {
	unsigned int type;		/* VPD_*_ENTITY_TYPE */
	int feature;			/* VPD_FLAG_* */
	int group_id;			/* VPLIB_NULL_VALUE: none */
	vpd_pool_t pool[VPD_MAX_BUFFER_NUM];	/* output buffers */
	int sn;				/* the entity: em fd layout, type[31:24] */
	unsigned long e;		/* (kernel) entity data, set by vpd */
	unsigned long priv;		/* (kernel) vpd's private data */
	unsigned int ap_bindfd;
	int extra_buffers;
	int max_buffer_size;
} vpd_entity_t;			/* 532 / 544 bytes */

/*
 * The VPD_SET_GRAPH argument: this header, then len - sizeof(vpd_graph_t)
 * bytes of entities and lines, all addressed by offsets from the start of
 * the header:
 *   entity: magic "ENTY", next entity offset (0 ends), vpd_entity_t, the
 *           entity's data (vpd_*_entity_t, size by type)
 *   line:   magic "LINE", next line offset (0 ends), line_idx, link_nr,
 *           link_nr * { in entity offset, out entity offset }
 * Entity offsets in links point at the entity's magic.
 */
typedef struct {
	int valid;		/* vpd: graph in use; gmlib sets bit 31 to force exit */
	char name[20];
	int len;		/* total size of the description */
	int id;			/* in: 0 to allocate; out: the graph id */
	int buf_size;
	unsigned int type;	/* GRAPH_* */
	int entity_nr;
	int line_nr;
	unsigned long group;	/* gmlib only */
	unsigned long gs_priv;	/* vpd */
	unsigned long entity_priv;	/* vpd */
	unsigned int entity_offs;	/* first entity */
	unsigned int line_offs;		/* first line */
} __attribute__((packed, aligned(8))) vpd_graph_t;	/* 72 / 80 bytes */

#define VPD_ENTITY_HEAD_LEN	8	/* magic + next offset */
#define VPD_LINE_HEAD_LEN	16	/* magic + next + line_idx + link_nr */

typedef struct {
	unsigned int in_offs;
	unsigned int out_offs;
} vpd_link_entity_offs_t;

typedef struct {
	int array[1];		/* bit n: graph n */
} vpd_graph_list_t;		/* VPD_APPLY */

/*
 * VPD_UPDATE_ENTITY_SETTING: new data for an entity of an applied graph.
 * The vendor vpd finds the entity by the line index (+8) and the graph id
 * (+12); libhdal puts the entity's em fd at +20 and the graph id again at
 * +28.
 */
typedef struct {
	unsigned int magic;	/* VPD_ENTITY_MAGIC_NUM */
	int len;		/* total size, entity data follows the header */
	vpd_channel_fd_t channel_fd;	/* line and graph id of the entity */
	int id;
	vpd_entity_t entity;
	unsigned int entity_offs;	/* offset of the entity data from magic */
} __attribute__((packed, aligned(8))) vpd_update_entity_t;	/* 568 / 584 bytes */

typedef struct {
	int len;
	int id;
	vpd_channel_fd_t channel_fd;
	unsigned int type;	/* VPD_*_ENTITY_TYPE wanted */
	int get_fd;		/* out: its em fd, 0 if none */
} __attribute__((packed, aligned(8))) vpd_get_fd_t;	/* 40 bytes */

typedef struct {
	unsigned int type;	/* em entity type (TYPE_*) */
	int chip;
	int engine;
	int minor;
	int fd;			/* out */
} __attribute__((packed, aligned(8))) vpd_usr_proc_fd_t;	/* 24 bytes */

typedef struct {
	int id;			/* low 16 bits 0: list the graphs in use */
	unsigned long g_array;	/* int[VPD_MAX_GRAPH_ID + 1] in user space */
} __attribute__((packed, aligned(8))) vpd_query_graph_t;	/* 8 / 16 bytes */

/* ---- entity data (vpd_entity_t.e) ---- */

typedef struct {			/* 128 bytes */
	unsigned int pch;
	unsigned int cap_vch;
	unsigned int path;
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int dst_fmt;
	dim_t src_bg_dim;
	dim_t dst_bg_dim;
	rect_t dst_rect;
	rect_t crop_rect;
	unsigned int target_fps;
	unsigned int fps_ratio;
	unsigned int method;
	int dma_number;
	int drc_mode;
	int auto_aspect_ratio;
	int dummy_skip;
	int frame_retrieve_when_overrun;
	unsigned int flip_mode;
	int is_right_extend;
	int pallete_idx;
	unsigned int ext_manual_h;
	unsigned int ext_manual_v;
	unsigned int md_offset;
} vpd_cap_entity_t;

typedef struct {			/* 52 bytes; XM: two words more */
	int pch;
	int attr_vch;
	pos_t dst_pos;
	dim_t dst_bg_dim;
	unsigned int dst_fmt;
	unsigned int yuv_width_threshold;
	unsigned int sub_yuv_ratio;
	unsigned int max_ref_num;
	unsigned int codec_type;	/* 0 jpeg, 1 h264, 2 h265 */
	unsigned int dec_out_mode;	/* XM, sent in em's dec_out_mode [7:0] */
	unsigned int xm_word12;		/* XM, sent in em's dec_out_mode [15:8] */
} vpd_dec_entity_t;

typedef struct {			/* 264 / 268 bytes */
	int attr_vch;
	int pch_count;
	int engine_nu;
	int predict_enable;
	unsigned int pch;
	unsigned int src_fmt;
	int is_dynamic_src_rect;
	dim_t src_bg_dim;
	rect_t crop_rect;
	dim_t crop_bg_dim;
	rect_t crop_rect2;
	dim_t crop_bg_dim2;
	rect_t src_rect;
	rect_t src_rect2;
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int src_x_offset;
	unsigned int dst_fmt;
	dim_t dst_bg_dim;
	dim_t dup_dst_bg_dim;
	int dup_src_region;
	rect_t dst_rect;
	rect_t dst_rect2;
	rect_t hole;
	unsigned int draw_sequence;
	unsigned int di_mode;
	unsigned int dn_mode;
	unsigned int shrp_mode;
	unsigned int spnr;
	unsigned int tmnr;
	unsigned int sharpness;
	unsigned int false_color;
	unsigned int flip_mode;
	unsigned int rotate_mode;
	unsigned int aspect_ratio_palette;
	unsigned int cas_scl_ratio;
	unsigned int cas_scl_offset;
	unsigned int copy_raw_enable;
	unsigned int is_combined_job;
	unsigned int sub_ratio_thld;
#if NVT_ABI_64
	unsigned int reserved_v2136;	/* v2.136: one word more (entity size 268), use unknown */
#endif
} vpd_vpe_1_entity_t;

typedef struct {			/* 732 / 744 bytes */
	int pch;
	unsigned int enc_type;
	unsigned int src_frame_rate;
	unsigned int fps_ratio;
	unsigned int bitrate;
	unsigned int rc_mode;		/* 0..3: CBR VBR FIXQP EVBR */
	struct { unsigned int init_val, max_val, min_val; } p_qp, i_qp;
	struct { unsigned int idr_period, svc_layer, ltr_period; } idr_interval;
	unsigned int enable_gray_coding;
	unsigned int enable_source_out;
	struct {
		unsigned int matrix_coefficient;
		unsigned int transfer_character;
		unsigned int colour_primary;
		unsigned int video_format;
		unsigned int full_range;
		unsigned int is_enc_frame_rate;
	} vui_format;
	struct { unsigned int width, height; } vui_sar;
	unsigned int vui_param_value;
	unsigned int vui_sar_value;
	struct {
		unsigned int aq_enable, i_strength, p_strength, max_qp, min_qp;
	} aq;
	unsigned int slice_type;
	unsigned int slice_number;
	unsigned int di_mode;
	unsigned int dn_mode;
	unsigned int shrp_mode;
	unsigned int spnr;
	unsigned int tmnr;
	unsigned int sharpness;
	struct { unsigned int type_value, level_value, coding_symbol_value; } profile;
	unsigned int checksum_type_value;
	unsigned int rotate_mode;
	struct {
		unsigned int ip_weight, kp_weight, raw_rc_range, raw_rc_step;
		unsigned int raw_rc_enable, motion_aq_enable, motion_aq_strength;
	} qp_offset;
	struct { unsigned int static_time, change_pos, still_frame_cnt; } rc_feature;
	struct {
		unsigned int i_frame_qp, kp_frame_qp, p_frame_qp, motion_ratio_threshold;
	} evbr_qp;
	unsigned int src_fmt;
	dim_t src_bg_dim;
	rect_t src_rect;
	h26x_param_set hdal_params;	/* first word non-zero: sent as is */
} vpd_h26x_enc_entity_t;

typedef struct {			/* 68 bytes; XM: one word more */
	int pch;
	unsigned int src_fmt;
	dim_t src_bg_dim;
	rect_t src_rect;
	struct {			/* XM order and fields (as em's video_data_jpeg_e_t) */
		unsigned int vbr_mode;
		unsigned int quality;	/* em qp_value */
		unsigned int min_qp;
		unsigned int max_qp;
		unsigned int bitrate;
		unsigned int frame_rate_base;
		unsigned int frame_rate_incr;
	} rc;
	unsigned int rotate_mode;
	unsigned int restart_interval;
} vpd_mjpege_entity_t;

typedef struct {			/* 56 bytes */
	int lcd_vch;
	unsigned int src_fmt;
	dim_t src_bg_dim;
	rect_t src_rect;
	rect_t disp1_rect;
	unsigned int src_frame_rate;
	unsigned int feature;
} vpd_disp_entity_t;

typedef struct {			/* 40 bytes; XM: four words more */
	int pch;
	unsigned int fmt;
	dim_t buf_dim;			/* em: src_bg_dim */
	dim_t dim;			/* XM, em: src_dim */
	int attr_vch;
	int is_audio;
	unsigned int side_info_offset;	/* XM */
	unsigned int side_info_size;	/* XM */
} vpd_din_entity_t;

typedef struct {			/* 24 bytes */
	unsigned int id;
	int is_raw_out;
	unsigned int raw_out_size;
	unsigned int src_frame_rate;
	unsigned int fps_ratio;		/* num[31:16] den[15:0] */
	unsigned int md_offset;
} vpd_dout_entity_t;

#define VPD_MAX_PCH_COUNT	65
typedef struct {			/* 1592 bytes */
	unsigned int au_group_no;
	unsigned int sample_rate;
	unsigned int sample_bits;
	unsigned int tracks;
	unsigned int ch_bmp;
	unsigned int ch_bmp2;
	unsigned int frame_samples;
	int pch_count;
	struct {
		unsigned int pch;
		unsigned int vch;
		unsigned int enc_type;	/* 0..5 */
		unsigned int bitrate;
		unsigned int buf_offset;
		unsigned int buf_size;
	} pch_param[VPD_MAX_PCH_COUNT];
} vpd_au_grab_entity_t;

typedef struct {			/* 40 bytes */
	unsigned int src_vch;
	unsigned int ch_bmp;
	unsigned int ch_bmp2;
	unsigned int resample_ratio;
	unsigned int encode_type;
	int block_size;
	int sync_with_lcd_vch;
	int sample_rate;
	int sample_bits;
	unsigned int tracks;
} vpd_au_render_entity_t;

typedef struct {			/* 20 bytes */
	int attr_vch;
	unsigned int src_fmt;
	dim_t src_bg_dim;
	unsigned int osg_param_1;	/* direction in [31:30] */
} vpd_osg_entity_t;

typedef struct {			/* 52 bytes */
	int attr_vch;
	int pch_count;
	int engine_nu;
	int predict_enable;
	unsigned int pch;
	unsigned int src_fmt;
	dim_t src_dim;
	unsigned int dst_fmt;
	dim_t dst_dim;
	unsigned int di_mode;
	unsigned int dn_mode;
} vpd_di_entity_t;

/* ---- system information ---- */

typedef struct {
	unsigned int version;		/* VPD_VERSION_CODE */
	char compiler_date[16];
	char compiler_time[16];
} vpd_version_t;			/* 36 bytes */

typedef struct {
	unsigned int dbg_level;		/* gmlib_dbglevel */
	unsigned int dbg_mode;		/* gmlib_dbgmode */
	unsigned int dbg_quiet;		/* quiet */
} vpd_gmlib_dbg_t;			/* 12 bytes */

typedef struct {
	unsigned int length;		/* at most 318 */
	unsigned long str;		/* user pointer */
} vpd_send_log_t;			/* 8 / 16 bytes */

typedef struct {
	char name[48];
	unsigned int id;
	unsigned int width;
	unsigned int height;
} vpd_lcd_res_info_t;

typedef struct {			/* 28 bytes, bit fields as in the SDK */
	unsigned int word[3];
	int reserved[4];
} vpd_chip_info_t;

typedef struct {			/* 40 bytes */
	unsigned int word[3];		/* vcapch, chipid, paths, scan, fps / ch, vlos / w, h */
	unsigned int engine_minor;
	unsigned int ability[2];
	int reserved[4];
} vpd_cap_sys_info_t;

typedef struct {			/* 228 / 240 bytes */
	unsigned int word[2];		/* lcdid, chipid, is3di, fps, type, ... */
	vpd_lcd_res_info_t fb0_win;
	vpd_lcd_res_info_t desk_res;
	vpd_lcd_res_info_t output_type;
	unsigned long fb_vaddr;
	int active;
	unsigned int lcd_fmt;		/* src_fmt of the display entity */
	unsigned int max_pixel_per_bits;
	unsigned int reserved[6];
} vpd_lcd_sys_info_t;

#define VPD_MAX_CHIP_NUM		4
#define VPD_MAX_CAPTURE_CHANNEL_NUM	128
#define VPD_MAX_LCD_NUM			6

/*
 * VPD_GET/UPDATE_PLATFORM_INFO. The capture and display parts are laid
 * out as in the SDK; this build keeps fewer audio entries than the SDK's
 * 40 + 32, and the rest (audio, dec/enc/spec info, buffer formats) is
 * opaque here: vpd only stores and returns it.
 */
typedef struct {
	unsigned int graph_type;
	char graph_name[48];
	vpd_chip_info_t chip_info[VPD_MAX_CHIP_NUM];
	vpd_cap_sys_info_t cap_info[VPD_MAX_CAPTURE_CHANNEL_NUM];
	vpd_lcd_sys_info_t lcd_info[VPD_MAX_LCD_NUM];	/* at 5284 */
	unsigned char rest[1676];			/* at 6652 / 6724 */
} __attribute__((packed, aligned(8))) vpd_sys_info_t;	/* 8328 / 8400 bytes */

typedef struct {
	unsigned char qp;
	unsigned char ratio;
} vpd_enc_qp_ratio_t;

#define QP_RATIO_TABLE_NU	20
#define JPG_QP_RATIO_TABLE_NU	100	/* XM */
typedef struct {
	vpd_enc_qp_ratio_t h264_qp_ratio_table[QP_RATIO_TABLE_NU];
	vpd_enc_qp_ratio_t h265_qp_ratio_table[QP_RATIO_TABLE_NU];
	vpd_enc_qp_ratio_t jpg_qp_ratio_table[JPG_QP_RATIO_TABLE_NU];
} vpd_sys_spec_info_t;			/* 280 bytes (SDK 120) */

/* VPD_SET_ENC_QP_RATIO: codec 0 jpeg (100 entries), 1 h264, 2 h265 (20) */
typedef struct {
	unsigned int codec_type;
	unsigned long p_table;		/* user pointer to vpd_enc_qp_ratio_t[] */
} vpd_codec_qp_ratio_t;			/* 8 / 16 bytes */

/* ---- notifications (read(), VPD_GET_SIG_INFO) ---- */

#define INFO_TYPE_UNKNOWN		0
#define INFO_TYPE_PERF_LOG		1
#define INFO_TYPE_GMLIB_DBGMODE		3
#define INFO_TYPE_GMLIB_DBGLEVEL	4
#define INFO_TYPE_SIGNAL_LOSS		5
#define INFO_TYPE_SIGNAL_PRESENT	6
#define INFO_TYPE_FRAMERATE_CHANGE	7
#define INFO_TYPE_HW_CONFIG_CHANGE	8
#define INFO_TYPE_TAMPER_ALARM		9
#define INFO_TYPE_TAMPER_ALARM_RELEASE	10
#define INFO_TYPE_AU_BUF_UNDERRUN	11
#define INFO_TYPE_AU_BUF_OVERRUN	12
#define INFO_TYPE_HDAL_LOG		13
#define INFO_TYPE_HDAL_FLOW		14
#define INFO_TYPE_GMLIB_FLOW		15
#define INFO_TYPE_DATA			100

#define INFO_TYPE_HDAL_LOG_MSG_LEN	32

typedef struct {
	int info_type;
	unsigned long sig_jiffies;	/* when it was generated */
	unsigned long query_jiffies;
	union {
		struct {
			unsigned int entity_type;	/* VPD_*_ENTITY_TYPE */
			unsigned int gmlib_vch;
		} general_notify;
		struct {
			unsigned char msg[INFO_TYPE_HDAL_LOG_MSG_LEN];
			unsigned int flow;
		} hdal_data;
		unsigned int words[9];
	};
	int reserved[4];
} vpd_sig_info_t;			/* 64 / 80 bytes */

#define VPD_SIG_RING_SIZE	1024

/* ---- memory pools (VPD_SET_MEM_INIT) ---- */

#define VPD_MAX_POOL_NUM	128
#define VPD_SHARED_POOL_NUM	5	/* XM (SDK 4) */
#define VPD_MAX_DDR_NUM		8

typedef struct {
	unsigned int ddr_id;		/* 0..7 */
	unsigned int type;		/* pool type, VPD_END_POOL: unused */
	unsigned int attr;		/* XM, printed as "Type"; use unknown */
	unsigned int size;		/* 0 ends the list */
	unsigned long start_addr;	/* physical */
	unsigned int blk_size;
	unsigned int blk_cnt;
	unsigned int shared_pool[VPD_SHARED_POOL_NUM];	/* hybrid members, VPD_END_POOL: none */
	unsigned int add_to_ms;		/* 0: entry skipped */
} vpd_pool_size_info_t;			/* 52 / 56 bytes (SDK 44) */

typedef struct {
	vpd_pool_size_info_t pool_info[VPD_MAX_POOL_NUM];
	unsigned long ddr_info[32];	/* XM: kept, returned by VPD_GET_HDAL_DDR_INFO */
} vpd_mem_init_t;			/* 6784 / 7424 bytes */

/* VPD_CLEAR_BLK_BY_POOL: the DDR id first (vendor vpd.ko and libhdal, both widths) */
typedef struct {
	unsigned int ddr_id;
	char pool_name[32];
} vpd_clear_pool_blk_t;			/* 36 bytes */

/* ---- cache, addresses, time ---- */

#define VPD_FLUSH_DIR_BIDIRECTIONAL	0
#define VPD_FLUSH_DIR_DMA_TO_DEVICE	1
#define VPD_FLUSH_DIR_DMA_FROM_DEVICE	2
typedef struct {
	unsigned int dir;
	unsigned long addr_va;		/* user virtual */
	unsigned int size;
} vpd_flush_data_t;			/* 12 / 24 bytes */

typedef struct {
	unsigned long va;		/* in: user virtual address */
	unsigned long pa;		/* out */
	int cached;			/* out */
} vpd_get_usr_va_info_t;		/* 12 / 24 bytes */

/* mmap(): offset = physical address; with this bit in the offset, uncached */
#define NONCACHE_FLAG		0x80000000

/* ---- HDAL process bookkeeping and limits (XM) ---- */

#define VPD_HDAL_CMD_PID	1	/* arg[0]: 1 add, 0 remove; arg[3]: pid */
#define VPD_HDAL_CMD_FLAG	4	/* arg[0]: flag */
typedef struct {
	unsigned int cmd;
	unsigned int arg[19];
} vpd_hdal_module_info_t;		/* 80 bytes */
/*
 * What VPD_GET_HDAL_MODULE_INFO returns, as the vendor vpd.ko keeps it
 * (arg[i] at byte 4 + 4 * i): arg[1] (byte 8) bit 0 while a pid is
 * registered, arg[2] the count, arg[3..10] the pids (added at slot
 * count % 8), arg[11] (byte 0x30) the VPD_HDAL_CMD_FLAG flag. libhdal
 * reads bytes 8 and 0x30.
 */
#define VPD_HDAL_INFO_REG	1
#define VPD_HDAL_INFO_COUNT	2
#define VPD_HDAL_INFO_PIDS	3	/* 8 of them */
#define VPD_HDAL_INFO_FLAG	11

typedef struct {
	unsigned int lcd_idx;		/* 0..5 */
	unsigned int fps;		/* at most 60; default 30 */
} vpd_hdal_max_fps_t;			/* 8 bytes */

typedef struct {
	unsigned int type;		/* 0 cap 1 proc 2 dec 3 enc 4 osg 5 out 6 grab 7 render */
	unsigned int chk_in_buf;	/* 0, 1 */
	unsigned int chk_out_buf;	/* 0, 1 */
} vpd_chk_trigger_buf_t;		/* 12 bytes */

/* ---- user triggers through /dev/vpd (trig_ioctl.h, AHB layout) ---- */

typedef struct {
	unsigned int type;	/* USR_ENTITY_TYPE_* */
	int chip;
	int engine;
	int minor;
	int fd;			/* out */
} __attribute__((packed, aligned(8))) usr_proc_fd_t;	/* 24 bytes */

#define USR_PROC_STOP_FD		0
#define USR_PROC_STOP_FD_DOWNSTREAM	1
#define USR_PROC_STOP_FD_BUF_CLEAR	2

typedef struct {
	unsigned long queue_handle;	/* out (CREATE), in (DESTROY) */
} __attribute__((packed, aligned(8))) usr_proc_queue_info_t;	/* 8 bytes */

typedef struct {
	usr_proc_fd_t usr_proc_fd;	/* .fd */
	int mode;			/* USR_PROC_STOP_* */
} __attribute__((packed, aligned(8))) usr_proc_stop_trigger_t;	/* 32 bytes */

typedef struct {
	usr_proc_fd_t usr_proc_fd;
	unsigned long queue_handle;
	unsigned int left_frames;	/* out: triggered, not yet done */
	unsigned int done_frames;	/* out: done, not yet received */
	unsigned int dti_buf_cnt;
} __attribute__((packed, aligned(8))) usr_proc_queue_status_t;	/* 40 / 48 bytes */

/*
 * The trigger structures. queue_handle 0: run synchronously (vpe: refused);
 * otherwise the result goes to that queue and is fetched with the matching
 * USR_PROC_RECV_DATA_* ioctl, which returns p_user_data with it.
 */
typedef struct {
	unsigned int fd;
	usr_buffer_info_t out_frame_buffer;
	usr_video_frame_info_t out_frame_info;	/* type, dim */
	dim_t src_bg_dim;
	struct { int ch, path, frame_rate; } info;
	struct {
		int enable;
		rect_t src_crop;
		rect_t dst_rect;
	} scale;
	unsigned int flip_mode;
	unsigned int ext_manual_h;
	unsigned int ext_manual_v;
	unsigned int cap_method;	/* XM */
	dim_t dst_bg_dim;
	unsigned long queue_handle;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_trigger_capture_t;	/* 224 / 256 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t in_frame_buffer;
	usr_buffer_info_t out_frame_buffer;
	usr_video_frame_info_t in_frame_info;
	usr_video_frame_info_t out_frame_info;
	struct { rect_t src_rect, dst_rect; } scale;
	struct { int enable; unsigned int flip_mode, rotate_mode; } transform;
	struct {
		int enable;
		unsigned int di_mode, dn_mode, shrp_mode;
		int false_color;
	} quality;
	unsigned long queue_handle;
	unsigned long p_user_data;
	unsigned long p_next;		/* user pointer to the next job of the group */
	unsigned int vpe_num;
	unsigned int uv_swap;
	unsigned int sub_ratio_thld;
	unsigned int side_info_ofs;	/* XM */
	unsigned int side_info_size;	/* XM */
#if NVT_ABI_64
	unsigned int vpe_slice;		/* v2.136: VPLIB_NULL_VALUE none, else slice [15:0] */
#endif
} __attribute__((packed, aligned(8))) usr_proc_trigger_vpe_t;	/* 360 / 424 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t in_frame_buffer;
	usr_video_frame_info_t in_frame_info;
	unsigned int direction;
	unsigned long queue_handle;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_trigger_osg_t;	/* 144 / 176 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t in_frame_buffer;
	usr_video_frame_info_t in_frame_info;
	usr_lcd_param_t lcd_param;
	int is_cb_put_queue;		/* XM */
	unsigned long queue_handle;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_trigger_lcd_t;	/* 192 / 224 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t out_frame_buffer;
	usr_au_grab_param_t au_grab_param;
	unsigned long queue_handle;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_trigger_au_grab_t;	/* 104 / 136 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t in_frame_buffer;
	usr_au_render_param_t au_render_param;
	unsigned long queue_handle;
	unsigned long p_user_data;
	int is_cb_put_queue;
} __attribute__((packed, aligned(8))) usr_proc_trigger_au_render_t;	/* 104 / 136 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t in_bs_buffer;
	usr_buffer_info_t out_frame_buffer;
	usr_buffer_info_t vps_buffer;
	usr_buffer_info_t sps_buffer;
	usr_buffer_info_t pps_buffer;
	usr_buffer_info_t ref_frame_buffer;
	/* in: type, dim, poc, codec (src_fmt 0 jpeg 1 h264 2 h265), ...; out (synchronous): decoded type, dim */
	usr_video_frame_info_t decoded_out_frame_info;
	unsigned long queue_handle;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_trigger_decode_t;	/* 464 / 616 bytes */

typedef struct {
	unsigned int fd;
	usr_buffer_info_t in_frame_buffer;
	usr_buffer_info_t max_out_bs_buffer;
	usr_video_frame_info_t in_frame_info;
	usr_buffer_info_t ref_frame_buffer;
	unsigned int enc_type;		/* 0 jpeg, else h26x (usr_enc_type_t) */
	unsigned int force_keyframe;	/* h26x */
	unsigned int reserved67;
	unsigned int jpeg_fps_ratio;	/* jpeg: num[15:0] den[31:16] (struct usr_fps_ratio) */
	union {
		struct {
			usr_jpeg_enc_param_t param;
			unsigned int reserved;
		} jpeg;
		h26x_param_set h26x;	/* update_mask says which blocks are passed */
	};
	int out_bs_length;		/* out (synchronous) */
	int out_slice_type;
	unsigned long queue_handle;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_trigger_adv_encode_t;	/* 760 / 856 bytes */

/* results (USR_PROC_RECV_DATA_*); queue_handle and wait_ms (ms, <= 0: no wait) in */
typedef struct {
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned long long timestamp;
	unsigned long addr_pa;
	unsigned int out_w;
	unsigned int out_h;
	unsigned int out_fmt;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_cap_cb_info_t;	/* 48 / 56 bytes */

typedef struct {			/* XM: ddr_id added */
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	unsigned int ddr_id;
	unsigned long addr_pa;
	int status;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_vpe_cb_info_t;	/* 32 / 40 bytes */

typedef struct {			/* XM: buf_type2 added */
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	dim_t dim;
	dim_t dim2;
	dim_t bg_dim;
	dim_t bg_dim2;
	unsigned int buf_type;
	unsigned int buf_type2;
	unsigned long addr_pa;
	unsigned long addr_pa2;
	unsigned int poc_info;
	unsigned int ddr_id;
	unsigned long p_user_data;
	unsigned long long timestamp;
} __attribute__((packed, aligned(8))) usr_proc_dec_cb_info_t;	/* 88 / 104 bytes */

typedef struct {			/* XM: bs_info added */
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned long addr_pa;
	unsigned int bs_info;
	unsigned int ddr_id;
	unsigned int bs_len;
	unsigned long p_user_data;
	unsigned int qp;
	unsigned int evbr_state;
	unsigned int frame_type;
	unsigned int slice_type;
	unsigned int stats[21];		/* sps_offset .. psnr_v_mse, as usr_enc_cb_info */
	unsigned int motion_ratio;
	unsigned long long timestamp;
} __attribute__((packed, aligned(8))) usr_proc_adv_enc_cb_info_t;	/* 152 / 160 bytes */

typedef struct {			/* XM order */
	unsigned long queue_handle;
	unsigned long addr_pa;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned int ddr_id;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_lcd_cb_info_t;	/* 32 / 40 bytes */

typedef struct {			/* XM: addr_pa added */
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	unsigned long addr_pa;
	int status;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_osg_cb_info_t;	/* 24 / 40 bytes */

typedef struct {
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned int timestamp;
	struct { unsigned int offset, size; } ch[USR_AU_GRAB_MAX_CH_COUNT];
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_au_grab_cb_info_t;	/* 280 / 288 bytes */

typedef struct {
	unsigned long queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned long p_user_data;
} __attribute__((packed, aligned(8))) usr_proc_au_render_cb_info_t;	/* 24 / 32 bytes */

/* ---- bitstreams to and from user space (datain / dataout) ---- */

#define VPD_POLL_READ		1	/* a dataout has a bitstream */
#define VPD_POLL_WRITE		2	/* a datain wants one */

typedef struct {
	unsigned int event;		/* VPD_POLL_* that is ready, 0 if not */
	unsigned int bs_len;		/* read: bitstream length; write: buffer size */
	unsigned int extra_len;		/* read: mv/second audio bitstream length */
	unsigned int keyframe;		/* read: 1 for an I frame */
	unsigned long long timestamp __attribute__((packed, aligned(4)));
} vpd_poll_ret_events_t;		/* 24 bytes (XM: timestamp added) */

typedef struct {
	vpd_channel_fd_t channel_fd;	/* line_idx, id: the datain/dataout's line; gs_ver_id: its fd (out) */
	unsigned long fd;		/* gmlib's */
	unsigned int event;		/* VPD_POLL_READ or VPD_POLL_WRITE */
	vpd_poll_ret_events_t revent;	/* out */
	unsigned int reserved;
} vpd_poll_obj_t;			/* 56 / 64 bytes (XM) */

typedef struct {
	int timeout_ms;			/* -1: 8 s */
	unsigned int nr_poll;
	unsigned long poll_objs;	/* user pointer to vpd_poll_obj_t[nr_poll] */
} vpd_poll_t;				/* 12 / 16 bytes */

/*
 * One bitstream from a dataout (XM layout). The kernel addresses (*_va,
 * *_pa) are vpd's own and zeroed before the structure goes back to user
 * space. v2.136 (aarch64) has another head: no second part in its user
 * layout, the physical address (with the DDR id in its low 4 bits) at 48;
 * open_vpd keeps its second part in words that build leaves unused
 * (bs2_len at 44, bs2_pa at 60, bs2_va after priv), all kernel-only.
 */
typedef struct {
#if NVT_ABI_64
	unsigned long extra_va;		/* 0: audio: the second bitstream */
	unsigned int extra_len;		/* 8 */
	unsigned int ddr_id;		/* 12 */
	unsigned long bs_va;		/* 16: kernel address (first part) */
	unsigned int bs_len;		/* 24: first part; 0 if no bs_buf was given */
	unsigned int new_bs;		/* 28 */
	unsigned int codec;		/* 32 */
	unsigned int bitstream_type;	/* 36 */
	unsigned int ref_frame;		/* 40 */
	unsigned int bs2_len;		/* 44: open_vpd only */
	unsigned long bs_pa;		/* 48: | ddr_id in [3:0] (vendor) */
	unsigned int checksum;		/* 56 */
	unsigned int bs2_pa;		/* 60: open_vpd only (DRAM is below 4 GiB) */
#else
	unsigned int extra_va;		/* audio: the second bitstream */
	unsigned int extra_len;
	unsigned int ddr_id;
	unsigned int bs_va;		/* kernel address (first part) */
	unsigned int bs_pa;
	unsigned int bs_len;		/* first part; 0 if no bs_buf was given */
	unsigned int bs2_va;		/* second part (the buffer wrapped) */
	unsigned int bs2_pa;
	unsigned int bs2_len;
	unsigned int new_bs;		/* VPD_FLAG_NEW_*: a setting changed with this one */
	unsigned int codec;		/* 1 h264, 2 h265 (enc_feature / parameter set) */
	unsigned int bitstream_type;	/* slice type: 0 P, 1 B, 2 I, 5 audio, 6 raw, ... */
	unsigned int ref_frame;
	unsigned int reserved13;
	unsigned int checksum;
	unsigned int reserved15;
#endif
	unsigned long long timestamp __attribute__((packed, aligned(4)));	/* us */
	unsigned int slice_offset[4];
	unsigned int sps_offset;
	unsigned int pps_offset;
	unsigned int vps_offset;
	unsigned int bs_offset;
	unsigned int svc_layer_type;
	unsigned int intra_16_mb_num;
	unsigned int intra_8_mb_num;
	unsigned int intra_4_mb_num;
	unsigned int inter_mb_num;
	unsigned int skip_mb_num;
	unsigned int intra_32_cu_num;
	unsigned int intra_16_cu_num;
	unsigned int intra_8_cu_num;
	unsigned int inter_64_cu_num;
	unsigned int inter_32_cu_num;
	unsigned int inter_16_cu_num;
	unsigned int skip_cu_num;
	unsigned int merge_cu_num;
	unsigned int psnr_y_mse;
	unsigned int psnr_u_mse;
	unsigned int psnr_v_mse;
	unsigned int qp_value;
	unsigned int evbr_state;
	unsigned int motion_ratio;
#if NVT_ABI_64
	unsigned long priv;		/* 184: kernel */
	unsigned long bs2_va;		/* 192: open_vpd only */
#else
	unsigned int priv;		/* kernel */
	unsigned int reserved;
#endif
} vpd_dout_bs_t;			/* 192 / 200 bytes (XM) */

#define VPD_FLAG_NEW_FRAME_RATE	(1 << 3)
#define VPD_FLAG_NEW_GOP	(1 << 4)
#define VPD_FLAG_NEW_DIM	(1 << 6)
#define VPD_FLAG_NEW_BITRATE	(1 << 7)

typedef struct {
	vpd_channel_fd_t channel_fd;	/* line_idx, id in; gs_ver_id: the dataout fd (out) */
	vpd_dout_bs_t bs;		/* out */
	unsigned int bs_buf_len;	/* 0: the bitstream is not copied */
	unsigned long bs_buf;		/* user pointer */
	unsigned int extra_buf_len;
	unsigned long extra_buf;
	unsigned int reserved1;
	int retval;			/* out: 0, -1 no dataout, -2 bs_buf too small, -3 extra too small, -4 none */
	int priv;
	unsigned int reserved[4];
} __attribute__((packed, aligned(8))) vpd_get_copy_dout_t;	/* 256 / 280 bytes (XM) */

typedef struct {
	int user_private[NVT_ABI(56, 60)];	/* gmlib's */
	vpd_get_copy_dout_t dout;
} vpd_multi_dout_t;			/* 480 / 520 bytes (XM) */

typedef struct {
	unsigned int nr_bs;
	unsigned long multi_bs;		/* user pointer to vpd_multi_dout_t[nr_bs] */
} vpd_get_copy_multi_bs_t;		/* 8 / 16 bytes */

/*
 * A datain buffer (XM layout, v2.133). In AArch64 open_vpd works on this
 * layout internally only; the user's entries are the v2.132 layout with
 * longs (vpd_multi_din_v2132_t below), as v2.136 aarch64 has them.
 */
typedef struct {
	unsigned long va;
	unsigned long pa;
	unsigned int size;
	unsigned long va2;
	unsigned long pa2;
	unsigned int size2;
	unsigned int total;		/* size + size2 */
	unsigned int used_size;
	unsigned int user_flag;
	unsigned int fail_job_count;	/* out: the decoder's failed jobs */
	unsigned int reserved;
	unsigned int time_ofs;		/* out */
	unsigned long long timestamp __attribute__((packed, aligned(4)));	/* us */
	unsigned long long ap_timestamp __attribute__((packed, aligned(4)));	/* the user's (mode 2) */
	unsigned long priv;
} __attribute__((packed, aligned(4))) vpd_din_buf_t;	/* 68 bytes (AArch32) */

typedef struct {
	vpd_channel_fd_t channel_fd;	/* line_idx, id in; gs_ver_id: the datain fd (out) */
	unsigned int bs_len;		/* bytes in bs_buf */
	unsigned long bs_buf;		/* user pointer */
	unsigned int time_align_by_user;	/* 0 graph rate, 1 one frame, 2 ap_timestamp */
	int timeout_ms;
	vpd_din_buf_t din_buf;
	/*
	 * vpd copies reserved[0..1] (low, high) into din_buf.ap_timestamp,
	 * reserved[2] into din_buf.user_flag and reserved[4] into
	 * din_buf.reserved before it uses the entry (both vendor builds)
	 */
	unsigned int reserved[10];
} __attribute__((packed, aligned(8))) vpd_put_copy_din_t;	/* 144 bytes (XM, AArch32) */

typedef struct {
	int user_private[12];		/* gmlib's */
	vpd_put_copy_din_t din;
} vpd_multi_din_t;			/* 192 bytes (XM, AArch32) */

/*
 * The same entry as the older vendor build (vpd v2.132, Feb 2023, on the
 * YK-NBD80N32RA-KL-V3) and its libhdal have it: the datain buffer has no
 * second fragment (va2, pa2, size2, total), 16 bytes less. open_vpd takes
 * it with vendor_build=v2.132 and converts it to vpd_multi_din_t. v2.136
 * aarch64 has this layout too, with long va, pa, priv, bs_buf and 14 words
 * of gmlib data in front: 208 bytes (fail_job_count at 128, time_ofs 136).
 */
typedef struct {
	unsigned long va;
	unsigned long pa;
	unsigned int size;
	unsigned int used_size;
	unsigned int user_flag;
	unsigned int fail_job_count;	/* out */
	unsigned int reserved;
	unsigned int time_ofs;		/* out */
	unsigned long long timestamp __attribute__((packed, aligned(4)));
	unsigned long long ap_timestamp __attribute__((packed, aligned(4)));
	unsigned long priv;
} __attribute__((packed, aligned(4))) vpd_din_buf_v2132_t;	/* 52 / 64 bytes */

typedef struct {
	vpd_channel_fd_t channel_fd;
	unsigned int bs_len;
	unsigned long bs_buf;
	unsigned int time_align_by_user;
	int timeout_ms;
	vpd_din_buf_v2132_t din_buf;
	unsigned int reserved[10];	/* as in vpd_put_copy_din_t */
} __attribute__((packed, aligned(8))) vpd_put_copy_din_v2132_t;	/* 128 / 152 bytes */

typedef struct {
	int user_private[NVT_ABI(12, 14)];
	vpd_put_copy_din_v2132_t din;
} vpd_multi_din_v2132_t;		/* 176 / 208 bytes */

typedef struct {
	unsigned int nr_bs;
	int timeout_ms;			/* -1: 8 s */
	unsigned long multi_bs;		/* user pointer to vpd_multi_din_t[nr_bs] */
} vpd_put_copy_multi_bs_t;		/* 12 / 16 bytes */

/* VPD_FREE_DATAOUT_JOB_BY_TIME: drop a dataout's waiting bitstreams older than timestamp */
typedef struct {
	unsigned int fd;		/* the dataout's em fd */
	unsigned int reserved;
	unsigned long long timestamp;
} vpd_free_dout_by_time_t;		/* 16 bytes */

/* ---- buffers pulled from an entity (VPD_GET/RELEASE_VG_BUFFER) ---- */

/* an encoder output's description (XM) */
typedef struct {
	unsigned int slice_type;	/* USR slice type (usr_slice_type_t) */
	unsigned int qp_value;
	unsigned int evbr_state;
	unsigned int ref_frame;
	unsigned int sps_offset, pps_offset, vps_offset, bs_offset, svc_layer_type;
	unsigned int mb[5];		/* intra 16/8/4, inter, skip */
	unsigned int cu[8];		/* intra 32/16/8, inter 64/32/16, skip, merge */
	unsigned int psnr[3];		/* y u v mse */
	unsigned int motion_ratio;
} usr_enc_info;				/* 104 bytes */

/*
 * The next job of entity_fd hands over a buffer: its input (post_handling
 * 0: what the job reads, for encoders, vpe/di and displays) or its output
 * (post_handling 1: captures, decoders, vpe/di, encoders, audio grab). The
 * buffer stays reserved until VPD_RELEASE_VG_BUFFER.
 */
typedef struct {
	unsigned int bind_fd;
	unsigned int entity_type;	/* VPD_*_ENTITY_TYPE */
	unsigned int entity_fd;
	usr_buffer_info_t buffer_info;	/* out: ddr_id, addr_pa, size (2nd plane: "reserved" = its ddr) */
	usr_video_frame_info_t frame_info;	/* out: type, dim, bg dim (reserved0), timestamp */
	usr_enc_info enc_info;		/* out, encoders */
	unsigned int post_handling;
	int timeout_ms;			/* < 0: 8 s */
	unsigned int reserved;
} __attribute__((packed, aligned(8))) vpd_vg_buffer_t;	/* 256 / 280 bytes */

/*
 * VPD_PULL_OUT_BUFFER: the next bitstream of a dataout without copying
 * (XM). v2.136 aarch64: no second part (bs2_pa, bs2_len), the physical
 * address a long at 248 (a wrapped bitstream cannot be pulled there).
 */
typedef struct {
	vpd_channel_fd_t channel_fd;	/* line_idx, id */
	unsigned int reserved1[NVT_ABI(7, 8)];
	unsigned char bs[184];		/* out: vpd_dout_bs_t up to motion_ratio (addresses 0) */
	unsigned int ddr_id;		/* out */
#if NVT_ABI_64
	unsigned int reserved3;
	unsigned long bs_pa;		/* out */
	unsigned int bs_len;		/* out */
	int timeout_ms;			/* -1: 8 s */
#else
	unsigned int bs_pa;		/* out */
	unsigned int bs_len;		/* out */
	unsigned int bs2_pa;		/* out: the rest, if the buffer wrapped */
	unsigned int bs2_len;		/* out */
	int timeout_ms;			/* -1: 8 s */
	unsigned int reserved2[2];
#endif
	vpd_get_copy_dout_t dout;	/* for VPD_RELEASE_OUT_BUFFER (channel_fd) */
} __attribute__((packed, aligned(8))) vpd_pull_t;	/* 520 / 544 bytes */

/* ---- display: clear window, lines ---- */

typedef struct {
	vpd_channel_fd_t channel_fd;	/* not read */
	int in_width;
	int in_height;
	unsigned int in_fmt;		/* 0x10 or 0x20 (2 bytes a pixel) */
	unsigned long in_buf;		/* the picture */
	int lcd_vch;
	int out_x, out_y, out_width, out_height;
	unsigned int mode;		/* 0: when the display is ready, 1: at once */
	int reserved[5];
} __attribute__((packed, aligned(8))) vpd_clr_win_t;	/* 80 / 88 bytes */

typedef struct {
	int lcd_vch;			/* 0..2 */
	int clrwin_stat;		/* out: 1 ready for a clear window */
	int reserved[4];
} vpd_get_clr_win_t;			/* 24 bytes */

#define VPD_LINE_PARAM_SIZE	24	/* one line (gmlib's layout, kept as is) */
typedef struct {
	unsigned long lines;		/* user pointer to line_nu * 24 bytes */
	unsigned int line_nu;		/* set: how many; get: in the room, out the count */
	unsigned int lcd_id;		/* 0..5 */
	unsigned int reserved[NVT_ABI(5, 4)];
} vpd_draw_lines_t;			/* 32 bytes */

/* ---- ioctls ---- */

#define VPD_VOS_IOC_MAGIC	'V'
#define VPD_IOC(dir, nr, size)	_IOC(dir, VPD_VOS_IOC_MAGIC, nr, size)

#define VPD_SET_GRAPH			_IOWR('V', 1, vpd_graph_t)
#define VPD_APPLY			_IOW('V', 2, vpd_graph_list_t)
#define VPD_POLL			_IOWR('V', 3, vpd_poll_t)
#define VPD_GET_COPY_MULTI_DOUT		_IOWR('V', 4, vpd_get_copy_multi_bs_t)
#define VPD_PUT_COPY_MULTI_DIN		_IOWR('V', 5, vpd_put_copy_multi_bs_t)
#define VPD_UPDATE_ENTITY_SETTING	_IOWR('V', 6, vpd_update_entity_t)
#define VPD_REQUEST_KEYFRAME		_IOW('V', 20, vpd_channel_fd_t)
#define VPD_GET_VG_BUFFER		_IOWR('V', 22, vpd_vg_buffer_t)
#define VPD_RELEASE_VG_BUFFER		_IOWR('V', 23, vpd_vg_buffer_t)	/* App only */
/* the number says sizeof(vpd_vg_buffer_t); the vendor copies vpd_pull_t (520 / 544) */
#define VPD_PULL_OUT_BUFFER		_IOWR('V', 24, vpd_vg_buffer_t)
#define VPD_RELEASE_OUT_BUFFER		_IOWR('V', 25, vpd_get_copy_dout_t)	/* 256 / 280 */
#define VPD_FREE_DATAOUT_JOB_BY_TIME	_IOWR('V', 30, vpd_free_dout_by_time_t)	/* XM */
#define VPD_CLEAR_WINDOW		_IOW('V', 40, vpd_clr_win_t)
#define VPD_GET_CLEAR_STATE		_IOW('V', 42, vpd_get_clr_win_t)
#define VPD_DRAW_LINE			_IOW('V', 43, vpd_draw_lines_t)	/* XM */
#define VPD_GET_DRAW_LINE		_IOW('V', 44, vpd_draw_lines_t)	/* XM */
#define VPD_GET_GMLIB_DBG_MODE		_IOR('V', 50, vpd_gmlib_dbg_t)
#define VPD_SEND_LOGMSG			_IOW('V', 51, vpd_send_log_t)
#define VPD_GET_PLATFORM_INFO		_IOR('V', 52, vpd_sys_info_t)
#define VPD_UPDATE_PLATFORM_INFO	_IOW('V', 53, vpd_sys_info_t)
#define VPD_GET_PLATFORM_VERSION	_IOR('V', 54, vpd_version_t)
#define VPD_GET_SIG_INFO		_IOR('V', 55, vpd_sig_info_t)
#define VPD_ENV_UPDATE			VPD_IOC(_IOC_READ, 56, 8)
#define VPD_GET_SIG_NR			_IOWR('V', 57, int)
#define VPD_SET_SIG_NR			_IOWR('V', 58, int)
#define VPD_GET_TIMESTAMP		_IOWR('V', 60, unsigned int)
/* XM: nvt, linux jiffies (two longs) */
#define VPD_GET_TIMESTAMP2		VPD_IOC(_IOC_READ | _IOC_WRITE, 60, 2 * sizeof(unsigned long))
#define VPD_GET_SYS_SPEC_INFO		_IOR('V', 61, vpd_sys_spec_info_t)
#define VPD_QUERY_GRAPH			_IOR('V', 71, vpd_query_graph_t)
#define VPD_GET_FD			_IOWR('V', 72, vpd_get_fd_t)
#define VPD_ALLOC_USR_PROC_FD		_IOWR('V', 73, vpd_usr_proc_fd_t)
#define VPD_SET_MEM_INIT		_IOW('V', 74, vpd_mem_init_t)
#define VPD_SET_MEM_UNINIT		_IOW('V', 75, int)
#define VPD_GET_POOL_INFO		_IOWR('V', 76, vpd_pool_size_info_t)
#define VPD_MODULE_INIT_DONE		_IOWR('V', 77, int)
#define VPD_FLUSH			_IOWR('V', 78, vpd_flush_data_t)
#define VPD_GET_JIFFIES_U64		_IOWR('V', 79, unsigned long long)	/* hwclock, us */
#define VPD_SET_ENC_QP_RATIO		_IOW('V', 80, vpd_codec_qp_ratio_t)
#define VPD_GET_USR_VA_INFO		_IOWR('V', 81, vpd_get_usr_va_info_t)
#define VPD_GET_MEM_INIT_STATE		_IOWR('V', 82, int)
#define VPD_SET_HDAL_MODULE_INFO	_IOWR('V', 83, vpd_hdal_module_info_t)	/* XM */
#define VPD_GET_HDAL_MODULE_INFO	_IOWR('V', 84, vpd_hdal_module_info_t)	/* XM */
#define VPD_CLEAR_ALL_BLK		_IOWR('V', 85, int)	/* XM number (SDK: 78) */
#define VPD_CLEAR_BLK_BY_POOL		_IOWR('V', 86, vpd_clear_pool_blk_t)	/* XM */
/* XM: the number says 4 longs; all of vpd_mem_init_t.ddr_info (128 / 256 bytes) is written */
#define VPD_GET_HDAL_DDR_INFO		VPD_IOC(_IOC_READ | _IOC_WRITE, 87, 4 * sizeof(unsigned long))
#define VPD_SET_CHK_TRI_BUF_INFO	_IOWR('V', 88, vpd_chk_trigger_buf_t)	/* XM */
#define VPD_GET_CHK_TRI_BUF_INFO	_IOWR('V', 89, vpd_chk_trigger_buf_t)	/* XM */
#define VPD_SET_HDAL_MAX_FPS		_IOWR('V', 90, vpd_hdal_max_fps_t)	/* XM */
#define VPD_GET_HDAL_MAX_FPS		_IOWR('V', 91, vpd_hdal_max_fps_t)	/* XM */

#define USR_PROC_VOS_IOC_MAGIC	'U'
#define USR_PROC_ALLOC_USER_FD		_IOWR('U', 1, usr_proc_fd_t)
#define USR_PROC_ALLOC_USER_FD_HDAL	_IOWR('U', 2, usr_proc_fd_t)
#define USR_PROC_FREE_USER_FD		_IOWR('U', 3, usr_proc_fd_t)
#define USR_PROC_CREATE_CB_QUEUE	_IOWR('U', 4, usr_proc_queue_info_t)
#define USR_PROC_DESTROY_CB_QUEUE	_IOWR('U', 5, usr_proc_queue_info_t)
#define USR_PROC_STOP_TRIGGER		_IOWR('U', 6, usr_proc_stop_trigger_t)
#define USR_PROC_QUERY_STATUS		_IOWR('U', 7, usr_proc_queue_status_t)
#define USR_PROC_TRIGGER_VPE		_IOWR('U', 10, usr_proc_trigger_vpe_t)
#define USR_PROC_TRIGGER_DECODE		_IOWR('U', 11, usr_proc_trigger_decode_t)
#define USR_PROC_PUSH_LIST_VPE		_IOWR('U', 12, usr_proc_trigger_vpe_t)
#define USR_PROC_TRIGGER_CAPTURE	_IOWR('U', 14, usr_proc_trigger_capture_t)
#define USR_PROC_TRIGGER_OSG		_IOWR('U', 15, usr_proc_trigger_osg_t)
#define USR_PROC_TRIGGER_LCD		_IOWR('U', 16, usr_proc_trigger_lcd_t)
#define USR_PROC_TRIGGER_ADV_ENCODE	_IOWR('U', 17, usr_proc_trigger_adv_encode_t)
#define USR_PROC_TRIGGER_AU_GRAB	_IOWR('U', 18, usr_proc_trigger_au_grab_t)
#define USR_PROC_TRIGGER_AU_RENDER	_IOWR('U', 19, usr_proc_trigger_au_render_t)
#define USR_PROC_RECV_DATA_CAPTURE	_IOWR('U', 30, usr_proc_cap_cb_info_t)
#define USR_PROC_RECV_DATA_VPE		_IOWR('U', 31, usr_proc_vpe_cb_info_t)
#define USR_PROC_RECV_DATA_DEC		_IOWR('U', 32, usr_proc_dec_cb_info_t)
#define USR_PROC_RECV_DATA_ADV_ENC	_IOWR('U', 33, usr_proc_adv_enc_cb_info_t)
#define USR_PROC_RECV_DATA_LCD		_IOWR('U', 34, usr_proc_lcd_cb_info_t)
#define USR_PROC_RECV_DATA_OSG		_IOWR('U', 35, usr_proc_osg_cb_info_t)
#define USR_PROC_RECV_DATA_AU_GRAB	_IOWR('U', 36, usr_proc_au_grab_cb_info_t)
#define USR_PROC_RECV_DATA_AU_RENDER	_IOWR('U', 37, usr_proc_au_render_cb_info_t)

#endif /* _KFLOW_COMMON_VPD_H_ */
