/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_usr_proc: the "user trigger" job entity of the HDAL video graph.
 * vpd (and later its open replacement) calls usr_trigger_*() to run one job
 * on a capture, scaler, codec, OSD, display or audio entity; the job is
 * handed to em as a struct video_user_work_t and completes synchronously
 * (no callback) or through the given usr_callback_func_t.
 *
 * Structures are those of the Xiongmai NA51103 build of usr_proc.ko, which
 * differs from the NA51068 SDK headers in places (marked "XM"). Offsets in
 * comments are bytes on the 32-bit ARM ABI; the ones usr_proc.ko reads are
 * checked by static asserts in usr_proc/usr_main.c (AArch32 only: these
 * are kernel structures between our own modules, except usr_buffer_info_t
 * and usr_video_frame_info_t, which are also in vpd's user ABI and pinned
 * for both widths in vpd/vpd_abi.c). Plain C types: the header also builds
 * on the host for tests/usr_proc_test.c.
 */
#ifndef _KFLOW_COMMON_USR_H_
#define _KFLOW_COMMON_USR_H_

#include <kflow_common/h26x_param.h>
#include <nvt_abi.h>

/* ---- common geometry and buffer types (vpd ABI) ---- */

typedef struct {
	unsigned int x;
	unsigned int y;
} pos_t;

typedef struct {
	unsigned int w;
	unsigned int h;
} dim_t;

typedef struct {
	unsigned int x;
	unsigned int y;
	unsigned int w;
	unsigned int h;
} rect_t;

typedef enum {
	VPD_BUFTYPE_UNKNOWN	= 0x00,
	VPD_BUFTYPE_YUV420_SP	= 0x10,
	VPD_BUFTYPE_YUV420_SCE	= 0x11,
	VPD_BUFTYPE_YUV420_MB	= 0x12,
	VPD_BUFTYPE_YUV420_16x2	= 0x13,
	VPD_BUFTYPE_YUV420_SP8	= 0x14,
	VPD_BUFTYPE_YUV420_EXT15 = 0x15,	/* XM: accepted, meaning unknown */
	VPD_BUFTYPE_YUV420_EXT16 = 0x16,	/* XM: accepted, meaning unknown */
	VPD_BUFTYPE_YUV422	= 0x20,
	VPD_BUFTYPE_YUV422_SCE	= 0x21,
	VPD_BUFTYPE_YUV422_MB	= 0x22,
	VPD_BUFTYPE_ARGB1555	= 0x31,
	VPD_BUFTYPE_ARGB8888	= 0x32,
	VPD_BUFTYPE_RGB565	= 0x33,
	VPD_BUFTYPE_RGB_CV	= 0x34,
	VPD_BUFTYPE_MD		= 0x35,		/* not accepted by usr_proc */
	VPD_BUFTYPE_DATA	= 0x90,
	MAX_VPD_BUFTYPE_COUNT	= 0x99,
} vpd_buf_type_t;

typedef enum {
	VPD_FLIP_NONE = 0,
	VPD_FLIP_VERTICAL,
	VPD_FLIP_HORIZONTAL,
	VPD_FLIP_VERTICAL_AND_HORIZONTAL,
} vpd_flip_t;

typedef enum {
	VPD_ROTATE_NONE = 0,
	VPD_ROTATE_LEFT,
	VPD_ROTATE_RIGHT,
	VPD_ROTATE_180,
} vpd_rotate_t;

typedef enum {
	VPD_DI_OFF = 0,
	VPD_DI_TEMPORAL,
	VPD_DI_SPATIAL,
	VPD_DI_TEMPORAL_SPATIAL,
} vpd_di_mode_t;

typedef enum {
	VPD_DN_OFF = 0,
	VPD_DN_TEMPORAL,
	VPD_DN_SPATIAL,
	VPD_DN_TEMPORAL_SPATIAL,
} vpd_dn_mode_t;

typedef enum {
	VPD_SHARPNESS_OFF = 0,
	VPD_SHARPNESS_ON,
} vpd_sharpness_mode_t;

typedef enum {
	VPD_VPE_BACKGROUND = 0,
	VPD_VPE_PIP_LAYER = 1,
} vpd_vpe_feature_t;

/*
 * XM: one word more than the SDK between size and addr_pa2 (the AHB build
 * reads addr_pa2/addr_va2/size2 at 20/24/28; the older NBD build at
 * 16/20/24 like the SDK). This header follows the AHB build. The addresses
 * are longs: in AArch64 (vpd v2.136) 88 bytes, pa 8, va 16, size 24, pa2
 * 32, va2 40, size2 48 (offsets after the slash below).
 */
#define MAX_POOL_NAME_LEN	31
typedef struct {
	int ddr_id;			/* 0 */
	unsigned long addr_pa;		/* 4 / 8 */
	unsigned long addr_va;		/* 8 / 16 */
	int size;			/* 12 / 24 */
	unsigned int reserved;		/* 16 / 28, XM AHB build, not read */
	unsigned long addr_pa2;		/* 20 / 32 */
	unsigned long addr_va2;		/* 24 / 40 */
	int size2;			/* 28 / 48 */
	char pool_name[MAX_POOL_NAME_LEN + 1];
} usr_buffer_info_t;			/* 64 / 88 bytes */

/* XM: 64 bytes (SDK: 40); names of the reserved words are not known */
typedef struct {
	vpd_buf_type_t type;		/* 0 */
	dim_t dim;			/* 4 */
	unsigned int reserved0[2];	/* 12 */
	unsigned int poc_info;		/* 20 */
	unsigned int src_fmt;		/* 24 */
	unsigned long long timestamp;	/* 32 */
	unsigned int sub_yuv_ratio;	/* 40, decode: 0 means 2 */
	unsigned int pathid;		/* 44, not read */
	unsigned int dec_out_mode;	/* 48 */
	unsigned int max_ref_num;	/* 52 */
	unsigned int reserved1[2];	/* 56 */
} usr_video_frame_info_t;

/* ---- entity types and fds ---- */

typedef enum {
	USR_ENTITY_UNKNOWN		= 0x00,
	USR_ENTITY_TYPE_CAPTURE		= 0x10,
	USR_ENTITY_TYPE_DECODER		= 0x20,
	USR_ENTITY_TYPE_H26X_ENC	= 0x31,
	USR_ENTITY_TYPE_JPEG_ENC	= 0x33,
	USR_ENTITY_TYPE_VPE		= 0x40,
	USR_ENTITY_TYPE_OSG		= 0x41,
	USR_ENTITY_TYPE_DISPLAY0	= 0x60,
	USR_ENTITY_TYPE_DISPLAY1	= 0x61,
	USR_ENTITY_TYPE_DISPLAY2	= 0x62,
	USR_ENTITY_TYPE_DISPLAY3	= 0x63,
	USR_ENTITY_TYPE_AUDIO_IN	= 0x80,
	USR_ENTITY_TYPE_AUDIO_OUT	= 0x81,
	USR_ENTITY_TYPE_IVS		= 0x90,
} usr_entity_type_t;

typedef enum {
	VPUSR_ENC_TYPE_JPEG = 0,
	VPUSR_ENC_TYPE_H264,
	VPUSR_ENC_TYPE_H265,
} usr_enc_type_t;

typedef enum {
	VPUSR_SLICE_TYPE_AUTO = -1,
	VPUSR_SLICE_TYPE_P = 0,
	VPUSR_SLICE_TYPE_B = 1,
	VPUSR_SLICE_TYPE_I = 2,
	VPUSR_SLICE_TYPE_KP = 4,
	VPUSR_SLICE_TYPE_SKIP = 10,
} usr_slice_type_t;

/*
 * Returns the em fd (entity type in bits 31:24), 0 on error or while em.ko
 * is not loaded. AUDIO_IN and AUDIO_OUT are swapped on the way to em
 * (em numbers audio grab 0x81, render 0x80).
 */
unsigned int usr_alloc_fd(usr_entity_type_t type, unsigned int chip,
			  unsigned int engine, unsigned int channel);
int usr_free_fd(unsigned int fd);		/* always 0 */
int usr_stop_fd(unsigned int fd);		/* always 0; failures are logged */

/* ---- callbacks ---- */

typedef struct {
	int (*callback)(void *cb_info, void *user_data);
	int (*reserve_buf)(unsigned int addr_pa, int ddr_id, unsigned int fd);
	int (*free_buf)(unsigned int addr_pa, int ddr_id);
} usr_callback_func_t;

/*
 * Every usr_trigger_*() returns 0 when the job was queued (or, without a
 * callback, done), -1 for bad arguments or no memory, -2 when em refused
 * the job or is not loaded; the encoders return -3 when the synchronous
 * result lacks the bitstream length or slice type.
 * With p_cb_func, cb_info passed to p_cb_func->callback is one of the
 * *_cb_info structures below and user_data is the "private" argument.
 */

/* ---- capture ---- */

typedef struct {
	dim_t bg_dim;
	rect_t rect;
} usr_param_cap_src_t;

typedef struct {
	dim_t bg_dim;			/* 0 */
	rect_t rect;			/* 8 */
	vpd_buf_type_t type;		/* 24 */
	vpd_flip_t flip_mode;		/* 28 */
	unsigned int ext_manual_h;	/* 32 */
	unsigned int ext_manual_v;	/* 36 */
	unsigned int cap_method;	/* 40, XM: 0..2 go to cap_feature[6:5] */
} usr_param_cap_dst_t;

typedef struct {			/* not read by this build */
	int cap_ch;
	int cap_path;
	unsigned int frame_rate;
	unsigned int fps_ratio;
} usr_param_cap_t;

typedef struct {			/* 32 bytes */
	unsigned int fd;
	int status;
	unsigned long long timestamp;	/* low 32 bits of the job root time */
	unsigned int out_addr_pa;
	unsigned int out_w;
	unsigned int out_h;
	unsigned int out_fmt;
} usr_cap_cb_info;

int usr_trigger_capture(unsigned int fd, usr_buffer_info_t *p_out_frame_buffer,
			usr_param_cap_src_t *p_src_param,
			usr_param_cap_dst_t *p_dst_param,
			usr_param_cap_t *p_cap_param,
			usr_callback_func_t *p_cb_func, void *private);

/* ---- scaler (vpe) ---- */

typedef struct usr_param_vpe {		/* 156 bytes */
	int priority;			/* 0 */
	rect_t src_rect;		/* 4, clamped in place to the input dim */
	rect_t dst_rect;		/* 20 */
	rect_t pip_src_rect;		/* 36 */
	rect_t pip_rect;		/* 52 */
	rect_t hole_rect;		/* 68 */
	vpd_flip_t flip_mode;		/* 84 */
	vpd_rotate_t rotate_mode;	/* 88 */
	vpd_di_mode_t di_mode;		/* 92 */
	vpd_dn_mode_t dn_mode;		/* 96 */
	vpd_sharpness_mode_t shrp_mode;	/* 100 */
	int false_color;		/* 104 */
	vpd_vpe_feature_t feature;	/* 108 */
	usr_buffer_info_t *p_in_frame_buffer;	/* 112 */
	usr_buffer_info_t *p_out_frame_buffer;	/* 116 */
	usr_video_frame_info_t *p_in_frame_info;	/* 120 */
	usr_video_frame_info_t *p_out_frame_info;	/* 124 */
	usr_callback_func_t *p_cb_func;	/* 128 */
	void *private;			/* 132 */
	struct usr_param_vpe *next;	/* 136, usr_trigger_vpe(): job group */
	unsigned int uv_swap;		/* 140, 0: src_type 2, else 0 */
	unsigned int sub_ratio_thld;	/* 144, not read (see README) */
	unsigned int side_info_ofs;	/* 148, XM */
	unsigned int side_info_size;	/* 152, XM */
#if NVT_ABI_64
	unsigned int vpe_slice;		/* v2.136 (AArch64): em "vpe_slice", 0 none */
#endif
} usr_param_vpe_t;

typedef struct {			/* XM: ddr_id added */
	unsigned int fd;
	unsigned int ddr_id;
	int status;
	unsigned int out_addr_pa;
} usr_vpe_cb_info;

/* p_vpe_param->next chains further jobs into one em job group */
int usr_trigger_vpe(unsigned int fd, usr_param_vpe_t *p_vpe_param);
/* num jobs, p_fd[i] for p_vpe_param[i] (array, ->next ignored) */
int usr_push_list_vpe(unsigned int *p_fd, usr_param_vpe_t *p_vpe_param, unsigned int num);

/* ---- encoders ---- */

typedef struct {			/* 136 bytes, XM order */
	unsigned int fd;
	int status;
	unsigned int bs_addr_pa;
	unsigned int bs_info;		/* em property 0x701, meaning unknown */
	unsigned int bs_len;
	unsigned int bs_ddr_id;
	unsigned int slice_type;
	unsigned int qp;
	unsigned int evbr_state;
	unsigned int frame_type;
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
	unsigned int motion_ratio;
	unsigned long long timestamp;
} usr_enc_cb_info;

typedef struct {
	int out_bs_length;
	int slice_type;
} usr_rc_enc_out;

struct usr_fps_ratio {
	int numerator : 16;
	int denominator : 16;
};

typedef struct {			/* XM, 40 bytes */
	unsigned int image_quality;	/* 76 in the encode param */
	dim_t src_dim;			/* 80 */
	unsigned int rotate;		/* 88 */
	unsigned int bitrate;		/* 92 */
	unsigned int frame_rate_base;	/* 96 */
	unsigned int frame_rate_incr;	/* 100 */
	unsigned int qp_value;		/* 104 */
	unsigned int min_qp_value;	/* 108 */
	unsigned int max_qp_value;	/* 112 */
	unsigned int vbr_mode;		/* 116 */
} usr_jpeg_enc_param_t;

typedef struct {
	usr_video_frame_info_t in_frame_info;	/* 0 */
	usr_enc_type_t enc_type;		/* 64 */
	int src_framerate;			/* 68 */
	struct usr_fps_ratio fps_ratio;		/* 72 */
	usr_jpeg_enc_param_t jpeg;		/* 76 */
} usr_video_jpeg_encode_param_t;

int usr_trigger_video_jpeg_encode(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
				  usr_buffer_info_t *p_max_out_bs_buffer,
				  usr_buffer_info_t *p_ref_frame_buffer,
				  usr_video_jpeg_encode_param_t *p_jpeg_encode_param,
				  usr_rc_enc_out *out_bs_info,
				  usr_callback_func_t *p_cb_func, void *private);

typedef struct {
	usr_video_frame_info_t in_frame_info;	/* 0 */
	usr_enc_type_t enc_type;		/* 64, H264: codec 1, else 2 */
	usr_slice_type_t slice_type;		/* 68 */
	unsigned int force_keyframe;		/* 72, XM: em_signal('FKEY') */
	struct {				/* 76, NULL: not updated */
		VG_ENC_BUF_PARAM *p_enc_buf_param;
		VG_H26XENC_FEATURE *p_enc_feature;
		VG_H26XENC_VUI *p_vui;
		VG_H26XENC_DEBLOCK *p_deblock;
		VG_H26XENC_RATE_CONTROL *p_rate_control;
		VG_H26XENC_USR_QP *p_usr_qp;
		VG_H26XENC_SLICE_SPLIT *p_slice_split;
		VG_H26XENC_MASK_WIN *p_mask_win;	/* ignored */
		VG_H26XENC_MASK_INIT *p_mask_init;	/* ignored */
		VG_H26XENC_GDR *p_gdr;
		VG_H26XENC_ROI *p_roi;
		VG_H26XENC_ROW_RC *p_row_rc;
		VG_H26XENC_AQ *p_aq;
		VG_H26XENC_LPM *p_lpm;
		VG_H26XENC_RND *p_rnd;
		VG_H26XENC_OSG_WIN *p_osg_win;		/* ignored */
		VG_H26XENC_OSG_INIT *p_osg_init;	/* ignored */
		VG_H26XENC_MOTION_AQ *p_motion_aq;
		VG_H26XENC_TMNR *p_tmnr;		/* ignored */
	} params;
	unsigned int param_ver;			/* 152 */
} usr_video_adv_h26xenc_param_t;

int usr_trigger_video_adv_h26x_encode(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
				      usr_buffer_info_t *p_max_out_bs_buffer,
				      usr_buffer_info_t *p_ref_frame_buffer,
				      usr_video_adv_h26xenc_param_t *p_adv_h26xenc_param,
				      usr_rc_enc_out *out_bs_info,
				      usr_callback_func_t *p_cb_func, void *private);

/* ---- decoder ---- */

typedef struct {			/* 72 bytes, XM: buf_type2 added */
	unsigned int fd;
	int status;
	dim_t dim;
	dim_t dim2;			/* dim scaled by the sub-yuv ratio */
	dim_t bg_dim;
	dim_t bg_dim2;
	vpd_buf_type_t buf_type;
	vpd_buf_type_t buf_type2;
	unsigned int out_addr_pa;
	unsigned int out_addr_pa2;
	unsigned int poc_info;
	unsigned int ddr_id;
	unsigned long long timestamp;
} usr_dec_cb_info;

/*
 * Without p_cb_func, p_decode_out_frame_info->type and ->dim are updated
 * with the decoded format and size.
 */
int usr_trigger_video_decode(unsigned int fd, usr_buffer_info_t *p_in_bs_buffer,
			     usr_buffer_info_t *p_out_frame_buffer,
			     usr_buffer_info_t *p_ref_frame_buffer,
			     usr_buffer_info_t *p_vps_buffer,
			     usr_buffer_info_t *p_sps_buffer,
			     usr_buffer_info_t *p_pps_buffer,
			     usr_video_frame_info_t *p_decode_out_frame_info,
			     usr_callback_func_t *p_cb_func, void *private);

/* ---- OSD blend (osg) ---- */

typedef struct {
	unsigned int direction;		/* 0 none, 1 left, 2 right, 3 180 */
} usr_osg_param_t;

typedef struct {			/* XM: out_addr_pa added */
	unsigned int fd;
	unsigned int out_addr_pa;
	int status;
} usr_osg_cb_info;

int usr_trigger_osg(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
		    usr_video_frame_info_t *p_in_frame_info,
		    usr_osg_param_t *p_osg_param,
		    usr_callback_func_t *p_cb_func, void *private);

/* ---- display ---- */

typedef struct {
	int lcd_ch;			/* 0, not read */
	int src_fps;			/* 4 */
	int src_fmt;			/* 8, not read */
	int src_xy;			/* 12, not read (src_xy is sent as 0) */
	dim_t src_dim;			/* 16 */
	dim_t src_bg_dim;		/* 24 */
	dim_t disp1_dim;		/* 32, not read (src_dim is sent) */
	int disp1_xy;			/* 40 */
	int feature;			/* 44 */
} usr_lcd_param_t;

typedef struct {			/* XM: ddr_id added */
	unsigned int fd;
	unsigned int out_addr_pa;
	unsigned int ddr_id;
	int status;
} usr_lcd_cb_info;

int usr_trigger_lcd(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
		    usr_video_frame_info_t *p_in_frame_info,
		    usr_lcd_param_t *p_lcd_param,
		    usr_callback_func_t *p_cb_func, void *private);

/* ---- audio ---- */

#define USR_AU_GRAB_MAX_CH_COUNT	32

typedef struct {
	unsigned int channel_bmp;
	unsigned int sample_rate;
	unsigned int bit_width;
	unsigned int mode;		/* sent as au_tracks */
	unsigned int codec_type;
} usr_au_render_param_t;

typedef struct {
	unsigned int fd;
	int status;
} usr_au_render_cb_info;

int usr_trigger_au_render(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
			  usr_au_render_param_t *p_au_render_param,
			  usr_callback_func_t *p_cb_func, void *private);

typedef struct {
	unsigned int channel_bmp;
	unsigned int sample_rate;
	unsigned int bit_width;
	unsigned int mode;		/* sent as au_tracks */
	unsigned int codec_type;	/* not read */
	unsigned int frame_samples;
} usr_au_grab_param_t;

typedef struct {			/* 268 bytes */
	unsigned int fd;
	int status;
	unsigned int timestamp;
	struct {
		unsigned int offset;
		unsigned int size;
	} ch[USR_AU_GRAB_MAX_CH_COUNT];
} usr_au_grab_cb_info;

/* each channel of channel_bmp gets frame_samples * bit_width / 8 bytes */
int usr_trigger_au_grab(unsigned int fd, usr_buffer_info_t *p_out_frame_buffer,
			usr_au_grab_param_t *p_augrab_param,
			usr_callback_func_t *p_cb_func, void *private);

/* ---- intelligent video (ivs) ---- */

typedef struct {
	unsigned int fd;
	int status;
} usr_ivs_cb_info;

int usr_trigger_ivs(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
		    usr_video_frame_info_t *p_in_frame_info,
		    usr_callback_func_t *p_cb_func, void *private);

/* ---- helpers ---- */

/* 0 and *p_type = type when valid, else -1 and *p_type = 0 */
int usr_parse_buf_type(int type, vpd_buf_type_t *p_type);
/* the type itself when valid, else 0 */
int usr_get_buf_type(vpd_buf_type_t type);

/* an em property list: count entries of { id, value } */
struct usr_property {
	unsigned int id;
	unsigned int value;
};
struct usr_properties {
	unsigned int count;
	struct usr_property *items;
};

/*
 * Reads format (id 0x1nn), source x/y (0x2nn), w/h (0x3nn), background
 * dim (0x4nn) and frame rate (0x8nn) from a struct usr_properties; any
 * output pointer may be NULL. Stops at the first id below 0x100.
 */
void usr_get_info_from_property(void *p_properties, dim_t *p_src_bg_dim, rect_t *p_src_rect,
				vpd_buf_type_t *p_type, int *p_frame_rate);

#endif /* _KFLOW_COMMON_USR_H_ */
