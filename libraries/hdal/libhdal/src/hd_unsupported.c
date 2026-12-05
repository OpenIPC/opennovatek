// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: units this library does not implement yet. Every call fails
 * with HD_ERR_NOT_SUPPORT (pointer results: NULL), so applications that only
 * probe for them keep running.
 */
#include "hdal.h"

/* ---- videocap ---- */
HD_RESULT hd_videocap_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	(void)out_id;
	(void)dest_in_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_unbind(HD_OUT_ID out_id)
{
	(void)out_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	(void)in_id;
	(void)out_id;
	(void)p_path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_start(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_stop(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_start_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_stop_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_get(HD_PATH_ID path_id, HD_VIDEOCAP_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_set(HD_PATH_ID path_id, HD_VIDEOCAP_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_ID id, VOID *p_param)
{
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_ID id, VOID *p_param)
{
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_video_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_video_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_video_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_video_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_video_frame)
{
	(void)path_id;
	(void)p_video_frame;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_close(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videocap_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

/* ---- videoenc ---- */
HD_RESULT hd_videoenc_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	(void)out_id;
	(void)dest_in_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_unbind(HD_OUT_ID out_id)
{
	(void)out_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	(void)in_id;
	(void)out_id;
	(void)p_path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_start(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_stop(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_start_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_stop_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_close(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_get(HD_PATH_ID path_id, HD_VIDEOENC_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_set(HD_PATH_ID path_id, HD_VIDEOENC_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_in_video_frame, HD_VIDEOENC_BS *p_user_out_videoenc_bs, INT32 wait_ms)
{
	(void)path_id;
	(void)p_in_video_frame;
	(void)p_user_out_videoenc_bs;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_pull_out_buf(HD_PATH_ID path_id, HD_VIDEOENC_BS *p_videoenc_bs, INT32 wait_ms)
{
	(void)path_id;
	(void)p_videoenc_bs;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_release_out_buf(HD_PATH_ID path_id, HD_VIDEOENC_BS *p_videoenc_bs)
{
	(void)path_id;
	(void)p_videoenc_bs;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_poll_list(HD_VIDEOENC_POLL_LIST *p_poll, UINT32 num, INT32 wait_ms)
{
	(void)p_poll;
	(void)num;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_recv_list(HD_VIDEOENC_RECV_LIST *p_videoenc_list, UINT32 num)
{
	(void)p_videoenc_list;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoenc_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

/* ---- audiocap ---- */
HD_RESULT hd_audiocap_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	(void)out_id;
	(void)dest_in_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_unbind(HD_OUT_ID out_id)
{
	(void)out_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	(void)in_id;
	(void)out_id;
	(void)p_path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_start(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_stop(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_start_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_stop_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_set(HD_PATH_ID path_id, HD_AUDIOCAP_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_get(HD_PATH_ID path_id, HD_AUDIOCAP_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_audio_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame)
{
	(void)path_id;
	(void)p_audio_frame;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_close(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiocap_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

/* ---- audioout ---- */
HD_RESULT hd_audioout_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	(void)in_id;
	(void)out_id;
	(void)p_path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_start(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_stop(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_start_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_stop_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_set(HD_PATH_ID path_id, HD_AUDIOOUT_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_get(HD_PATH_ID path_id, HD_AUDIOOUT_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_in_audio_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_in_audio_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_close(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioout_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

/* ---- audioenc ---- */
HD_RESULT hd_audioenc_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	(void)out_id;
	(void)dest_in_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_unbind(HD_OUT_ID out_id)
{
	(void)out_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	(void)in_id;
	(void)out_id;
	(void)p_path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_start(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_stop(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_start_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_stop_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_get(HD_PATH_ID path_id, HD_AUDIOENC_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_set(HD_PATH_ID path_id, HD_AUDIOENC_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_in_audio_frame, HD_AUDIO_BS *p_user_out_audio_bs, INT32 wait_ms)
{
	(void)path_id;
	(void)p_in_audio_frame;
	(void)p_user_out_audio_bs;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_BS *p_audio_bs, INT32 wait_ms)
{
	(void)path_id;
	(void)p_audio_bs;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_BS *p_audio_bs)
{
	(void)path_id;
	(void)p_audio_bs;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_poll_list(HD_AUDIOENC_POLL_LIST *p_poll, UINT32 num, INT32 wait_ms)
{
	(void)p_poll;
	(void)num;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_recv_list(HD_AUDIOENC_RECV_LIST *p_audio_bs, UINT32 num)
{
	(void)p_audio_bs;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_close(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audioenc_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

/* ---- audiodec ---- */
HD_RESULT hd_audiodec_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	(void)out_id;
	(void)dest_in_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_unbind(HD_OUT_ID out_id)
{
	(void)out_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	(void)in_id;
	(void)out_id;
	(void)p_path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_start(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_stop(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_start_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_stop_list(HD_PATH_ID *path_id, UINT num)
{
	(void)path_id;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_close(HD_PATH_ID path_id)
{
	(void)path_id;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_get(HD_PATH_ID path_id, HD_AUDIODEC_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_set(HD_PATH_ID path_id, HD_AUDIODEC_PARAM_ID id, VOID *p_param)
{
	(void)path_id;
	(void)id;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_BS *p_in_audio_bs, HD_AUDIO_FRAME *p_user_out_audio_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_in_audio_bs;
	(void)p_user_out_audio_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_audio_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame)
{
	(void)path_id;
	(void)p_audio_frame;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_send_list(HD_AUDIODEC_SEND_LIST *p_audiodec_bs, UINT32 num, INT32 wait_ms)
{
	(void)p_audiodec_bs;
	(void)num;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

/* ---- gfx ---- */
HD_RESULT hd_gfx_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_crop_img(HD_GFX_IMG_BUF src_img, HD_IRECT src_region, HD_GFX_IMG_BUF dst_img)
{
	(void)src_img;
	(void)src_region;
	(void)dst_img;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_copy(HD_GFX_COPY *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_scale(HD_GFX_SCALE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_rotate(HD_GFX_ROTATE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_color_transform(HD_GFX_COLOR_TRANSFORM *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_draw_line(HD_GFX_DRAW_LINE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_draw_rect(HD_GFX_DRAW_RECT *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_begin_job(HD_GFX_HANDLE *p_handle)
{
	(void)p_handle;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_end_job(HD_GFX_HANDLE handle)
{
	(void)handle;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_cancel_job(HD_GFX_HANDLE handle)
{
	(void)handle;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_add_job(HD_GFX_HANDLE handle, HD_GFX_OP op, void *p_param)
{
	(void)handle;
	(void)op;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_add_draw_line_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_LINE param[], UINT32 num)
{
	(void)handle;
	(void)param;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_add_draw_rect_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_RECT param[], UINT32 num)
{
	(void)handle;
	(void)param;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

void *hd_gfx_memcpy(UINTPTR dest, const UINTPTR src, size_t n)
{
	(void)dest;
	(void)src;
	(void)n;
	return NULL;
}

HD_RESULT hd_gfx_arithmetic(HD_GFX_ARITHMETIC *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_affine(HD_GFX_AFFINE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}
