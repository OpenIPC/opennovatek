/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: video encoder unit (H.264, H.265, JPEG).
 */
#ifndef _HD_VIDEOENC_H_
#define _HD_VIDEOENC_H_

#include "hd_type.h"
#include "hd_util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ports a device: NA51103 128, NA51068 64 (hd_chip.h); sizes HD_VIDEOENC_SYSCAPS */
#if HD_CHIP == HD_CHIP_NA51068
#define HD_VIDEOENC_MAX_IN 64
#define HD_VIDEOENC_MAX_OUT 64
#else
#define HD_VIDEOENC_MAX_IN 128
#define HD_VIDEOENC_MAX_OUT 128
#endif
#define HD_VIDEOENC_MAX_DATA_TYPE 4

#define HD_VIDEOENC_SET_COUNT(a, b) ((a)*10)+(b)

typedef enum HD_VIDEOENC_INCAPS {
	HD_VIDEOENC_INCAPS_ONEBUF = 0x02000000,
	HD_VIDEOENC_INCAPS_LOWLATENCY = 0x04000000,
	ENUM_DUMMY4WORD(HD_VIDEOENC_INCAPS)
} HD_VIDEOENC_INCAPS;

typedef enum _HD_VIDEOENC_CAPS {
	HD_VIDEOENC_CAPS_JPEG = 0x00000001,
	HD_VIDEOENC_CAPS_H264 = 0x00000002,
	HD_VIDEOENC_CAPS_H265 = 0x00000004,
	ENUM_DUMMY4WORD(HD_VIDEOENC_CAPS)
} HD_VIDEOENC_CAPS;

typedef enum _HD_VIDEOENC_SVC_LAYER {
	HD_SVC_DISABLE = 0,
	HD_SVC_2X = 1,
	HD_SVC_4X = 2,
	HD_SVC_MAX,
	ENUM_DUMMY4WORD(HD_VIDEOENC_SVC_LAYER)
} HD_VIDEOENC_SVC_LAYER;

typedef enum _HD_VIDEOENC_PROFILE {

	HD_H264E_BASELINE_PROFILE = 66,
	HD_H264E_MAIN_PROFILE = 77,
	HD_H264E_HIGH_PROFILE = 100,

	HD_H265E_MAIN_PROFILE = 1,
	ENUM_DUMMY4WORD(HD_VIDEOENC_PROFILE)
} HD_VIDEOENC_PROFILE;

typedef enum _HD_VIDEOENC_LEVEL {

	HD_H264E_LEVEL_1 = 10,
	HD_H264E_LEVEL_1_1 = 11,
	HD_H264E_LEVEL_1_2 = 12,
	HD_H264E_LEVEL_1_3 = 13,
	HD_H264E_LEVEL_2 = 20,
	HD_H264E_LEVEL_2_1 = 21,
	HD_H264E_LEVEL_2_2 = 22,
	HD_H264E_LEVEL_3 = 30,
	HD_H264E_LEVEL_3_1 = 31,
	HD_H264E_LEVEL_3_2 = 32,
	HD_H264E_LEVEL_4 = 40,
	HD_H264E_LEVEL_4_1 = 41,
	HD_H264E_LEVEL_4_2 = 42,
	HD_H264E_LEVEL_5 = 50,
	HD_H264E_LEVEL_5_1 = 51,

	HD_H265E_LEVEL_1 = 30,
	HD_H265E_LEVEL_2 = 60,
	HD_H265E_LEVEL_2_1 = 63,
	HD_H265E_LEVEL_3 = 90,
	HD_H265E_LEVEL_3_1 = 93,
	HD_H265E_LEVEL_4 = 120,
	HD_H265E_LEVEL_4_1 = 123,
	HD_H265E_LEVEL_5 = 150,
	HD_H265E_LEVEL_5_1 = 153,
	HD_H265E_LEVEL_5_2 = 156,
	HD_H265E_LEVEL_6 = 180,
	HD_H265E_LEVEL_6_1 = 183,
	HD_H265E_LEVEL_6_2 = 186,
	ENUM_DUMMY4WORD(HD_VIDEOENC_LEVEL)

} HD_VIDEOENC_LEVEL;

typedef enum _HD_VIDEOENC_CODING {

	HD_H264E_CAVLC_CODING = 0,
	HD_H264E_CABAC_CODING = 1,

	HD_H265E_CABAC_CODING = 2,
	ENUM_DUMMY4WORD(HD_VIDEOENC_CODING)
} HD_VIDEOENC_CODING;

typedef enum _HD_VIDEOENC_RC_MODE {
	HD_RC_MODE_CBR = 1,
	HD_RC_MODE_VBR,
	HD_RC_MODE_FIX_QP,
	HD_RC_MODE_EVBR,
	HD_RC_MAX,
	ENUM_DUMMY4WORD(HD_VIDEOENC_RC_MODE)
} HD_VIDEOENC_RC_MODE;

typedef enum _HD_VIDEOENC_QPMODE {
	HD_VIDEOENC_QPMODE_DELTA = 0,
	HD_VIDEOENC_QPMODE_RESERVED = 1,
	HD_VIDEOENC_QPMODE_DISABLE_AQ = 2,
	HD_VIDEOENC_QPMODE_FIXED_QP = 3,
	ENUM_DUMMY4WORD(HD_VIDEOENC_QPMODE)
} HD_VIDEOENC_QPMODE;

typedef struct _HD_VIDEOENC_SYSCAPS {
	HD_DAL dev_id;
	UINT32 chip_id;
	UINT32 max_in_count;
	UINT32 max_out_count;
	HD_DEVICE_CAPS dev_caps;
	HD_VIDEO_CAPS in_caps[HD_VIDEOENC_MAX_IN];
	HD_VIDEOENC_CAPS out_caps[HD_VIDEOENC_MAX_OUT];
	UINT32 max_in_stamp;
	UINT32 max_in_stamp_ex;
	UINT32 max_in_mask;
	UINT32 max_in_mask_ex;
} HD_VIDEOENC_SYSCAPS;

typedef struct _HD_VIDEOENC_BUFINFO {
	HD_BUFINFO buf_info;
} HD_VIDEOENC_BUFINFO;

typedef struct _HD_VIDEOENC_MAXMEM {
	HD_VIDEO_CODEC codec_type;
	HD_DIM max_dim;
	UINT32 bitrate;
	UINT32 enc_buf_ms;
	HD_VIDEOENC_SVC_LAYER svc_layer;
	BOOL ltr;
	BOOL rotate;
	BOOL source_output;
} HD_VIDEOENC_MAXMEM;

typedef enum _HD_VIDEOENC_POOL_MODE {
	HD_VIDEOENC_POOL_AUTO = 0,
	HD_VIDEOENC_POOL_ENABLE = 1,
	HD_VIDEOENC_POOL_DISABLE = 2,
	ENUM_DUMMY4WORD(HD_VIDEOENC_POOL_MODE),
} HD_VIDEOENC_POOL_MODE;

typedef struct _HD_VIDEOENC_POOL {
	INT ddr_id;
	UINT32 counts;
	UINT32 max_counts;
	UINT32 min_counts;
	HD_VIDEOENC_POOL_MODE mode;
} HD_VIDEOENC_POOL;

typedef struct _HD_VIDEOENC_PATH_CONFIG {
	HD_VIDEOENC_MAXMEM max_mem;
	UINT32 isp_id;
	HD_VIDEOENC_POOL data_pool[HD_VIDEOENC_MAX_DATA_TYPE];
} HD_VIDEOENC_PATH_CONFIG;

typedef enum _HD_VIDEOENC_INFUNC {
	HD_VIDEOENC_INFUNC_ONEBUF = 0x00000002,
	HD_VIDEOENC_INFUNC_LOWLATENCY = 0x00000004,
	ENUM_DUMMY4WORD(HD_VIDEOENC_INFUNC)
} HD_VIDEOENC_INFUNC;

typedef struct _HD_VIDEOENC_FUNC_CONFIG {
	UINT32 ddr_id;
	HD_VIDEOENC_INFUNC in_func;
} HD_VIDEOENC_FUNC_CONFIG;

typedef struct _HD_VIDEOENC_FRC {
	HD_VIDEO_FRC frc;
} HD_VIDEOENC_FRC;

typedef struct _HD_VIDEOENC_IN {
	HD_DIM dim;
	HD_VIDEO_PXLFMT pxl_fmt;
	HD_VIDEO_DIR dir;
	HD_VIDEO_FRC frc;
} HD_VIDEOENC_IN;

typedef struct _HD_H26X_CONFIG {
	UINT32 gop_num;
	INT8 chrm_qp_idx;
	INT8 sec_chrm_qp_idx;
	UINT32 ltr_interval;
	BOOL ltr_pre_ref;
	BOOL gray_en;
	BOOL source_output;
	HD_VIDEOENC_PROFILE profile;
	HD_VIDEOENC_LEVEL level_idc;
	HD_VIDEOENC_SVC_LAYER svc_layer;
	HD_VIDEOENC_CODING entropy_mode;
} HD_H26X_CONFIG;

typedef struct _HD_JPEG_CONFIG {
	UINT32 retstart_interval;
	UINT32 image_quality;
} HD_JPEG_CONFIG;

typedef struct _HD_JPEG_CONFIG2 {
	UINT32 retstart_interval;
	UINT32 image_quality;
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
} HD_JPEG_CONFIG2;

/*
 * NA51103: the H.26x and JPEG settings follow each other, the vendor
 * library copies 52 / 64 bytes; NA51068: one or the other, as codec_type
 * says (a union, 44 bytes both) (hd_chip.h).
 */
#if HD_CHIP == HD_CHIP_NA51068
typedef struct _HD_VIDEOENC_OUT {
	HD_VIDEO_CODEC codec_type;
	union {
		HD_H26X_CONFIG h26x;
		HD_JPEG_CONFIG jpeg;
	};
} HD_VIDEOENC_OUT;

typedef struct _HD_VIDEOENC_OUT2 {
	HD_VIDEO_CODEC codec_type;
	union {
		HD_H26X_CONFIG h26x;
		HD_JPEG_CONFIG2 jpeg;
	};
} HD_VIDEOENC_OUT2;
#else
typedef struct _HD_VIDEOENC_OUT {
	HD_VIDEO_CODEC codec_type;
	HD_H26X_CONFIG h26x;
	HD_JPEG_CONFIG jpeg;
} HD_VIDEOENC_OUT;

typedef struct _HD_VIDEOENC_OUT2 {
	HD_VIDEO_CODEC codec_type;
	HD_H26X_CONFIG h26x;
	HD_JPEG_CONFIG2 jpeg;
} HD_VIDEOENC_OUT2;
#endif

typedef struct _HD_H26XENC_VUI {
	BOOL vui_en;
	UINT32 sar_width;
	UINT32 sar_height;
	UINT8 matrix_coef;
	UINT8 transfer_characteristics;
	UINT8 colour_primaries;
	UINT8 video_format;
	UINT8 color_range;
	BOOL timing_present_flag;
} HD_H26XENC_VUI;

#define MAKE_DIS_ILF_IDC(db_disable, across_slice_en, across_tile_en) (db_disable ? 1:((across_slice_en ? 2:0)|(across_tile_en ? 4:0)))

typedef struct _HD_H26XENC_DEBLOCK {
	UINT8 dis_ilf_idc;
	INT8 db_alpha;
	INT8 db_beta;
} HD_H26XENC_DEBLOCK;

typedef struct _HD_H26XENC_CBR {
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 init_i_qp;
	UINT8 max_i_qp;
	UINT8 min_i_qp;
	UINT8 init_p_qp;
	UINT8 max_p_qp;
	UINT8 min_p_qp;
	UINT32 static_time;
	INT32 ip_weight;
} HD_H26XENC_CBR;

typedef struct _HD_H26XENC_CBR2 {
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 init_i_qp;
	UINT8 max_i_qp;
	UINT8 min_i_qp;
	UINT8 init_p_qp;
	UINT8 max_p_qp;
	UINT8 min_p_qp;
	UINT32 static_time;
	INT32 ip_weight;
	UINT32 key_p_period;
	INT32 kp_weight;
	INT32 p2_weight;
	INT32 p3_weight;
	INT32 lt_weight;
	INT32 motion_aq_str;
	UINT32 max_frame_size;
} HD_H26XENC_CBR2;

typedef struct _HD_H26XENC_VBR {
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 init_i_qp;
	UINT8 max_i_qp;
	UINT8 min_i_qp;
	UINT8 init_p_qp;
	UINT8 max_p_qp;
	UINT8 min_p_qp;
	UINT32 static_time;
	INT32 ip_weight;
	UINT32 change_pos;
} HD_H26XENC_VBR;

typedef struct _HD_H26XENC_VBR2 {
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 init_i_qp;
	UINT8 max_i_qp;
	UINT8 min_i_qp;
	UINT8 init_p_qp;
	UINT8 max_p_qp;
	UINT8 min_p_qp;
	UINT32 static_time;
	INT32 ip_weight;
	UINT32 change_pos;
	UINT32 key_p_period;
	INT32 kp_weight;
	INT32 p2_weight;
	INT32 p3_weight;
	INT32 lt_weight;
	INT32 motion_aq_str;
	UINT32 max_frame_size;
} HD_H26XENC_VBR2;

typedef struct _HD_H26XENC_FIXQP {
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 fix_i_qp;
	UINT8 fix_p_qp;
} HD_H26XENC_FIXQP;

typedef struct _HD_H26XENC_EVBR {
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 init_i_qp;
	UINT8 max_i_qp;
	UINT8 min_i_qp;
	UINT8 init_p_qp;
	UINT8 max_p_qp;
	UINT8 min_p_qp;
	UINT32 static_time;
	INT32 ip_weight;
	UINT32 key_p_period;
	INT32 kp_weight;
	UINT32 still_frame_cnd;
	UINT32 motion_ratio_thd;
	INT32 motion_aq_str;
	UINT32 still_i_qp;
	UINT32 still_p_qp;
	UINT32 still_kp_qp;
} HD_H26XENC_EVBR;

typedef struct _HD_H26XENC_EVBR2 {
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
	UINT8 init_i_qp;
	UINT8 max_i_qp;
	UINT8 min_i_qp;
	UINT8 init_p_qp;
	UINT8 max_p_qp;
	UINT8 min_p_qp;
	UINT32 static_time;
	INT32 ip_weight;
	UINT32 key_p_period;
	INT32 kp_weight;
	UINT32 still_frame_cnd;
	UINT32 motion_ratio_thd;
	INT32 motion_aq_str;
	UINT32 still_i_qp;
	UINT32 still_p_qp;
	UINT32 still_kp_qp;
	INT32 p2_weight;
	INT32 p3_weight;
	INT32 lt_weight;
	UINT32 max_frame_size;
} HD_H26XENC_EVBR2;

typedef struct _HD_H26XENC_RATE_CONTROL {
	HD_VIDEOENC_RC_MODE rc_mode;
	union {
		HD_H26XENC_CBR cbr;
		HD_H26XENC_VBR vbr;
		HD_H26XENC_FIXQP fixqp;
		HD_H26XENC_EVBR evbr;
	};
} HD_H26XENC_RATE_CONTROL;

typedef struct _HD_H26XENC_RATE_CONTROL2 {
	HD_VIDEOENC_RC_MODE rc_mode;
	union {
		HD_H26XENC_CBR2 cbr;
		HD_H26XENC_VBR2 vbr;
		HD_H26XENC_FIXQP fixqp;
		HD_H26XENC_EVBR2 evbr;
	};
} HD_H26XENC_RATE_CONTROL2;

#define MAKE_QP_MAP_ADDR(mode, qp) ((mode << 6) | (qp))

typedef struct _HD_H26XENC_USR_QP {
	BOOL enable;
	UINTPTR qp_map_addr;
} HD_H26XENC_USR_QP;

typedef struct _HD_H26XENC_SLICE_SPLIT {
	UINT32 enable;
	UINT32 slice_row_num;
} HD_H26XENC_SLICE_SPLIT;

typedef struct _HD_H26XENC_GDR {
	BOOL enable;
	UINT32 period;
	UINT32 number;
} HD_H26XENC_GDR;

#define HD_H26XENC_ROI_WIN_COUNT 10
typedef struct _HD_H26XENC_ROI_WIN {
	BOOL enable;
	HD_URECT rect;
	HD_VIDEOENC_QPMODE mode;
	INT8 qp;

} HD_H26XENC_ROI_WIN;

typedef struct _HD_H26XENC_ROI {
	HD_VIDEOENC_QPMODE roi_qp_mode;
	HD_H26XENC_ROI_WIN st_roi[HD_H26XENC_ROI_WIN_COUNT];

} HD_H26XENC_ROI;

typedef struct _HD_H26XENC_ROW_RC {
	BOOL enable;
	UINT8 i_qp_range;
	UINT8 i_qp_step;
	UINT8 p_qp_range;
	UINT8 p_qp_step;
	UINT8 min_i_qp;
	UINT8 max_i_qp;
	UINT8 min_p_qp;
	UINT8 max_p_qp;
} HD_H26XENC_ROW_RC;

#define HD_H26XENC_AQ_MAP_TABLE_NUM 30
typedef struct _HD_H26XENC_AQ {
	BOOL enable;
	UINT8 i_str;
	UINT8 p_str;
	INT8 max_delta_qp;
	INT8 min_delta_qp;
	UINT8 depth;
	INT16 thd_table[HD_H26XENC_AQ_MAP_TABLE_NUM];

} HD_H26XENC_AQ;

typedef struct _HD_VIDEO_ENC_PSNR_INFO {
	UINT32 y_mse;
	UINT32 u_mse;
	UINT32 v_mse;
} HD_VIDEO_ENC_PSNR_INFO;

typedef struct _HD_VIDEO_ENC_QP_RATIO {
	UINT8 qp;
	UINT8 ratio;
} HD_VIDEO_ENC_QP_RATIO;

typedef struct _HD_VIDEO_ENC_MIN_COMPRESS_RATIO {
	HD_VIDEO_CODEC codec_type;
	HD_VIDEO_ENC_QP_RATIO qp_ratio;
} HD_VIDEO_ENC_MIN_COMPRESS_RATIO;

typedef struct _HD_H26XENC_REQUEST_IFRAME {
	BOOL enable;
} HD_H26XENC_REQUEST_IFRAME;

typedef struct _HD_H26XENC_TRIG_SNAPSHOT {
	UINTPTR phy_addr;
	UINT32 size;

	UINT32 image_quality;
} HD_H26XENC_TRIG_SNAPSHOT;

typedef struct {
	BOOL event;
	UINT32 bs_size;
	HD_FRAME_TYPE frame_type;
	HD_SVC_LAYER_TYPE svc_layer_type;
} HD_ENC_RET_EVENT;

typedef struct _HD_VIDEOENC_POLL_LIST {
	HD_PATH_ID path_id;
	HD_ENC_RET_EVENT revent;
} HD_VIDEOENC_POLL_LIST;

typedef struct _HD_VIDEOENC_USER_BS_DATA {
	HD_NALU_TYPE pack_type;
	UINTPTR user_buf_addr;
	UINT32 size;
} HD_VIDEOENC_USER_BS_DATA;

#define VENC_USER_BS_PACK_MAX 4
#define VENC_USER_SLICE_MAX 16

typedef struct _HD_VIDEOENC_USER_BS {
	UINT32 sign;
	HD_METADATA* p_next;
	HD_VIDEO_CODEC vcodec_format;
	UINT32 pack_num;
	UINT64 timestamp;
	HD_FRAME_TYPE frame_type;
	HD_SVC_LAYER_TYPE svc_layer_type;
	HD_VIDEOENC_USER_BS_DATA video_pack[VENC_USER_BS_PACK_MAX];
	HD_VIDEO_BS_PSNR_INFO psnr_info;
	HD_VIDEO_BS_BLOCK_PARTITION_INFO blk_info;
	UINT32 newbs_flag;
	UINT32 qp;
	HD_VIDEO_EVBR_STATE evbr_state;
	UINT16 slice_offset[VENC_USER_SLICE_MAX];
	UINT32 motion_ratio;

	CHAR *p_user_buf;
	UINT32 user_buf_size;
} HD_VIDEOENC_USER_BS;

typedef struct _HD_VIDEOENC_RECV_LIST {
	HD_PATH_ID path_id;
	HD_VIDEOENC_USER_BS user_bs;
	INT32 retval;
} HD_VIDEOENC_RECV_LIST;

typedef struct _HD_VIDEOENC_STATUS {
	UINT32 left_frames;
	UINT32 done_frames;
	UINT32 reserved[8];
} HD_VIDEOENC_STATUS;

typedef enum _HD_VIDEOENC_PARAM_ID {
	HD_VIDEOENC_PARAM_DEVCOUNT,
	HD_VIDEOENC_PARAM_SYSCAPS,
	HD_VIDEOENC_PARAM_PATH_CONFIG,
	HD_VIDEOENC_PARAM_BUFINFO,
	HD_VIDEOENC_PARAM_IN,
	HD_VIDEOENC_PARAM_OUT_ENC_PARAM,
	HD_VIDEOENC_PARAM_OUT_VUI,
	HD_VIDEOENC_PARAM_OUT_DEBLOCK,
	HD_VIDEOENC_PARAM_OUT_RATE_CONTROL,
	HD_VIDEOENC_PARAM_OUT_USR_QP,
	HD_VIDEOENC_PARAM_OUT_SLICE_SPLIT,
	HD_VIDEOENC_PARAM_OUT_ENC_GDR,
	HD_VIDEOENC_PARAM_OUT_ROI,
	HD_VIDEOENC_PARAM_OUT_ROW_RC,
	HD_VIDEOENC_PARAM_OUT_AQ,
	HD_VIDEOENC_PARAM_OUT_REQUEST_IFRAME,
	HD_VIDEOENC_PARAM_OUT_TRIG_SNAPSHOT,
	HD_VIDEOENC_PARAM_IN_STAMP_BUF,
	HD_VIDEOENC_PARAM_IN_STAMP_IMG,
	HD_VIDEOENC_PARAM_IN_STAMP_ATTR,
	HD_VIDEOENC_PARAM_IN_MASK_ATTR,
	HD_VIDEOENC_PARAM_IN_MOSAIC_ATTR,
	HD_VIDEOENC_PARAM_IN_PALETTE_TABLE,
	HD_VIDEOENC_PARAM_STATUS,
	HD_VIDEOENC_PARAM_IN_FRC,
	HD_VIDEOENC_PARAM_MIN_COMPRESS_RATIO,
	HD_VIDEOENC_PARAM_FUNC_CONFIG,
	HD_VIDEOENC_PARAM_OUT_ENC_PARAM2,
	HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2,
	HD_VIDEOENC_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_VIDEOENC_PARAM_ID)
} HD_VIDEOENC_PARAM_ID;

HD_RESULT hd_videoenc_init(VOID);

HD_RESULT hd_videoenc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id);
HD_RESULT hd_videoenc_unbind(HD_OUT_ID out_id);
HD_RESULT hd_videoenc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id);
HD_RESULT hd_videoenc_start(HD_PATH_ID path_id);
HD_RESULT hd_videoenc_stop(HD_PATH_ID path_id);
HD_RESULT hd_videoenc_start_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_videoenc_stop_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_videoenc_close(HD_PATH_ID path_id);

HD_RESULT hd_videoenc_get(HD_PATH_ID path_id, HD_VIDEOENC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_videoenc_set(HD_PATH_ID path_id, HD_VIDEOENC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_videoenc_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_in_video_frame, HD_VIDEOENC_BS *p_user_out_videoenc_bs, INT32 wait_ms);
HD_RESULT hd_videoenc_pull_out_buf(HD_PATH_ID path_id, HD_VIDEOENC_BS *p_videoenc_bs, INT32 wait_ms);
HD_RESULT hd_videoenc_release_out_buf(HD_PATH_ID path_id, HD_VIDEOENC_BS *p_videoenc_bs);

HD_RESULT hd_videoenc_poll_list(HD_VIDEOENC_POLL_LIST *p_poll, UINT32 num, INT32 wait_ms);
HD_RESULT hd_videoenc_recv_list(HD_VIDEOENC_RECV_LIST *p_videoenc_list, UINT32 num);

HD_RESULT hd_videoenc_uninit(VOID);

#ifdef __cplusplus
}
#endif

#endif
