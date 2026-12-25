/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: video decoder unit (H.264, H.265, JPEG).
 *
 * A decoder path (one input, one output of HD_VIDEODEC device 0) takes
 * bitstreams with hd_videodec_push_in_buf(). With the output bound to a
 * videoproc or videoout input the pictures flow on by themselves; unbound,
 * the caller supplies the output frame and gets the decoded picture back.
 */
#ifndef _HD_VIDEODEC_H_
#define _HD_VIDEODEC_H_

#include "hd_type.h"
#include "hd_util.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HD_VIDEODEC_MAX_IN		64
#define HD_VIDEODEC_MAX_OUT		64
#define HD_VIDEODEC_MAX_DATA_TYPE	4
#define HD_VIDEODEC_FLAG_NOT_DISPLAY	0x00000001	/* HD_VIDEODEC_USER_BS.user_flag */
/* Pool counts are given in tenths: a buffers plus b tenths. */
#define HD_VIDEODEC_SET_COUNT(a, b)	((a) * 10) + (b)

typedef enum _HD_VIDEODEC_CAPS {
	HD_VIDEODEC_CAPS_JPEG = 0x00000001,
	HD_VIDEODEC_CAPS_H264 = 0x00000002,
	HD_VIDEODEC_CAPS_H265 = 0x00000004,
	ENUM_DUMMY4WORD(HD_VIDEODEC_CAPS)
} HD_VIDEODEC_CAPS;

typedef struct _HD_VIDEODEC_SYSCAPS {
	HD_DAL dev_id;
	UINT32 chip;
	UINT32 max_in_count;
	UINT32 max_out_count;
	HD_DEVICE_CAPS dev_caps;
	HD_VIDEODEC_CAPS in_caps[HD_VIDEODEC_MAX_IN];
	HD_VIDEO_CAPS out_caps[HD_VIDEODEC_MAX_OUT];
	HD_DIM max_dim;
	UINT32 max_bitrate;
} HD_VIDEODEC_SYSCAPS;

/* How the decoder paces output against the input time stamps. */
typedef enum _HD_VIDEODEC_ALIGN {
	HD_VIDEODEC_TIME_ALIGN_ENABLE = 0xFEFE01FE,
	HD_VIDEODEC_TIME_ALIGN_DISABLE = 0xFEFE07FE,
	HD_VIDEODEC_TIME_ALIGN_USER = 0xFEFE09FE,
	ENUM_DUMMY4WORD(HD_VIDEODEC_ALIGN)
} HD_VIDEODEC_ALIGN;

/* A bitstream in user memory, for hd_videodec_send_list(). */
typedef struct _HD_VIDEODEC_USER_BS {
	UINT32 sign;
	HD_METADATA *p_next;
	CHAR *p_bs_buf;
	UINT32 bs_buf_size;
	INT32 retval;
	HD_VIDEODEC_ALIGN time_align;
	UINT32 time_diff;
	UINT64 timestamp;
	UINT32 user_flag;
	UINT32 reserved[2];
} HD_VIDEODEC_USER_BS;

typedef struct _HD_VIDEODEC_SEND_LIST {
	HD_PATH_ID path_id;
	HD_VIDEODEC_USER_BS user_bs;
	INT32 retval;
} HD_VIDEODEC_SEND_LIST;

typedef struct _HD_VIDEODEC_BUFINFO {
	HD_BUFINFO buf_info;
} HD_VIDEODEC_BUFINFO;

/* Upper bounds of a path, used to size its buffers. */
typedef struct _HD_VIDEODEC_MAXMEM {
	HD_VIDEO_CODEC codec_type;
	HD_DIM dim;
	UINT32 frame_rate;
	UINT32 max_bitrate;
	UINT32 bs_counts;
	UINT32 max_ref_num;
	INT ddr_id;
	UINT32 max_bs_size;
	UINT32 max_multi_slice_num;
	UINT32 reserved[5];
} HD_VIDEODEC_MAXMEM;

typedef enum _HD_VIDEODEC_POOL_MODE {
	HD_VIDEODEC_POOL_AUTO = 0,
	HD_VIDEODEC_POOL_ENABLE = 1,
	HD_VIDEODEC_POOL_DISABLE = 2,
	ENUM_DUMMY4WORD(HD_VIDEODEC_POOL_MODE),
} HD_VIDEODEC_POOL_MODE;

/* Buffer counts of one of the path's pools (in HD_VIDEODEC_SET_COUNT units). */
typedef struct _HD_VIDEODEC_POOL {
	INT ddr_id;
	UINT32 counts;
	UINT32 max_counts;
	UINT32 min_counts;
	INT mode;
} HD_VIDEODEC_POOL;

typedef struct _HD_VIDEODEC_PATH_CONFIG {
	HD_VIDEODEC_MAXMEM max_mem;
	HD_VIDEODEC_POOL data_pool[HD_VIDEODEC_MAX_DATA_TYPE];
} HD_VIDEODEC_PATH_CONFIG;

typedef struct _HD_VIDEODEC_IN {
	HD_VIDEO_CODEC codec_type;
} HD_VIDEODEC_IN;

/* Codec header (SPS/PPS, VPS/SPS/PPS) handed over ahead of the stream. */
typedef struct _HD_H26XDEC_DESC {
	UINTPTR addr;
	UINT32 len;
} HD_H26XDEC_DESC;

typedef struct _HD_VIDEODEC_STATUS {
	UINT32 left_frames;
	UINT32 reserved_ref_frame;
	UINT32 done_frames;
	UINT32 reserved[7];
} HD_VIDEODEC_STATUS;

typedef enum _HD_VIDEODEC_PARAM_ID {
	HD_VIDEODEC_PARAM_DEVCOUNT,	/* HD_DEVCOUNT, ctrl path */
	HD_VIDEODEC_PARAM_SYSCAPS,	/* HD_VIDEODEC_SYSCAPS, ctrl path */
	HD_VIDEODEC_PARAM_PATH_CONFIG,	/* HD_VIDEODEC_PATH_CONFIG */
	HD_VIDEODEC_PARAM_BUFINFO,	/* HD_VIDEODEC_BUFINFO */
	HD_VIDEODEC_PARAM_IN,		/* HD_VIDEODEC_IN */
	HD_VIDEODEC_PARAM_IN_DESC,	/* HD_H26XDEC_DESC */
	HD_VIDEODEC_PARAM_STATUS,	/* HD_VIDEODEC_STATUS */
	HD_VIDEODEC_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_VIDEODEC_PARAM_ID)
} HD_VIDEODEC_PARAM_ID;

HD_RESULT hd_videodec_init(VOID);
HD_RESULT hd_videodec_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id);
HD_RESULT hd_videodec_unbind(HD_OUT_ID out_id);
HD_RESULT hd_videodec_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id);
HD_RESULT hd_videodec_start(HD_PATH_ID path_id);
HD_RESULT hd_videodec_stop(HD_PATH_ID path_id);
HD_RESULT hd_videodec_start_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_videodec_stop_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_videodec_close(HD_PATH_ID path_id);
HD_RESULT hd_videodec_get(HD_PATH_ID path_id, HD_VIDEODEC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_videodec_set(HD_PATH_ID path_id, HD_VIDEODEC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_videodec_push_in_buf(HD_PATH_ID path_id, HD_VIDEODEC_BS *p_in_videodec_bs,
				  HD_VIDEO_FRAME *p_user_out_video_frame, INT32 wait_ms);
HD_RESULT hd_videodec_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_video_frame, INT32 wait_ms);
HD_RESULT hd_videodec_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_video_frame);
HD_RESULT hd_videodec_send_list(HD_VIDEODEC_SEND_LIST *p_videodec_list, UINT32 num, INT32 wait_ms);
HD_RESULT hd_videodec_uninit(VOID);

#ifdef __cplusplus
}
#endif

#endif
