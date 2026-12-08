// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd on NA51068: conversions between the NA51068 user ABI
 * (include/kflow_common/vpd68.h) and the NA51103 layouts the shared vpd
 * code works with. Fields that exist on one side only are zero on the way
 * in and dropped on the way out, unless noted. Also built on the host by
 * tests/vpd68_test.c.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/stddef.h>
#include <linux/errno.h>
#define VPD68_ASSERT(c, m) static_assert(c, m)
#else
#include <stddef.h>
#include <string.h>
#include <errno.h>
#define VPD68_ASSERT(c, m) _Static_assert(c, m)
#endif
#include <kflow_common/vpd68.h>
#include <nvt_abi.h>

#define SIZE(t, n) VPD68_ASSERT(sizeof(t) == (n), #t " is " #n " bytes")
/*
 * NA51068 is AArch32 only: what embeds NA51103 structures with longs is
 * checked in the module build; the LP64 host tests leave it out.
 */
#if NVT_ABI_64
#define VPD68_SIZE32(t, n)
#else
#define VPD68_SIZE32(t, n) SIZE(t, n)
#endif

/* the SDK's sizes, as encoded in the ioctl numbers the App uses */
SIZE(usr68_buffer_info_t, 60);
SIZE(usr68_video_frame_info_t, 40);
SIZE(usr68_proc_trigger_capture_t, 192);
SIZE(usr68_proc_trigger_vpe_t, 296);
SIZE(usr68_proc_trigger_decode_t, 416);
SIZE(usr68_jpeg_enc_param_t, 24);
SIZE(h26x68_param_set, 452);
SIZE(usr68_proc_trigger_adv_encode_t, 704);
SIZE(usr68_proc_trigger_osg_t, 120);
SIZE(usr68_proc_trigger_lcd_t, 160);
SIZE(usr68_proc_trigger_au_grab_t, 96);
SIZE(usr68_proc_trigger_au_render_t, 96);
SIZE(usr68_proc_vpe_cb_info_t, 24);
SIZE(usr68_proc_dec_cb_info_t, 80);
SIZE(usr68_proc_adv_enc_cb_info_t, 144);
SIZE(usr68_proc_lcd_cb_info_t, 24);
SIZE(usr68_proc_osg_cb_info_t, 24);
SIZE(vpd68_dec_entity_t, 44);
SIZE(vpd68_din_entity_t, 24);
SIZE(vpd68_mjpege_entity_t, 64);
VPD68_ASSERT(VPD68_H26X_ENC_SIZE == 716, "vpd68 h26x entity is 716 bytes");
SIZE(vpd68_pool_size_info_t, 32);
SIZE(vpd68_mem_init_t, 4096);
SIZE(vpd68_sys_spec_info_t, 120);
SIZE(vpd68_poll_ret_events_t, 16);
VPD68_SIZE32(vpd68_poll_obj_t, 44);
SIZE(vpd68_dout_bs_t, 160);
VPD68_SIZE32(vpd68_get_copy_dout_t, 232);
VPD68_SIZE32(vpd68_multi_dout_t, 448);
SIZE(vpd68_din_buf_t, 44);
VPD68_SIZE32(vpd68_put_copy_din_t, 120);
VPD68_SIZE32(vpd68_multi_din_t, 160);
SIZE(vpd68_vg_buffer_t, 224);
VPD68_SIZE32(vpd68_pull_t, 456);
SIZE(vpd68_flush_data_by_cpu_t, 20);
SIZE(vpd68_adjust_timestamp_t, 12);
SIZE(vpd68_set_usr_env_setting_t, 16);
SIZE(vpd68_cvbs_vision_t, 48);
SIZE(gs68_left_frames_t, 16);
#if !NVT_ABI_64
VPD68_ASSERT(sizeof(ms_usr_buffer_info_t) == 64, "ms_usr_buffer_info_t is 64 bytes");
#endif
/* the common tail after the audio entries: 116 bytes at the end of both blocks */
VPD68_ASSERT(VPD68_AU_RENDER_OFF + VPD68_AU_RENDER_NUM * VPD68_AU_ENTRY == VPD68_SYS_INFO_TAIL_OFF,
	     "NA51068 tail after au_render_info");
VPD68_ASSERT(VPD68_SYS_INFO_TAIL_OFF + VPD68_SYS_INFO_TAIL == VPD68_SYS_INFO_SIZE, "NA51068 tail at the end");
/* the capture and display parts of the platform information line up */
#if !NVT_ABI_64
VPD68_ASSERT(VPD68_SYS_INFO_SHARED == 6652, "vpd_sys_info_t shared part");
/* NA51068 runs AArch32 only; NA51103's set grows in LP64 (the host tests) */
VPD68_ASSERT(sizeof(h26x_param_set) - sizeof(VG_H26XENC_RATE_CONTROL) ==
	     H26X68_PARAM_SIZE - H26X68_RC_SIZE, "h26x_param_set differs in rate control only");
#endif

/* ---- common types ---- */

/*
 * The helpers take untyped pointers: they are handed members of packed
 * structures, which are copied through aligned locals.
 */
void usr68_to_buffer_info(const void *src, void *dst)
{
	usr68_buffer_info_t s;
	usr_buffer_info_t d;

	memcpy(&s, src, sizeof(s));
	memset(&d, 0, sizeof(d));
	d.ddr_id = s.ddr_id;
	d.addr_pa = s.addr_pa;
	d.addr_va = s.addr_va;
	d.size = s.size;
	d.addr_pa2 = s.addr_pa2;
	d.addr_va2 = s.addr_va2;
	d.size2 = s.size2;
	memcpy(d.pool_name, s.pool_name, sizeof(d.pool_name));
	memcpy(dst, &d, sizeof(d));
}

void usr68_from_buffer_info(const void *src, void *dst)
{
	usr_buffer_info_t s;
	usr68_buffer_info_t d;

	memcpy(&s, src, sizeof(s));
	d.ddr_id = s.ddr_id;
	d.addr_pa = s.addr_pa;
	d.addr_va = s.addr_va;
	d.size = s.size;
	d.addr_pa2 = s.addr_pa2;
	d.addr_va2 = s.addr_va2;
	d.size2 = s.size2;
	memcpy(d.pool_name, s.pool_name, sizeof(d.pool_name));
	memcpy(dst, &d, sizeof(d));
}

void usr68_to_frame_info(const void *src, void *dst)
{
	usr68_video_frame_info_t s;
	usr_video_frame_info_t d;

	memcpy(&s, src, sizeof(s));
	memset(&d, 0, sizeof(d));
	d.type = s.type;
	d.dim = s.dim;
	d.poc_info = s.poc_info;
	d.src_fmt = s.src_fmt;
	d.timestamp = s.timestamp;
	d.sub_yuv_ratio = s.sub_yuv_ratio;
	d.pathid = s.pathid;
	memcpy(dst, &d, sizeof(d));
}

void usr68_from_frame_info(const void *src, void *dst)
{
	usr_video_frame_info_t s;
	usr68_video_frame_info_t d;

	memcpy(&s, src, sizeof(s));
	d.type = s.type;
	d.dim = s.dim;
	d.poc_info = s.poc_info;
	d.src_fmt = s.src_fmt;
	d.timestamp = s.timestamp;
	d.sub_yuv_ratio = s.sub_yuv_ratio;
	d.pathid = s.pathid;
	memcpy(dst, &d, sizeof(d));
}

/* the SDK's 64-byte rate control block: the 80-byte one with a zero tail */
void h26x68_to_param(const void *src, void *dst)
{
	const size_t rc_end = H26X_RC_OFFSET + H26X68_RC_SIZE;
	const char *s = src;
	char *p = dst;

	memset(p, 0, sizeof(h26x_param_set));
	memcpy(p, s, rc_end);
	memcpy(p + H26X_RC_OFFSET + sizeof(VG_H26XENC_RATE_CONTROL), s + rc_end,
	       H26X68_PARAM_SIZE - rc_end);
}

static void h26x68_from_param(const void *src, void *dst)
{
	const size_t rc_end = H26X_RC_OFFSET + H26X68_RC_SIZE;
	const char *p = src;
	char *d = dst;

	memcpy(d, p, rc_end);
	memcpy(d + rc_end, p + H26X_RC_OFFSET + sizeof(VG_H26XENC_RATE_CONTROL),
	       H26X68_PARAM_SIZE - rc_end);
}

/* ---- user triggers ---- */

void usr68_to_capture(const usr68_proc_trigger_capture_t *s, usr_proc_trigger_capture_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->out_frame_buffer, &d->out_frame_buffer);
	usr68_to_frame_info(&s->out_frame_info, &d->out_frame_info);
	d->src_bg_dim = s->src_bg_dim;
	d->info.ch = s->info.ch;
	d->info.path = s->info.path;
	d->info.frame_rate = s->info.frame_rate;
	d->scale.enable = s->scale.enable;
	d->scale.src_crop = s->scale.src_crop;
	d->scale.dst_rect = s->scale.dst_rect;
	d->flip_mode = s->flip_mode;
	d->ext_manual_h = s->ext_manual_h;
	d->ext_manual_v = s->ext_manual_v;
	d->dst_bg_dim = s->dst_bg_dim;
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
}

/* p_next is left for the caller to re-point */
void usr68_to_vpe(const usr68_proc_trigger_vpe_t *s, usr_proc_trigger_vpe_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->in_frame_buffer, &d->in_frame_buffer);
	usr68_to_buffer_info(&s->out_frame_buffer, &d->out_frame_buffer);
	usr68_to_frame_info(&s->in_frame_info, &d->in_frame_info);
	usr68_to_frame_info(&s->out_frame_info, &d->out_frame_info);
	d->scale.src_rect = s->scale.src_rect;
	d->scale.dst_rect = s->scale.dst_rect;
	d->transform.enable = s->transform.enable;
	d->transform.flip_mode = s->transform.flip_mode;
	d->transform.rotate_mode = s->transform.rotate_mode;
	d->quality.enable = s->quality.enable;
	d->quality.di_mode = s->quality.di_mode;
	d->quality.dn_mode = s->quality.dn_mode;
	d->quality.shrp_mode = s->quality.shrp_mode;
	d->quality.false_color = s->quality.false_color;
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
	d->p_next = s->p_next;
	d->vpe_num = s->vpe_num;
	d->uv_swap = s->uv_swap;
	d->sub_ratio_thld = s->sub_ratio_thld;
}

void usr68_to_decode(const usr68_proc_trigger_decode_t *s, usr_proc_trigger_decode_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->in_bs_buffer, &d->in_bs_buffer);
	usr68_to_buffer_info(&s->out_frame_buffer, &d->out_frame_buffer);
	usr68_to_buffer_info(&s->vps_buffer, &d->vps_buffer);
	usr68_to_buffer_info(&s->sps_buffer, &d->sps_buffer);
	usr68_to_buffer_info(&s->pps_buffer, &d->pps_buffer);
	usr68_to_buffer_info(&s->ref_frame_buffer, &d->ref_frame_buffer);
	usr68_to_frame_info(&s->decoded_out_frame_info, &d->decoded_out_frame_info);
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
}

/* a synchronous decode reports the decoded type and size back */
void usr68_from_decode(const usr_proc_trigger_decode_t *s, usr68_proc_trigger_decode_t *d)
{
	usr68_from_frame_info(&s->decoded_out_frame_info, &d->decoded_out_frame_info);
}

void usr68_to_encode(const usr68_proc_trigger_adv_encode_t *s, usr_proc_trigger_adv_encode_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->in_frame_buffer, &d->in_frame_buffer);
	usr68_to_buffer_info(&s->max_out_bs_buffer, &d->max_out_bs_buffer);
	usr68_to_frame_info(&s->in_frame_info, &d->in_frame_info);
	usr68_to_buffer_info(&s->ref_frame_buffer, &d->ref_frame_buffer);
	d->enc_type = s->enc_type;
	/* the SDK has no force_keyframe here (VPD_REQUEST_KEYFRAME does it) */
	d->reserved67 = s->src_framerate;
	d->jpeg_fps_ratio = s->fps_ratio;
	if (s->enc_type == VPUSR_ENC_TYPE_JPEG) {
		const usr68_jpeg_enc_param_t *j = &s->jpeg;

		d->jpeg.param.image_quality = j->init_quality;
		d->jpeg.param.src_dim = j->src_dim;
		d->jpeg.param.rotate = j->rotate;
		d->jpeg.param.bitrate = j->bitrate;
		/* the frame rate is the source rate scaled by fps_ratio */
		d->jpeg.param.frame_rate_base = s->src_framerate;
		d->jpeg.param.frame_rate_incr = 1;
		d->jpeg.param.qp_value = j->init_quality;
		d->jpeg.param.vbr_mode = j->rc_mode == VPUSR_RC_MODE_VBR68 ||
					 j->rc_mode == VPUSR_RC_MODE_EVBR68;
	} else {
		h26x68_to_param(&s->h26x, &d->h26x);
	}
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
}

void usr68_from_encode(const usr_proc_trigger_adv_encode_t *s, usr68_proc_trigger_adv_encode_t *d)
{
	d->out_bs_length = s->out_bs_length;
	d->out_slice_type = s->out_slice_type;
	if (s->enc_type != VPUSR_ENC_TYPE_JPEG)
		h26x68_from_param(&s->h26x, &d->h26x);
}

void usr68_to_osg(const usr68_proc_trigger_osg_t *s, usr_proc_trigger_osg_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->in_frame_buffer, &d->in_frame_buffer);
	usr68_to_frame_info(&s->in_frame_info, &d->in_frame_info);
	d->direction = s->direction;
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
}

void usr68_to_lcd(const usr68_proc_trigger_lcd_t *s, usr_proc_trigger_lcd_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->in_frame_buffer, &d->in_frame_buffer);
	usr68_to_frame_info(&s->in_frame_info, &d->in_frame_info);
	d->lcd_param = s->lcd_param;
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
}

void usr68_to_au_grab(const usr68_proc_trigger_au_grab_t *s, usr_proc_trigger_au_grab_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->out_frame_buffer, &d->out_frame_buffer);
	d->au_grab_param = s->au_grab_param;
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
}

void usr68_to_au_render(const usr68_proc_trigger_au_render_t *s, usr_proc_trigger_au_render_t *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	usr68_to_buffer_info(&s->in_frame_buffer, &d->in_frame_buffer);
	d->au_render_param = s->au_render_param;
	d->queue_handle = s->queue_handle;
	d->p_user_data = s->p_user_data;
	d->is_cb_put_queue = s->is_cb_put_queue;
}

/* ---- results ---- */

void usr68_from_vpe_cb(const usr_proc_vpe_cb_info_t *s, usr68_proc_vpe_cb_info_t *d)
{
	d->queue_handle = s->queue_handle;
	d->wait_ms = s->wait_ms;
	d->fd = s->fd;
	d->addr_pa = s->addr_pa;
	d->status = s->status;
	d->p_user_data = s->p_user_data;
}

void usr68_from_dec_cb(const usr_proc_dec_cb_info_t *s, usr68_proc_dec_cb_info_t *d)
{
	d->queue_handle = s->queue_handle;
	d->wait_ms = s->wait_ms;
	d->fd = s->fd;
	d->status = s->status;
	d->dim = s->dim;
	d->dim2 = s->dim2;
	d->bg_dim = s->bg_dim;
	d->bg_dim2 = s->bg_dim2;
	d->buf_type = s->buf_type;
	d->addr_pa = s->addr_pa;
	d->addr_pa2 = s->addr_pa2;
	d->poc_info = s->poc_info;
	d->ddr_id = s->ddr_id;
	d->p_user_data = s->p_user_data;
	d->timestamp = s->timestamp;
}

void usr68_from_enc_cb(const usr_proc_adv_enc_cb_info_t *s, usr68_proc_adv_enc_cb_info_t *d)
{
	d->queue_handle = s->queue_handle;
	d->wait_ms = s->wait_ms;
	d->fd = s->fd;
	d->status = s->status;
	d->addr_pa = s->addr_pa;
	d->ddr_id = s->ddr_id;
	d->bs_len = s->bs_len;
	d->p_user_data = s->p_user_data;
	d->qp = s->qp;
	d->evbr_state = s->evbr_state;
	d->frame_type = s->frame_type;
	d->slice_type = s->slice_type;
	memcpy(d->stats, s->stats, sizeof(d->stats));
	d->motion_ratio = s->motion_ratio;
	d->timestamp = s->timestamp;
}

void usr68_from_lcd_cb(const usr_proc_lcd_cb_info_t *s, usr68_proc_lcd_cb_info_t *d)
{
	d->queue_handle = s->queue_handle;
	d->wait_ms = s->wait_ms;
	d->fd = s->fd;
	d->status = s->status;
	d->addr_pa = s->addr_pa;
	d->p_user_data = s->p_user_data;
}

void usr68_from_osg_cb(const usr_proc_osg_cb_info_t *s, usr68_proc_osg_cb_info_t *d)
{
	d->queue_handle = s->queue_handle;
	d->wait_ms = s->wait_ms;
	d->fd = s->fd;
	d->status = s->status;
	d->p_user_data = s->p_user_data;
}

/* ---- graph entity data ---- */

/*
 * The NA51068 header (the SDK's vpd_update_entity_t): the graph id, then
 * the channel (line index, graph id, ...); NA51103's has the channel first
 * and the graph id after it. The same 24 bytes, the first word moved last.
 */
VPD68_ASSERT(sizeof(vpd68_clr_win_t) == 80, "vpd68_clr_win_t");

void vpd68_to_clr_win(const vpd68_clr_win_t *s, vpd_clr_win_t *d)
{
	memset(d, 0, sizeof(*d));
	d->channel_fd = s->channel_fd;
	d->in_width = s->in_width;
	d->in_height = s->in_height;
	d->in_fmt = s->in_fmt;
	d->in_buf = s->in_buf;
	d->lcd_vch = s->lcd_vch;
	d->out_x = s->out_x;
	d->out_y = s->out_y;
	d->out_width = s->out_width;
	d->out_height = s->out_height;
	d->mode = s->mode;
}

VPD68_ASSERT(offsetof(vpd_update_entity_t, id) ==
	     offsetof(vpd_update_entity_t, channel_fd) + sizeof(vpd_channel_fd_t), "update: id after the channel");

void vpd68_to_update_head(void *u)
{
	unsigned char *b = (unsigned char *)u + offsetof(vpd_update_entity_t, channel_fd);
	unsigned int id;

	memcpy(&id, b, sizeof(id));
	memmove(b, b + sizeof(id), sizeof(vpd_channel_fd_t));
	memcpy(b + sizeof(vpd_channel_fd_t), &id, sizeof(id));
}

int vpd68_entity_data_size(unsigned int type)
{
	switch (type) {
	case VPD_DEC_ENTITY_TYPE:	return sizeof(vpd68_dec_entity_t);
	case VPD_DIN_ENTITY_TYPE:	return sizeof(vpd68_din_entity_t);
	case VPD_MJPEGE_ENTITY_TYPE:	return sizeof(vpd68_mjpege_entity_t);
	case VPD_H26X_ENC_ENTITY_TYPE:	return VPD68_H26X_ENC_SIZE;
	}
	return vpd_entity_data_size(type);
}

void vpd68_to_entity_data(unsigned int type, const void *src, void *dst)
{
	int size = vpd_entity_data_size(type);

	if (size <= 0)
		return;
	memset(dst, 0, size);
	switch (type) {
	case VPD_DEC_ENTITY_TYPE: {
		const vpd68_dec_entity_t *s = src;
		vpd_dec_entity_t *d = dst;

		d->pch = s->pch;
		d->attr_vch = s->attr_vch;
		d->dst_pos = s->dst_pos;
		d->dst_bg_dim = s->dst_bg_dim;
		d->dst_fmt = s->dst_fmt;
		d->yuv_width_threshold = s->yuv_width_threshold;
		d->sub_yuv_ratio = s->sub_yuv_ratio;
		d->max_ref_num = s->max_ref_num;
		d->codec_type = s->codec_type;
		break;
	}
	case VPD_DIN_ENTITY_TYPE: {
		const vpd68_din_entity_t *s = src;
		vpd_din_entity_t *d = dst;

		d->pch = s->pch;
		d->fmt = s->fmt;
		d->buf_dim = s->buf_dim;
		d->dim = s->buf_dim;	/* no separate source size on NA51068 */
		d->attr_vch = s->attr_vch;
		d->is_audio = s->is_audio;
		break;
	}
	case VPD_MJPEGE_ENTITY_TYPE: {
		const vpd68_mjpege_entity_t *s = src;
		vpd_mjpege_entity_t *d = dst;

		d->pch = s->pch;
		d->src_fmt = s->src_fmt;
		d->src_bg_dim = s->src_bg_dim;
		d->src_rect = s->src_rect;
		d->rc.vbr_mode = s->rc.mode == VPUSR_RC_MODE_VBR68 || s->rc.mode == VPUSR_RC_MODE_EVBR68;
		d->rc.quality = s->rc.quality;
		d->rc.bitrate = s->rc.bitrate;
		/* the output rate: source rate times fps_ratio (num[31:16]/den[15:0]) */
		d->rc.frame_rate_base = s->rc.src_frame_rate * ((s->rc.fps_ratio >> 16) ?: 1);
		d->rc.frame_rate_incr = (s->rc.fps_ratio & 0xffff) ?: 1;
		d->rotate_mode = s->rotate_mode;
		d->restart_interval = s->restart_interval;
		break;
	}
	case VPD_H26X_ENC_ENTITY_TYPE: {
		memcpy(dst, src, VPD68_H26X_ENC_HEAD);
		h26x68_to_param((const char *)src + VPD68_H26X_ENC_HEAD,
				(char *)dst + offsetof(vpd_h26x_enc_entity_t, hdal_params));
		break;
	}
	default:
		memcpy(dst, src, size);
	}
}

static unsigned int v68_rd32(const void *base, unsigned int offs)
{
	unsigned int v;

	memcpy(&v, (const char *)base + offs, sizeof(v));
	return v;
}

static void v68_wr32(void *base, unsigned int offs, unsigned int v)
{
	memcpy((char *)base + offs, &v, sizeof(v));
}

/*
 * Walks the entity chain: n entities at offs[], their extra bytes (beyond
 * header, vpd_entity_t and data) in extra[]. Returns the count or < 0.
 */
static int walk_entities(const void *g, unsigned int len, unsigned int *offs, unsigned int *extra)
{
	const vpd_graph_t *h = g;
	unsigned int o, n = 0;

	for (o = h->entity_offs; o; o = v68_rd32(g, o + 4)) {
		const vpd_entity_t *e;
		unsigned int next, end;
		int size;

		if (n >= VPD68_MAX_ENTITIES || o < sizeof(vpd_graph_t) || (o & 3) ||
		    o > len - VPD_ENTITY_HEAD_LEN - sizeof(vpd_entity_t))
			return -EINVAL;
		e = (const vpd_entity_t *)((const char *)g + o + VPD_ENTITY_HEAD_LEN);
		size = vpd68_entity_data_size(e->type);
		end = o + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + (size > 0 ? size : 0);
		if (size < 0 || end > len)
			return -EINVAL;
		next = v68_rd32(g, o + 4);
		if (next && next <= o)
			return -EINVAL;
		offs[n] = o;
		/* bytes up to the next entity (or none for the last) are kept */
		extra[n] = next && next > end ? next - end : 0;
		n++;
	}
	return n;
}

/*
 * The new layout: header, the entities in order with NA51103 data sizes,
 * then everything from the first line on (lines and whatever follows),
 * shifted by the growth.
 */
static int graph_plan(const void *in, unsigned int len, unsigned int *offs, unsigned int *extra,
		      unsigned int *n_out, unsigned int *ent_end_in, unsigned int *ent_end_out)
{
	const vpd_graph_t *h = in;
	unsigned int i, o_in = sizeof(vpd_graph_t), o_out = sizeof(vpd_graph_t);
	int n;

	if (len < sizeof(vpd_graph_t) || (unsigned int)h->len != len)
		return -EINVAL;
	n = walk_entities(in, len, offs, extra);
	if (n < 0)
		return n;
	for (i = 0; i < (unsigned int)n; i++) {
		const vpd_entity_t *e = (const void *)((const char *)in + offs[i] + VPD_ENTITY_HEAD_LEN);
		int s68 = vpd68_entity_data_size(e->type), s = vpd_entity_data_size(e->type);

		if (offs[i] < o_in)
			return -EINVAL;
		/* gaps before an entity are kept as they are */
		o_out += offs[i] - o_in;
		o_in = offs[i] + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + s68 + extra[i];
		o_out += VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + s + extra[i];
	}
	*n_out = n;
	*ent_end_in = o_in;
	*ent_end_out = o_out;
	return 0;
}

int vpd68_graph_out_len(const void *in, unsigned int len, unsigned int *work)
{
	unsigned int *offs = work, *extra = work + VPD68_MAX_ENTITIES, n, ei, eo;
	int r = graph_plan(in, len, offs, extra, &n, &ei, &eo);

	if (r < 0)
		return r;
	if (ei > len)
		return -EINVAL;
	return eo + (len - ei);
}

/* an NA51068 offset inside the description to the NA51103 one */
static unsigned int map_offs(unsigned int o, const unsigned int *in_offs, const unsigned int *out_offs,
			     unsigned int n, unsigned int ent_end_in, unsigned int ent_end_out)
{
	unsigned int i;

	if (!o)
		return 0;
	if (o >= ent_end_in)
		return o - ent_end_in + ent_end_out;
	for (i = 0; i < n; i++)
		if (o == in_offs[i])
			return out_offs[i];
	return o;	/* not an entity: left as it is (refused by the check) */
}

int vpd68_to_graph(const void *in, unsigned int len, void *out, unsigned int out_len,
		   unsigned int *work)
{
	unsigned int *offs = work, *extra = work + VPD68_MAX_ENTITIES;
	unsigned int *new_offs = work + 2 * VPD68_MAX_ENTITIES;
	unsigned int n, ei, eo, i, o_in, o_out;
	vpd_graph_t *h;
	int r = graph_plan(in, len, offs, extra, &n, &ei, &eo);

	if (r < 0)
		return r;
	if (ei > len || out_len < eo + (len - ei))
		return -EINVAL;
	memset(out, 0, out_len);
	memcpy(out, in, sizeof(vpd_graph_t));
	o_in = o_out = sizeof(vpd_graph_t);
	for (i = 0; i < n; i++) {
		const char *src = (const char *)in + offs[i];
		const vpd_entity_t *e = (const vpd_entity_t *)(src + VPD_ENTITY_HEAD_LEN);
		unsigned int s68 = vpd68_entity_data_size(e->type);
		unsigned int s = vpd_entity_data_size(e->type);
		char *dst;

		memcpy((char *)out + o_out, (const char *)in + o_in, offs[i] - o_in);
		o_out += offs[i] - o_in;
		new_offs[i] = o_out;
		dst = (char *)out + o_out;
		memcpy(dst, src, VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t));
		vpd68_to_entity_data(e->type, src + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t),
				     dst + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t));
		memcpy(dst + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + s,
		       src + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + s68, extra[i]);
		o_in = offs[i] + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + s68 + extra[i];
		o_out += VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + s + extra[i];
	}
	memcpy((char *)out + eo, (const char *)in + ei, len - ei);
	/* re-point the entity chain, the header and the line links */
	for (i = 0; i < n; i++)
		v68_wr32(out, new_offs[i] + 4, i + 1 < n ? new_offs[i + 1] : 0);
	h = out;
	h->len = eo + (len - ei);
	h->entity_offs = n ? new_offs[0] : 0;
	h->line_offs = map_offs(h->line_offs, offs, new_offs, n, ei, eo);
	/* i is the caller's: compared by subtraction, as i + n can wrap */
	for (i = h->line_offs; i && i <= (unsigned int)h->len &&
	     (unsigned int)h->len - i >= VPD_LINE_HEAD_LEN; ) {
		unsigned int k, nr = v68_rd32(out, i + 12), next = v68_rd32(out, i + 4);

		if (v68_rd32(out, i) != VPD_LINE_MAGIC_NUM || nr > VPD_MAX_LINE_ENTITY_NUM ||
		    nr * 8 > (unsigned int)h->len - i - VPD_LINE_HEAD_LEN)
			break;
		for (k = 0; k < nr * 2; k++) {
			unsigned int a = i + VPD_LINE_HEAD_LEN + k * 4;

			v68_wr32(out, a, map_offs(v68_rd32(out, a), offs, new_offs, n, ei, eo));
		}
		next = map_offs(next, offs, new_offs, n, ei, eo);
		v68_wr32(out, i + 4, next);
		if (next <= i)
			break;
		i = next;
	}
	return h->len;
}

/* ---- pools, spec ---- */

void vpd68_to_pool_info(const vpd68_pool_size_info_t *s, vpd_pool_size_info_t *d)
{
	unsigned int i;

	memset(d, 0, sizeof(*d));
	d->ddr_id = s->ddr_id;
	d->type = s->type;
	d->size = s->size;
	d->start_addr = s->start_addr;
	d->blk_size = s->blk_size;
	d->blk_cnt = s->blk_cnt;
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		d->shared_pool[i] = i < VPD68_SHARED_POOL_NUM ? s->shared_pool[i] : VPD_END_POOL;
	d->add_to_ms = s->add_to_ms;
}

void vpd68_from_pool_info(const vpd_pool_size_info_t *s, vpd68_pool_size_info_t *d)
{
	unsigned int i;

	d->ddr_id = s->ddr_id;
	d->type = s->type;
	d->size = s->size;
	d->start_addr = s->start_addr;
	d->blk_size = s->blk_size;
	d->blk_cnt = s->blk_cnt;
	for (i = 0; i < VPD68_SHARED_POOL_NUM; i++)
		d->shared_pool[i] = s->shared_pool[i];
	d->add_to_ms = s->add_to_ms;
}

/* the SDK's 44-byte entries: four shared pools */
void vpd68_sdk_to_pool_info(const vpd68_sdk_pool_size_info_t *s, vpd_pool_size_info_t *d)
{
	unsigned int i;

	memset(d, 0, sizeof(*d));
	d->ddr_id = s->ddr_id;
	d->type = s->type;
	d->size = s->size;
	d->start_addr = s->start_addr;
	d->blk_size = s->blk_size;
	d->blk_cnt = s->blk_cnt;
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		d->shared_pool[i] = i < VPD68_SDK_SHARED_POOL_NUM ? s->shared_pool[i] : VPD_END_POOL;
	d->add_to_ms = s->add_to_ms;
}

void vpd68_sdk_from_pool_info(const vpd_pool_size_info_t *s, vpd68_sdk_pool_size_info_t *d)
{
	unsigned int i;

	d->ddr_id = s->ddr_id;
	d->type = s->type;
	d->size = s->size;
	d->start_addr = s->start_addr;
	d->blk_size = s->blk_size;
	d->blk_cnt = s->blk_cnt;
	for (i = 0; i < VPD68_SDK_SHARED_POOL_NUM; i++)
		d->shared_pool[i] = s->shared_pool[i];
	d->add_to_ms = s->add_to_ms;
}

void vpd68_from_spec_info(const vpd_sys_spec_info_t *s, vpd68_sys_spec_info_t *d)
{
	memcpy(d->h264_qp_ratio_table, s->h264_qp_ratio_table, sizeof(d->h264_qp_ratio_table));
	memcpy(d->h265_qp_ratio_table, s->h265_qp_ratio_table, sizeof(d->h265_qp_ratio_table));
	memcpy(d->jpg_qp_ratio_table, s->jpg_qp_ratio_table, sizeof(d->jpg_qp_ratio_table));
}

/* ---- datain / dataout ---- */

void vpd68_to_poll_obj(const vpd68_poll_obj_t *s, vpd_poll_obj_t *d)
{
	memset(d, 0, sizeof(*d));
	d->channel_fd = s->channel_fd;
	d->fd = s->fd;
	d->event = s->event;
}

void vpd68_from_poll_obj(const vpd_poll_obj_t *s, vpd68_poll_obj_t *d)
{
	d->channel_fd = s->channel_fd;
	d->revent.event = s->revent.event;
	d->revent.bs_len = s->revent.bs_len;
	d->revent.extra_len = s->revent.extra_len;
	d->revent.keyframe = s->revent.keyframe;
}

void vpd68_from_dout_bs(const vpd_dout_bs_t *s, vpd68_dout_bs_t *d)
{
	memset(d, 0, sizeof(*d));
	d->extra_va = s->extra_va;
	d->extra_len = s->extra_len;
	d->bs_va = s->bs_va;
	d->bs_len = s->bs_len;
	d->new_bs = s->new_bs;
	d->bitstream_type = s->bitstream_type;
	d->frame_type = s->bitstream_type;
	d->ref_frame = s->ref_frame;
	d->checksum = s->checksum;
	d->timestamp = s->timestamp;
	memcpy(d->slice_offset, s->slice_offset, sizeof(d->slice_offset));
	d->sps_offset = s->sps_offset;
	d->pps_offset = s->pps_offset;
	d->vps_offset = s->vps_offset;
	d->bs_offset = s->bs_offset;
	d->svc_layer_type = s->svc_layer_type;
	memcpy(d->mb_cu, &s->intra_16_mb_num, sizeof(d->mb_cu));
	d->psnr_y_mse = s->psnr_y_mse;
	d->psnr_u_mse = s->psnr_u_mse;
	d->psnr_v_mse = s->psnr_v_mse;
	d->qp_value = s->qp_value;
	d->evbr_state = s->evbr_state;
	d->motion_ratio = s->motion_ratio;
}

void vpd68_to_get_copy_dout(const vpd68_get_copy_dout_t *s, vpd_get_copy_dout_t *d)
{
	memset(d, 0, sizeof(*d));
	d->channel_fd = s->channel_fd;
	d->bs_buf_len = s->bs_buf_len;
	d->bs_buf = s->bs_buf;
	d->extra_buf_len = s->extra_buf_len;
	d->extra_buf = s->extra_buf;
	d->priv = s->priv[1];
}

void vpd68_from_get_copy_dout(const vpd_get_copy_dout_t *s, vpd68_get_copy_dout_t *d)
{
	vpd68_from_dout_bs(&s->bs, &d->dout_buf.bs);
	d->dout_buf.priv = s->bs.priv;
	d->channel_fd = s->channel_fd;
	d->bs_buf_len = s->bs_buf_len;
	d->extra_buf_len = s->extra_buf_len;
	d->priv[0] = s->retval;
	d->priv[1] = s->priv;
}

void vpd68_to_put_copy_din(const vpd68_put_copy_din_t *s, vpd_put_copy_din_t *d)
{
	memset(d, 0, sizeof(*d));
	d->channel_fd = s->channel_fd;
	d->bs_len = s->bs_len;
	d->bs_buf = s->bs_buf;
	d->time_align_by_user = s->time_align_by_user;
	d->timeout_ms = s->timeout_ms;
	d->din_buf.va = s->din_buf.bs.va;
	d->din_buf.pa = s->din_buf.bs.pa;
	d->din_buf.size = s->din_buf.bs.size;
	d->din_buf.total = s->din_buf.bs.size;
	d->din_buf.used_size = s->din_buf.bs.used_size;
	/* the SDK passes the user's flag and time stamp beside the buffer */
	d->din_buf.user_flag = s->user_flag ? s->user_flag : s->din_buf.bs.user_flag;
	d->din_buf.timestamp = s->din_buf.bs.timestamp;
	d->din_buf.ap_timestamp = s->ap_timestamp ? s->ap_timestamp : s->din_buf.bs.ap_timestamp;
	d->din_buf.priv = s->din_buf.priv;
}

void vpd68_from_put_copy_din(const vpd_put_copy_din_t *s, vpd68_put_copy_din_t *d)
{
	d->channel_fd = s->channel_fd;
	d->din_buf.bs.va = s->din_buf.va;
	d->din_buf.bs.pa = s->din_buf.pa;
	d->din_buf.bs.size = s->din_buf.size;
	d->din_buf.bs.used_size = s->din_buf.used_size;
	d->din_buf.bs.user_flag = s->din_buf.user_flag;
	d->din_buf.bs.fail_job_count = s->din_buf.fail_job_count;
	d->din_buf.bs.timestamp = s->din_buf.timestamp;
	d->din_buf.bs.ap_timestamp = s->din_buf.ap_timestamp;
	d->din_buf.priv = s->din_buf.priv;
}

/* ---- pulled buffers ---- */

void vpd68_to_vg_buffer(const vpd68_vg_buffer_t *s, vpd_vg_buffer_t *d)
{
	usr_buffer_info_t b;
	usr_video_frame_info_t f;

	memset(d, 0, sizeof(*d));
	d->bind_fd = s->bind_fd;
	d->entity_type = s->entity_type;
	d->entity_fd = s->entity_fd;
	usr68_to_buffer_info(&s->buffer_info, &b);
	memcpy(&d->buffer_info, &b, sizeof(b));
	usr68_to_frame_info(&s->frame_info, &f);
	memcpy(&d->frame_info, &f, sizeof(f));
	memcpy(&d->enc_info, &s->enc_info, sizeof(d->enc_info));
	d->post_handling = s->post_handling;
	d->timeout_ms = s->timeout_ms;
}

void vpd68_from_vg_buffer(const vpd_vg_buffer_t *s, vpd68_vg_buffer_t *d)
{
	usr_buffer_info_t b;
	usr_video_frame_info_t f;
	usr68_buffer_info_t b68;
	usr68_video_frame_info_t f68;

	d->bind_fd = s->bind_fd;
	d->entity_type = s->entity_type;
	d->entity_fd = s->entity_fd;
	memcpy(&b, &s->buffer_info, sizeof(b));
	memcpy(&b68, &d->buffer_info, sizeof(b68));
	usr68_from_buffer_info(&b, &b68);
	memcpy(&d->buffer_info, &b68, sizeof(b68));
	memcpy(&f, &s->frame_info, sizeof(f));
	memcpy(&f68, &d->frame_info, sizeof(f68));
	usr68_from_frame_info(&f, &f68);
	memcpy(&d->frame_info, &f68, sizeof(f68));
	memcpy(&d->enc_info, &s->enc_info, sizeof(d->enc_info));
	d->post_handling = s->post_handling;
	d->timeout_ms = s->timeout_ms;
}

void vpd68_to_pull(const vpd68_pull_t *s, vpd_pull_t *d)
{
	vpd_channel_fd_t c;
	vpd68_get_copy_dout_t g;
	vpd_get_copy_dout_t g103;

	memset(d, 0, sizeof(*d));
	memcpy(&c, &s->channel_fd, sizeof(c));
	memcpy(&d->channel_fd, &c, sizeof(c));
	d->timeout_ms = (int)s->timeout_ms;
	memcpy(&g, &s->dout, sizeof(g));
	vpd68_to_get_copy_dout(&g, &g103);
	memcpy(&d->dout, &g103, sizeof(g103));
}

void vpd68_from_pull(const vpd_pull_t *s, vpd68_pull_t *d)
{
	vpd_dout_bs_t bs;
	vpd68_dout_bs_t bs68;
	vpd_get_copy_dout_t g103;
	vpd68_get_copy_dout_t g;
	unsigned int n = sizeof(s->bs) < sizeof(bs) ? sizeof(s->bs) : sizeof(bs);

	/* NA51103 hands back the bitstream description up to motion_ratio */
	memset(&bs, 0, sizeof(bs));
	memcpy(&bs, s->bs, n);
	vpd68_from_dout_bs(&bs, &bs68);
	memcpy(&d->bs, &bs68, sizeof(bs68));
	d->ddr_id = s->ddr_id;
	d->buf_pa = s->bs_pa;
#if NVT_ABI_64
	d->buf_size = s->bs_len;	/* (host tests only: NA51068 is AArch32) */
#else
	d->buf_size = s->bs_len + s->bs2_len;
#endif
	memcpy(&g103, &s->dout, sizeof(g103));
	memcpy(&g, &d->dout, sizeof(g));
	vpd68_from_get_copy_dout(&g103, &g);
	memcpy(&d->dout, &g, sizeof(g));
}

/* ---- the platform info's audio part, from /proc/audio/au_info ---- */

static void au68_put32(unsigned char *p, unsigned int v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

/*
 * As the vendor's slvsys_init(): every entry cleared and marked unused
 * (ch -1), then slvsys_parsing_AuGrabInfoParam() /
 * slvsys_parsing_AuRenderInfoParam() over the table's rows ("In/Out vch#
 * chip# ssp# Group SampleRate SampleSize Channels EncType Description",
 * after the dashed line): a record row (In/Out 0) fills au_grab_info[vch],
 * a playback row (1) au_render_info[vch]: ch and chipid, 2048 frame
 * samples, the rate, size, channel and encoder bitmaps, the SSP, the group
 * (counting changes of SSP down the table), for a record row its index
 * within its SSP's run, and the description. The text is modified.
 */
void vpd68_au_info_build(unsigned char *si, char *text)
{
	unsigned char *e;
	char *line = text, *next, *d;
	int i, dashed = 0, g_ssp = -1, g_grp = -1, g_run = 0, r_ssp = -1, r_grp = -1;

	for (i = 0; i < VPD68_AU_GRAB_NUM; i++) {
		e = si + VPD68_AU_GRAB_OFF + VPD68_AU_ENTRY * i;
		memset(e, 0, VPD68_AU_ENTRY);
		au68_put32(e, 0x3ff);
	}
	for (i = 0; i < VPD68_AU_RENDER_NUM; i++) {
		e = si + VPD68_AU_RENDER_OFF + VPD68_AU_ENTRY * i;
		memset(e, 0, VPD68_AU_ENTRY);
		au68_put32(e, 0x3ff);
	}
	for (; line; line = next) {
		int io, vch, chip, ssp, grp, rate, size, chans, enc, n;
		char desc[64];

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (*line == '|') {
			dashed = 0;
			continue;
		}
		if (*line == '-') {
			dashed = 1;
			continue;
		}
		/* the rows follow the dashed line (the vendor also reads an older
		 * eight-column table before one; open_kflow_audio prints the new) */
		if (!dashed)
			continue;
		n = sscanf(line, " %d %d %d %d %d 0x%x 0x%x 0x%x 0x%x %63s", &io, &vch, &chip,
			   &ssp, &grp, &rate, &size, &chans, &enc, desc);
		if (n != 10 || vch < 0)
			continue;
		if (io == 0 && vch < VPD68_AU_GRAB_NUM) {
			e = si + VPD68_AU_GRAB_OFF + VPD68_AU_ENTRY * vch;
			if (ssp != g_ssp) {
				g_grp++;
				g_run = 0;
			}
			au68_put32(e + 68, g_run++);		/* idx_for_ssp */
			au68_put32(e + 28, g_grp);		/* group */
			g_ssp = ssp;
		} else if (io == 1 && vch < VPD68_AU_RENDER_NUM) {
			e = si + VPD68_AU_RENDER_OFF + VPD68_AU_ENTRY * vch;
			if (ssp != r_ssp)
				r_grp++;
			au68_put32(e + 28, r_grp);
			r_ssp = ssp;
		} else {
			continue;
		}
		au68_put32(e, (vch & 0x3ff) | (chip & 3) << 10);
		au68_put32(e + 4, 2048);			/* frame samples */
		au68_put32(e + 8, rate & 0x7f);
		au68_put32(e + 12, size & 3);
		au68_put32(e + 16, chans & 3);
		au68_put32(e + 20, enc & 0x1f);
		au68_put32(e + 24, ssp);
		/* the rest of the line from the description on, 30 characters */
		d = strstr(line, desc);
		if (d) {
			strncpy((char *)e + 32, d, 30);
			e[62] = 0;
		}
	}
}
