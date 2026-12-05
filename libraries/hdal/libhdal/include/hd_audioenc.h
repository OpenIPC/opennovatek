/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: audio encoder unit.
 * Declared for API compatibility; not implemented yet (HD_ERR_NOT_SUPPORT).
 */
#ifndef _HD_AUDIOENC_H_
#define _HD_AUDIOENC_H_

#include "hd_type.h"
#include "hd_util.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HD_AUDIOENC_MAX_IN 64
#define HD_AUDIOENC_MAX_OUT 64

typedef enum _HD_AUDIOENC_CAPS {
	HD_AUDIOENC_CAPS_PCM = 0x00010000,
	HD_AUDIOENC_CAPS_AAC = 0x00020000,
	HD_AUDIOENC_CAPS_ADPCM = 0x00040000,
	HD_AUDIOENC_CAPS_ULAW = 0x00080000,
	HD_AUDIOENC_CAPS_ALAW = 0x00100000,
	ENUM_DUMMY4WORD(HD_AUDIOENC_CAPS)
} HD_AUDIOENC_CAPS;

typedef struct _HD_AUDIOENC_SYSCAPS {
	HD_DAL dev_id;
	UINT32 chip_id;
	UINT32 max_in_count;
	UINT32 max_out_count;
	HD_DEVICE_CAPS dev_caps;
	HD_AUDIO_CAPS in_caps[HD_AUDIOENC_MAX_IN];
	HD_AUDIOENC_CAPS out_caps[HD_AUDIOENC_MAX_OUT];
} HD_AUDIOENC_SYSCAPS;

typedef struct _HD_AUDIOENC_BUFINFO {
	HD_BUFINFO buf_info;
} HD_AUDIOENC_BUFINFO;

typedef struct _HD_AUDIOENC_MAXMEM {
	HD_AUDIO_CODEC codec_type;
	HD_AUDIO_SR sample_rate;
	HD_AUDIO_BIT_WIDTH sample_bit;
	HD_AUDIO_SOUND_MODE mode;
} HD_AUDIOENC_MAXMEM;

typedef struct _HD_AUDIOENC_PATH_CONFIG {
	HD_AUDIOENC_MAXMEM max_mem;
} HD_AUDIOENC_PATH_CONFIG;

typedef struct _HD_AUDIOENC_MAXMEM2 {
	HD_AUDIO_CODEC codec_type;
	HD_AUDIO_SR sample_rate;
	HD_AUDIO_BIT_WIDTH sample_bit;
	HD_AUDIO_SOUND_MODE mode;
	UINT32 buf_ms;
} HD_AUDIOENC_MAXMEM2;

typedef struct _HD_AUDIOENC_PATH_CONFIG2 {
	HD_AUDIOENC_MAXMEM2 max_mem;
} HD_AUDIOENC_PATH_CONFIG2;

typedef struct _HD_AUDIOENC_IN {
	HD_AUDIO_SR sample_rate;
	HD_AUDIO_BIT_WIDTH sample_bit;
	HD_AUDIO_SOUND_MODE mode;
} HD_AUDIOENC_IN;

typedef struct _HD_AUDIOENC_OUT {
	HD_AUDIO_CODEC codec_type;
	UINT32 aac_adts;
} HD_AUDIOENC_OUT;

typedef struct _HD_AUDIOENC_RET_EVENT {
	BOOL event;
	UINT32 bs_size;
} HD_AUDIOENC_RET_EVENT;

typedef struct _HD_AUDIOENC_POLL_LIST {
	HD_PATH_ID path_id;
	HD_AUDIOENC_RET_EVENT revent;
} HD_AUDIOENC_POLL_LIST;

typedef struct _HD_AUDIOENC_USER_BS {
	UINT32 sign;
	HD_METADATA *p_next;
	HD_AUDIO_CODEC acodec_format;
	UINT64 timestamp;
	UINT32 size;
	UINT32 newbs_flag;

	CHAR *p_user_buf;
	UINT32 user_buf_size;
} HD_AUDIOENC_USER_BS;

typedef struct _HD_AUDIOENC_RECV_LIST {
	HD_PATH_ID path_id;
	HD_AUDIOENC_USER_BS user_bs;
	INT32 retval;
} HD_AUDIOENC_RECV_LIST;

typedef enum _HD_AUDIOENC_PARAM_ID {
	HD_AUDIOENC_PARAM_DEVCOUNT,
	HD_AUDIOENC_PARAM_SYSCAPS,
	HD_AUDIOENC_PARAM_BUFINFO,
	HD_AUDIOENC_PARAM_PATH_CONFIG,
	HD_AUDIOENC_PARAM_IN,
	HD_AUDIOENC_PARAM_OUT,
	HD_AUDIOENC_PARAM_PATH_CONFIG2,
	HD_AUDIOENC_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_AUDIOENC_PARAM_ID)
} HD_AUDIOENC_PARAM_ID;

HD_RESULT hd_audioenc_init(VOID);
HD_RESULT hd_audioenc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id);
HD_RESULT hd_audioenc_unbind(HD_OUT_ID out_id);
HD_RESULT hd_audioenc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id);

HD_RESULT hd_audioenc_start(HD_PATH_ID path_id);
HD_RESULT hd_audioenc_stop(HD_PATH_ID path_id);
HD_RESULT hd_audioenc_start_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_audioenc_stop_list(HD_PATH_ID *path_id, UINT num);
HD_RESULT hd_audioenc_get(HD_PATH_ID path_id, HD_AUDIOENC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_audioenc_set(HD_PATH_ID path_id, HD_AUDIOENC_PARAM_ID id, VOID *p_param);
HD_RESULT hd_audioenc_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_in_audio_frame, HD_AUDIO_BS *p_user_out_audio_bs, INT32 wait_ms);
HD_RESULT hd_audioenc_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_BS *p_audio_bs, INT32 wait_ms);
HD_RESULT hd_audioenc_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_BS *p_audio_bs);
HD_RESULT hd_audioenc_poll_list(HD_AUDIOENC_POLL_LIST *p_poll, UINT32 num, INT32 wait_ms);
HD_RESULT hd_audioenc_recv_list(HD_AUDIOENC_RECV_LIST *p_audio_bs, UINT32 num);

HD_RESULT hd_audioenc_close(HD_PATH_ID path_id);
HD_RESULT hd_audioenc_uninit(VOID);

#ifdef __cplusplus
}
#endif

#endif
