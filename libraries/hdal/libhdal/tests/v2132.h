/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * The vpd v2.132 user structures (AArch32), declared field by field for the
 * fake kernel: what the NBD80N32RA-KL-V3 and Herospeed vendor libraries
 * send (their sizes are in the ioctl numbers; the offsets pinned here are
 * those of the vendor library's traced words). The library itself derives
 * them from the v2.133 layouts (src/na51103/abi.c): the fake converts with
 * these, so the two descriptions check each other.
 */
#ifndef HDAL_TESTS_V2132_H
#define HDAL_TESTS_V2132_H

#include <stddef.h>
#include <stdint.h>

#include "kapi.h"

#if !KAPI_LP64

#define V_SIZE(t, s)	_Static_assert(sizeof(t) == (s), "size of " #t)
#define V_OFFS(t, f, o)	_Static_assert(offsetof(t, f) == (o), "offset of " #t "." #f)
#define V_PACKED	__attribute__((packed, aligned(8)))

typedef struct {
	int ddr_id;
	uint32_t addr_pa, addr_va;
	int size;
	uint32_t addr_pa2, addr_va2;
	int size2;
	char pool_name[32];
} k132_buf_t;
V_SIZE(k132_buf_t, 60);

typedef struct {
	uint32_t fd;
	k132_buf_t in_bs, out, vps, sps, pps, ref;
	usr_frame_info_t info;
	uint32_t queue_handle, p_user_data;
} V_PACKED k132_decode_t;
V_SIZE(k132_decode_t, 440);
V_OFFS(k132_decode_t, info, 364);
V_OFFS(k132_decode_t, queue_handle, 428);

typedef struct {
	uint32_t fd;
	k132_buf_t in, out;
	usr_frame_info_t in_info, out_info;
	usr_rect_t src_rect, dst_rect;
	uint32_t transform_enable, flip_mode, rotate_mode;
	uint32_t quality_enable, di_mode, dn_mode, shrp_mode, false_color;
	uint32_t queue_handle, p_user_data, p_next, vpe_num, uv_swap, sub_ratio_thld;
	uint32_t side_info_ofs, side_info_size, tail;
} V_PACKED k132_vpe_t;
V_SIZE(k132_vpe_t, 352);
V_OFFS(k132_vpe_t, src_rect, 252);
V_OFFS(k132_vpe_t, queue_handle, 316);
V_OFFS(k132_vpe_t, side_info_size, 344);

typedef struct {
	uint32_t fd;
	k132_buf_t in;
	usr_frame_info_t info;
	uint32_t lcd_ch, src_fps, src_fmt, src_xy;
	uint32_t src_w, src_h, bg_w, bg_h, disp1_w, disp1_h, disp1_xy, feature;
	uint32_t is_cb_put_queue, queue_handle, p_user_data;
} V_PACKED k132_lcd_t;
V_SIZE(k132_lcd_t, 192);
V_OFFS(k132_lcd_t, lcd_ch, 128);
V_OFFS(k132_lcd_t, queue_handle, 180);

typedef struct {
	uint32_t fd;
	k132_buf_t in;
	usr_frame_info_t info;
	uint32_t direction, queue_handle, p_user_data;
} V_PACKED k132_osg_t;
V_SIZE(k132_osg_t, 144);
V_OFFS(k132_osg_t, direction, 128);

typedef struct {
	uint32_t bind_fd, entity_type, entity_fd;
	k132_buf_t buf;
	usr_frame_info_t info;
	uint32_t enc_info[26];
	uint32_t post_handling;
	int32_t timeout_ms;
} V_PACKED k132_vg_t;
V_SIZE(k132_vg_t, 248);
V_OFFS(k132_vg_t, info, 72);
V_OFFS(k132_vg_t, post_handling, 240);

typedef struct {
	uint32_t fd;
	k132_buf_t out;
	usr_frame_info_t info;
	uint32_t src_bg_w, src_bg_h, ch, path, frame_rate, scale_enable;
	usr_rect_t src_crop, dst_rect;
	uint32_t flip_mode, ext_manual_h, ext_manual_v, cap_method, dst_bg_w, dst_bg_h;
	uint32_t queue_handle, p_user_data;
} V_PACKED k132_cap_t;
V_SIZE(k132_cap_t, 216);
V_OFFS(k132_cap_t, src_crop, 0x98);
V_OFFS(k132_cap_t, dst_bg_w, 0xc8);

typedef struct {
	uint32_t fd;
	k132_buf_t in, out;
	usr_frame_info_t info;
	k132_buf_t ref;
	uint32_t enc_type, src_frame_rate, fps_ratio;
	unsigned char param[468];
	int32_t out_bs_length, out_slice_type;
	uint32_t queue_handle, p_user_data;
} V_PACKED k132_enc_t;
V_SIZE(k132_enc_t, 744);
V_OFFS(k132_enc_t, enc_type, 248);
V_OFFS(k132_enc_t, param, 260);
V_OFFS(k132_enc_t, queue_handle, 736);

/* the same trigger of Xiongmai's v2.132 vpd (NBD80N32RA-KL-V3): with force_keyframe, 752 bytes */
typedef struct {
	uint32_t fd;
	k132_buf_t in, out;
	usr_frame_info_t info;
	k132_buf_t ref;
	uint32_t enc_type, force_keyframe, src_frame_rate, fps_ratio;
	unsigned char param[468];
	int32_t out_bs_length, out_slice_type;
	uint32_t queue_handle, p_user_data;
} V_PACKED k132x_enc_t;
V_SIZE(k132x_enc_t, 752);
V_OFFS(k132x_enc_t, param, 264);
V_OFFS(k132x_enc_t, queue_handle, 740);

/* the audio triggers: 96 bytes (the buffer 4 bytes shorter, no padding) */
typedef struct {
	uint32_t fd;
	k132_buf_t in;
	usr_au_render_param_t param;
	uint32_t queue_handle, p_user_data;
	int32_t is_cb_put_queue;
} V_PACKED k132_au_render_t;
V_SIZE(k132_au_render_t, 96);
V_OFFS(k132_au_render_t, param, 64);
V_OFFS(k132_au_render_t, queue_handle, 84);

typedef struct {
	uint32_t fd;
	k132_buf_t out;
	usr_au_grab_param_t param;
	uint32_t queue_handle, p_user_data;
} V_PACKED k132_au_grab_t;
V_SIZE(k132_au_grab_t, 96);
V_OFFS(k132_au_grab_t, queue_handle, 88);

/* VPD_PUT_COPY_MULTI_DIN entry */
typedef struct {
	int lib_private[12];
	vpd_channel_fd_t channel_fd;
	uint32_t bs_len, bs_buf, time_align_by_user;
	int32_t timeout_ms;
	uint32_t va, pa, size, used_size, user_flag;
	int32_t fail_job_count;
	uint32_t reserved;
	int32_t time_ofs;
	uint32_t timestamp[2], ap_timestamp[2], priv;
	uint32_t res[10];
} k132_din_t;
V_SIZE(k132_din_t, 176);
V_OFFS(k132_din_t, used_size, 96);

/* a dataout bitstream description */
typedef struct {
	uint32_t extra_va, extra_len, bs_va, bs_len, new_bs, codec, bitstream_type, ref_frame, reserved8,
		 checksum;
	unsigned char tail[128];	/* from the time stamp on, as v2.133 */
} k132_dout_bs_t;
V_SIZE(k132_dout_bs_t, 168);

typedef struct {
	vpd_channel_fd_t channel_fd;
	k132_dout_bs_t bs;
	uint32_t bs_buf_len, bs_buf, extra_buf_len, extra_buf, reserved1;
	int32_t retval, priv;
	uint32_t reserved[4];
} V_PACKED k132_dout_t;
V_SIZE(k132_dout_t, 232);

typedef struct {
	int32_t user_private[56];
	k132_dout_t dout;
} k132_multi_dout_t;
V_SIZE(k132_multi_dout_t, 456);

typedef struct {
	vpd_channel_fd_t channel_fd;
	uint32_t reserved1[7];
	unsigned char bs[160];
	uint32_t ddr_id, bs_pa, bs_len;
	int32_t timeout_ms;
	k132_dout_t dout;
} V_PACKED k132_pull_t;
V_SIZE(k132_pull_t, 456);
V_OFFS(k132_pull_t, ddr_id, 208);
V_OFFS(k132_pull_t, dout, 224);

#define K132_IOC(cmd, size)	(((cmd) & ~(0x3fffUL << 16)) | (unsigned long)(size) << 16)
#define K132_TRIGGER_DECODE	K132_IOC(USR_PROC_TRIGGER_DECODE, 440)
#define K132_TRIGGER_VPE	K132_IOC(USR_PROC_TRIGGER_VPE, 352)
#define K132_PUSH_LIST_VPE	K132_IOC(USR_PROC_PUSH_LIST_VPE, 352)
#define K132_TRIGGER_CAPTURE	K132_IOC(USR_PROC_TRIGGER_CAPTURE, 216)
#define K132_TRIGGER_ADV_ENCODE	K132_IOC(USR_PROC_TRIGGER_ADV_ENCODE, 744)
#define K132X_TRIGGER_ADV_ENCODE K132_IOC(USR_PROC_TRIGGER_ADV_ENCODE, 752)
#define K132_GET_VG_BUFFER	K132_IOC(VPD_GET_VG_BUFFER, 248)
#define K132_RELEASE_VG_BUFFER	K132_IOC(VPD_RELEASE_VG_BUFFER, 248)
#define K132_PULL_OUT_BUFFER	K132_IOC(VPD_PULL_OUT_BUFFER, 248)
#define K132_TRIGGER_AU_RENDER	K132_IOC(USR_PROC_TRIGGER_AU_RENDER, 96)
#define K132_TRIGGER_AU_GRAB	K132_IOC(USR_PROC_TRIGGER_AU_GRAB, 96)
#define K132_RELEASE_OUT_BUFFER	K132_IOC(VPD_RELEASE_OUT_BUFFER, 248)

#endif
#endif
