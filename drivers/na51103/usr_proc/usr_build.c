// SPDX-License-Identifier: GPL-2.0
/*
 * open_usr_proc: building em jobs from vpd trigger parameters and reading
 * their results. No kernel services beyond <linux/string.h>; see
 * usr_build.h. Property names and packings are those em expects from the
 * vendor usr_proc.ko (Xiongmai NA51103 build).
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/stddef.h>
#include <linux/string.h>
#else
#include <stddef.h>
#endif
#include "usr_build.h"

unsigned int usr_alloc_type(unsigned int type)
{
	switch (type) {
	case USR_ENTITY_TYPE_CAPTURE:
	case USR_ENTITY_TYPE_DECODER:
	case USR_ENTITY_TYPE_H26X_ENC:
	case USR_ENTITY_TYPE_JPEG_ENC:
	case USR_ENTITY_TYPE_VPE:
	case USR_ENTITY_TYPE_OSG:
	case USR_ENTITY_TYPE_DISPLAY0:
	case USR_ENTITY_TYPE_DISPLAY1:
	case USR_ENTITY_TYPE_DISPLAY2:
	case USR_ENTITY_TYPE_DISPLAY3:
	case USR_ENTITY_TYPE_IVS:
		return type;
	/* em numbers audio grab 0x81 and render 0x80 */
	case USR_ENTITY_TYPE_AUDIO_IN:
		return USR_ENTITY_TYPE_AUDIO_OUT;
	case USR_ENTITY_TYPE_AUDIO_OUT:
		return USR_ENTITY_TYPE_AUDIO_IN;
	default:
		return 0;
	}
}

int usr_buf_type_valid(int type)
{
	switch (type) {
	case VPD_BUFTYPE_YUV420_SP:
	case VPD_BUFTYPE_YUV420_SCE:
	case VPD_BUFTYPE_YUV420_MB:
	case VPD_BUFTYPE_YUV420_16x2:
	case VPD_BUFTYPE_YUV420_SP8:
	case VPD_BUFTYPE_YUV420_EXT15:
	case VPD_BUFTYPE_YUV420_EXT16:
	case VPD_BUFTYPE_YUV422:
	case VPD_BUFTYPE_YUV422_SCE:
	case VPD_BUFTYPE_YUV422_MB:
	case VPD_BUFTYPE_ARGB1555:
	case VPD_BUFTYPE_ARGB8888:
	case VPD_BUFTYPE_RGB565:
	case VPD_BUFTYPE_RGB_CV:
	case VPD_BUFTYPE_DATA:
		return 1;
	default:
		return 0;
	}
}

static unsigned int buf_type(int type)
{
	return usr_buf_type_valid(type) ? (unsigned int)type : 0;
}

void usr_info_from_property(const struct usr_properties *props, dim_t *bg, rect_t *rect,
			    vpd_buf_type_t *type, int *frame_rate)
{
	unsigned int i;

	if (bg)
		memset(bg, 0, sizeof(*bg));
	if (rect)
		memset(rect, 0, sizeof(*rect));
	if (type)
		*type = VPD_BUFTYPE_UNKNOWN;
	if (frame_rate)
		*frame_rate = 0;

	for (i = 0; i < props->count; i++) {
		unsigned int id = props->items[i].id, v = props->items[i].value;

		if (id < 0x100)
			break;
		switch (id >> 8) {
		case 1:
			if (type)
				*type = buf_type((int)v);
			break;
		case 2:
			if (rect) {
				rect->x = v >> 16;
				rect->y = v & 0xffff;
			}
			break;
		case 3:
			if (rect) {
				rect->w = v >> 16;
				rect->h = v & 0xffff;
			}
			break;
		case 4:
			if (bg) {
				bg->w = v >> 16;
				bg->h = v & 0xffff;
			}
			break;
		case 8:
			if (frame_rate)
				*frame_rate = (int)v;
			break;
		}
	}
}

static unsigned int flip_value(unsigned int v)
{
	return v <= 3 ? v : 0;
}

unsigned int usr_flip_rotate(unsigned int flip, unsigned int rotate)
{
	return flip_value(flip) << 4 | flip_value(rotate);
}

void usr_props_init(struct usr_props *b, struct video_user_work_t *w)
{
	b->p = w->in_param;
	b->n = 0;
	b->overflow = 0;
}

void usr_props_add_ch(struct usr_props *b, const char *name, unsigned int pch, unsigned int value)
{
	struct video_user_param_t *e;

	if (b->n >= MAX_PROCESS_PROPERTIES) {
		b->overflow++;
		return;
	}
	e = &b->p[b->n++];
	memset(e, 0, sizeof(*e));
	strncpy(e->name, name, MAX_EM_USER_PARAM_NAME_LEN);
	e->pch = pch;
	e->value = value;
}

void usr_props_add(struct usr_props *b, const char *name, unsigned int value)
{
	usr_props_add_ch(b, name, 0, value);
}

void usr_props_end(struct usr_props *b)
{
	usr_props_add(b, "", 0);
}

int usr_prop_find_ch(const struct video_user_param_t *list, unsigned int id,
		     unsigned int pch, unsigned int *value)
{
	int i;

	for (i = 0; i < MAX_PROCESS_PROPERTIES && list[i].id; i++) {
		if (list[i].id == id && list[i].pch == pch) {
			*value = list[i].value;
			return 0;
		}
	}
	return -1;
}

int usr_prop_find(const struct video_user_param_t *list, unsigned int id, unsigned int *value)
{
	int i;

	for (i = 0; i < MAX_PROCESS_PROPERTIES && list[i].id; i++) {
		if (list[i].id == id) {
			*value = list[i].value;
			return 0;
		}
	}
	return -1;
}

unsigned int usr_clamp_src_rect(rect_t *r, unsigned int bg_w, unsigned int bg_h)
{
	unsigned int x = 0, y = 0, w = bg_w, h = bg_h, flags = 0;

	if (!bg_w || !bg_h)
		return USR_CLAMP_BAD_BG;
	if (r->w && r->h) {
		x = r->x;
		y = r->y;
		w = r->w;
		h = r->h;
	}
	if (w < USR_MIN_CROP) {
		w = USR_MIN_CROP;
		flags |= USR_CLAMP_MIN_W;
	}
	if (h < USR_MIN_CROP) {
		h = USR_MIN_CROP;
		flags |= USR_CLAMP_MIN_H;
	}
	if (x + w > bg_w) {
		x = 0;
		w = bg_w;
		flags |= USR_CLAMP_OVER_W;
	}
	if (y + h > bg_h) {
		y = 0;
		h = bg_h;
		flags |= USR_CLAMP_OVER_H;
	}
	r->x = x;
	r->y = y;
	r->w = w;
	r->h = h;
	return flags;
}

/* ---- job headers and buffers ---- */

static void work_head(struct video_user_work_t *w, unsigned int type, unsigned int fd)
{
	w->type = (int)type;
	w->fd = fd;
	w->chip = 0;
	w->engine = ~0u;
	w->minor = ~0u;
	w->need_stop = 0;
	w->next = NULL;
}

#define ALIGN32(v)	(((v) + 31) & ~31ul)

static void set_in(struct video_user_work_t *w, const usr_buffer_info_t *b, int align)
{
	w->in_ddr_id = (unsigned int)b->ddr_id;
	w->in_addr_pa = align ? ALIGN32(b->addr_pa) : b->addr_pa;
	w->in_addr_va = align ? ALIGN32(b->addr_va) : b->addr_va;
	w->in_size = (unsigned int)b->size;
}

static void set_out(struct video_user_work_t *w, const usr_buffer_info_t *b, int align)
{
	w->out_ddr_id = (unsigned int)b->ddr_id;
	w->out_addr_pa = align ? ALIGN32(b->addr_pa) : b->addr_pa;
	w->out_addr_va = align ? ALIGN32(b->addr_va) : b->addr_va;
	w->out_size = (unsigned int)b->size;
}

/* ---- builders ---- */

#define CAP_FEATURE_BASE	0x100
#define CAP_FEATURE_EXT		0x1a100100	/* manual extension: ctrl 1, region R|B, palette 1 */

void usr_build_capture(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *out,
		       const usr_param_cap_src_t *src, const usr_param_cap_dst_t *dst)
{
	struct usr_props b;
	unsigned int feature;

	usr_props_init(&b, w);
	usr_props_add(&b, "src_bg_dim", usr_pack(src->bg_dim.w, src->bg_dim.h));
	usr_props_add(&b, "src_xy", usr_pack(src->rect.x, src->rect.y));
	usr_props_add(&b, "src_dim", usr_pack(src->rect.w, src->rect.h));
	usr_props_add(&b, "dst_xy", usr_pack(dst->rect.x, dst->rect.y));
	usr_props_add(&b, "dst_dim", usr_pack(dst->rect.w, dst->rect.h));
	usr_props_add(&b, "dst_bg_dim", usr_pack(dst->bg_dim.w, dst->bg_dim.h));
	usr_props_add(&b, "dst_fmt", buf_type(dst->type));
	usr_props_add(&b, "buf_size", (unsigned int)out->size);
	feature = (dst->ext_manual_h || dst->ext_manual_v) ? CAP_FEATURE_EXT : CAP_FEATURE_BASE;
	if (dst->cap_method < 3)
		feature |= dst->cap_method << 5;
	usr_props_add(&b, "cap_feature", feature);
	if (dst->flip_mode)
		usr_props_add(&b, "flip_rotate", flip_value(dst->flip_mode) << 4);
	usr_props_add(&b, "cap_extend_h", dst->ext_manual_h);
	usr_props_add(&b, "cap_extend_v", dst->ext_manual_v);
	usr_props_end(&b);

	work_head(w, USR_ENTITY_TYPE_CAPTURE, fd);
	set_in(w, out, 1);
	set_out(w, out, 1);
}

unsigned int usr_build_vpe(struct video_user_work_t *w, unsigned int fd, usr_param_vpe_t *p)
{
	const usr_video_frame_info_t *ii = p->p_in_frame_info, *oi = p->p_out_frame_info;
	struct usr_props b;
	unsigned int didn, flags;

	usr_props_init(&b, w);
	usr_props_add(&b, "src_fmt", buf_type(ii->type));
	flags = usr_clamp_src_rect(&p->src_rect, ii->dim.w, ii->dim.h);
	usr_props_add(&b, "src_xy", usr_pack(p->src_rect.x, p->src_rect.y));
	usr_props_add(&b, "src_dim", usr_pack(p->src_rect.w, p->src_rect.h));
	usr_props_add(&b, "src_bg_dim", usr_pack(ii->dim.w, ii->dim.h));
	usr_props_add(&b, "src_type", p->uv_swap ? 0 : 2);
	usr_props_add(&b, "dst_xy", usr_pack(p->dst_rect.x, p->dst_rect.y));
	usr_props_add(&b, "dst_dim", usr_pack(p->dst_rect.w, p->dst_rect.h));
	usr_props_add(&b, "dst_bg_dim", usr_pack(oi->dim.w, oi->dim.h));
	if (p->pip_src_rect.w && p->pip_src_rect.h) {
		usr_props_add(&b, "src_xy2", usr_pack(p->pip_src_rect.x, p->pip_src_rect.y));
		usr_props_add(&b, "src_dim2", usr_pack(p->pip_src_rect.w, p->pip_src_rect.h));
		usr_props_add(&b, "dst_xy2", usr_pack(p->pip_rect.x, p->pip_rect.y));
		usr_props_add(&b, "dst_dim2", usr_pack(p->pip_rect.w, p->pip_rect.h));
		usr_props_add(&b, "hole_xy", usr_pack(p->hole_rect.x, p->hole_rect.y));
		usr_props_add(&b, "hole_dim", usr_pack(p->hole_rect.w, p->hole_rect.h));
	}
	usr_props_add(&b, "flip_rotate", usr_flip_rotate(p->flip_mode, p->rotate_mode));
	usr_props_add(&b, "dst_fmt", buf_type(oi->type));
	usr_props_add(&b, "vpe_feature", (unsigned int)p->feature | 0x2000000);
	didn = (unsigned int)p->dn_mode | (unsigned int)p->di_mode << 4 |
	       (unsigned int)p->shrp_mode << 8 | (unsigned int)p->false_color << 12;
	usr_props_add(&b, "didn_mode", didn);
	/* the vendor sends the didn word here too, not p->sub_ratio_thld */
	usr_props_add(&b, "sub_ratio_thld", didn);
	usr_props_add(&b, "side_info_ofs", p->side_info_ofs);
	usr_props_add(&b, "side_info_size", p->side_info_size);
#if NVT_ABI_64
	/* the aarch64 build (usr_proc v2.17) sends this one more */
	usr_props_add(&b, "vpe_slice", p->vpe_slice);
#endif
	usr_props_end(&b);

	work_head(w, USR_FD_TYPE(fd), fd);
	w->priority = p->priority;
	set_in(w, p->p_in_frame_buffer, 0);
	set_out(w, p->p_out_frame_buffer, 0);
	return flags;
}

void usr_build_jpeg_enc(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
			const usr_buffer_info_t *out, const usr_video_jpeg_encode_param_t *p)
{
	struct usr_props b;
	unsigned int fps = (unsigned int)(p->fps_ratio.numerator & 0xffff) |
			   (unsigned int)p->fps_ratio.denominator << 16;

	usr_props_init(&b, w);
	usr_props_add(&b, "src_fmt", buf_type(p->in_frame_info.type));
	usr_props_add(&b, "src_xy", 0);
	usr_props_add(&b, "src_dim", usr_pack(p->jpeg.src_dim.w, p->jpeg.src_dim.h));
	usr_props_add(&b, "src_bg_dim", usr_pack(p->in_frame_info.dim.w, p->in_frame_info.dim.h));
	usr_props_add(&b, "src_frame_rate", (unsigned int)p->src_framerate);
	usr_props_add(&b, "fps_ratio", fps);
	usr_props_add(&b, "jpeg_vbr_mode", p->jpeg.vbr_mode);
	usr_props_add(&b, "image_quality", p->jpeg.image_quality);
	usr_props_add(&b, "bitrate", p->jpeg.bitrate);
	usr_props_add(&b, "flip_rotate", usr_flip_rotate(0, p->jpeg.rotate));
	usr_props_add(&b, "qp_value", p->jpeg.qp_value);
	usr_props_add(&b, "min_qp_value", p->jpeg.min_qp_value);
	usr_props_add(&b, "max_qp_value", p->jpeg.max_qp_value);
	usr_props_add(&b, "frame_rate_base", p->jpeg.frame_rate_base);
	usr_props_add(&b, "frame_rate_incr", p->jpeg.frame_rate_incr);
	usr_props_end(&b);

	work_head(w, USR_ENTITY_TYPE_JPEG_ENC, fd);
	set_in(w, in, 0);
	set_out(w, out, 1);
	w->bypass_timestamp = p->in_frame_info.timestamp;
}

static int slice_type_known(int t)
{
	return t == VPUSR_SLICE_TYPE_P || t == VPUSR_SLICE_TYPE_B || t == VPUSR_SLICE_TYPE_I ||
	       t == VPUSR_SLICE_TYPE_KP || t == VPUSR_SLICE_TYPE_SKIP;
}

/* copy one optional parameter block and mark it valid */
#define H26X_TAKE(set, src, field, bit) do {				\
		if (src) {						\
			memcpy(&(set)->field, (src), sizeof((set)->field)); \
			(set)->update_mask |= (bit);			\
		}							\
	} while (0)

void usr_build_h26x_enc(struct video_user_work_t *w, h26x_param_set *set, unsigned int fd,
			const usr_buffer_info_t *in, const usr_buffer_info_t *out,
			const usr_buffer_info_t *ref, const usr_video_adv_h26xenc_param_t *p)
{
	const usr_video_frame_info_t *ii = &p->in_frame_info;
	struct usr_props b;

	usr_props_init(&b, w);
	usr_props_add(&b, "src_fmt", buf_type(ii->type));
	usr_props_add(&b, "src_xy", 0);
	usr_props_add(&b, "src_dim", usr_pack(ii->dim.w, ii->dim.h));
	usr_props_add(&b, "src_bg_dim", usr_pack(ii->dim.w, ii->dim.h));
	if (slice_type_known(p->slice_type))
		usr_props_add(&b, "slice_type", (unsigned int)p->slice_type);
	/* the parameter set follows the properties as extra data */
#if NVT_ABI_64
	/* a kernel address in two halves (em fills them, as the vendor aarch64 builds) */
	usr_props_add(&b, "h26x_param_addr_l", 0);
	usr_props_add(&b, "h26x_param_addr_h", 0);
#else
	usr_props_add(&b, "h26x_param_addr", 0);
#endif
	if (ref->addr_pa && ref->addr_va) {
		usr_props_add(&b, "ref_frame_addr_pa", ref->addr_pa);
		usr_props_add(&b, "ref_frame_addr_va", ref->addr_va);
		usr_props_add(&b, "ref_frame_addr_size", (unsigned int)ref->size);
	}
	usr_props_end(&b);

	set->ver = VIDEOENC_PARAM_H_VER;
	set->update_mask = 0;
	set->codec_type = p->enc_type == VPUSR_ENC_TYPE_H264 ? VG_CODEC_TYPE_H264 : VG_CODEC_TYPE_H265;
	H26X_TAKE(set, p->params.p_enc_buf_param, enc_buf_param, H26X_UPD_ENC_BUF_PARAM);
	H26X_TAKE(set, p->params.p_enc_feature, enc_feature, H26X_UPD_FEATURE);
	H26X_TAKE(set, p->params.p_vui, vui, H26X_UPD_VUI);
	H26X_TAKE(set, p->params.p_deblock, deblock, H26X_UPD_DEBLOCK);
	H26X_TAKE(set, p->params.p_rate_control, rate_control, H26X_UPD_RATE_CONTROL);
	H26X_TAKE(set, p->params.p_usr_qp, usr_qp, H26X_UPD_USR_QP);
	H26X_TAKE(set, p->params.p_slice_split, slice_split, H26X_UPD_SLICE_SPLIT);
	H26X_TAKE(set, p->params.p_gdr, gdr, H26X_UPD_GDR);
	H26X_TAKE(set, p->params.p_roi, roi, H26X_UPD_ROI);
	H26X_TAKE(set, p->params.p_row_rc, row_rc, H26X_UPD_ROW_RC);
	H26X_TAKE(set, p->params.p_aq, aq, H26X_UPD_AQ);
	H26X_TAKE(set, p->params.p_lpm, lpm, H26X_UPD_LPM);
	H26X_TAKE(set, p->params.p_rnd, rnd, H26X_UPD_RND);
	H26X_TAKE(set, p->params.p_motion_aq, motion_aq, H26X_UPD_MOTION_AQ);
	set->param_ver = p->param_ver;

	work_head(w, USR_ENTITY_TYPE_H26X_ENC, fd);
	w->param_ver = 0;
	set_in(w, in, 0);
	set_out(w, out, 1);
	w->bypass_timestamp = ii->timestamp;
	w->extra_in_data.p_data = set;
	w->extra_in_data.data_size = (int)sizeof(*set);
}

static int have(const usr_buffer_info_t *b)
{
	return b && b->addr_pa;
}

unsigned int usr_build_decode(struct video_user_work_t *w, unsigned int fd,
			      const usr_buffer_info_t *in, const usr_buffer_info_t *out,
			      const usr_buffer_info_t *ref, const usr_buffer_info_t *vps,
			      const usr_buffer_info_t *sps, const usr_buffer_info_t *pps,
			      const usr_video_frame_info_t *info)
{
	struct usr_props b;
	unsigned int bad = 0;

	usr_props_init(&b, w);
	usr_props_add(&b, "bitstream_size", (unsigned int)in->size);
	usr_props_add(&b, "dst_fmt", info->type);
	usr_props_add(&b, "dst_bg_dim", usr_pack(info->dim.w, info->dim.h));
	usr_props_add(&b, "poc_info", info->poc_info);
	usr_props_add(&b, "src_fmt", info->src_fmt);
	usr_props_add(&b, "max_ref_num", info->max_ref_num);
	if (out->addr_pa2)
		usr_props_add(&b, "sub_yuv", info->sub_yuv_ratio ? info->sub_yuv_ratio : 2);
	usr_props_add(&b, "dec_out_mode", info->dec_out_mode);
	usr_props_add(&b, "yuv_width_threshold", 1);
	if (have(ref))
		usr_props_add(&b, "ref_frame_addr_pa", ref->addr_pa);
	if (have(vps)) {
		usr_props_add(&b, "vps_buf_addr_pa", vps->addr_pa);
		usr_props_add(&b, "vps_buf_size", (unsigned int)vps->size);
	}
	if (have(sps)) {
		usr_props_add(&b, "sps_buf_addr_pa", sps->addr_pa);
		usr_props_add(&b, "sps_buf_size", (unsigned int)sps->size);
	}
	if (have(pps)) {
		usr_props_add(&b, "pps_buf_addr_pa", pps->addr_pa);
		usr_props_add(&b, "pps_buf_size", (unsigned int)pps->size);
	}
	usr_props_end(&b);

	if (in->addr_pa & 31)
		bad |= 1;
	if (out->addr_pa & 31)
		bad |= 2;
	if (out->addr_pa2 & 31)
		bad |= 4;

	work_head(w, USR_ENTITY_TYPE_DECODER, fd);
	w->chip = (fd & 0xffffff) >> 20;
	set_in(w, in, 0);
	set_out(w, out, 0);
	w->out_ddr_id2 = (unsigned int)out->ddr_id;
	w->out_addr_pa2 = out->addr_pa2;
	w->out_addr_va2 = out->addr_va2;
	w->out_size2 = (unsigned int)out->size2;
	w->bypass_timestamp = info->timestamp;
	return bad;
}

void usr_build_osg(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
		   const usr_video_frame_info_t *info, const usr_osg_param_t *p)
{
	struct usr_props b;

	usr_props_init(&b, w);
	usr_props_add(&b, "src_fmt", buf_type(info->type));
	usr_props_add(&b, "src_bg_dim", usr_pack(info->dim.w, info->dim.h));
	usr_props_add(&b, "osg_param_1", p->direction & 3);

	work_head(w, USR_ENTITY_TYPE_OSG, fd);
	set_in(w, in, 0);
	set_out(w, in, 0);
}

void usr_build_lcd(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
		   const usr_video_frame_info_t *info, const usr_lcd_param_t *p)
{
	struct usr_props b;
	unsigned int dim = usr_pack(p->src_dim.w, p->src_dim.h);

	usr_props_init(&b, w);
	usr_props_add(&b, "src_fmt", info->type);
	usr_props_add(&b, "src_bg_dim", usr_pack(p->src_bg_dim.w, p->src_bg_dim.h));
	usr_props_add(&b, "src_dim", dim);
	usr_props_add(&b, "disp1_dim", dim);
	usr_props_add(&b, "src_xy", 0);
	usr_props_add(&b, "src_frame_rate", (unsigned int)p->src_fps);
	usr_props_add(&b, "disp1_xy", (unsigned int)p->disp1_xy);
	usr_props_add(&b, "feature", (unsigned int)p->feature);
	usr_props_end(&b);

	work_head(w, USR_FD_TYPE(fd), fd);
	set_in(w, in, 1);
	set_out(w, in, 1);
	w->out_addr_va = 0;
}

void usr_build_ivs(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
		   const usr_video_frame_info_t *info)
{
	struct usr_props b;

	usr_props_init(&b, w);
	usr_props_add(&b, "src_fmt", buf_type(info->type));
	usr_props_add(&b, "src_bg_dim", usr_pack(info->dim.w, info->dim.h));

	work_head(w, USR_ENTITY_TYPE_IVS, fd);
	set_in(w, in, 0);
}

#define AU_BLOCK_SIZE		0x400
#define AU_RESAMPLE_RATIO	100
#define AU_GRAB_BITRATE		32000

void usr_build_au_render(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
			 const usr_au_render_param_t *p)
{
	struct usr_props b;

	usr_props_init(&b, w);
	usr_props_add(&b, "au_sample_rate", p->sample_rate);
	usr_props_add(&b, "au_sample_bits", p->bit_width);
	usr_props_add(&b, "au_tracks", p->mode);
	usr_props_add(&b, "au_enc_type", p->codec_type);
	usr_props_add(&b, "au_channel_bmp", p->channel_bmp);
	usr_props_add(&b, "au_channel_bmp2", 0);
	usr_props_add(&b, "au_block_size", AU_BLOCK_SIZE);
	usr_props_add(&b, "au_resample_ratio", AU_RESAMPLE_RATIO);
	usr_props_add(&b, "bitstream_size", (unsigned int)in->size);
	usr_props_end(&b);

	/* em numbers audio render 0x80 */
	work_head(w, USR_ENTITY_TYPE_AUDIO_IN, fd);
	set_in(w, in, 0);
}

int usr_build_au_grab(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *out,
		      const usr_au_grab_param_t *p)
{
	unsigned long long per_ch = (unsigned long long)p->frame_samples * (p->bit_width >> 3);
	unsigned int ch, offset = 0;
	struct usr_props b;

	if (out->size < 0 || per_ch > (unsigned int)out->size)
		return -1;
	usr_props_init(&b, w);
	for (ch = 0; ch < USR_AU_GRAB_MAX_CH_COUNT; ch++) {
		if (!(p->channel_bmp & (1u << ch)))
			continue;
		/* offset <= out->size: no wrap below */
		if (per_ch > (unsigned int)out->size - offset)
			return -1;
		usr_props_add_ch(&b, "au_enc_type", ch, ch << 16 | 1);
		usr_props_add_ch(&b, "bitrate", ch, AU_GRAB_BITRATE);
		usr_props_add_ch(&b, "au_buf_offset", ch, offset);
		usr_props_add_ch(&b, "au_buf_length", ch, (unsigned int)per_ch);
		offset += per_ch;
	}
	usr_props_add(&b, "au_sample_rate", p->sample_rate);
	usr_props_add(&b, "au_sample_bits", p->bit_width);
	usr_props_add(&b, "au_tracks", p->mode);
	usr_props_add(&b, "au_channel_bmp", p->channel_bmp);
	usr_props_add(&b, "au_channel_bmp2", 0);
	usr_props_add(&b, "au_frame_samples", p->frame_samples);
	usr_props_end(&b);
	if (b.overflow)
		return -2;

	/* em numbers audio grab 0x81 */
	work_head(w, USR_ENTITY_TYPE_AUDIO_OUT, fd);
	set_out(w, out, 0);
	return 0;
}

/* ---- results ---- */

static unsigned int out_prop(const struct video_user_work_t *w, unsigned int id)
{
	unsigned int v = 0;

	usr_prop_find(w->out_param, id, &v);
	return v;
}

void usr_result_capture(const struct video_user_work_t *w, int status, usr_cap_cb_info *ci)
{
	unsigned int v;

	memset(ci, 0, sizeof(*ci));
	ci->fd = w->fd;
	ci->status = status;
	ci->timestamp = (unsigned int)w->root_time;
	ci->out_addr_pa = w->out_addr_pa;
	/* the vendor looks these up in the input list */
	if (!usr_prop_find(w->in_param, EM_PROP_DST_DIM, &v)) {
		ci->out_w = v >> 16;
		ci->out_h = v & 0xffff;
	}
	if (!usr_prop_find(w->in_param, EM_PROP_DST_FMT, &v))
		ci->out_fmt = v;
}

void usr_result_vpe(const struct video_user_work_t *w, int status, usr_vpe_cb_info *ci)
{
	ci->fd = w->fd;
	ci->ddr_id = w->out_ddr_id;
	ci->status = status;
	ci->out_addr_pa = w->out_addr_pa;
}

void usr_result_osg(const struct video_user_work_t *w, int status, usr_osg_cb_info *ci)
{
	ci->fd = w->fd;
	ci->out_addr_pa = w->out_addr_pa;
	ci->status = status;
}

void usr_result_lcd(const struct video_user_work_t *w, int status, usr_lcd_cb_info *ci)
{
	ci->fd = w->fd;
	ci->out_addr_pa = w->out_addr_pa;
	ci->ddr_id = w->out_ddr_id;
	ci->status = status;
}

void usr_result_ivs(const struct video_user_work_t *w, int status, usr_ivs_cb_info *ci)
{
	ci->fd = w->fd;
	ci->status = status;
}

void usr_result_au_render(const struct video_user_work_t *w, int status, usr_au_render_cb_info *ci)
{
	ci->fd = w->fd;
	ci->status = status;
}

void usr_result_au_grab(const struct video_user_work_t *w, int status, usr_au_grab_cb_info *ci)
{
	unsigned int ch, off, len;

	memset(ci, 0, sizeof(*ci));
	ci->fd = w->fd;
	ci->status = status;
	ci->timestamp = (unsigned int)w->root_time;
	for (ch = 0; ch < USR_AU_GRAB_MAX_CH_COUNT; ch++) {
		if (usr_prop_find_ch(w->out_param, EM_PROP_AU_BUF_OFFSET, ch, &off) ||
		    usr_prop_find_ch(w->out_param, EM_PROP_AU_BUF_LENGTH, ch, &len))
			continue;
		ci->ch[ch].offset = off;
		ci->ch[ch].size = len;
	}
}

/* encoder statistics: em property id -> usr_enc_cb_info word */
static const struct {
	unsigned short id;
	unsigned short off;
} enc_map[] = {
	{ EM_PROP_BS_INFO, offsetof(usr_enc_cb_info, bs_info) },
	{ EM_PROP_BS_LENGTH, offsetof(usr_enc_cb_info, bs_len) },
	{ EM_PROP_SLICE_TYPE, offsetof(usr_enc_cb_info, slice_type) },
	{ EM_PROP_QP, offsetof(usr_enc_cb_info, qp) },
	{ EM_PROP_EVBR_STATE, offsetof(usr_enc_cb_info, evbr_state) },
	{ EM_PROP_FRAME_TYPE, offsetof(usr_enc_cb_info, frame_type) },
	{ EM_PROP_SPS_OFFSET + 0, offsetof(usr_enc_cb_info, sps_offset) },
	{ EM_PROP_SPS_OFFSET + 1, offsetof(usr_enc_cb_info, pps_offset) },
	{ EM_PROP_SPS_OFFSET + 2, offsetof(usr_enc_cb_info, vps_offset) },
	{ EM_PROP_SPS_OFFSET + 3, offsetof(usr_enc_cb_info, bs_offset) },
	{ EM_PROP_SPS_OFFSET + 4, offsetof(usr_enc_cb_info, svc_layer_type) },
	{ EM_PROP_INTRA_16_MB + 0, offsetof(usr_enc_cb_info, intra_16_mb_num) },
	{ EM_PROP_INTRA_16_MB + 1, offsetof(usr_enc_cb_info, intra_8_mb_num) },
	{ EM_PROP_INTRA_16_MB + 2, offsetof(usr_enc_cb_info, intra_4_mb_num) },
	{ EM_PROP_INTRA_16_MB + 3, offsetof(usr_enc_cb_info, inter_mb_num) },
	{ EM_PROP_INTRA_16_MB + 4, offsetof(usr_enc_cb_info, skip_mb_num) },
	{ EM_PROP_INTRA_32_CU + 0, offsetof(usr_enc_cb_info, intra_32_cu_num) },
	{ EM_PROP_INTRA_32_CU + 1, offsetof(usr_enc_cb_info, intra_16_cu_num) },
	{ EM_PROP_INTRA_32_CU + 2, offsetof(usr_enc_cb_info, intra_8_cu_num) },
	{ EM_PROP_INTRA_32_CU + 3, offsetof(usr_enc_cb_info, inter_64_cu_num) },
	{ EM_PROP_INTRA_32_CU + 4, offsetof(usr_enc_cb_info, inter_32_cu_num) },
	{ EM_PROP_INTRA_32_CU + 5, offsetof(usr_enc_cb_info, inter_16_cu_num) },
	{ EM_PROP_INTRA_32_CU + 6, offsetof(usr_enc_cb_info, skip_cu_num) },
	{ EM_PROP_INTRA_32_CU + 7, offsetof(usr_enc_cb_info, merge_cu_num) },
	{ EM_PROP_PSNR_Y + 0, offsetof(usr_enc_cb_info, psnr_y_mse) },
	{ EM_PROP_PSNR_Y + 1, offsetof(usr_enc_cb_info, psnr_u_mse) },
	{ EM_PROP_PSNR_Y + 2, offsetof(usr_enc_cb_info, psnr_v_mse) },
	{ EM_PROP_MOTION_RATIO, offsetof(usr_enc_cb_info, motion_ratio) },
};

void usr_result_enc(const struct video_user_work_t *w, int status, usr_enc_cb_info *ci)
{
	unsigned int i;

	memset(ci, 0, sizeof(*ci));
	ci->fd = w->fd;
	ci->status = status;
	ci->bs_addr_pa = w->out_addr_pa;
	ci->bs_ddr_id = w->out_ddr_id;
	for (i = 0; i < sizeof(enc_map) / sizeof(enc_map[0]); i++)
		*(unsigned int *)((char *)ci + enc_map[i].off) = out_prop(w, enc_map[i].id);
	ci->timestamp = w->bypass_timestamp;
}

static void scale_dim(dim_t *d2, const dim_t *d, unsigned int ratio)
{
	unsigned int num = ratio >> 16, den = ratio & 0xffff;

	d2->w = den ? num * d->w / den : 0;
	d2->h = den ? num * d->h / den : 0;
}

void usr_result_dec(const struct video_user_work_t *w, int status, usr_dec_cb_info *ci)
{
	unsigned int v, ratio = out_prop(w, EM_PROP_SUB_YUV_RATIO), fmt;
	vpd_buf_type_t t;

	memset(ci, 0, sizeof(*ci));
	ci->fd = w->fd;
	ci->status = status;
	v = out_prop(w, EM_PROP_DST_DIM);
	ci->dim.w = v >> 16;
	ci->dim.h = v & 0xffff;
	scale_dim(&ci->dim2, &ci->dim, ratio);
	v = out_prop(w, EM_PROP_DST_BG_DIM);
	ci->bg_dim.w = v >> 16;
	ci->bg_dim.h = v & 0xffff;
	scale_dim(&ci->bg_dim2, &ci->bg_dim, ratio);
	fmt = out_prop(w, EM_PROP_DST_FMT);
	t = buf_type((int)(fmt & 0xff));
	ci->buf_type = t;
	if (w->out_addr_pa2)
		ci->buf_type2 = buf_type((int)((fmt >> 8) & 0xff));
	ci->out_addr_pa = w->out_addr_pa;
	ci->out_addr_pa2 = w->out_addr_pa2;
	ci->poc_info = out_prop(w, EM_PROP_POC_INFO);
	ci->ddr_id = w->out_ddr_id;
	ci->timestamp = w->bypass_timestamp;
}

int usr_result_enc_sync(const struct video_user_work_t *w, usr_rc_enc_out *out)
{
	unsigned int len, slice;

	out->out_bs_length = 0;
	out->slice_type = 0;
	if (usr_prop_find(w->out_param, EM_PROP_BS_LENGTH, &len))
		return -1;
	if (usr_prop_find(w->out_param, EM_PROP_SLICE_TYPE, &slice))
		return -2;
	out->out_bs_length = (int)len;
	out->slice_type = (int)slice;
	return 0;
}

void usr_result_dec_sync(const struct video_user_work_t *w, usr_video_frame_info_t *info)
{
	unsigned int dim = out_prop(w, EM_PROP_DST_DIM);

	info->type = out_prop(w, EM_PROP_DST_FMT);
	info->dim.w = dim >> 16;
	info->dim.h = dim & 0xffff;
}
