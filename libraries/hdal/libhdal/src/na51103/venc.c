// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: the video encoder (H.264 / H.265 on the h26x engine, JPEG).
 *
 * /dev/videoenc tells the engine limits (GET_HW_SPEC_INFO) and default
 * parameters, takes the reference buffers (hd_common_mem_init) and counts
 * the paths' em fds (FD_OPEN / FD_CLOSE). A path gets an em fd of each
 * encoder type and two result queues at open.
 *
 * Bound: a running encode line ends at a dataout; VPD_POLL says when it
 * holds bitstreams, VPD_GET_COPY_MULTI_DOUT copies them out and finishes
 * them, VPD_PULL_OUT_BUFFER hands one out by address until
 * VPD_RELEASE_OUT_BUFFER. Unbound: USR_PROC_TRIGGER_ADV_ENCODE encodes one
 * picture into a bitstream buffer, USR_PROC_RECV_DATA_ADV_ENC returns it.
 *
 * Structure layouts (kapi.h): AArch32 vpd v2.132, the boards' vendor
 * library's (a buffer description is 60 bytes, a dataout bitstream
 * description 168); AArch64 vpd v2.136 (88 and 200). The H.26x settings
 * travel as an h26x_param_set (468 / 480 bytes, version 0x20200120): built
 * here for the graph's encoder entity and the trigger.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

/* ---- /dev/videoenc ---- */

/* the rotation part of an HD_VIDEO_DIR (the low bits are the mirrors) */
#define ROT_MASK		0x01ff0000u

#define H26X_PARAM_ROW_RC	11
#define H26X_PARAM_AQ		12

static struct {
	int fd;
	uint32_t spec[72];		/* GET_HW_SPEC_INFO, 288 bytes */
	int spec_valid;
	unsigned int ref_id;		/* reference buffers handed to the encoder */
} venc = { .fd = -1 };

static int venc_fd(void)
{
	if (venc.fd < 0)
		venc.fd = hd_sys_open("/dev/videoenc", O_RDWR);
	return venc.fd;
}

HD_RESULT hd_chip_venc_init(void)
{
	if (venc_fd() < 0) {
		HDAL_ERR("/dev/videoenc: %s", strerror(errno));
		return HD_ERR_SYS;
	}
	memset(venc.spec, 0, sizeof(venc.spec));
	venc.spec_valid = hd_chip_ioctl(venc.fd, KFLOW_VIDEOENC_IOC_GET_HW_SPEC, venc.spec, 0) == 0 &&
			  venc.spec[2] && venc.spec[3];
	if (!venc.spec_valid)
		HDAL_LOG("the encoder does not tell its limits (GET_HW_SPEC_INFO): not checked");
	return HD_OK;
}

void hd_chip_venc_uninit(void)
{
	hd_sys_close(venc.fd);
	venc.fd = -1;
}

/*
 * HD_COMMON_MEM_ENC_REF_POOL: each block is a reference buffer of the H.26x
 * encoder (H26X_ENC_IOC_SET_BUFFER_INFO {id, chip, pa, size, ddr}); not a
 * vpd pool. Ids count up over the process, as the vendor library's.
 */
HD_RESULT nvt_venc_ref_pool(const HD_COMMON_MEM_POOL_INFO *p, unsigned int chip)
{
	unsigned int k;

	if (venc_fd() < 0)
		return HD_ERR_NG;
	for (k = 0; k < p->blk_cnt; k++) {
		h26x_ref_buffer_t b;

		memset(&b, 0, sizeof(b));
		b.buf_id = ++venc.ref_id;
		b.chip_id = chip;
		b.addr_pa = p->start_addr + (UINTPTR)k * p->blk_size;
		b.size = p->blk_size;
		b.ddr_no = p->ddr_id;
		if (hd_chip_ioctl(venc.fd, H26X_ENC_IOC_SET_BUFFER_INFO, &b, 0) < 0) {
			HDAL_ERR("encoder reference buffer %u: %s", k, strerror(errno));
			return HD_ERR_NG;
		}
	}
	return HD_OK;
}

/* the encoder's info buffers (an extended pool named HD_COMMON_MEM_ENC_INFO_POOL...): one a block */
HD_RESULT nvt_venc_info_pool(const HD_COMMON_MEM_POOL_INFO *p, unsigned int chip)
{
	unsigned int k;

	if (venc_fd() < 0)
		return HD_ERR_NG;
	for (k = 0; k < p->blk_cnt; k++) {
		h26x_info_buffer_t b;

		memset(&b, 0, sizeof(b));
		b.chip_id = chip;
		b.addr_pa = (unsigned int)(p->start_addr + (UINTPTR)k * p->blk_size);
		b.size = p->blk_size;
		if (hd_chip_ioctl(venc.fd, H26X_ENC_IOC_SET_INFO_BUFFER_INFO, &b, 0) < 0) {
			HDAL_ERR("encoder info buffer %u: %s", k, strerror(errno));
			return HD_ERR_NG;
		}
	}
	return HD_OK;
}

/* default ROW_RC / AQ: what the encoder starts with (GET_H26X_PARAM) */
static void h26x_default(int fd, unsigned int id, void *dst, size_t n)
{
	uint32_t a[42];

	memset(a, 0, sizeof(a));
	a[0] = fd;
	a[1] = id;
	if (venc_fd() >= 0 && hd_chip_ioctl(venc.fd, KFLOW_VIDEOENC_IOC_GET_H26X_PARAM, a, 0) == 0)
		memcpy(dst, &a[2], n);
}

HD_RESULT hd_chip_venc_open(unsigned int dev, unsigned int port, struct hd_enc_cfg *c)
{
	uint32_t fds[2];

	c->h26x_fd = hd_chip_usr_fd(0x31, dev, 0, port);
	c->jpeg_fd = hd_chip_usr_fd(0x33, dev, 0, port);
	if (!c->h26x_fd || !c->jpeg_fd || hd_chip_usr_queue(&c->queue) < 0 || hd_chip_usr_queue(&c->osg_queue) < 0)
		goto fail;
	fds[0] = c->h26x_fd;
	fds[1] = c->jpeg_fd;
	if (venc_fd() < 0 || hd_chip_ioctl(venc.fd, KFLOW_VIDEOENC_IOC_FD_OPEN, fds, 0) < 0) {
		HDAL_ERR("/dev/videoenc FD_OPEN: %s", strerror(errno));
		goto fail;
	}
	h26x_default(c->h26x_fd, H26X_PARAM_ROW_RC, &c->row_rc, sizeof(c->row_rc));
	h26x_default(c->h26x_fd, H26X_PARAM_AQ, &c->aq, 70);
	return HD_OK;
fail:
	hd_chip_usr_queue_free(c->queue);
	hd_chip_usr_queue_free(c->osg_queue);
	c->h26x_fd = c->jpeg_fd = 0;
	c->queue = c->osg_queue = 0;
	return HD_ERR_SYS;
}

void hd_chip_venc_close(struct hd_enc_cfg *c)
{
	uint32_t fds[2] = { c->h26x_fd, c->jpeg_fd };

	hd_chip_usr_stop(c->jpeg_fd, 0);
	hd_chip_usr_stop(c->h26x_fd, 0);
	if (venc.fd >= 0 && (fds[0] || fds[1]))
		hd_chip_ioctl(venc.fd, KFLOW_VIDEOENC_IOC_FD_CLOSE, fds, 0);
	hd_chip_usr_queue_free(c->queue);
	hd_chip_usr_queue_free(c->osg_queue);
	c->h26x_fd = c->jpeg_fd = 0;
	c->queue = c->osg_queue = 0;
}

/* the encode size: IN, turned for a 90 / 270 degree rotation */
static void enc_dim(const struct hd_enc_cfg *c, UINT32 *w, UINT32 *h)
{
	UINT32 rot = (UINT32)c->in.dir & ROT_MASK;

	*w = c->in.dim.w;
	*h = c->in.dim.h;
	if (rot == HD_VIDEO_DIR_ROTATE_90 || rot == HD_VIDEO_DIR_ROTATE_270) {
		*w = c->in.dim.h;
		*h = c->in.dim.w;
	}
}

/*
 * The engine's limits for the codec: size range, input formats (a bit per
 * vpd buffer type), size alignment (YUV420 or the others); as
 * GET_HW_SPEC_INFO tells them. Without that answer (the boards' own vendor
 * kflow_videoenc does not know the call), nothing is checked.
 */
HD_RESULT hd_chip_venc_check_in(const struct hd_enc_cfg *c)
{
	const uint32_t *s = venc.spec;
	unsigned int lim, fmts, al, t = nvt_buf_type(c->in.pxl_fmt);
	UINT32 w, h;

	if (!(c->set & HD_ENC_SET_IN) || !(c->set & HD_ENC_SET_OUT)) {
		HDAL_ERR("HD_VIDEOENC_PARAM_IN and _OUT_ENC_PARAM must be set");
		return HD_ERR_PARAM;
	}
	if (!venc.spec_valid || c->out.codec_type == HD_CODEC_TYPE_RAW)
		return HD_OK;
	enc_dim(c, &w, &h);
	switch (c->out.codec_type) {
	case HD_CODEC_TYPE_H264: lim = 0; fmts = 0x40 / 4; al = 0x10 / 4; break;
	case HD_CODEC_TYPE_H265: lim = 0x20 / 4; fmts = 0x40 / 4; al = 0x30 / 4; break;
	case HD_CODEC_TYPE_JPEG: lim = 0xb0 / 4; fmts = 0x9c / 4; al = 0xc0 / 4; break;
	default: return HD_ERR_PARAM;
	}
	if (!s[lim + 2] || !s[lim + 3])
		return HD_OK;	/* this codec's limits are not told (open kflow_videoenc: JPEG's lie elsewhere) */
	if (w < s[lim] || w > s[lim + 2] || h < s[lim + 1] || h > s[lim + 3]) {
		HDAL_ERR("encode size %ux%u out of %ux%u..%ux%u", (unsigned)w, (unsigned)h, s[lim], s[lim + 1],
			 s[lim + 2], s[lim + 3]);
		return HD_ERR_PARAM;
	}
	if (!t || t > 0x98 || !(s[fmts + t / 32] & (1u << (t % 32)))) {
		HDAL_ERR("format %#x not encodable", (unsigned)c->in.pxl_fmt);
		return HD_ERR_PARAM;
	}
	if ((UINT32)c->in.pxl_fmt != HD_VIDEO_PXLFMT_YUV420)
		al += 2;
	if ((s[al] > 1 && w % s[al]) || (s[al + 1] > 1 && h % s[al + 1])) {
		HDAL_ERR("encode size %ux%u not a multiple of %ux%u", (unsigned)w, (unsigned)h, s[al], s[al + 1]);
		return HD_ERR_PARAM;
	}
	return HD_OK;
}

/* ---- the H.26x parameter set ---- */

#define H26X_PARAM_VER		0x20200120
/* an offset in the set from slice_split on (AArch64: 12 bytes further) */
#define T(o)			((o) + H26X_SET_TAIL)

static void put32(unsigned char *b, unsigned int off, uint32_t v)
{
	memcpy(b + off, &v, 4);
}

static void put16(unsigned char *b, unsigned int off, uint16_t v)
{
	memcpy(b + off, &v, 2);
}

static unsigned int rotate_of(HD_VIDEO_DIR dir)
{
	switch ((UINT32)dir & ROT_MASK) {
	case HD_VIDEO_DIR_ROTATE_180: return 3;
	case HD_VIDEO_DIR_ROTATE_270: return 1;
	case HD_VIDEO_DIR_ROTATE_90: return 2;
	default: return 0;
	}
}

/* the rate control as the kernel wants it, field by field (a gap keeps its fill) */
static void put_rc(unsigned char *b, const HD_H26XENC_RATE_CONTROL2 *rc)
{
	const HD_H26XENC_CBR2 *c = &rc->cbr;
	unsigned int o = 96, i;

	put32(b, 92, rc->rc_mode);
	if (rc->rc_mode == HD_RC_MODE_FIX_QP) {
		put32(b, 96, rc->fixqp.frame_rate_base);
		put32(b, 100, rc->fixqp.frame_rate_incr);
		b[104] = rc->fixqp.fix_i_qp;
		b[105] = rc->fixqp.fix_p_qp;
		return;
	}
	if (rc->rc_mode != HD_RC_MODE_CBR && rc->rc_mode != HD_RC_MODE_VBR) {
		/* EVBR (and anything else): the stored words as they are */
		memcpy(b + 96, (const char *)rc + 4, 19 * 4);
		return;
	}
	put32(b, o, c->bitrate);
	put32(b, o + 4, c->frame_rate_base);
	put32(b, o + 8, c->frame_rate_incr);
	b[o + 12] = c->init_i_qp;
	b[o + 13] = c->max_i_qp;
	b[o + 14] = c->min_i_qp;
	b[o + 15] = c->init_p_qp;
	b[o + 16] = c->max_p_qp;
	b[o + 17] = c->min_p_qp;
	put32(b, o + 20, c->static_time);
	put32(b, o + 24, (uint32_t)c->ip_weight);
	o += 28;
	if (rc->rc_mode == HD_RC_MODE_VBR) {
		const HD_H26XENC_VBR2 *v = &rc->vbr;
		const uint32_t tail[7] = { v->change_pos, v->key_p_period, (uint32_t)v->kp_weight,
					   (uint32_t)v->p2_weight, (uint32_t)v->p3_weight, (uint32_t)v->lt_weight,
					   (uint32_t)v->motion_aq_str };

		for (i = 0; i < 7; i++)
			put32(b, o + 4 * i, tail[i]);
		put32(b, o + 28, v->max_frame_size);
	} else {
		const uint32_t tail[7] = { c->key_p_period, (uint32_t)c->kp_weight, (uint32_t)c->p2_weight,
					   (uint32_t)c->p3_weight, (uint32_t)c->lt_weight,
					   (uint32_t)c->motion_aq_str, c->max_frame_size };

		for (i = 0; i < 7; i++)
			put32(b, o + 4 * i, tail[i]);
	}
}

/*
 * The h26x_param_set of a path into b (H26X_SET_SIZE bytes, already filled with
 * 0xfe for a graph entity, 0 for a trigger): what the application set,
 * each block with its update_mask bit; w, h, fmt the source. The graph's
 * entity needs IN, OUT and the rate control; a trigger sends what is set.
 */
void nvt_venc_h26x_params(unsigned char *b, const struct hd_enc_cfg *c, UINT32 w, UINT32 h, HD_VIDEO_PXLFMT fmt)
{
	const HD_H26X_CONFIG *f = &c->out.h26x;
	uint32_t mask = 0x1, i;

	put32(b, 0, H26X_PARAM_VER);
	if (c->set & HD_ENC_SET_OUT)
		put32(b, 8, c->out.codec_type);
	/* the source's lines: a compressed (SCE / NVX) 4:2:0 picture is 3/4 a line */
	if ((UINT32)fmt == HD_VIDEO_PXLFMT_YUV420_NVX3) {
		uint32_t l = HD_ALIGN_UP(HD_ALIGN_UP(w, 32) * 3 / 4, 16);

		put32(b, 12, l);
		put32(b, 16, l);
		put32(b, 20, l * h);
	} else {
		put32(b, 12, w);
		put32(b, 16, w);
		put32(b, 20, w * h);
	}
	if (c->set & HD_ENC_SET_OUT) {
		mask |= 0x2;
		put32(b, 24, f->gop_num);
		b[28] = (unsigned char)f->chrm_qp_idx;
		b[29] = (unsigned char)f->sec_chrm_qp_idx;
		put32(b, 32, f->ltr_interval);
		put32(b, 36, f->ltr_pre_ref);
		put32(b, 40, f->gray_en);
		b[44] = rotate_of(c->in.dir);
		put32(b, 48, f->source_output);
		put32(b, 52, f->profile);
		put32(b, 56, f->level_idc);
		put32(b, 60, f->svc_layer);
		put32(b, 64, f->entropy_mode);
	}
	if (c->set & HD_ENC_SET_VUI) {
		mask |= 0x4;
		b[68] = c->vui.vui_en;
		put32(b, 72, c->vui.sar_width);
		put32(b, 76, c->vui.sar_height);
		b[80] = c->vui.matrix_coef;
		b[81] = c->vui.transfer_characteristics;
		b[82] = c->vui.colour_primaries;
		b[83] = c->vui.video_format;
		b[84] = c->vui.color_range;
		b[85] = (unsigned char)c->vui.timing_present_flag;
	}
	if (c->set & HD_ENC_SET_DEBLOCK) {
		mask |= 0x8;
		b[88] = c->deblock.dis_ilf_idc;
		b[89] = (unsigned char)c->deblock.db_alpha;
		b[90] = (unsigned char)c->deblock.db_beta;
	}
	if (c->set & HD_ENC_SET_RC) {
		mask |= 0x10;
		put_rc(b, &c->rc);
	}
	if (c->set & HD_ENC_SET_USR_QP) {
		mask |= 0x20;
		kulong a = c->usr_qp.qp_map_addr;

		put32(b, H26X_SET_USR_QP, c->usr_qp.enable);
		memcpy(b + H26X_SET_QP_MAP, &a, sizeof(a));
	}
	if (c->set & HD_ENC_SET_SLICE) {
		mask |= 0x40;
		put32(b, T(180), c->slice.enable);
		put32(b, T(184), c->slice.slice_row_num);
	}
	if (c->set & HD_ENC_SET_GDR) {
		mask |= 0x200;
		put32(b, T(188), c->gdr.enable);
		put32(b, T(192), c->gdr.period);
		put32(b, T(196), c->gdr.number);
	}
	if (c->set & HD_ENC_SET_ROI) {
		mask |= 0x400;
		for (i = 0; i < HD_H26XENC_ROI_WIN_COUNT; i++) {
			const HD_H26XENC_ROI_WIN *r = &c->roi.st_roi[i];
			unsigned int o = T(200) + 16 * i;

			put32(b, o, r->enable);
			put16(b, o + 4, r->rect.x);
			put16(b, o + 6, r->rect.y);
			put16(b, o + 8, r->rect.w);
			put16(b, o + 10, r->rect.h);
			b[o + 12] = r->mode;
			b[o + 13] = (unsigned char)r->qp;
		}
	}
	if (c->set & HD_ENC_SET_ROW_RC) {
		const HD_H26XENC_ROW_RC *r = &c->row_rc;

		mask |= 0x800;
		put32(b, T(360), r->enable);
		b[T(364)] = r->i_qp_range;
		b[T(365)] = r->i_qp_step;
		b[T(366)] = r->p_qp_range;
		b[T(367)] = r->p_qp_step;
		b[T(368)] = r->min_i_qp;
		b[T(369)] = r->max_i_qp;
		b[T(370)] = r->min_p_qp;
		b[T(371)] = r->max_p_qp;
	}
	if (c->set & HD_ENC_SET_AQ) {
		const HD_H26XENC_AQ *a = &c->aq;

		mask |= 0x1000;
		put32(b, T(372), a->enable);
		b[T(376)] = a->i_str;
		b[T(377)] = a->p_str;
		b[T(378)] = (unsigned char)a->max_delta_qp;
		b[T(379)] = (unsigned char)a->min_delta_qp;
		b[T(380)] = a->depth;
		for (i = 0; i < HD_H26XENC_AQ_MAP_TABLE_NUM; i++)
			put16(b, T(382) + 2 * i, (uint16_t)a->thd_table[i]);
	}
	put32(b, 4, mask);
}

/* ---- bitstream descriptions ---- */

/*
 * The packs of an encoded picture at base (len bytes): JPEG one; H.26x the
 * VPS, SPS and PPS when present (offset -1: absent), then the slices
 * (slice_type: the NAL type of the picture's slices).
 */
static HD_RESULT fill_packs(HD_VIDEO_BS_DATA *pk, UINT32 *num, HD_VIDEO_CODEC codec, UINTPTR base, UINT32 len,
			    uint32_t sps, uint32_t pps, uint32_t vps, uint32_t bs, unsigned int slice_type)
{
	int h265 = codec == HD_CODEC_TYPE_H265, n = 0;

	if (codec != HD_CODEC_TYPE_H264 && codec != HD_CODEC_TYPE_H265) {
		pk[0].pack_type.jpeg_type = JPEG_PACK_TYPE_PIC;
		pk[0].phy_addr = base;
		pk[0].size = len;
		*num = 1;
		return HD_OK;
	}
	if (bs == 0xffffffffu || bs > len || (sps == 0xffffffffu) != (pps == 0xffffffffu))
		return HD_ERR_NG;
	if (vps != 0xffffffffu && sps != 0xffffffffu) {
		pk[n].pack_type.h265_type = H265_NALU_TYPE_VPS;
		pk[n].phy_addr = base + vps;
		pk[n].size = sps - vps;
		n++;
	}
	if (sps != 0xffffffffu) {
		if (h265)
			pk[n].pack_type.h265_type = H265_NALU_TYPE_SPS;
		else
			pk[n].pack_type.h264_type = H264_NALU_TYPE_SPS;
		pk[n].phy_addr = base + sps;
		pk[n].size = pps - sps;
		n++;
		if (h265)
			pk[n].pack_type.h265_type = H265_NALU_TYPE_PPS;
		else
			pk[n].pack_type.h264_type = H264_NALU_TYPE_PPS;
		pk[n].phy_addr = base + pps;
		pk[n].size = bs - pps;
		n++;
	}
	pk[n].pack_type.h264_type = slice_type;
	pk[n].phy_addr = base + bs;
	pk[n].size = len - bs;
	*num = n + 1;
	return HD_OK;
}

/* the kernel's slice type (0 P, 2 I, 4 key P) as HDAL's frame type */
static HD_FRAME_TYPE frame_type(uint32_t t)
{
	return t == 0 ? HD_FRAME_TYPE_P : t == 2 ? HD_FRAME_TYPE_I : HD_FRAME_TYPE_KP;
}

static unsigned int slice_nal(HD_VIDEO_CODEC codec, HD_FRAME_TYPE t)
{
	if (t != HD_FRAME_TYPE_I)
		return 1;
	return codec == HD_CODEC_TYPE_H265 ? H265_NALU_TYPE_IDR : H264_NALU_TYPE_IDR;
}

/* what a dataout bitstream description says, common to pull and recv */
static void bs_info(HD_VIDEOENC_BS *b, HD_VIDEO_CODEC codec, const vpd_dout_bs_t *k)
{
	b->sign = MAKEFOURCC('V', 'S', 'T', 'M');
	b->vcodec_format = codec;
	b->timestamp = (UINT64)k->timestamp[1] << 32 | k->timestamp[0];
	b->frame_type = frame_type(k->bitstream_type);
	b->svc_layer_type = k->svc_layer_type;
	b->qp = k->qp;
	b->evbr_state = k->evbr_state;
	b->motion_ratio = k->motion_ratio;
	b->psnr_info.y_mse = k->psnr[0];
	b->psnr_info.u_mse = k->psnr[1];
	b->psnr_info.v_mse = k->psnr[2];
	if (codec == HD_CODEC_TYPE_H265)
		memcpy(&b->blk_info, k->cu, sizeof(k->cu));
	else if (codec == HD_CODEC_TYPE_H264)
		memcpy(&b->blk_info, k->mb, sizeof(k->mb));
}

/* ---- bound: the dataout of a running line ---- */

#define PULL_HANDLE_SIGN	MAKEFOURCC('P', 'U', 'B', 'S')

/* what release_out_buf gives back: the kernel's description of the pulled bitstream */
struct pull_handle {
	uint32_t sign;
	vpd_dout_t dout;
	/* the release number says a VG buffer's size: room for what a kernel may read past the dout */
	unsigned char room[sizeof(vpd_vg_buffer_t) - sizeof(vpd_dout_t) + 8];
};

static HD_RESULT kerr(int r, int err)
{
	if (r >= 0)
		return HD_OK;
	if (err == EINTR)		/* errno 4: nothing in time */
		return HD_ERR_TIMEDOUT;
	return HD_ERR_SYS;
}

HD_RESULT hd_chip_venc_poll(const struct hd_enc_line *l, HD_VIDEOENC_POLL_LIST *p, unsigned int n, INT32 wait_ms)
{
	vpd_poll_obj_t *o;
	vpd_poll_t h;
	unsigned int i, usable = 0;
	int r;

	o = calloc(n ? n : 1, sizeof(*o));
	if (!o)
		return HD_ERR_NOMEM;
	for (i = 0; i < n; i++) {
		if (l[i].graph_id < 0)
			continue;
		o[i].channel_fd.line_idx = l[i].line_idx;
		o[i].channel_fd.id = l[i].graph_id;
		o[i].event = 1;
		usable++;
	}
	if (!usable) {
		free(o);
		return HD_ERR_SYS;
	}
	memset(&h, 0, sizeof(h));
	h.timeout_ms = wait_ms;
	h.nr_poll = n;
	h.poll_objs = (kulong)(uintptr_t)o;
	r = hd_chip_ioctl(g_nvt.vpd_fd, VPD_POLL, &h, 0);
	if (r < 0) {
		HD_RESULT e = kerr(r, errno);

		free(o);
		return e;
	}
	for (i = 0; i < n; i++) {
		if (o[i].r_event == 1) {
			p[i].revent.event = TRUE;
			p[i].revent.bs_size = o[i].r_bs_len;
			p[i].revent.frame_type = o[i].r_keyframe == 1 ? HD_FRAME_TYPE_I : HD_FRAME_TYPE_P;
		} else {
			p[i].revent.event = FALSE;
			p[i].revent.bs_size = 0;
		}
	}
	free(o);
	return HD_OK;
}

HD_RESULT hd_chip_venc_recv(const struct hd_enc_line *l, HD_VIDEOENC_RECV_LIST *rl, unsigned int n)
{
	vpd_multi_dout_t *m;
	vpd_get_copy_multi_bs_t h;
	unsigned int i, used = 0, same = 1;
	int r, first = 0;

	m = calloc(n ? n : 1, sizeof(*m));
	if (!m)
		return HD_ERR_NOMEM;
	for (i = 0; i < n; i++) {
		vpd_dout_t *d = &m[i].dout;

		if (l[i].graph_id < 0)
			continue;
		d->channel_fd.line_idx = l[i].line_idx;
		d->channel_fd.id = l[i].graph_id;
		d->bs_buf_len = rl[i].user_bs.user_buf_size;
		d->bs_buf = (kulong)(uintptr_t)rl[i].user_bs.p_user_buf;
		d->retval = -1;
	}
	memset(&h, 0, sizeof(h));
	h.nr_bs = n;
	h.multi_bs = (kulong)(uintptr_t)m;
	r = nvt_vpd_ioctl(VPD_GET_COPY_MULTI_DOUT, &h, 0);
	if (r < 0) {
		free(m);
		return HD_ERR_NG;
	}
	/* every entry failed the same way: the call fails (the vendor's) */
	for (i = 0; i < n; i++) {
		int32_t ret = m[i].dout.retval;

		if (l[i].graph_id < 0)
			continue;
		if (used++ && ret != first)
			same = 0;
		if (used == 1)
			first = ret;
	}
	if (used && same && first < 0) {
		free(m);
		return HD_ERR_NG;
	}
	for (i = 0; i < n; i++) {
		const vpd_dout_t *d = &m[i].dout;
		const vpd_dout_bs_t *k = &d->bs;
		HD_VIDEOENC_USER_BS *u = &rl[i].user_bs;
		uint32_t j;
		HD_VIDEOENC_BS b;
		HD_VIDEO_CODEC codec;

		if (l[i].graph_id < 0) {
			rl[i].retval = -1;
			continue;
		}
		rl[i].retval = d->retval;
		if (d->retval < 0) {
			u->user_buf_size = k->bs_len;	/* -2: the size needed */
			continue;
		}
		/* the codec the path encodes (the kernel's word says only H.264 or not) */
		codec = l[i].codec;
		memset(&b, 0, sizeof(b));
		bs_info(&b, codec, k);
		if (fill_packs(b.video_pack, &b.pack_num, codec, (UINTPTR)u->p_user_buf, k->bs_len, k->sps_offset,
			       k->pps_offset, k->vps_offset, k->bs_offset, slice_nal(codec, b.frame_type)) != HD_OK) {
			rl[i].retval = -1;
			continue;
		}
		u->sign = b.sign;
		u->p_next = NULL;
		u->vcodec_format = codec;
		u->pack_num = b.pack_num;
		u->timestamp = b.timestamp;
		u->frame_type = b.frame_type;
		u->svc_layer_type = b.svc_layer_type;
		for (j = 0; j < VENC_USER_BS_PACK_MAX; j++) {
			u->video_pack[j].pack_type = b.video_pack[j].pack_type;
			u->video_pack[j].user_buf_addr = b.video_pack[j].phy_addr;
			u->video_pack[j].size = b.video_pack[j].size;
		}
		u->psnr_info = b.psnr_info;
		u->blk_info = b.blk_info;
		u->newbs_flag = k->new_bs & 0xd8;
		u->qp = b.qp;
		u->evbr_state = k->evbr_state != 0;
		for (j = 0; j < 4; j++)
			u->slice_offset[j] = (UINT16)k->slice_offset[j];
		u->motion_ratio = b.motion_ratio;
	}
	free(m);
	return HD_OK;
}

HD_RESULT hd_chip_venc_pull(const struct hd_enc_line *l, HD_VIDEOENC_BS *b, INT32 wait_ms)
{
	vpd_pull_t p;
	vpd_dout_bs_t k;
	struct pull_handle *hnd;
	HD_RESULT ret;
	int r;

	memset(&p, 0, sizeof(p));
	p.channel_fd.line_idx = l->line_idx;
	p.channel_fd.id = l->graph_id;
	p.timeout_ms = wait_ms;
	r = nvt_vpd_ioctl(VPD_PULL_OUT_BUFFER, &p, sizeof(p));
	if (r < 0)
		return errno == EINTR ? HD_ERR_TIMEDOUT : HD_ERR_NG;
	/* the description up to motion_ratio (its addresses zero) */
	memset(&k, 0, sizeof(k));
	memcpy(&k, p.bs, sizeof(p.bs));
	hnd = calloc(1, sizeof(*hnd));
	if (!hnd)
		return HD_ERR_NOMEM;
	hnd->sign = PULL_HANDLE_SIGN;
	hnd->dout = p.dout;
	memset(b, 0, sizeof(*b));
	bs_info(b, l->codec, &k);
	b->ddr_id = p.ddr_id;
	b->p_next = (HD_METADATA *)hnd;
#if !KAPI_LP64
	/* v2.133: a bitstream that wrapped round its buffer comes in two parts; the first is given */
	if (p.bs2_len) {
		static int told;

		if (!told++)
			HDAL_LOG("pull_out_buf: a bitstream in two parts (%u + %u bytes): the first only",
				 p.bs_len, p.bs2_len);
	}
#endif
	ret = fill_packs(b->video_pack, &b->pack_num, l->codec, p.bs_pa, p.bs_len, k.sps_offset, k.pps_offset,
			 k.vps_offset, k.bs_offset, slice_nal(l->codec, b->frame_type));
	if (ret != HD_OK || !b->video_pack[0].phy_addr) {
		/* not usable: finished at once */
		nvt_vpd_ioctl(VPD_RELEASE_OUT_BUFFER, &hnd->dout, sizeof(hnd->dout));
		free(hnd);
		b->p_next = NULL;
		return HD_ERR_NG;
	}
	return HD_OK;
}

HD_RESULT hd_chip_venc_release(HD_VIDEOENC_BS *b)
{
	struct pull_handle *hnd = (struct pull_handle *)b->p_next;

	if (!hnd || hnd->sign != PULL_HANDLE_SIGN)
		return HD_ERR_NOT_AVAIL;
	if (nvt_vpd_ioctl(VPD_RELEASE_OUT_BUFFER, &hnd->dout, sizeof(hnd->dout)) < 0)
		return HD_ERR_NG;
	hnd->sign = 0;
	free(hnd);
	b->p_next = NULL;
	return HD_OK;
}

HD_RESULT hd_chip_venc_keyframe(const struct hd_enc_line *l)
{
	vpd_channel_fd_t ch;

	memset(&ch, 0, sizeof(ch));
	ch.line_idx = l->line_idx;
	ch.id = l->graph_id;
	return hd_chip_ioctl(g_nvt.vpd_fd, VPD_REQUEST_KEYFRAME, &ch, 0) < 0 ? HD_ERR_NG : HD_OK;
}

/* ---- unbound: user triggers ---- */

#define ENC_BS_POOL			"enc_cap_out_ddr0"

HD_RESULT hd_chip_venc_status(const struct hd_enc_cfg *c, UINT32 *left, UINT32 *done)
{
	UINT32 dti;

	/* the H.26x fd even for JPEG, as the vendor library */
	return hd_chip_usr_status(c->h26x_fd, c->queue, left, done, &dti);
}

HD_RESULT hd_chip_venc_push(struct hd_enc_cfg *c, const HD_VIDEO_FRAME *f, HD_VIDEOENC_BS *bs)
{
	usr_trigger_enc_t t;
	unsigned char *u = t.param;
	HD_VIDEO_CODEC codec = c->out.codec_type;
	UINT32 w = f->dim.w, h = f->dim.h, rot = (UINT32)c->in.dir & ROT_MASK, out_size, in_size;
	unsigned int out_ddr = 0, enc_type;
	UINTPTR out_pa, user = 0;
	int own = 0;

	enc_type = codec <= HD_CODEC_TYPE_H265 ? (unsigned int)codec : HD_CODEC_TYPE_H264;
	if (rot == HD_VIDEO_DIR_ROTATE_90 || rot == HD_VIDEO_DIR_ROTATE_270) {
		w = f->dim.h;
		h = f->dim.w;
	}
	in_size = hd_frame_size(f->dim.w, f->dim.h, f->pxlfmt);
	if (!in_size)
		return HD_ERR_PARAM;
	if (bs && bs->video_pack[0].phy_addr) {
		out_ddr = bs->ddr_id;
		out_pa = bs->video_pack[0].phy_addr;
		out_size = bs->video_pack[0].size;
		user = bs->blk;
	} else {
		/* a bitstream buffer of 0.3 bytes a pixel, given back by release_out_buf */
		out_size = HD_ALIGN_UP(f->dim.w * f->dim.h * 60 / 200, 4096);
		if (hd_mem_alloc_blk(ENC_BS_POOL, out_size, 0, &out_pa) < 0)
			return HD_ERR_NOMEM;
		own = 1;
	}
	memset(&t, 0, sizeof(t));
	t.fd = enc_type ? c->h26x_fd : c->jpeg_fd;
	t.in.ddr_id = f->ddr_id;
	t.in.addr_pa = f->phy_addr[0];
	t.in.size = in_size;
	t.out.ddr_id = out_ddr;
	t.out.addr_pa = out_pa;
	t.out.size = out_size;
	/* the picture: vpd type, size, time stamp, path */
	t.info.type = nvt_buf_type(f->pxlfmt);
	t.info.w = w;
	t.info.h = h;
	t.info.timestamp = f->timestamp;
	t.info.pathid = f->reserved[0];
	t.enc_type = enc_type;
	t.src_frame_rate = 30;
	t.fps_ratio = 0x00010001;	/* 1/1 */
	if (enc_type) {
		if (c->changes != c->seen_changes) {
			c->param_ver++;
			c->seen_changes = c->changes;
		}
		nvt_venc_h26x_params(u, c, w, h, f->pxlfmt);
		put32(u, H26X_SET_PARAM_VER, c->param_ver);
	} else {
		UINT32 qw = c->in.dim.w, qh = c->in.dim.h;

		if (rot == HD_VIDEO_DIR_ROTATE_90 || rot == HD_VIDEO_DIR_ROTATE_270) {
			qw = c->in.dim.h;
			qh = c->in.dim.w;
		}
		put32(u, 0, c->out.jpeg.image_quality);
		put32(u, 4, qw);
		put32(u, 8, qh);
		put32(u, 12, rotate_of(c->in.dir));
		put32(u, 16, c->jpeg_rc.bitrate);
		put32(u, 20, c->jpeg_rc.frame_rate_base);
		put32(u, 24, c->jpeg_rc.frame_rate_incr);
		put32(u, 28, c->jpeg_rc.vbr_mode == 2 ? c->out.jpeg.image_quality : c->jpeg_rc.quality);
		put32(u, 32, c->jpeg_rc.min_quality);
		put32(u, 36, c->jpeg_rc.max_quality);
		put32(u, 40, c->jpeg_rc.vbr_mode);
	}
	t.queue_handle = c->queue;
	t.p_user_data = user;
	if (nvt_vpd_ioctl(USR_PROC_TRIGGER_ADV_ENCODE, &t, 0) < 0) {
		if (errno == ENOENT)
			HDAL_ERR("the input frame %#lx is still in use: pull its bitstream first",
				 (unsigned long)f->phy_addr[0]);
		if (own)
			hd_mem_free_blk(out_pa, 0);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_chip_venc_user_pull(struct hd_enc_cfg *c, HD_VIDEOENC_BS *b, INT32 wait_ms)
{
	usr_recv_enc_t r;
	HD_VIDEO_CODEC codec = c->out.codec_type;
	UINTPTR pa;
	HD_RESULT ret;

	if (!c->queue)
		return HD_ERR_NG;
	memset(&r, 0, sizeof(r));
	r.queue_handle = c->queue;
	r.wait_ms = wait_ms;
	if (hd_chip_ioctl(g_nvt.vpd_fd, USR_PROC_RECV_DATA_ADV_ENC, &r, 0) < 0)
		return errno == 15 ? HD_ERR_TIMEDOUT : HD_ERR_SYS;
	if (r.status != 1)
		return HD_ERR_NG;
	memset(b, 0, sizeof(*b));
	b->sign = MAKEFOURCC('V', 'S', 'T', 'M');
	b->vcodec_format = codec;
	b->ddr_id = r.ddr_id;
	b->blk = r.p_user_data;
	b->qp = r.qp;
	b->evbr_state = r.evbr_state;
	b->frame_type = frame_type(r.slice_type);
	b->svc_layer_type = r.svc_layer_type;
	b->motion_ratio = r.motion_ratio;
	memcpy(&b->psnr_info, r.psnr, sizeof(r.psnr));
	b->timestamp = r.timestamp;
	if (codec == HD_CODEC_TYPE_H265)
		memcpy(&b->blk_info, r.cu, sizeof(r.cu));
	else if (codec == HD_CODEC_TYPE_H264)
		memcpy(&b->blk_info, r.mb, sizeof(r.mb));
	pa = r.addr_pa;
	if (codec == HD_CODEC_TYPE_JPEG)
		pa += r.bs_info;	/* the JPEG data's offset in the buffer */
	ret = fill_packs(b->video_pack, &b->pack_num, codec, pa, r.bs_len, r.sps_offset, r.pps_offset,
			 r.vps_offset, r.bs_offset, slice_nal(codec, b->frame_type));
	if (ret != HD_OK)
		return ret;
	return HD_OK;
}

HD_RESULT hd_chip_venc_free_bs(const HD_VIDEOENC_BS *bs)
{
	/* the first pack starts the buffer (the sequence header or the picture at 0) */
	return hd_mem_free_blk(bs->video_pack[0].phy_addr, bs->ddr_id) < 0 ? HD_ERR_NG : HD_OK;
}

/* ---- the encoder's own stamps and masks (internal OSG) ---- */

static int venc_osd_type(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_ARGB1555: return 0;
	case HD_VIDEO_PXLFMT_ARGB8888: return 1;
	case HD_VIDEO_PXLFMT_ARGB4444: return 2;
	case HD_VIDEO_PXLFMT_RGB565: return 3;
	case HD_VIDEO_PXLFMT_I1: return 4;
	case HD_VIDEO_PXLFMT_I2: return 5;
	case HD_VIDEO_PXLFMT_I4: return 6;
	}
	return -1;
}

/*
 * Stamp idx of the channel: on with its picture and place, or off. The
 * line offset is the vendor library's: ARGB1555 two bytes a pixel, every
 * other format four.
 */
HD_RESULT hd_chip_venc_osd(const struct hd_enc_cfg *c, unsigned int idx, int enable, const HD_OSG_STAMP_IMG *img,
			   const HD_OSG_STAMP_ATTR *at)
{
	venc_osg_win_t w;
	int t = enable ? venc_osd_type(img->fmt) : 0;

	if (t < 0)
		return HD_ERR_SYS;
	memset(&w, 0, sizeof(w));
	w.fd = (uint32_t)c->h26x_fd;
	w.osg_idx = (uint8_t)idx;
	w.enable = enable != 0;
	if (enable) {
		w.grap.type = (uint8_t)t;
		w.grap.width = img->dim.w;
		w.grap.height = img->dim.h;
		w.grap.pa_addr = (uint32_t)img->p_addr;
		w.grap.line_offset = (uint16_t)(t == 0 ? (img->dim.w & 0x7ffe) * 2 : (img->dim.w & 0x3fff) * 4);
		w.disp.pos_x = (uint32_t)at->position.x;
		w.disp.pos_y = (uint32_t)at->position.y;
		w.disp.fg_alpha = (uint8_t)at->alpha;
		w.gcac.enable = at->gcac_enable;
		w.gcac.blk_w = at->gcac_blk_width;
		w.gcac.blk_h = at->gcac_blk_height;
	}
	if (c->out.codec_type == HD_CODEC_TYPE_JPEG) {
		w.fd = (uint32_t)c->jpeg_fd;
		return venc_fd() >= 0 && hd_chip_ioctl(venc.fd, JPEG_ENC_IOC_SET_OSG_WIN, &w, 0) == 0 ? HD_OK : HD_ERR_SYS;
	}
	return venc_fd() >= 0 && hd_chip_ioctl(venc.fd, H26X_ENC_IOC_SET_OSG_WIN, &w, 0) == 0 ? HD_OK : HD_ERR_SYS;
}

/*
 * Mask idx of the channel (H.26x), on or off: a mask (alpha 0..255, its
 * palette entry, SOLID inside, INVERSE outside, HOLLOW the border) or a
 * mosaic (its block size first; alpha as the vendor's: 255 - alpha).
 */
HD_RESULT hd_chip_venc_mask(const struct hd_enc_cfg *c, unsigned int idx, int enable, const HD_OSG_MASK_ATTR *m,
			    const HD_OSG_MOSAIC_ATTR *z)
{
	venc_mask_win_t w;
	const HD_UPOINT *p = z ? z->position : m->position;
	unsigned int k;
	HD_RESULT r = HD_OK;

	if (venc_fd() < 0)
		return HD_ERR_SYS;
	if (z) {
		venc_mosaic_t b = { (uint32_t)c->h26x_fd, (uint8_t)(enable ? z->mosaic_blk_w : 8),
				    (uint8_t)(enable ? z->mosaic_blk_h : 8) };

		if (hd_chip_ioctl(venc.fd, H26X_ENC_IOC_SET_MASK_MOSAIC, &b, 0) < 0)
			r = HD_ERR_SYS;
	}
	memset(&w, 0, sizeof(w));
	w.fd = (uint32_t)c->h26x_fd;
	w.mask_idx = (uint8_t)idx;
	w.enable = enable != 0;
	w.mosaic_en = z != NULL;
	if (enable) {
		HD_OSG_MASK_TYPE t = z ? z->type : m->type;

		w.line_hit_opt = t == HD_OSG_MASK_TYPE_INVERSE ? 1 : (!z && t == HD_OSG_MASK_TYPE_HOLLOW) ? 2 : 0;
		w.alpha = z ? (z->alpha < 256 ? 255 - z->alpha : 0) : (m->alpha > 255 ? 255 : m->alpha);
		for (k = 0; k < 4; k++) {
			w.pos[k][0] = p[k].x;
			w.pos[k][1] = p[k].y;
		}
		w.pal_sel = z ? 0 : (uint8_t)(m->color & 7);
	}
	if (hd_chip_ioctl(venc.fd, H26X_ENC_IOC_SET_MASK_WIN, &w, 0) < 0)
		r = HD_ERR_SYS;
	return r;
}

HD_RESULT hd_chip_venc_mask_pal(const struct hd_enc_cfg *c, HD_OSG_PALETTE_TBL *t, int set)
{
	venc_mask_pal_t p;

	if (venc_fd() < 0)
		return HD_ERR_SYS;
	memset(&p, 0, sizeof(p));
	p.fd = (uint32_t)c->h26x_fd;
	if (set) {
		memcpy(p.pal_y, t->pal_y, 8);
		memcpy(p.pal_cb, t->pal_cb, 8);
		memcpy(p.pal_cr, t->pal_cr, 8);
	}
	if (hd_chip_ioctl(venc.fd, set ? H26X_ENC_IOC_SET_MASK_PAL : H26X_ENC_IOC_GET_MASK_PAL, &p, 0) < 0)
		return HD_ERR_SYS;
	if (!set) {
		memcpy(t->pal_y, p.pal_y, 8);
		memcpy(t->pal_cb, p.pal_cb, 8);
		memcpy(t->pal_cr, p.pal_cr, 8);
	}
	return HD_OK;
}
