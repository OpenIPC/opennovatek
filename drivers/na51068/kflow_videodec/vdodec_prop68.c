// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videodec, NA51068: the job properties to kdrv parameters, the
 * results to output properties and the hardware spec as the vendor
 * kflow_videodec.ko 0x01000F00 has them (docs/kflow_videodec.md here). The
 * codec detection and the helpers are NA51103's (the file included
 * first); vdodec_prop.h is the interface. No kernel services: also built
 * on the host (tests/kflow_videodec68_test.c).
 */
#include "../../na51103/kflow_videodec/vdodec_prop.c"

#define ALIGN16(x)	ALIGN_UP((x), 16ull)	/* 64-bit: no mask drops high bits */
#define ALIGN64(x)	ALIGN_UP((x), 64ull)

unsigned int vdodec_vpd_buf_type(unsigned int kdrv_type)
{
	switch (kdrv_type) {
	case 4:		/* KDRV_BUFTYPE_YUV420_SP */
		return 0x10;
	case 7:		/* YUV420_16x2 (H.265) */
		return 0x13;
	case 8:		/* YUV420_SP8 (JPEG) */
		return 0x14;
	}
	return 0;
}

/* SUB_YUV (0x500): 2 a half each way, 4 a quarter, 8 / 16 half one way and a quarter the other */
static int sub_ratio_valid(unsigned int r)
{
	return r == 0 || r == 2 || r == 4 || r == 8 || r == 16;
}

int vdodec_h26x_parse(KDRV_VDODEC_H26X_PARAM *prm, const struct video_entity_job_t *job,
		      int codec, unsigned int *user_flag, unsigned int *seen)
{
	const struct video_properties_t *props = &job->in_prop;
	const struct video_buf_t *in = &job->in_buf.buf[0];
	const struct video_buf_t *out = &job->out_buf.buf[0];
	unsigned int w = 0, h = 0;
	unsigned long long area;	/* ALIGN64(65520)^2 is 4 GiB */
	unsigned long long mb_off, mb_size;
	int i, n = prop_limit(props, MAX_HUGE_PROPERTIES), err = 0, sub = 0;

	*seen = 0;
	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	if (codec != VDODEC_CODEC_H264 && codec != VDODEC_CODEC_H265)
		return VDODEC_ERR_CODEC;

	prm->sub_yuv_ratio = 0;
	prm->sub_out_pack = 0;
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
			/* 16 for both codecs here (NA51103: 64) */
			if ((w | h) & 0xf)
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
		case VDODEC_ID_USER_FLAG:	/* the vendor ignores it; kept for GET_USER_INFO */
			if (user_flag)
				*user_flag = v;
			break;
		}
	}
	if (*seen != 7)
		return VDODEC_ERR_MISSING;
	if (err)
		return err;

	if (!w || !h)
		return VDODEC_ERR_SIZE;
	area = codec == VDODEC_CODEC_H264 ? (unsigned long long)ALIGN16(w) * ALIGN16(h) :
					    (unsigned long long)ALIGN64(w) * ALIGN64(h);
	{
		/*
		 * The frame and then, 16-aligned, the MB info: both in out buf 0,
		 * below 4 GiB (64-bit sums). The MB info that has to fit is the
		 * one the SDK sizes the App's buffers with (kdrv_videodec_lmt.h):
		 * none for H.264 (H264D_MBINFO_SIZE is 0, "sdk mode is not
		 * support B frame"), a sixteenth of the area for H.265 here (what
		 * goes down to the decoder). The NBD80N32RA-KL's Sofia decodes
		 * H.264 into 720x576 backgrounds with the H.265 size, 691200
		 * bytes: the frame and less than the w*h*5/16 passed down.
		 * H.264 writes no MB info with h26xdec's disable_mv_wo (the
		 * vendor's default), and with it off only into the room said
		 * here: the vendor's w*h*5/16 or what the buffer has after the
		 * frame, the smaller.
		 */
		unsigned long long mb_need;

		mb_off = ALIGN16((unsigned long long)out->addr_pa + area * 3 / 2) - out->addr_pa;
		mb_need = codec == VDODEC_CODEC_H264 ? 0 : area >> 4;
		if (mb_off + mb_need > out->size ||
		    (unsigned long long)out->addr_pa + mb_off + mb_need > 0x100000000ull)
			return VDODEC_ERR_OUT_SIZE;
		mb_size = (codec == VDODEC_CODEC_H264 ? area * 5 : area) >> 4;
		if (mb_size > out->size - mb_off)
			mb_size = out->size - mb_off;
	}
	prm->in_bs_buffer.ddr_id = (int)in->ddr_id;
	prm->in_bs_buffer.addr_pa = (int)in->addr_pa;
	prm->in_bs_buffer.addr_va = (int)in->addr_va;
	prm->in_bs_buffer.size = (int)in->size;

	/* the buffer's own size (NA51103: the picture's) */
	prm->out_frame_buffer.ddr_id = (int)out->ddr_id;
	prm->out_frame_buffer.addr_pa = (int)out->addr_pa;
	prm->out_frame_buffer.addr_va = (int)out->addr_va;
	prm->out_frame_buffer.size = (int)out->size;

	prm->mbinfo_buffer.ddr_id = (int)out->ddr_id;
	prm->mbinfo_buffer.addr_pa = (int)ALIGN16(out->addr_pa + (unsigned int)(area * 3 / 2));
	prm->mbinfo_buffer.addr_va = 0;
	prm->mbinfo_buffer.size = (int)mb_size;

	if (sub) {
		const struct video_buf_t *s = &job->out_buf.buf[1];

		prm->sub_out_frame_buffer.ddr_id = (int)s->ddr_id;
		prm->sub_out_frame_buffer.addr_pa = (int)s->addr_pa;
		prm->sub_out_frame_buffer.addr_va = (int)s->addr_va;
		prm->sub_out_frame_buffer.size = (int)s->size;
	} else {
		memset(&prm->sub_out_frame_buffer, 0, sizeof(prm->sub_out_frame_buffer));
	}

	/*
	 * The vendor passes in buf 0 only. A bitstream longer than it with an
	 * in buf 1 (a wrapped ring buffer, as NA51103's AHB flow) continues
	 * there: open_h26xdec takes both pieces.
	 */
	memset(&prm->in_bs_buffer2, 0, sizeof(prm->in_bs_buffer2));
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

int vdodec_jpeg_parse(VDODEC_JPEG_PARAM *prm, const struct video_entity_job_t *job,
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
		} else if (props->p[i].id == ID_DST_BG_DIM) {
			/* w and h should be multiples of 16; the vendor only warns */
			area = ALIGN16(v >> 16) * ALIGN16(v & 0xffff);
		} else if (props->p[i].id == VDODEC_ID_USER_FLAG && user_flag) {
			*user_flag = v;
		}
	}
	if (!area)
		return VDODEC_ERR_SIZE;

	memset(prm, 0, sizeof(*prm));
	/*
	 * The vendor takes the first input property's value as the size,
	 * whatever its id (usr_proc puts the bitstream size first); the
	 * bitstream size (0x700) wins here when the job has one.
	 */
	prm->bs_size = have_len ? bs_len : props->p[0].value;
	/* the header parser and the software decoder read all of it with the CPU */
	if (!prm->bs_size || prm->bs_size > in->size)
		return VDODEC_ERR_SPLIT_BS;
	/* kdrv_jpg wants kernel virtual addresses: the JPEG and the picture */
	prm->jpeg_hdr_addr = in->addr_va;
	prm->y_addr = out->addr_va;
	prm->raw_size = out->size;
	prm->fd = (UINT32)job->fd;
	prm->job_id = job->id;
	return 0;
}

int vdodec_sub_ratio_fraction(unsigned int ratio, unsigned int *value)
{
	/* NA51068 reports the ratio itself (0x500), never a fraction (0x517) */
	(void)ratio;
	(void)value;
	return -1;
}

int vdodec_h26x_out_props(struct video_properties_t *props, const KDRV_VDODEC_H26X_CB_DATA *r)
{
	int lim = prop_limit(props, MAX_PROCESS_PROPERTIES), i = 0, ret;
	unsigned int sub = vdodec_vpd_buf_type((r->dst_fmt >> 8) & 0xff);

	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	/* the main buffer's type, then the sub's three times, as the vendor */
	i = put(props, i, lim, ID_DST_FMT,
		vdodec_vpd_buf_type(r->dst_fmt & 0xff) | sub << 8 | sub << 16 | sub << 24);
	i = put(props, i, lim, ID_DST_XY, 0);
	i = put(props, i, lim, ID_DST_BG_DIM, r->out_bg_dim.w << 16 | (r->out_bg_dim.h & 0xffff));
	i = put(props, i, lim, ID_DST_DIM, r->out_dim.w << 16 | (r->out_dim.h & 0xffff));
	if (r->sub_bg_dim.w && r->sub_bg_dim.h)
		i = put(props, i, lim, VDODEC_ID_SUB_BG_DIM,
			r->sub_bg_dim.w << 16 | (r->sub_bg_dim.h & 0xffff));
	i = put(props, i, lim, EM_PROP_SUB_YUV, r->sub_yuv_ratio);
	i = put(props, i, lim, ID_FRAME_INTERLACE, r->frame_interlace);
	i = put(props, i, lim, ID_SRC_FMT, VDODEC_SRC_TYPE_DEC);
	i = put(props, i, lim, ID_SRC_TYPE, 0);
	i = put(props, i, lim, EM_PROP_POC_INFO, (unsigned int)r->poc);
	i = put(props, i, lim, ID_YUV_RANGE, (unsigned int)r->yuv_range);
	ret = i;
	i = put(props, i, lim, ID_NULL, 0);
	return i < 0 ? -1 : ret;
}

int vdodec_jpeg_out_props(struct video_properties_t *props, const VDODEC_JPEG_RESULT *r)
{
	int lim = prop_limit(props, MAX_PROCESS_PROPERTIES), i = 0, ret;

	if (!props->p)
		return VDODEC_ERR_NO_PROP;
	i = put(props, i, lim, ID_DST_FMT, vdodec_vpd_buf_type(r->yuv_fmt));
	i = put(props, i, lim, ID_DST_DIM, r->uiWidth << 16 | (r->uiHeight & 0xffff));
	i = put(props, i, lim, ID_DST_BG_DIM, ALIGN16(r->uiWidth) << 16 | (ALIGN16(r->uiHeight) & 0xffff));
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
	s->max_dim.w = 4096;
	s->max_dim.h = 4096;
	s->first_align.w = h265 ? 64 : 16;
	s->first_align.h = h265 ? 64 : 16;
	s->extra_align.w = 16;
	s->extra_align.h = 16;
	s->first_out_buf_addr_align = h265 ? 32 : 16;
	s->extra_out_buf_addr_align = 16;
	s->mbinfo_buf_addr_align = 16;
	s->out_buf_fmt[0] = vdodec_vpd_buf_type(h265 ? 7 : 4);
	s->out_buf_fmt[1] = vdodec_vpd_buf_type(4);
}

void vdodec_fill_hw_spec(KFLOW_VIDEODEC_HW_SPEC_INFO *spec)
{
	memset(spec, 0, sizeof(*spec));
	fill_h26x(&spec->h264, 0);
	fill_h26x(&spec->h265, 1);
	spec->h26x.in_bs_buf_addr_align = 4;
	spec->jpeg.min_dim.w = 64;
	spec->jpeg.min_dim.h = 64;
	spec->jpeg.max_dim.w = 4096;
	spec->jpeg.max_dim.h = 4096;
	spec->jpeg.align.w = 16;
	spec->jpeg.align.h = 16;
	spec->jpeg.in_bs_buf_addr_align = 4;
	spec->jpeg.out_buf_addr_align = 4;
	spec->jpeg.out_buf_fmt = vdodec_vpd_buf_type(8);
}
