// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videodec: codec detection, job properties to kdrv
 * parameters, kdrv results to output properties, hardware spec (see
 * vdodec_prop.h and docs/kflow_videodec.md). No kernel services.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#else
#include <stddef.h>
#include <string.h>
#endif
#include "vdodec_prop.h"

#define ALIGN_UP(x, a)		(((x) + (a) - 1) & ~((a) - 1))

/*
 * Property lists: em bounds its own by max_p_num; lists built elsewhere
 * may leave it 0, and the vendor module reads up to the first id 0 in
 * any case.
 */
static int prop_limit(const struct video_properties_t *props, int dflt)
{
	return props->max_p_num ? (int)props->max_p_num : dflt;
}

unsigned int vdodec_codec_engine(int codec)
{
	switch (codec) {
	case VDODEC_CODEC_JPEG:
		return KDRV_VDODEC_ENGINE_JPEG;
	case VDODEC_CODEC_H264:
		return KDRV_VDODEC_ENGINE_H264;
	case VDODEC_CODEC_H265:
		return KDRV_VDODEC_ENGINE_H265;
	}
	return 0;
}

const char *vdodec_codec_name(int codec)
{
	switch (codec) {
	case VDODEC_CODEC_JPEG:
		return "JPEG";
	case VDODEC_CODEC_H264:
		return "H264";
	case VDODEC_CODEC_H265:
		return "H265";
	}
	return "";
}

int vdodec_job_codec(const struct video_entity_job_t *job)
{
	const struct video_properties_t *props = &job->in_prop;
	int i, n = prop_limit(props, MAX_HUGE_PROPERTIES), codec = -1;

	if (!props->p)
		return -1;
	for (i = 0; i < n && props->p[i].id; i++) {
		unsigned int t;

		if (props->p[i].id != ID_SRC_FMT)
			continue;
		t = props->p[i].value & 0xff;
		/* 0x91 JPEG, 0x92 H.264, 0x93 H.265; the last one counts */
		codec = (t > VDODEC_SRC_TYPE_DEC && t <= VDODEC_SRC_TYPE_DEC + VDODEC_CODEC_NUM) ?
			(int)(t - VDODEC_SRC_TYPE_DEC - 1) : -1;
	}
	return codec;
}

#if !VDODEC_CHIP_OWN_PROP
unsigned int vdodec_vpd_buf_type(unsigned int kdrv_type)
{
	/* KDRV_BUFTYPE_YUV420_SP (4) .. RGB888 (10) */
	static const unsigned char map[7] = { 0x10, 0x11, 0x00, 0x13, 0x16, 0x15, 0x14 };

	return (kdrv_type >= 4 && kdrv_type <= 10) ? map[kdrv_type - 4] : 0;
}

static int sub_ratio_valid(unsigned int r)
{
	return r == 0 || r == 2 || r == 3 || r == 4 || r == 8 || r == 16 || r == 32 || r == 64;
}

int vdodec_h26x_parse(KDRV_VDODEC_H26X_PARAM *prm, const struct video_entity_job_t *job,
		      int codec, unsigned int *user_flag, unsigned int *seen)
{
	const struct video_properties_t *props = &job->in_prop;
	const struct video_buf_t *in = &job->in_buf.buf[0];
	const struct video_buf_t *out = &job->out_buf.buf[0];
	unsigned int w = 0, h = 0, area, sub_pack = 0;
	unsigned long long frame, mb_off, mb_size, room;
	int i, n = prop_limit(props, MAX_HUGE_PROPERTIES), err = 0, sub = 0;

	*seen = 0;
	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	if (codec != VDODEC_CODEC_H264 && codec != VDODEC_CODEC_H265)
		return VDODEC_ERR_CODEC;

	prm->sub_yuv_ratio = 0;
	prm->hdal_max_ref_num = VDODEC_DEFAULT_MAX_REF;
	for (i = 0; i < n && props->p[i].id; i++) {
		unsigned int v = props->p[i].value;

		switch (props->p[i].id) {
		case EM_PROP_BS_LENGTH:
			prm->bs_size = v;
			*seen |= 1;
			break;
		case VDODEC_ID_YUV_WIDTH_THRD:
			prm->yuv_width_thrd = v;
			*seen |= 2;
			break;
		case ID_DST_BG_DIM:
			w = v >> 16;
			h = v & 0xffff;
			*seen |= 4;
			if ((w | h) & 0x3f)
				err = VDODEC_ERR_ALIGN;
			prm->hdal_rec_bg_dim = v;
			break;
		case VDODEC_ID_MAX_REF_NUM:
			prm->hdal_max_ref_num = v;
			break;
		case VDODEC_ID_SUB_YUV_RATIO:
			if (!sub_ratio_valid(v)) {
				err = VDODEC_ERR_SUB_RATIO;
				sub = 0;
				break;
			}
			prm->sub_yuv_ratio = (unsigned char)v;
			sub = v != 0;
			break;
		case VDODEC_ID_SUB_PACK:
			sub_pack = (v >> 8) & 0xff;
			break;
		case VDODEC_ID_USER_FLAG:
			if (user_flag)
				*user_flag = v;
			break;
		}
	}
	if (*seen != 7)
		return VDODEC_ERR_MISSING;
	if (err)
		return err;

	/*
	 * The frame of the 64-aligned background (4:2:0) must fit in out buf 0,
	 * the MB info follows it, 16-aligned. H.265 writes its MB info, a
	 * sixteenth of the area, for every picture: that has to fit too (the
	 * NBD80N32RA-KL-V3 App's 4096x2176 buffers are the frame and w*h/16).
	 * H.264 writes none with h26xdec's disable_mv_wo (the vendor's
	 * default), and with it off only into the room said here: the MB info
	 * size passed down is the vendor's (w*h*5/16, the whole background)
	 * or what the buffer has after the frame, the smaller. w and h are
	 * below 64 Ki and 64-aligned; the sums are 64-bit.
	 */
	frame = (unsigned long long)w * h * 3 / 2;
	mb_off = ALIGN_UP((unsigned long long)out->addr_pa + frame, 16) - out->addr_pa;
	mb_size = ((unsigned long long)w * h * (codec == VDODEC_CODEC_H264 ? 5 : 1)) >> 4;
	if (!w || !h)
		return VDODEC_ERR_SIZE;
	if (frame > out->size || (unsigned long long)out->addr_pa + mb_off > 0x100000000ull)
		return VDODEC_ERR_OUT_SIZE;
	if (codec == VDODEC_CODEC_H265 && (mb_off + mb_size > out->size ||
	    (unsigned long long)out->addr_pa + mb_off + mb_size > 0x100000000ull))
		return VDODEC_ERR_OUT_SIZE;
	room = out->size > mb_off ? out->size - mb_off : 0;
	area = w * h;
	prm->in_bs_buffer.ddr_id = (int)in->ddr_id;
	prm->in_bs_buffer.addr_pa = (int)in->addr_pa;
	prm->in_bs_buffer.addr_va = (int)in->addr_va;
	prm->in_bs_buffer.size = (int)in->size;

	prm->out_frame_buffer.ddr_id = (int)out->ddr_id;
	prm->out_frame_buffer.addr_pa = (int)out->addr_pa;
	prm->out_frame_buffer.size = (int)(area * 3 / 2);

	prm->mbinfo_buffer.ddr_id = (int)out->ddr_id;
	prm->mbinfo_buffer.addr_pa =
		(int)ALIGN_UP((unsigned int)prm->out_frame_buffer.addr_pa +
			      (unsigned int)prm->out_frame_buffer.size, 16);
	prm->mbinfo_buffer.size = (int)(mb_size < room ? mb_size : room);

	if (sub) {
		const struct video_buf_t *s = &job->out_buf.buf[1];

		prm->sub_out_frame_buffer.ddr_id = (int)s->ddr_id;
		prm->sub_out_frame_buffer.addr_pa = (int)s->addr_pa;
		prm->sub_out_frame_buffer.size = (int)s->size;
		prm->sub_out_pack = sub_pack <= 1;
	} else {
		prm->sub_out_frame_buffer.ddr_id = 0;
		prm->sub_out_frame_buffer.addr_pa = 0;
		prm->sub_out_frame_buffer.size = 0;
	}

	/*
	 * AHB's flow splits a bitstream that wraps its ring buffer over in
	 * bufs 0 and 1: the decoder gets both pieces.
	 */
	prm->in_bs_buffer2.ddr_id = 0;
	prm->in_bs_buffer2.addr_pa = 0;
	prm->in_bs_buffer2.addr_va = 0;
	prm->in_bs_buffer2.size = 0;
	if (in->size && prm->bs_size > in->size) {
		const struct video_buf_t *in2 = &job->in_buf.buf[1];

		if (!in2->addr_pa || prm->bs_size - in->size > in2->size)
			return VDODEC_ERR_SPLIT_BS;
		prm->in_bs_buffer2.ddr_id = (int)in2->ddr_id;
		prm->in_bs_buffer2.addr_pa = (int)in2->addr_pa;
		prm->in_bs_buffer2.addr_va = (int)in2->addr_va;
		prm->in_bs_buffer2.size = (int)in2->size;
	}
	return 0;
}

int vdodec_jpeg_parse(KDRV_VDOJPGD_PARAM *prm, const struct video_entity_job_t *job,
		      unsigned int *user_flag)
{
	const struct video_properties_t *props = &job->in_prop;
	const struct video_buf_t *in = &job->in_buf.buf[0];
	const struct video_buf_t *out = &job->out_buf.buf[0];
	unsigned int area = 0, bs_len = 0, have_len = 0;
	int i, n = prop_limit(props, MAX_HUGE_PROPERTIES);

	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	for (i = 0; i < n && props->p[i].id; i++) {
		unsigned int v = props->p[i].value;

		if (props->p[i].id == EM_PROP_BS_LENGTH) {
			bs_len = v;
			have_len = 1;
		} else if (props->p[i].id == ID_DST_BG_DIM)
			/* w should be a multiple of 64 and h of 16; the vendor only warns */
			area = ALIGN_UP(v & 0xffff, 16) * ALIGN_UP(v >> 16, 64);
		else if (props->p[i].id == VDODEC_ID_USER_FLAG && user_flag)
			*user_flag = v;
	}
	if (!area)
		return VDODEC_ERR_SIZE;

	prm->job_id = job->id;
	prm->bs_ddr_id = in->ddr_id;
	prm->bs_addr[0] = in->addr_pa;
	prm->bs_addr_va = in->addr_va;
	/*
	 * The NBD build takes the value of the first input property, whatever
	 * it is; the AHB build takes BS_LENGTH (0x700) and, when that is longer
	 * than in buf 0, continues the bitstream in in buf 1 (a wrapped ring
	 * buffer) as the second segment.
	 */
	prm->bs_size[0] = have_len ? bs_len : props->p[0].value;
	prm->bs_addr[1] = 0;
	prm->bs_size[1] = 0;
	if (in->size && prm->bs_size[0] > in->size && job->in_buf.buf[1].addr_pa) {
		prm->bs_size[1] = prm->bs_size[0] - in->size;
		prm->bs_size[0] = in->size;
		prm->bs_addr[1] = job->in_buf.buf[1].addr_pa;
		if (prm->bs_size[1] > job->in_buf.buf[1].size)
			return VDODEC_ERR_SPLIT_BS;
	}
	/* the engine reads it all; the header parser with the CPU */
	if (!prm->bs_size[0] || prm->bs_size[0] > in->size)
		return VDODEC_ERR_SPLIT_BS;
	prm->dst_ddr_id = out->ddr_id;
	prm->y_addr = out->addr_pa;
	prm->y_addr_va = out->addr_va;
	prm->raw_size = out->size;
	return 0;
}

int vdodec_sub_ratio_fraction(unsigned int ratio, unsigned int *value)
{
	unsigned int num, den;

	switch (ratio) {
	case 2:
	case 3:
	case 4:
		num = ratio;
		den = 1;
		break;
	case 32:
		num = 16;
		den = 10;
		break;
	case 64:
		num = 16;
		den = 12;
		break;
	default:
		return -1;
	}
	*value = num | den << 16;
	return 0;
}
#endif

static int put(struct video_properties_t *props, int i, int lim, unsigned int id,
	       unsigned int value)
{
	if (i < 0 || i >= lim)
		return -1;
	props->p[i].id = id & 0xffffff;
	props->p[i].value = value;
	return i + 1;
}

#if !VDODEC_CHIP_OWN_PROP
int vdodec_h26x_out_props(struct video_properties_t *props, const KDRV_VDODEC_H26X_CB_DATA *r)
{
	int lim = prop_limit(props, MAX_PROCESS_PROPERTIES), i = 0, ret;
	unsigned int fmt, frac = 0;

	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	if (r->sub_yuv_ratio) {
		if (!r->sub_bg_dim.w || !r->sub_bg_dim.h)
			return VDODEC_ERR_SIZE;
		if (vdodec_sub_ratio_fraction(r->sub_yuv_ratio, &frac) < 0)
			return VDODEC_ERR_SUB_RATIO;
	}
	fmt = vdodec_vpd_buf_type(r->dst_fmt & 0xff) |
	      vdodec_vpd_buf_type((r->dst_fmt >> 8) & 0xff) << 8 |
	      vdodec_vpd_buf_type((r->dst_fmt >> 16) & 0xff) << 16 |
	      vdodec_vpd_buf_type(r->dst_fmt >> 24) << 24;
	i = put(props, i, lim, ID_DST_FMT, fmt);
	i = put(props, i, lim, ID_DST_XY, 0);
	i = put(props, i, lim, ID_DST_BG_DIM, r->out_bg_dim.w << 16 | (r->out_bg_dim.h & 0xffff));
	i = put(props, i, lim, ID_DST_DIM, r->out_dim.w << 16 | (r->out_dim.h & 0xffff));
	if (r->sub_yuv_ratio) {
		i = put(props, i, lim, VDODEC_ID_SUB_BG_DIM,
			r->sub_bg_dim.w << 16 | (r->sub_bg_dim.h & 0xffff));
		i = put(props, i, lim, EM_PROP_SUB_YUV_RATIO, frac);
	}
	i = put(props, i, lim, EM_PROP_SUB_YUV, r->sub_yuv_ratio ? 1 : 0);
	i = put(props, i, lim, ID_FRAME_INTERLACE, r->frame_interlace);
	i = put(props, i, lim, ID_SRC_FMT, VDODEC_SRC_TYPE_DEC);
	i = put(props, i, lim, ID_SRC_TYPE, 0);
	i = put(props, i, lim, EM_PROP_POC_INFO, (unsigned int)r->poc);
	i = put(props, i, lim, ID_YUV_RANGE, (unsigned int)r->yuv_range);
	ret = i;
	i = put(props, i, lim, ID_NULL, 0);
	return i < 0 ? -1 : ret;
}

int vdodec_jpeg_out_props(struct video_properties_t *props, const KDRV_VDOJPGD_RESULT *r)
{
	int lim = prop_limit(props, MAX_PROCESS_PROPERTIES), i = 0, ret;

	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	i = put(props, i, lim, ID_DST_FMT, vdodec_vpd_buf_type(r->dst_fmt & 0xff));
	i = put(props, i, lim, ID_DST_DIM, r->width << 16 | (r->height & 0xffff));
	i = put(props, i, lim, ID_DST_BG_DIM, r->bg_width << 16 | (r->bg_height & 0xffff));
	i = put(props, i, lim, EM_PROP_SUB_YUV, 0);
	i = put(props, i, lim, ID_FRAME_INTERLACE, 0);
	i = put(props, i, lim, ID_SRC_TYPE, 0);
	i = put(props, i, lim, ID_YUV_RANGE, 2);
	ret = i;
	i = put(props, i, lim, ID_NULL, 0);
	return i < 0 ? -1 : ret;
}

static void fill_h26x(VDODEC_H26X_SPEC *s, int h265)
{
	s->min_dim.w = 64;
	s->min_dim.h = 64;
	s->max_dim.w = 5120;
	s->max_dim.h = 4096;
	s->first_align.w = 64;
	s->first_align.h = 64;
	s->extra_align.w = 32;
	s->extra_align.h = 2;
	s->first_out_buf_addr_align = 128;
	s->extra_out_buf_addr_align = 16;
	s->mbinfo_buf_addr_align = 128;
	s->out_buf_fmt[0] = vdodec_vpd_buf_type(0);
	s->out_buf_fmt[1] = vdodec_vpd_buf_type(h265 ? 5 : 4);
	s->out_buf_fmt[2] = vdodec_vpd_buf_type(h265 ? 7 : 5);
	s->out_buf_fmt[3] = vdodec_vpd_buf_type(4);
}

void vdodec_fill_hw_spec(KFLOW_VIDEODEC_HW_SPEC_INFO *spec)
{
	memset(spec, 0, sizeof(*spec));
	fill_h26x(&spec->h264, 0);
	fill_h26x(&spec->h265, 1);
	spec->h26x.in_bs_buf_addr_align = 128;
	spec->jpeg.min_dim.w = 16;
	spec->jpeg.min_dim.h = 16;
	spec->jpeg.max_dim.w = 0xfff0;
	spec->jpeg.max_dim.h = 0xfff0;
	spec->jpeg.align.w = 64;
	spec->jpeg.align.h = 16;
	spec->jpeg.in_bs_buf_addr_align = 4;
	spec->jpeg.out_buf_addr_align = 4;
	spec->jpeg.out_buf_fmt = vdodec_vpd_buf_type(4);
}
#endif

int vdodec_user_info_check(unsigned int fd)
{
	if (EM_FD_CHIP(fd) > VDODEC_MAX_CHIP)
		return VDODEC_ERR_CODEC;
	if (EM_FD_ENGINE(fd) & 0xfe)	/* engines 0 and 1 pass, as in the vendor */
		return VDODEC_ERR_CODEC;
	if (EM_FD_MINOR(fd) > VDODEC_MAX_MINOR)
		return VDODEC_ERR_CODEC;
	return 0;
}
