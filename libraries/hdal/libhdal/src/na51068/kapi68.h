/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * The NA51068 (NT98321, NT98323) HDAL kernel interface where it differs
 * from NA51103's (src/na51103/kapi.h, the layouts the shared chip sources
 * fill in): what abi68.c turns them into and back.
 *
 * Written for this library from the documented ABI: the opennovatek
 * drivers/na51068 modules (include/ pins the sizes, vpd/README.md and the
 * module READMEs list the numbers) and the ioctl numbers the NT9832x SDK's
 * library and the boards' Apps (Sofia) issue. AArch32 only (the chips are
 * Cortex-A9): pointers and addresses are 32-bit words. Structures the
 * kernel declares packed and 8-byte aligned are declared the same way.
 */
#ifndef HDAL_NA51068_KAPI68_H
#define HDAL_NA51068_KAPI68_H

#include <stdint.h>
#include <sys/ioctl.h>

#define K68_PACKED	__attribute__((packed, aligned(8)))
#define K68_SIZE(t, s)	_Static_assert(sizeof(t) == (s), "size of " #t)
#define K68_OFFS(t, f, o) _Static_assert(__builtin_offsetof(t, f) == (o), "offset of " #t "." #f)

/* ---- the platform information (VPD_GET/UPDATE_PLATFORM_INFO) ---- */

#define K68_SYS_INFO_SIZE	12816
/* graph type, name, chip, capture and display parts: NA51103's layout */
#define K68_SYS_INFO_SHARED	6652
/* audio: 40 record entries, then 32 playback entries, 84 bytes each */
#define K68_AU_GRAB_OFF		6652
#define K68_AU_GRAB_NUM		40
#define K68_AU_RENDER_OFF	10012
#define K68_AU_RENDER_NUM	32
#define K68_AU_ENTRY		84
/* the last 116 bytes (decoder, encoder, spec, buffer formats .. chip count): NA51103's last 116 */
#define K68_SYS_INFO_TAIL_OFF	12700
#define K68_SYS_INFO_TAIL	116

/* the QP -> bitstream ratio tables: H.264 20, H.265 20, JPEG 20 entries of {qp, ratio} */
#define K68_SPEC_SIZE		120

/* ---- pools ---- */

typedef struct {			/* 32 bytes: one shared pool (the boards' vpd and App) */
	uint32_t ddr_id;
	uint32_t type;
	uint32_t size;
	uint32_t start_addr;
	uint32_t blk_size;
	uint32_t blk_cnt;
	uint32_t shared_pool;
	uint32_t add_to_ms;
} k68_pool_info_t;
K68_SIZE(k68_pool_info_t, 32);

#define K68_MAX_POOL_NUM	128

/* ---- /dev/nvtmem0 ---- */

typedef struct {			/* the HDAL memory: entry 0 is DDR 0's */
	uint32_t base[8];
	uint32_t size[8];
} k68_hdal_base_t;
K68_SIZE(k68_hdal_base_t, 64);

/* NVTMEM_ALLOC_TYPE's values on NA51068 (NA51103: flags) */
#define K68_NVTMEM_CACHED	1
#define K68_NVTMEM_UNCACHED	2
#define K68_NVTMEM_WC		3

/* ---- user triggers ---- */

typedef struct {			/* usr_buffer_info_t: 60 bytes */
	int32_t ddr_id;
	uint32_t addr_pa;
	uint32_t addr_va;
	int32_t size;
	uint32_t addr_pa2;
	uint32_t addr_va2;
	int32_t size2;
	char pool_name[32];
} k68_buf_t;
K68_SIZE(k68_buf_t, 60);

typedef struct {			/* usr_video_frame_info_t: 40 bytes */
	uint32_t type;
	uint32_t w, h;
	uint32_t poc_info;
	uint32_t src_fmt;
	uint64_t timestamp;
	uint32_t sub_yuv_ratio;
	uint32_t pathid;
} k68_frame_t;
K68_SIZE(k68_frame_t, 40);
K68_OFFS(k68_frame_t, timestamp, 24);

typedef struct {
	uint32_t fd;
	k68_buf_t in_bs, out, vps, sps, pps, ref;
	k68_frame_t info;
	uint32_t queue_handle;
	uint32_t p_user_data;
} K68_PACKED k68_trig_dec_t;
K68_SIZE(k68_trig_dec_t, 416);

typedef struct {
	uint32_t fd;
	k68_buf_t in, out;
	k68_frame_t in_info, out_info;
	uint32_t src_rect[4], dst_rect[4];
	uint32_t transform_enable, flip_mode, rotate_mode;
	uint32_t quality_enable, di_mode, dn_mode, shrp_mode, false_color;
	uint32_t queue_handle;
	uint32_t p_user_data;
	uint32_t p_next;		/* user pointer to the next job of a list */
	uint32_t vpe_num;
	uint32_t uv_swap;
	uint32_t sub_ratio_thld;
} K68_PACKED k68_trig_vpe_t;
K68_SIZE(k68_trig_vpe_t, 296);

typedef struct {
	uint32_t fd;
	k68_buf_t in;
	k68_frame_t info;
	uint32_t lcd[12];		/* lcd_ch .. feature: NA51103's words */
	uint32_t queue_handle;
	uint32_t p_user_data;
} K68_PACKED k68_trig_lcd_t;
K68_SIZE(k68_trig_lcd_t, 160);

typedef struct {
	uint32_t fd;
	k68_buf_t out;
	k68_frame_t info;
	uint32_t src_bg_w, src_bg_h;
	uint32_t ch, path, frame_rate;
	uint32_t scale_enable;
	uint32_t src_crop[4], dst_rect[4];
	uint32_t flip_mode;
	uint32_t ext_manual_h, ext_manual_v;
	uint32_t dst_bg_w, dst_bg_h;
	uint32_t queue_handle;
	uint32_t p_user_data;
} K68_PACKED k68_trig_cap_t;
K68_SIZE(k68_trig_cap_t, 192);

typedef struct {
	uint32_t fd;
	k68_buf_t in;
	k68_frame_t info;
	uint32_t direction;
	uint32_t queue_handle;
	uint32_t p_user_data;
} K68_PACKED k68_trig_osg_t;
K68_SIZE(k68_trig_osg_t, 120);

/* results (USR_PROC_RECV_DATA_*): queue_handle, wait_ms in */
typedef struct {
	uint32_t queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	uint32_t addr_pa;
	int32_t status;
	uint32_t p_user_data;
} K68_PACKED k68_recv_vpe_t;
K68_SIZE(k68_recv_vpe_t, 24);

typedef struct {
	uint32_t queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint32_t w, h, w2, h2, bg_w, bg_h, bg_w2, bg_h2;
	uint32_t buf_type;
	uint32_t addr_pa, addr_pa2;
	uint32_t poc_info;
	uint32_t ddr_id;
	uint32_t p_user_data;
	uint64_t timestamp;
} K68_PACKED k68_recv_dec_t;
K68_SIZE(k68_recv_dec_t, 80);

typedef struct {
	uint32_t queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint32_t p_user_data;
} K68_PACKED k68_recv_osg_t;
K68_SIZE(k68_recv_osg_t, 24);

/* VPD_GET/RELEASE_VG_BUFFER */
typedef struct {
	uint32_t bind_fd;
	uint32_t entity_type;
	uint32_t entity_fd;
	k68_buf_t buf;
	k68_frame_t info;
	uint32_t enc_info[26];
	uint32_t post_handling;
	int32_t timeout_ms;
} K68_PACKED k68_vg_buffer_t;
K68_SIZE(k68_vg_buffer_t, 224);

/* ---- bitstreams into datain entities (VPD_PUT_COPY_MULTI_DIN) ---- */

typedef struct {			/* 120 bytes */
	uint32_t channel_fd[5];
	uint32_t bs_len;
	uint32_t bs_buf;
	uint32_t time_align_by_user;
	int32_t timeout_ms;
	struct {
		uint32_t va, pa, size, used_size, user_flag;
		int32_t fail_job_count;
		uint32_t timestamp[2];
		uint32_t ap_timestamp[2];
		uint32_t priv;
	} din_buf;
	uint32_t ap_timestamp[2];
	uint32_t user_flag;
	uint32_t reserved[7];
} K68_PACKED k68_put_copy_din_t;
K68_SIZE(k68_put_copy_din_t, 120);

typedef struct {
	int32_t user_private[10];
	k68_put_copy_din_t din;
} k68_multi_din_t;
K68_SIZE(k68_multi_din_t, 160);

/* VPD_CLEAR_WINDOW: NA51103's number; the channel last (NA51103: first) */
typedef struct {
	int32_t in_width, in_height;
	uint32_t in_fmt;
	uint32_t in_buf;		/* user pointer to the picture */
	int32_t lcd_vch;
	int32_t out_x, out_y, out_w, out_h;
	uint32_t mode;
	uint32_t attr_vch;
	uint32_t channel_fd[5];
	int32_t reserved[3];
} K68_PACKED k68_clr_win_t;
K68_SIZE(k68_clr_win_t, 80);

/* ---- graph entity data whose size differs ---- */

#define K68_DEC_DATA_SIZE	44	/* NA51103 52: without dec_out_mode, dec_out_mode2 */
#define K68_DIN_DATA_SIZE	24	/* NA51103 40: pch, fmt, buf_dim, attr_vch, is_audio */
#define K68_VPE_DATA_SIZE	264	/* NA51103 268: without the last word */
#define K68_MJPEG_DATA_SIZE	64	/* NA51103 68: the SDK's rate control block */
/* the H.26x parameter set: its rate control 64 bytes (NA51103 80, its last 16 left out) */
#define K68_H26X_RC_OFF		92
#define K68_H26X_RC_SIZE	64
#define K68_H26X_SET_SIZE	452
#define K68_H26X_DATA_SIZE	(0x108 + K68_H26X_SET_SIZE)	/* 716 */

/* USR_PROC_TRIGGER_ADV_ENCODE */
typedef struct {
	uint32_t fd;
	k68_buf_t in, out;
	k68_frame_t info;
	k68_buf_t ref;
	uint32_t enc_type;
	uint32_t src_frame_rate;
	uint32_t fps_ratio;
	unsigned char param[K68_H26X_SET_SIZE];	/* h26x_param_set, or the JPEG's 24 bytes */
	int32_t out_bs_length;
	int32_t out_slice_type;
	uint32_t queue_handle;
	uint32_t p_user_data;
} K68_PACKED k68_trig_enc_t;
K68_SIZE(k68_trig_enc_t, 704);

typedef struct {
	uint32_t queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint32_t addr_pa;
	uint32_t ddr_id;
	uint32_t bs_len;
	uint32_t p_user_data;
	uint32_t qp, evbr_state, frame_type, slice_type;
	uint32_t stats[21];		/* sps_offset .. psnr: NA51103's words */
	uint32_t motion_ratio;
	uint64_t timestamp;
} K68_PACKED k68_recv_enc_t;
K68_SIZE(k68_recv_enc_t, 144);

/* VPD_POLL objects */
typedef struct {
	uint32_t fd;
	uint32_t event;
	uint32_t r_event, r_bs_len, r_extra_len, r_keyframe;
	uint32_t channel_fd[5];
} k68_poll_obj_t;
K68_SIZE(k68_poll_obj_t, 44);

/* a dataout bitstream's description (NA51103: 192 bytes) */
typedef struct {
	uint32_t extra_va, extra_len, bs_va, bs_len, new_bs;
	uint32_t codec;			/* NA51103's codec word */
	uint32_t slice_type;		/* NA51103's bitstream_type */
	uint32_t ref_frame, reserved, checksum;
	uint32_t timestamp[2];
	uint32_t rest[28];		/* slice offsets .. motion_ratio: NA51103's words */
} k68_dout_bs_t;
K68_SIZE(k68_dout_bs_t, 160);

/* VPD_GET_COPY_MULTI_DOUT's entry part and VPD_RELEASE_OUT_BUFFER's argument */
typedef struct {
	k68_dout_bs_t bs;
	uint32_t priv, reserved;
	uint32_t channel_fd[5];
	uint32_t bs_buf_len;
	uint32_t bs_buf;
	uint32_t extra_buf_len;
	uint32_t extra_buf;
	uint32_t reserved1;
	int32_t retval;			/* the SDK's priv[0] */
	int32_t priv2;
	uint32_t reserved2[4];
} k68_dout_t;
K68_SIZE(k68_dout_t, 232);

typedef struct {
	int32_t user_private[54];
	k68_dout_t dout;
} k68_multi_dout_t;
K68_SIZE(k68_multi_dout_t, 448);

/* VPD_PULL_OUT_BUFFER: the number a VG buffer's (224), 456 bytes passed */
typedef struct {
	uint32_t fd, event;
	uint32_t r_event, r_bs_len, r_extra_len, r_keyframe;
	uint32_t channel_fd[5];
	k68_dout_bs_t bs;
	uint32_t ddr_id, buf_pa, buf_size;
	int32_t timeout_ms;
	k68_dout_t dout;
} K68_PACKED k68_pull_t;
K68_SIZE(k68_pull_t, 456);

/* ---- audio: the user triggers (96 bytes) ---- */

typedef struct {
	uint32_t fd;
	k68_buf_t out;
	uint32_t param[6];		/* NA51103's usr_au_grab_param_t */
	uint32_t queue_handle;
	uint32_t p_user_data;
} K68_PACKED k68_trig_au_grab_t;
K68_SIZE(k68_trig_au_grab_t, 96);

typedef struct {
	uint32_t fd;
	k68_buf_t in;
	uint32_t param[5];		/* NA51103's usr_au_render_param_t */
	uint32_t queue_handle;
	uint32_t p_user_data;
	int32_t is_cb_put_queue;
} K68_PACKED k68_trig_au_render_t;
K68_SIZE(k68_trig_au_render_t, 96);

/*
 * /dev/nvt_audev (open_kflow_audio / the vendor's kflow_audio.ko): the
 * engine's set-up, 13 arrays of the four SSP slots and the length
 * (dsp_init_parm_t), its read-back, alignment, volume and live sound.
 */
#define K68_AU_SLOTS	4
typedef struct {
	int32_t ssp_num[K68_AU_SLOTS];
	int32_t in_enable[K68_AU_SLOTS];
	int32_t out_enable[K68_AU_SLOTS];
	int32_t ssp_chan[K68_AU_SLOTS];
	int32_t sample_size[K68_AU_SLOTS];
	int32_t sample_rate[K68_AU_SLOTS];
	int32_t ssp_clock[K68_AU_SLOTS];
	int32_t bit_clock[K68_AU_SLOTS];
	int32_t master[K68_AU_SLOTS];
	int32_t resample_ratio[K68_AU_SLOTS];
	int32_t live_sound_ch[K68_AU_SLOTS];
	int32_t playback_chmap[K68_AU_SLOTS];
	int32_t is_stereo[K68_AU_SLOTS];
	int32_t param_len;		/* 212 */
} k68_au_init_t;
K68_SIZE(k68_au_init_t, 212);

typedef struct {
	uint32_t in_align, out_align;
} k68_au_hw_t;
K68_SIZE(k68_au_hw_t, 8);

typedef struct {
	uint32_t volume[K68_AU_SLOTS];	/* per playback device, 0..100 */
} k68_au_volume_t;
K68_SIZE(k68_au_volume_t, 16);

#define K68_AU_SET_RUNMODE		_IOWR('f', 8, int)	/* 0 live sound, 1 playback */
#define K68_AU_SET_PLAYBACK_CH		_IOWR('f', 10, int)
#define K68_AU_SET_LVSND_OUT_CH		_IOWR('f', 11, int)
#define K68_AU_INIT_DSP			_IOWR('f', 13, k68_au_init_t)
#define K68_AU_UNINIT_DSP		_IOWR('f', 14, k68_au_init_t)
#define K68_AU_GET_HW_SPEC_INFO		_IOWR('f', 15, k68_au_hw_t)
#define K68_AU_GET_DRV_CONFIG		_IOWR('f', 16, k68_au_init_t)
#define K68_AU_SET_PLAYBACK_VOLUME	_IOWR('f', 17, k68_au_volume_t)

/* the platform information's audio entries (84 bytes): words */
#define K68_AU_E_ID		0	/* vch [9:0] (0x3ff unused), chip [11:10] */
#define K68_AU_E_RATES		2	/* bitmap: 8k, 16k, 22.05k, 32k, 44.1k, 48k */
#define K68_AU_E_SIZES		3	/* bitmap: 8, 16 bit */
#define K68_AU_E_CHANS		4	/* bitmap: mono, stereo */
#define K68_AU_E_SSP		6
#define K68_AU_E_GROUP		7

/*
 * /dev/gm2d (open_gm2d / the vendor's gm2d.ko): every ioctl _IOW('T', nr,
 * unsigned int), the argument the value (a pointer for the HW info);
 * the library lock 2 serialises lists, START_BLOCK runs the prepared one
 */
#define K68_GM2D_START_BLOCK		_IOW('T', 3, unsigned int)
#define K68_GM2D_GET_HW_INFO		_IOW('T', 15, unsigned int)
#define K68_SSCA_GET_HW_INFO		_IOW('T', 16, unsigned int)
#define K68_SSCA_SET_HW_CLK		_IOW('T', 17, unsigned int)
#define K68_GM2D_GET_LIB_LOCK		_IOW('T', 18, unsigned int)
#define K68_GM2D_REL_LIB_LOCK		_IOW('T', 19, unsigned int)
#define K68_SSCA_DIS_HW_CLK		_IOW('T', 20, unsigned int)
#define K68_SSCA_GET_CLK_GATING		_IOW('T', 21, unsigned int)
#define K68_GM2D_LOCK_FIRE		2

/* ---- ioctl numbers that differ (the NA51103 ones are kapi.h's) ---- */

#define K68_VPD_GET_PLATFORM_INFO	_IOR('V', 52, unsigned char[K68_SYS_INFO_SIZE])
#define K68_VPD_UPDATE_PLATFORM_INFO	_IOW('V', 53, unsigned char[K68_SYS_INFO_SIZE])
#define K68_VPD_GET_SYS_SPEC_INFO	_IOR('V', 61, unsigned char[K68_SPEC_SIZE])
#define K68_VPD_SET_MEM_INIT		_IOW('V', 74, k68_pool_info_t[K68_MAX_POOL_NUM])
#define K68_VPD_GET_POOL_INFO		_IOWR('V', 76, k68_pool_info_t)
#define K68_VPD_CLEAR_ALL_BLK		_IOWR('V', 78, int)
#define K68_VPD_GET_VG_BUFFER		_IOWR('V', 22, k68_vg_buffer_t)
#define K68_VPD_RELEASE_VG_BUFFER	_IOWR('V', 23, k68_vg_buffer_t)
#define K68_USR_PROC_TRIGGER_VPE	_IOWR('U', 10, k68_trig_vpe_t)
#define K68_USR_PROC_TRIGGER_DECODE	_IOWR('U', 11, k68_trig_dec_t)
#define K68_USR_PROC_PUSH_LIST_VPE	_IOWR('U', 12, k68_trig_vpe_t)
#define K68_USR_PROC_TRIGGER_CAPTURE	_IOWR('U', 14, k68_trig_cap_t)
#define K68_USR_PROC_TRIGGER_OSG	_IOWR('U', 15, k68_trig_osg_t)
#define K68_USR_PROC_TRIGGER_LCD	_IOWR('U', 16, k68_trig_lcd_t)
#define K68_USR_PROC_TRIGGER_AU_GRAB	_IOWR('U', 18, k68_trig_au_grab_t)
#define K68_USR_PROC_TRIGGER_AU_RENDER	_IOWR('U', 19, k68_trig_au_render_t)
#define K68_USR_PROC_RECV_DATA_OSG	_IOWR('U', 35, k68_recv_osg_t)
#define K68_USR_PROC_RECV_DATA_VPE	_IOWR('U', 31, k68_recv_vpe_t)
#define K68_USR_PROC_RECV_DATA_DEC	_IOWR('U', 32, k68_recv_dec_t)
#define K68_USR_PROC_TRIGGER_ADV_ENCODE	_IOWR('U', 17, k68_trig_enc_t)
#define K68_USR_PROC_RECV_DATA_ADV_ENC	_IOWR('U', 33, k68_recv_enc_t)
#define K68_VPD_PULL_OUT_BUFFER		_IOWR('V', 24, k68_vg_buffer_t)
#define K68_VPD_RELEASE_OUT_BUFFER	_IOWR('V', 25, k68_vg_buffer_t)
#define K68_USR_MS_ALLOC_BUFFER		_IOWR('M', 1, unsigned char[64])
#define K68_USR_MS_FREE_BUFFER		_IOWR('M', 2, unsigned char[64])
#define K68_NVTMEM_GET_DTS_HDAL_BASE	_IOR('M', 8, k68_hdal_base_t)
/* VCAP_IOC_HOST_INIT: 16 VIs (NA51103 32), 0xB0 bytes */
#define K68_VCAP_HOST_VI	16
#define K68_VCAP_IOC_HOST_INIT	_IOW('V', 2, unsigned char[0xb0])
#define K68_VDODEC_GET_HW_SPEC_INFO	_IOWR('d', 102, unsigned char[0x90])

/* the last NA51068 platform information read (abi68.c): its audio entries */
const unsigned char *k68_sys_info(void);

#endif
