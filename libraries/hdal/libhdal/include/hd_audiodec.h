/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: audio decoder unit.
 * Declared for API compatibility; not implemented yet (HD_ERR_NOT_SUPPORT).
 */
#ifndef _HD_AUDIODEC_H_
#define _HD_AUDIODEC_H_

#include "hd_type.h"
#include "hd_util.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HD_AUDIODEC_MAX_IN 32
#define HD_AUDIODEC_MAX_OUT 32
#define HD_AUDIODEC_MAX_DATA_TYPE 4

#define HD_AUDIODEC_SET_COUNT(a, b) ((a)*10)+(b)

typedef enum _HD_AUDIODEC_CAPS {
	HD_AUDIODEC_CAPS_PCM = 0x00010000,
	HD_AUDIODEC_CAPS_AAC = 0x00020000,
	HD_AUDIODEC_CAPS_ADPCM = 0x00040000,
	HD_AUDIODEC_CAPS_ULAW = 0x00080000,
	HD_AUDIODEC_CAPS_ALAW = 0x00100000,
	ENUM_DUMMY4WORD(HD_AUDIODEC_CAPS)
} HD_AUDIODEC_CAPS;

typedef struct _HD_AUDIODEC_SYSCAPS {
	HD_DAL dev_id;
	UINT32 chip_id;
	UINT32 max_in_count;
	UINT32 max_out_count;
	HD_DEVICE_CAPS dev_caps;
	HD_AUDIODEC_CAPS in_caps[HD_AUDIODEC_MAX_IN];
} HD_AUDIODEC_SYSCAPS;

typedef struct _HD_AUDIODEC_BUFINFO {
	HD_BUFINFO buf_info;
} HD_AUDIODEC_BUFINFO;

typedef struct _HD_AUDIODEC_IN {
	HD_AUDIO_CODEC codec_type;
	HD_AUDIO_SR sample_rate;
	HD_AUDIO_BIT_WIDTH sample_bit;
	HD_AUDIO_SOUND_MODE mode;
} HD_AUDIODEC_IN;

typedef HD_AUDIODEC_IN HD_AUDIODEC_MAXMEM;

typedef enum _HD_AUDIODEC_POOL_MODE {
	HD_AUDIODEC_POOL_AUTO = 0,
	HD_AUDIODEC_POOL_ENABLE = 1,
	HD_AUDIODEC_POOL_DISABLE = 2,
	ENUM_DUMMY4WORD(HD_AUDIODEC_POOL_MODE),
} HD_AUDIODEC_POOL_MODE;

typedef struct _HD_AUDIODEC_POOL {
	INT ddr_id;
	UINT32 frame_sample_size;
	UINT32 counts;
	UINT32 max_counts;
	UINT32 min_counts;
	HD_AUDIODEC_POOL_MODE mode;
} HD_AUDIODEC_POOL;

typedef struct _HD_AUDIODEC_PATH_CONFIG {
	HD_AUDIODEC_MAXMEM max_mem;
	HD_AUDIODEC_POOL data_pool[HD_AUDIODEC_MAX_DATA_TYPE];
} HD_AUDIODEC_PATH_CONFIG;

typedef struct _HD_AUDIODEC_USER_BS {
	UINT32 sign;
	HD_METADATA *p_next;
	HD_AUDIO_CODEC acodec_format;
	UINT64 timestamp;

	CHAR *p_user_buf;
	UINT32 user_buf_size;
} HD_AUDIODEC_USER_BS;

typedef struct _HD_AUDIODEC_SEND_LIST {
	HD_PATH_ID path_id;
	HD_AUDIODEC_USER_BS user_bs;
	INT32 retval;
} HD_AUDIODEC_SEND_LIST;

typedef enum _HD_AUDIODEC_PARAM_ID {
	HD_AUDIODEC_PARAM_DEVCOUNT,
	HD_AUDIODEC_PARAM_SYSCAPS,
	HD_AUDIODEC_PARAM_BUFINFO,
	HD_AUDIODEC_PARAM_PATH_CONFIG,
	HD_AUDIODEC_PARAM_IN,
	HD_AUDIODEC_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_AUDIODEC_PARAM_ID)
} HD_AUDIODEC_PARAM_ID;

HD_RESULT hd_audiodec_init(VOID);

HD_RESULT hd_audiodec_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id);
HD_RESULT hd_audiodec_unbind(HD_OUT_ID out_id);
HD_RESULT hd_audiodec_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id);
HD_RESULT hd_audiodec_start(HD_PATH_ID path_id);
HD_RESULT hd_audiodec_stop(HD_PATH_ID path_id);
HD_RESULT hd_audiodec_start_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_audiodec_stop_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_audiodec_close(HD_PATH_ID path_id);

HD_RESULT hd_audiodec_get(HD_PATH_ID path_id, HD_AUDIODEC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_audiodec_set(HD_PATH_ID path_id, HD_AUDIODEC_PARAM_ID id, VOID *p_param);

HD_RESULT hd_audiodec_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_BS *p_in_audio_bs, HD_AUDIO_FRAME *p_user_out_audio_frame, INT32 wait_ms);
HD_RESULT hd_audiodec_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame, INT32 wait_ms);
HD_RESULT hd_audiodec_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame);

HD_RESULT hd_audiodec_send_list(HD_AUDIODEC_SEND_LIST *p_audiodec_bs, UINT32 num, INT32 wait_ms);

HD_RESULT hd_audiodec_uninit(VOID);

#ifdef __cplusplus
}
#endif

#endif
