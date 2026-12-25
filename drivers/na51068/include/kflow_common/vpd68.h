/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The NA51068 user ABI of /dev/vpd, /dev/ms and /dev/gs, where it differs
 * from NA51103's (include/kflow_common/vpd.h, ms.h, gs_ioctl.h of
 * drivers/na51103, the layouts open_vpd/open_ms/open_gs work with).
 *
 * Layouts are those of the NA51068 SDK's GPL headers (NT9832x SDK
 * v1.02.024, hdal/drivers/k_flow/include/kflow_common/vpd_ioctl.h,
 * trig_ioctl.h, ms_ioctl.h, gs_ioctl.h, common_def.h, common_param.h,
 * Copyright Novatek Microelectronics Corp. 2019), restated in plain C
 * types: pointers are 32-bit words, enums unsigned int. The Xiongmai
 * NT98321/NT98323 App (Sofia, which links HDAL statically) issues exactly
 * the ioctl numbers these sizes give (checked against its code), and none
 * of NA51103's. Sizes are pinned by static asserts in vpd/vpd68_conv.c.
 *
 * Builds in the kernel and on the host (tests/vpd68_test.c).
 */
#ifndef _KFLOW_COMMON_VPD68_H_
#define _KFLOW_COMMON_VPD68_H_

#include <kflow_common/vpd.h>	/* NA51103 layouts, dim_t, rect_t, ... */
#include <kflow_common/ms.h>
#include <kflow_common/gs_ioctl.h>

#define VPD68_PACKED	__attribute__((packed, aligned(8)))

/* ---- common types ---- */

typedef struct {			/* 60 bytes (NA51103: 64) */
	int ddr_id;
	unsigned int addr_pa;
	unsigned int addr_va;
	int size;
	unsigned int addr_pa2;
	unsigned int addr_va2;
	int size2;
	char pool_name[MAX_POOL_NAME_LEN + 1];
} usr68_buffer_info_t;

typedef struct {			/* 40 bytes (NA51103: 64) */
	unsigned int type;		/* vpd_buf_type_t */
	dim_t dim;
	unsigned int poc_info;
	unsigned int src_fmt;
	unsigned long long timestamp;
	unsigned int sub_yuv_ratio;
	unsigned int pathid;
} usr68_video_frame_info_t;

/* ---- user triggers (trig_ioctl.h) ---- */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t out_frame_buffer;
	usr68_video_frame_info_t out_frame_info;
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
	dim_t dst_bg_dim;
	unsigned int queue_handle;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_trigger_capture_t;		/* 192 */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t in_frame_buffer;
	usr68_buffer_info_t out_frame_buffer;
	usr68_video_frame_info_t in_frame_info;
	usr68_video_frame_info_t out_frame_info;
	struct { rect_t src_rect, dst_rect; } scale;
	struct { int enable; unsigned int flip_mode, rotate_mode; } transform;
	struct {
		int enable;
		unsigned int di_mode, dn_mode, shrp_mode;
		int false_color;
	} quality;
	unsigned int queue_handle;
	unsigned int p_user_data;
	unsigned int p_next;		/* user pointer to the next usr68_proc_trigger_vpe_t */
	unsigned int vpe_num;
	unsigned int uv_swap;
	unsigned int sub_ratio_thld;
} VPD68_PACKED usr68_proc_trigger_vpe_t;		/* 296 */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t in_bs_buffer;
	usr68_buffer_info_t out_frame_buffer;
	usr68_buffer_info_t vps_buffer;
	usr68_buffer_info_t sps_buffer;
	usr68_buffer_info_t pps_buffer;
	usr68_buffer_info_t ref_frame_buffer;
	usr68_video_frame_info_t decoded_out_frame_info;
	unsigned int queue_handle;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_trigger_decode_t;		/* 416 */

/* rate control modes of the SDK's usr_enc_rc_mode_t */
#define VPUSR_RC_MODE_CBR68	1
#define VPUSR_RC_MODE_VBR68	2
#define VPUSR_RC_MODE_FIXQP68	3
#define VPUSR_RC_MODE_EVBR68	4

typedef struct {			/* 24 bytes */
	unsigned int rc_mode;		/* 1 CBR, 2 VBR, 3 fixed QP, 4 EVBR */
	int init_quality;
	int bitrate;
	dim_t src_dim;
	int rotate;
} usr68_jpeg_enc_param_t;

/* h26x_param_set with the SDK's 64-byte rate control block (NA51103: 80) */
#define H26X68_RC_SIZE		64
#define H26X68_PARAM_SIZE	452
#define H26X_RC_OFFSET		offsetof(h26x_param_set, rate_control)
typedef struct {
	unsigned char raw[H26X68_PARAM_SIZE];
} __attribute__((aligned(4))) h26x68_param_set;

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t in_frame_buffer;
	usr68_buffer_info_t max_out_bs_buffer;
	usr68_video_frame_info_t in_frame_info;
	usr68_buffer_info_t ref_frame_buffer;
	unsigned int enc_type;
	int src_framerate;
	unsigned int fps_ratio;		/* numerator[15:0] denominator[31:16] */
	union {
		usr68_jpeg_enc_param_t jpeg;
		h26x68_param_set h26x;
	};
	int out_bs_length;
	int out_slice_type;
	unsigned int queue_handle;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_trigger_adv_encode_t;	/* 704 */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t in_frame_buffer;
	usr68_video_frame_info_t in_frame_info;
	unsigned int direction;
	unsigned int queue_handle;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_trigger_osg_t;		/* 120 */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t in_frame_buffer;
	usr68_video_frame_info_t in_frame_info;
	usr_lcd_param_t lcd_param;
	unsigned int queue_handle;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_trigger_lcd_t;		/* 160 */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t out_frame_buffer;
	usr_au_grab_param_t au_grab_param;
	unsigned int queue_handle;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_trigger_au_grab_t;		/* 96 */

typedef struct {
	unsigned int fd;
	usr68_buffer_info_t in_frame_buffer;
	usr_au_render_param_t au_render_param;
	unsigned int queue_handle;
	unsigned int p_user_data;
	int is_cb_put_queue;
} VPD68_PACKED usr68_proc_trigger_au_render_t;	/* 96 */

/* results (USR_PROC_RECV_DATA_*): queue_handle and wait_ms in */
typedef struct {
	unsigned int queue_handle;
	int wait_ms;
	unsigned int fd;
	unsigned int addr_pa;
	int status;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_vpe_cb_info_t;		/* 24 */

typedef struct {
	unsigned int queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	dim_t dim;
	dim_t dim2;
	dim_t bg_dim;
	dim_t bg_dim2;
	unsigned int buf_type;
	unsigned int addr_pa;
	unsigned int addr_pa2;
	unsigned int poc_info;
	unsigned int ddr_id;
	unsigned int p_user_data;
	unsigned long long timestamp;
} VPD68_PACKED usr68_proc_dec_cb_info_t;		/* 80 */

typedef struct {
	unsigned int queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned int addr_pa;
	unsigned int ddr_id;
	unsigned int bs_len;
	unsigned int p_user_data;
	unsigned int qp;
	unsigned int evbr_state;
	unsigned int frame_type;
	unsigned int slice_type;
	unsigned int stats[21];		/* sps_offset .. psnr_v_mse */
	unsigned int motion_ratio;
	unsigned long long timestamp;
} VPD68_PACKED usr68_proc_adv_enc_cb_info_t;		/* 144 */

typedef struct {
	unsigned int queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned int addr_pa;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_lcd_cb_info_t;		/* 24 */

typedef struct {
	unsigned int queue_handle;
	int wait_ms;
	unsigned int fd;
	int status;
	unsigned int p_user_data;
} VPD68_PACKED usr68_proc_osg_cb_info_t;		/* 24, same number as NA51103's */

#define USR68_PROC_TRIGGER_VPE		_IOWR('U', 10, usr68_proc_trigger_vpe_t)
#define USR68_PROC_TRIGGER_DECODE	_IOWR('U', 11, usr68_proc_trigger_decode_t)
#define USR68_PROC_PUSH_LIST_VPE	_IOWR('U', 12, usr68_proc_trigger_vpe_t)
#define USR68_PROC_TRIGGER_CAPTURE	_IOWR('U', 14, usr68_proc_trigger_capture_t)
#define USR68_PROC_TRIGGER_OSG		_IOWR('U', 15, usr68_proc_trigger_osg_t)
#define USR68_PROC_TRIGGER_LCD		_IOWR('U', 16, usr68_proc_trigger_lcd_t)
#define USR68_PROC_TRIGGER_ADV_ENCODE	_IOWR('U', 17, usr68_proc_trigger_adv_encode_t)
#define USR68_PROC_TRIGGER_AU_GRAB	_IOWR('U', 18, usr68_proc_trigger_au_grab_t)
#define USR68_PROC_TRIGGER_AU_RENDER	_IOWR('U', 19, usr68_proc_trigger_au_render_t)
#define USR68_PROC_RECV_DATA_VPE	_IOWR('U', 31, usr68_proc_vpe_cb_info_t)
#define USR68_PROC_RECV_DATA_DEC	_IOWR('U', 32, usr68_proc_dec_cb_info_t)
#define USR68_PROC_RECV_DATA_ADV_ENC	_IOWR('U', 33, usr68_proc_adv_enc_cb_info_t)
#define USR68_PROC_RECV_DATA_LCD	_IOWR('U', 34, usr68_proc_lcd_cb_info_t)
/* same number as NA51103's, other layout */
#define USR68_PROC_RECV_DATA_OSG	_IOWR('U', 35, usr68_proc_osg_cb_info_t)

/* ---- graph entity data (vpd_entity_t.e) whose layout differs ---- */

typedef struct {			/* 44 bytes (NA51103: 52) */
	int pch;
	int attr_vch;
	pos_t dst_pos;
	dim_t dst_bg_dim;
	unsigned int dst_fmt;
	unsigned int yuv_width_threshold;
	unsigned int sub_yuv_ratio;
	unsigned int max_ref_num;
	unsigned int codec_type;
} vpd68_dec_entity_t;

typedef struct {			/* 24 bytes (NA51103: 40) */
	int pch;
	unsigned int fmt;
	dim_t buf_dim;
	int attr_vch;
	int is_audio;
} vpd68_din_entity_t;

typedef struct {			/* 64 bytes (NA51103: 68) */
	int pch;
	unsigned int src_fmt;
	dim_t src_bg_dim;
	rect_t src_rect;
	struct {
		unsigned int mode;	/* 1 CBR, 2 VBR, 3 fixed QP, 4 EVBR */
		unsigned int src_frame_rate;
		unsigned int fps_ratio;
		unsigned int quality;
		unsigned int bitrate;
		unsigned int bitrate_max;
	} rc;
	unsigned int rotate_mode;
	unsigned int restart_interval;
} vpd68_mjpege_entity_t;

/* vpd_h26x_enc_entity_t up to hdal_params is shared; then the 452-byte set */
#define VPD68_H26X_ENC_HEAD	offsetof(vpd_h26x_enc_entity_t, hdal_params)
#define VPD68_H26X_ENC_SIZE	(VPD68_H26X_ENC_HEAD + H26X68_PARAM_SIZE)	/* 716 */

/* ---- system information, pools ---- */

#define VPD68_SYS_INFO_SIZE	12816	/* NA51103: 8328 */
/* the capture and display parts, laid out alike, end here */
#define VPD68_SYS_INFO_SHARED	offsetof(vpd_sys_info_t, rest)

/*
 * One shared pool: the boards' Sofia (its static HDAL) fills 32-byte
 * entries, 4096 bytes for VPD_SET_MEM_INIT (0x5000564a) and 32 for
 * VPD_GET_POOL_INFO (0xc020564c); the NT9832x SDK v1.02.024's libhdal has
 * four (44-byte entries: 5632 bytes, 0x5600564a, and 0xc02c564c; its
 * hd_common_mem_init() marks an unused one VPD_END_POOL), below.
 */
#define VPD68_SHARED_POOL_NUM	1
typedef struct {			/* 32 bytes (NA51103: 52) */
	unsigned int ddr_id;
	unsigned int type;
	unsigned int size;
	unsigned int start_addr;
	unsigned int blk_size;
	unsigned int blk_cnt;
	unsigned int shared_pool[VPD68_SHARED_POOL_NUM];
	unsigned int add_to_ms;
} vpd68_pool_size_info_t;

typedef struct {
	vpd68_pool_size_info_t pool_info[VPD_MAX_POOL_NUM];
} vpd68_mem_init_t;			/* 4096 */

#define VPD68_SDK_SHARED_POOL_NUM	4
typedef struct {			/* 44 bytes: the SDK's libhdal */
	unsigned int ddr_id;
	unsigned int type;
	unsigned int size;
	unsigned int start_addr;
	unsigned int blk_size;
	unsigned int blk_cnt;
	unsigned int shared_pool[VPD68_SDK_SHARED_POOL_NUM];
	unsigned int add_to_ms;
} vpd68_sdk_pool_size_info_t;

typedef struct {
	vpd68_sdk_pool_size_info_t pool_info[VPD_MAX_POOL_NUM];
} vpd68_sdk_mem_init_t;			/* 5632 */

#define VPD68_JPG_QP_RATIO_TABLE_NU	20
typedef struct {
	vpd_enc_qp_ratio_t h264_qp_ratio_table[QP_RATIO_TABLE_NU];
	vpd_enc_qp_ratio_t h265_qp_ratio_table[QP_RATIO_TABLE_NU];
	vpd_enc_qp_ratio_t jpg_qp_ratio_table[VPD68_JPG_QP_RATIO_TABLE_NU];
} vpd68_sys_spec_info_t;		/* 120 */

/* ---- datain / dataout ---- */

typedef struct {			/* 16 bytes (NA51103: 24, + timestamp) */
	unsigned int event;
	unsigned int bs_len;
	unsigned int extra_len;
	unsigned int keyframe;
} vpd68_poll_ret_events_t;

typedef struct {			/* 44 bytes (NA51103: 56, other order) */
	unsigned int fd;
	unsigned int event;
	vpd68_poll_ret_events_t revent;
	vpd_channel_fd_t channel_fd;
} vpd68_poll_obj_t;

typedef struct {			/* 160 bytes (NA51103: 192) */
	unsigned int extra_va;
	unsigned int extra_len;
	unsigned int bs_va;
	unsigned int bs_len;
	unsigned int new_bs;
	unsigned int bitstream_type;
	unsigned int frame_type;
	unsigned int ref_frame;
	unsigned int reserved;
	unsigned int checksum;
	unsigned long long timestamp;
	unsigned int slice_offset[4];
	unsigned int sps_offset;
	unsigned int pps_offset;
	unsigned int vps_offset;
	unsigned int bs_offset;
	unsigned int svc_layer_type;
	unsigned int mb_cu[13];		/* intra_16_mb_num .. merge_cu_num */
	unsigned int psnr_y_mse;
	unsigned int psnr_u_mse;
	unsigned int psnr_v_mse;
	unsigned int qp_value;
	unsigned int evbr_state;
	unsigned int motion_ratio;
} vpd68_dout_bs_t;

typedef struct {			/* 232 bytes (NA51103: 256) */
	struct {
		vpd68_dout_bs_t bs;
		unsigned int priv;
		unsigned int reserved;
	} dout_buf;
	vpd_channel_fd_t channel_fd;
	unsigned int bs_buf_len;
	unsigned int bs_buf;
	unsigned int extra_buf_len;
	unsigned int extra_buf;
	unsigned int reserved1;
	int priv[2];			/* [0]: NA51103's retval, [1]: its priv */
	unsigned int reserved[4];
} vpd68_get_copy_dout_t;

#define VPD68_ENC_USER_PRIVATE_DATA	54
typedef struct {
	int user_private[VPD68_ENC_USER_PRIVATE_DATA];
	vpd68_get_copy_dout_t dout;
} vpd68_multi_dout_t;			/* 448 */

typedef struct {			/* 44 bytes (NA51103: 68) */
	struct {
		unsigned int va;
		unsigned int pa;
		unsigned int size;
		unsigned int used_size;
		unsigned int user_flag;
		unsigned int fail_job_count;
		unsigned long long timestamp __attribute__((packed, aligned(4)));
		unsigned long long ap_timestamp __attribute__((packed, aligned(4)));
	} bs;
	unsigned int priv;
} vpd68_din_buf_t;

typedef struct {			/* 120 bytes (NA51103: 144) */
	vpd_channel_fd_t channel_fd;
	unsigned int bs_len;
	unsigned int bs_buf;
	unsigned int time_align_by_user;
	int timeout_ms;
	vpd68_din_buf_t din_buf;
	unsigned long long ap_timestamp;
	unsigned int user_flag;
	unsigned int reserved[7];
} vpd68_put_copy_din_t;

#define VPD68_DEC_USER_PRIVATE_DATA	10
typedef struct {
	int user_private[VPD68_DEC_USER_PRIVATE_DATA];
	vpd68_put_copy_din_t din;
} vpd68_multi_din_t;			/* 160 */

/* ---- buffers pulled from an entity ---- */

typedef struct {
	unsigned int bind_fd;
	unsigned int entity_type;
	unsigned int entity_fd;
	usr68_buffer_info_t buffer_info;
	usr68_video_frame_info_t frame_info;
	usr_enc_info enc_info;
	unsigned int post_handling;
	int timeout_ms;
} VPD68_PACKED vpd68_vg_buffer_t;			/* 224 */

/* VPD_PULL_OUT_BUFFER / VPD_RELEASE_OUT_BUFFER (number of a vg_buffer) */
typedef struct {
	unsigned int fd;
	unsigned int event;
	vpd68_poll_ret_events_t revent;
	vpd_channel_fd_t channel_fd;
	vpd68_dout_bs_t bs;
	unsigned int ddr_id;
	unsigned int buf_pa;
	unsigned int buf_size;
	unsigned int timeout_ms;
	vpd68_get_copy_dout_t dout;
} VPD68_PACKED vpd68_pull_t;				/* 456 */

/* VPD_CLEAR_WINDOW: the same number as NA51103's, the channel last (NA51103: first) */
typedef struct {
	int in_width;
	int in_height;
	unsigned int in_fmt;
	unsigned int in_buf;		/* user pointer to the picture */
	int lcd_vch;
	int out_x, out_y, out_width, out_height;
	unsigned int mode;
	unsigned int attr_vch;
	vpd_channel_fd_t channel_fd;	/* clearing a bitstream channel only */
	int reserved[3];
} VPD68_PACKED vpd68_clr_win_t;		/* 80 */

/* ---- NA51068 only ---- */

typedef struct {
	unsigned int dir;
	unsigned int addr_va;
	unsigned int size;
	unsigned int cpu_id;
	unsigned int cpu_count;
} vpd68_flush_data_by_cpu_t;

typedef struct {
	unsigned int graphid;
	unsigned int linkid;
	unsigned int time_diff_ms;
} vpd68_adjust_timestamp_t;

typedef struct {
	int type;
	struct {
		int lcd_vch;
		int dup_from_lcd_vch;
		int disp_region;
	} dup_disp;
} VPD68_PACKED vpd68_set_usr_env_setting_t;

typedef struct {
	int lcd_vch;
	int id;
	int sn;
	int out_x, out_y, out_width, out_height;
	int reserved[4];
} VPD68_PACKED vpd68_cvbs_vision_t;

#define VPD68_GET_VG_BUFFER		_IOWR('V', 22, vpd68_vg_buffer_t)
#define VPD68_RELEASE_VG_BUFFER		_IOWR('V', 23, vpd68_vg_buffer_t)
#define VPD68_PULL_OUT_BUFFER		_IOWR('V', 24, vpd68_vg_buffer_t)
#define VPD68_RELEASE_OUT_BUFFER	_IOWR('V', 25, vpd68_vg_buffer_t)
#define VPD68_ADJUST_CVBS_VISION	_IOW('V', 41, vpd68_cvbs_vision_t)
#define VPD68_GET_PLATFORM_INFO		_IOR('V', 52, unsigned char[VPD68_SYS_INFO_SIZE])
#define VPD68_UPDATE_PLATFORM_INFO	_IOW('V', 53, unsigned char[VPD68_SYS_INFO_SIZE])
#define VPD68_SET_USR_ENV_SETTING	_IOWR('V', 59, vpd68_set_usr_env_setting_t)
#define VPD68_GET_SYS_SPEC_INFO		_IOR('V', 61, vpd68_sys_spec_info_t)
#define VPD68_SET_MEM_INIT		_IOW('V', 74, vpd68_mem_init_t)
#define VPD68_GET_POOL_INFO		_IOWR('V', 76, vpd68_pool_size_info_t)
#define VPD68_SDK_SET_MEM_INIT		_IOW('V', 74, vpd68_sdk_mem_init_t)
#define VPD68_SDK_GET_POOL_INFO		_IOWR('V', 76, vpd68_sdk_pool_size_info_t)
#define VPD68_CLEAR_ALL_BLK		_IOWR('V', 78, int)
#define VPD68_FLUSH_BY_CPU		_IOWR('V', 83, vpd68_flush_data_by_cpu_t)
#define VPD68_ADJUST_TIMESTAMP		_IOWR('V', 84, vpd68_adjust_timestamp_t)

/* ---- /dev/ms, /dev/gs ---- */

#define USR68_MS_ALLOC_BUFFER		_IOWR(USR_MS_IOC_MAGIC, 1, ms_usr_buffer_info_t)
#define USR68_MS_FREE_BUFFER		_IOWR(USR_MS_IOC_MAGIC, 2, ms_usr_buffer_info_t)

typedef struct {			/* 16 bytes (NA51103: 24) */
	unsigned int entity_fd;
	unsigned int number_of_frames;	/* NA51103 left_frames */
	unsigned int done_frames;
	unsigned int dti_buf_cnt;	/* NA51103 head_buf_cnt */
} __attribute__((packed, aligned(8))) gs68_left_frames_t;
#define GS68_IOC_GET_LEFT_FRAMES	_IOWR(GS_IOC_MAGIC, 1, gs68_left_frames_t)

/* ---- conversions (vpd/vpd68_conv.c) ---- */

/* usr68_buffer_info_t <-> usr_buffer_info_t etc.; any alignment */
void usr68_to_buffer_info(const void *s68, void *d);
void usr68_from_buffer_info(const void *s, void *d68);
void usr68_to_frame_info(const void *s68, void *d);
void usr68_from_frame_info(const void *s, void *d68);
void h26x68_to_param(const void *s68, void *d);

void usr68_to_capture(const usr68_proc_trigger_capture_t *s, usr_proc_trigger_capture_t *d);
void usr68_to_vpe(const usr68_proc_trigger_vpe_t *s, usr_proc_trigger_vpe_t *d);
void usr68_to_decode(const usr68_proc_trigger_decode_t *s, usr_proc_trigger_decode_t *d);
void usr68_from_decode(const usr_proc_trigger_decode_t *s, usr68_proc_trigger_decode_t *d);
void usr68_to_encode(const usr68_proc_trigger_adv_encode_t *s, usr_proc_trigger_adv_encode_t *d);
void usr68_from_encode(const usr_proc_trigger_adv_encode_t *s, usr68_proc_trigger_adv_encode_t *d);
void usr68_to_osg(const usr68_proc_trigger_osg_t *s, usr_proc_trigger_osg_t *d);
void usr68_to_lcd(const usr68_proc_trigger_lcd_t *s, usr_proc_trigger_lcd_t *d);
void usr68_to_au_grab(const usr68_proc_trigger_au_grab_t *s, usr_proc_trigger_au_grab_t *d);
void usr68_to_au_render(const usr68_proc_trigger_au_render_t *s, usr_proc_trigger_au_render_t *d);

void usr68_from_vpe_cb(const usr_proc_vpe_cb_info_t *s, usr68_proc_vpe_cb_info_t *d);
void usr68_from_dec_cb(const usr_proc_dec_cb_info_t *s, usr68_proc_dec_cb_info_t *d);
void usr68_from_enc_cb(const usr_proc_adv_enc_cb_info_t *s, usr68_proc_adv_enc_cb_info_t *d);
void usr68_from_lcd_cb(const usr_proc_lcd_cb_info_t *s, usr68_proc_lcd_cb_info_t *d);
void usr68_from_osg_cb(const usr_proc_osg_cb_info_t *s, usr68_proc_osg_cb_info_t *d);

/* entity data: the NA51068 size of a type, and the conversion (sizes as given) */
int vpd_entity_data_size(unsigned int type);	/* NA51103's, vpd_lib.c */
int vpd68_entity_data_size(unsigned int type);
void vpd68_to_entity_data(unsigned int type, const void *s, void *d);
/*
 * A VPD_SET_GRAPH description in NA51068 layout into NA51103's: entities
 * re-laid with the larger data, line links re-pointed. Returns the new
 * length, or a negative error; out has room for vpd68_graph_out_len(in).
 * work is scratch of VPD68_GRAPH_WORK_WORDS words.
 */
#define VPD68_MAX_ENTITIES	4096	/* as the shared graph check */
#define VPD68_GRAPH_WORK_WORDS	(3 * VPD68_MAX_ENTITIES)
int vpd68_graph_out_len(const void *in, unsigned int len, unsigned int *work);
int vpd68_to_graph(const void *in, unsigned int len, void *out, unsigned int out_len,
		   unsigned int *work);

void vpd68_to_pool_info(const vpd68_pool_size_info_t *s, vpd_pool_size_info_t *d);
void vpd68_from_pool_info(const vpd_pool_size_info_t *s, vpd68_pool_size_info_t *d);
void vpd68_sdk_to_pool_info(const vpd68_sdk_pool_size_info_t *s, vpd_pool_size_info_t *d);
void vpd68_sdk_from_pool_info(const vpd_pool_size_info_t *s, vpd68_sdk_pool_size_info_t *d);
void vpd68_from_spec_info(const vpd_sys_spec_info_t *s, vpd68_sys_spec_info_t *d);

/*
 * The audio part of the platform info (vpd_sys_info_t of the SDK): 40
 * au_grab_info and 32 au_render_info entries of 84 bytes, the first word
 * ch [9:0] (-1: unused), chipid [11:10]. The vendor's vpd builds them
 * from /proc/audio/au_info (open_kflow_audio).
 */
#define VPD68_AU_GRAB_OFF	6652
#define VPD68_AU_GRAB_NUM	40
#define VPD68_AU_RENDER_OFF	10012
#define VPD68_AU_RENDER_NUM	32
#define VPD68_AU_ENTRY		84
/*
 * After the audio entries both chips' platform info ends alike (the SDK's
 * dec_info, enc_info, spec_info, transcode_lcd_num, buffer, the capture
 * DMA bytes, vpe_out_linebuf_sz, chip_num, reserved): 116 bytes, at 12700
 * here and in the last 116 bytes of NA51103's rest[]. libhdal reads
 * chip_num (12782) as the chip count: the dataout fd of H.26x path k is
 * 0x71000000 | (k * chip_num + chip), so with it 0 every encoder's
 * bitstream went to dataout 0 and the encode graph linked 32 encoders
 * into one dataout.
 */
#define VPD68_SYS_INFO_TAIL_OFF	12700
#define VPD68_SYS_INFO_TAIL	116
void vpd68_au_info_build(unsigned char *sys_info, char *au_info);
/* the em fd of a graph entity's sn (NA51068 packing), 0 if none is set up */
unsigned int vpd_sn_em_fd(unsigned int sn);
void vpd68_to_clr_win(const vpd68_clr_win_t *s, vpd_clr_win_t *d);
/* VPD_UPDATE_ENTITY_SETTING: NA51068's header (graph id, then the channel) into NA51103's, in place */
void vpd68_to_update_head(void *u);
void vpd68_to_poll_obj(const vpd68_poll_obj_t *s, vpd_poll_obj_t *d);
void vpd68_from_poll_obj(const vpd_poll_obj_t *s, vpd68_poll_obj_t *d);
void vpd68_from_dout_bs(const vpd_dout_bs_t *s, vpd68_dout_bs_t *d);
void vpd68_to_get_copy_dout(const vpd68_get_copy_dout_t *s, vpd_get_copy_dout_t *d);
void vpd68_from_get_copy_dout(const vpd_get_copy_dout_t *s, vpd68_get_copy_dout_t *d);
void vpd68_to_put_copy_din(const vpd68_put_copy_din_t *s, vpd_put_copy_din_t *d);
void vpd68_from_put_copy_din(const vpd_put_copy_din_t *s, vpd68_put_copy_din_t *d);
void vpd68_to_vg_buffer(const vpd68_vg_buffer_t *s, vpd_vg_buffer_t *d);
void vpd68_from_vg_buffer(const vpd_vg_buffer_t *s, vpd68_vg_buffer_t *d);
void vpd68_to_pull(const vpd68_pull_t *s, vpd_pull_t *d);
void vpd68_from_pull(const vpd_pull_t *s, vpd68_pull_t *d);

#endif /* _KFLOW_COMMON_VPD68_H_ */
