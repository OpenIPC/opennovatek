// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: property lists, names, fd slots, user-job conversion and the
 * capture property mapping (see em_prop.h). No kernel services beyond
 * <linux/string.h>.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#else
#include <stddef.h>
#include <string.h>
#endif
#include "em_prop.h"

#define ARRAY_LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---- property lists ---- */

int em_props_count(const struct video_properties_t *props)
{
	int i;

	if (!props || !props->p)
		return 0;
	for (i = 0; i < (int)props->max_p_num && props->p[i].id; i++)
		;
	return i;
}

struct video_property_t *em_props_find(const struct video_properties_t *props, int id, int pch)
{
	int i, n = em_props_count(props);

	for (i = 0; i < n; i++)
		if ((int)props->p[i].id == id && (pch <= 0 || (int)props->p[i].pch == pch))
			return &props->p[i];
	return NULL;
}

unsigned int em_props_value(const struct video_properties_t *props, int id, int pch)
{
	struct video_property_t *p = em_props_find(props, id, pch);

	return p ? p->value : EM_PROPERTY_NULL_VALUE;
}

int em_props_add(struct video_properties_t *props, int idx, int pch, int id, unsigned int value)
{
	if (value == EM_PROPERTY_NULL_VALUE)
		return idx;
	if (idx < 0 || idx >= (int)props->max_p_num)
		return -1;
	props->p[idx].pch = (unsigned int)pch & 0xff;
	props->p[idx].id = (unsigned int)id & 0xffffff;
	props->p[idx].value = value;
	return idx + 1;
}

void em_props_end(struct video_properties_t *props, int idx)
{
	if (idx >= 0 && idx < (int)props->max_p_num) {
		props->p[idx].pch = 0;
		props->p[idx].id = 0;
		props->p[idx].value = 0;
	}
}

int em_props_copy(struct video_properties_t *dst, const struct video_properties_t *src)
{
	int n = em_props_count(src);

	if (n > (int)dst->max_p_num)
		return -1;
	if (n)
		memcpy(dst->p, src->p, (size_t)n * sizeof(*dst->p));
	em_props_end(dst, n);
	return n;
}

/* ---- names ---- */

struct prop_name {
	unsigned short id;
	const char *name;
};

/* short names: what em reports (em_query_propertystr, /proc) */
static const struct prop_name names[] = {
	{ 0x001, "src_fmt" }, { 0x002, "src_xy" }, { 0x003, "src_dim" },
	{ 0x004, "src_bg_dim" }, { 0x005, "src_xy2" }, { 0x006, "src_dim2" },
	{ 0x007, "src_type" }, { 0x008, "src_frm_rate" },
	{ 0x100, "dst_fmt" }, { 0x101, "dst_xy" }, { 0x102, "dst_dim" },
	{ 0x103, "dst_bg_dim" }, { 0x104, "dst_xy2" }, { 0x105, "dst_dim2" },
	{ 0x106, "dst_crop_xy" }, { 0x107, "dst_crop_dim" }, { 0x108, "dup_dst_bg_dim" },
	{ 0x200, "cap_feat" }, { 0x201, "tar_frm_rate" }, { 0x202, "cap_ext_h" },
	{ 0x203, "cap_ext_v" },
	{ 0x300, "vpe_feat" }, { 0x301, "hole_xy" }, { 0x302, "hole_dim" },
	{ 0x304, "cas_scl_ratio" }, { 0x305, "cas_scl_offset" }, { 0x306, "sub_ratio_thld" },
	{ 0x307, "md_feature" }, { 0x30b, "md_region_va_high" }, { 0x30c, "md_region_va_low" },
	{ 0x30d, "md_region_size" },
#if NVT_ABI_64
	/* the aarch64 build's (usr_proc v2.17 sends it with every VPE trigger) */
	{ 0x30e, "vpe_slice" },
#endif
	{ 0x400, "frm_interlace" }, { 0x401, "fps_ratio" }, { 0x402, "flip_st" },
	{ 0x403, "flip_rot" }, { 0x404, "buf_offset" }, { 0x405, "buf_sz" },
	{ 0x406, "buf_clean" }, { 0x407, "repeat_st" }, { 0x408, "md_offset" },
	{ 0x409, "timestamp_h" }, { 0x40a, "timestamp_l" }, { 0x40b, "flow_ctrl" },
	{ 0x40c, "ts_user_flag" },
	{ 0x500, "sub_yuv" }, { 0x501, "yuv_w_thh" }, { 0x502, "ref_frm_pa" },
	{ 0x503, "ref_frm_sz" }, { 0x504, "ref_frm_va" }, { 0x505, "vps_buf_pa" },
	{ 0x506, "vps_buf_sz" }, { 0x507, "sps_buf_pa" }, { 0x508, "sps_buf_sz" },
	{ 0x509, "pps_buf_pa" }, { 0x50a, "pps_buf_sz" }, { 0x50b, "bs_hder_pa" },
	{ 0x50c, "bs_hder_sz" }, { 0x510, "poc_info" }, { 0x511, "max_ref_num" },
	{ 0x512, "yuv_range" }, { 0x513, "sub_bg_dim" }, { 0x514, "side_info_ofs" },
	{ 0x515, "side_info_size" }, { 0x516, "dec_out_mode" }, { 0x517, "sub_yuv_frac" },
	{ 0x600, "disp1_xy" }, { 0x601, "disp1_dim" }, { 0x602, "feature" },
	{ 0x700, "stream_sz" }, { 0x701, "stream_offset" }, { 0x703, "didn_mode" },
	{ 0x704, "ref_frame" }, { 0x705, "identifier" },
	{ 0x800, "enc_feature" }, { 0x801, "restart_interval" }, { 0x802, "image_quality" },
	{ 0x803, "idr_interval" }, { 0x804, "src_out_buf_pa" }, { 0x806, "vui_format_param" },
	{ 0x807, "vui_sar_param" }, { 0x809, "slice_type" }, { 0x80a, "profile" },
	{ 0x80b, "checksum" }, { 0x80c, "force_intra" }, { 0x80d, "slice_offset1" },
	{ 0x80e, "slice_offset2" }, { 0x80f, "slice_offset3" },
#if NVT_ABI_64
	/* the aarch64 build splits the kernel address in two */
	{ 0x810, "h26x_param_addr_l" }, { 0x811, "h26x_param_addr_h" },
#else
	{ 0x810, "h26x_param_addr" },
#endif
	{ 0x812, "sps_offset" }, { 0x813, "pps_offset" }, { 0x814, "vps_offset" },
	{ 0x815, "bs_offset" }, { 0x816, "svc_layer_type" }, { 0x820, "slice_offset0" },
	{ 0x830, "intra_16_mb_num" }, { 0x831, "intra_8_mb_num" }, { 0x832, "intra_4_mb_num" },
	{ 0x833, "inter_mb_num" }, { 0x834, "skip_mb_num" },
	{ 0x840, "intra_32_cu_num" }, { 0x841, "intra_16_cu_num" }, { 0x842, "intra_8_cu_num" },
	{ 0x843, "inter_64_cu_num" }, { 0x844, "inter_32_cu_num" }, { 0x845, "inter_16_cu_num" },
	{ 0x846, "skip_cu_num" }, { 0x847, "merge_cu_num" },
	{ 0x850, "psnr_y_mse" }, { 0x851, "psnr_u_mse" }, { 0x852, "psnr_v_mse" },
	{ 0x853, "qp_value" }, { 0x854, "evbr_state" }, { 0x855, "motion_ratio" },
	{ 0x900, "rc_mode" }, { 0x901, "i_qp_value" }, { 0x902, "p_qp_value" },
	{ 0x903, "rc_feature" }, { 0x904, "qp_offset" }, { 0x905, "aq" },
	{ 0x906, "evbr_qp" }, { 0x907, "bitrate" }, { 0x908, "jpeg_vbr_mode" },
	{ 0x909, "min_qp_value" }, { 0x90a, "max_qp_value" }, { 0x90b, "frame_rate_base" },
	{ 0x90c, "frame_rate_incr" },
	{ 0xc00, "au_enc_type" }, { 0xc01, "au_block_size" }, { 0xc02, "au_frm_samples" },
	{ 0xc03, "au_ch_bmp" }, { 0xc04, "au_ch_bmp2" }, { 0xc05, "au_buf_offset" },
	{ 0xc06, "au_buf_len" }, { 0xc07, "au_bs_offset" }, { 0xc08, "au_bs_len" },
	{ 0xc09, "au_sam_rate" }, { 0xc0a, "au_sam_bits" }, { 0xc0b, "au_tracks" },
	{ 0xc0c, "au_res_ratio" }, { 0xc0d, "au_video_lat" }, { 0xc0e, "au_type_len" },
	{ 0xc0f, "au_dec_type" },
	{ 0xd00, "osg_par_1" }, { 0xe00, "fdt_global_1" },
};

/* long names em also accepts (the SDK's), e.g. from usr_proc */
static const struct prop_name aliases[] = {
	{ 0x008, "src_frame_rate" }, { 0x200, "cap_feature" }, { 0x201, "target_frame_rate" },
	{ 0x202, "cap_extend_h" }, { 0x203, "cap_extend_v" }, { 0x300, "vpe_feature" },
	{ 0x30b, "md_event_pa_high" }, { 0x30c, "md_event_pa_low" }, { 0x30d, "md_event_size" },
	{ 0x400, "frame_interlace" }, { 0x402, "flip_status" }, { 0x403, "flip_rotate" },
	{ 0x405, "buf_size" }, { 0x407, "repeat_status" }, { 0x409, "timestamp_high" },
	{ 0x40a, "timestamp_low" }, { 0x40b, "flow_control" }, { 0x501, "yuv_width_threshold" },
	{ 0x502, "ref_frame_addr_pa" }, { 0x503, "ref_frame_addr_size" },
	{ 0x504, "ref_frame_addr_va" }, { 0x505, "vps_buf_addr_pa" }, { 0x506, "vps_buf_size" },
	{ 0x507, "sps_buf_addr_pa" }, { 0x508, "sps_buf_size" }, { 0x509, "pps_buf_addr_pa" },
	{ 0x50a, "pps_buf_size" }, { 0x50b, "bs_header_addr_pa" }, { 0x50c, "bs_header_size" },
	{ 0x700, "bitstream_size" }, { 0x701, "bitstream_offset" },
	{ 0xc02, "au_frame_samples" }, { 0xc03, "au_channel_bmp" }, { 0xc04, "au_channel_bmp2" },
	{ 0xc06, "au_buf_length" }, { 0xc08, "au_bs_length" }, { 0xc09, "au_sample_rate" },
	{ 0xc0a, "au_sample_bits" }, { 0xc0c, "au_resample_ratio" },
	{ 0xc0d, "au_video_latency" }, { 0xc0e, "au_type_buflen" }, { 0xd00, "osg_param_1" },
};

unsigned int em_prop_id(const char *name)
{
	int i;

	if (!name || !name[0])
		return 0;
	for (i = 0; i < ARRAY_LEN(names); i++)
		if (!strcmp(names[i].name, name))
			return names[i].id;
	for (i = 0; i < ARRAY_LEN(aliases); i++)
		if (!strcmp(aliases[i].name, name))
			return aliases[i].id;
	return 0;
}

static const char *prop_name(int id)
{
	int i;

	for (i = 0; i < ARRAY_LEN(names); i++)
		if (names[i].id == id)
			return names[i].name;
	return NULL;
}

int em_prop_name(int id, char *name)
{
	const char *n = prop_name(id);

	if (!n)
		return -1;
	/* the names are short: copy no more than the name, the buffer may be small */
	memcpy(name, n, strlen(n) + 1);
	return 1;
}

const char *em_type_name(int type)
{
	switch (type) {
	case TYPE_CAPTURE:	return "capture";
	case TYPE_DECODER:	return "decoder";
	case TYPE_ENCODER:	return "encoder";
	case TYPE_H26X_ENC:	return "h26x_enc";
	case TYPE_JPEG_ENC:	return "jpeg_enc";
	case TYPE_VPE:		return "vpe";
	case TYPE_OSG:		return "osg";
	case TYPE_DI:		return "di";
	case TYPE_DISPLAY0:	return "display0";
	case TYPE_DISPLAY1:	return "display1";
	case TYPE_DISPLAY2:	return "display2";
	case TYPE_DISPLAY3:	return "display3";
	case TYPE_DATAIN:	return "datain";
	case TYPE_DATAOUT:	return "dataout";
	case TYPE_AU_RENDER:	return "au_render";
	case TYPE_AU_GRAB:	return "au_grab";
	case TYPE_IVS:		return "ivs";
	case TYPE_3DNR:		return "3dnr";
	default:		return "unknown";
	}
}

/* ---- fds ---- */

static int slot_free(const char *used, int engines, int minors, int chip, int engine, int minor)
{
	int idx = (chip * engines + engine) * minors + minor;

	return used[idx] ? -1 : idx;
}

int em_fd_slot(const char *used, int chips, int engines, int minors, int chip, int engine,
	       int minor)
{
	int e, m, lo, idx;

	if (chips <= 0)
		chips = 1;
	if (chip < 0 || chip >= chips || engines <= 0 || minors <= 0)
		return -1;
	lo = minors - EM_AUTO_MINORS;
	if (lo < 0)
		lo = 0;
	if (engine == ALLOC_AUTO && minor == ALLOC_AUTO) {
		for (e = 0; e < engines; e++)
			for (m = minors - 1; m >= lo; m--) {
				idx = slot_free(used, engines, minors, chip, e, m);
				if (idx >= 0)
					return idx;
			}
		return -1;
	}
	if (engine == ALLOC_AUTO)
		return -2;
	if (engine >= engines)
		return -1;
	if (minor == ALLOC_AUTO) {
		for (m = minors - 1; m >= lo; m--) {
			idx = slot_free(used, engines, minors, chip, engine, m);
			if (idx >= 0)
				return idx;
		}
		return -1;
	}
	if (minor < 0 || minor >= minors)
		return -1;
	return slot_free(used, engines, minors, chip, engine, minor);
}

/* ---- user (trigger) jobs ---- */

static unsigned int dim_size(unsigned int dim)
{
	return 2 * (dim >> 16) * (dim & 0xffff);
}

static void user_buf(struct video_buf_t *b, int fmt, unsigned int ddr, unsigned int pa,
		     em_va_t va, unsigned int size, unsigned int dim)
{
	b->mtype = TYPE_FIX_MEM;
	b->btype = fmt;
	b->ddr_id = ddr;
	b->addr_pa = pa;
	b->addr_va = va;
	b->width = (unsigned short)(dim >> 16);
	b->height = (unsigned short)(dim & 0xffff);
	b->size = size ? size : dim_size(dim);
}

int em_user_build_job(struct video_user_work_t *w, struct video_entity_job_t *job,
		      void *extra, int *unknown)
{
	unsigned int src_fmt = 0, src_bg = 0, dst_fmt = 0, dst_bg = 0, dup_bg = 0;
	int i, n = 0;

	if (unknown)
		*unknown = 0;
	for (i = 0; i < MAX_PROCESS_PROPERTIES && w->in_param[i].name[0]; i++) {
		struct video_user_param_t *up = &w->in_param[i];
		unsigned int id, value = up->value;

		up->name[MAX_EM_USER_PARAM_NAME_LEN] = 0;
		id = em_prop_id(up->name);
		up->id = (unsigned short)id;
		if (!id) {
			if (unknown)
				(*unknown)++;
			continue;
		}
		switch (id) {
		case ID_SRC_FMT:	src_fmt = value; break;
		case ID_SRC_BG_DIM:	src_bg = value; break;
		case ID_DST_FMT:	dst_fmt = value; break;
		case ID_DST_BG_DIM:	dst_bg = value; break;
		case ID_DUP_DST_BG_DIM:	dup_bg = value; break;
		case ID_H26X_PARAM_ADDR:	/* AArch64: the low half */
			if (extra)
				value = (unsigned int)(uintptr_t)extra;
			break;
#if NVT_ABI_64
		case ID_H26X_PARAM_ADDR2:	/* the high half */
			if (extra)
				value = (unsigned int)((uintptr_t)extra >> 32);
			break;
#endif
		}
		if (n >= (int)job->in_prop.max_p_num)
			break;
		job->in_prop.p[n].pch = up->pch & 0xff;
		job->in_prop.p[n].id = id;
		job->in_prop.p[n].value = value;
		n++;
	}
	em_props_end(&job->in_prop, n);

	job->in_buf.count = 1;
	user_buf(&job->in_buf.buf[0], (int)src_fmt, w->in_ddr_id, w->in_addr_pa, w->in_addr_va,
		 w->in_size, src_bg);
	job->in_buf.buf[1].ddr_id = w->in_ddr_id2;
	job->in_buf.buf[1].addr_pa = w->in_addr_pa2;
	job->in_buf.buf[1].addr_va = w->in_addr_va2;
	job->in_buf.buf[1].size = w->in_size2;

	job->out_buf.count = 1;
	user_buf(&job->out_buf.buf[0], (int)dst_fmt, w->out_ddr_id, w->out_addr_pa,
		 w->out_addr_va, w->out_size, dst_bg);
	user_buf(&job->out_buf.buf[1], 0, w->out_ddr_id2, w->out_addr_pa2, w->out_addr_va2,
		 w->out_size2, dup_bg);
	job->out_buf.buf[1].mtype = 0;
	if (job->out_buf.buf[0].buf_prop.p) {
		struct video_property_t *bp = job->out_buf.buf[0].buf_prop.p;

		job->out_buf.buf[0].buf_prop.max_p_num = MAX_PROCESS_PROPERTIES;
		bp[0].pch = 0;
		bp[0].id = 0;
	}
	return n ? n : -1;
}

/* encoder output properties reported by name (others by id only) */
static const unsigned short enc_named[] = {
	0x700, 0x704, 0x809, 0x812, 0x813, 0x814, 0x815, 0x816,
	0x830, 0x831, 0x832, 0x833, 0x834,
	0x840, 0x841, 0x842, 0x843, 0x844, 0x845, 0x846, 0x847,
	0x850, 0x851, 0x852, 0x853, 0x854, 0x855,
};

static const struct prop_name dec_out[] = {
	{ 0x100, "dst_fmt" }, { 0x102, "dst_dim" }, { 0x103, "dst_bg_dim" },
	{ 0x510, "poc_info" }, { 0x500, "sub_yuv" }, { 0x517, "sub_yuv_frac" },
};

static const struct prop_name au_out[] = {
	{ 0xc05, "au_buf_offset" }, { 0xc06, "au_buf_length" },
};

static const char *long_name(int id)
{
	int i;

	/* the encoder results go out under their SDK names */
	if (id == 0x700)
		return "bitstream_size";
	for (i = 0; i < ARRAY_LEN(enc_named); i++)
		if (enc_named[i] == id)
			return prop_name(id);
	return NULL;
}

static void set_out(struct video_user_param_t *op, const char *name, int id, int pch,
		    unsigned int value)
{
	memset(op->name, 0, sizeof(op->name));
	if (name)
		strncpy(op->name, name, MAX_EM_USER_PARAM_NAME_LEN);
	op->id = (unsigned short)id;
	op->pch = (unsigned int)pch;
	op->value = value;
}

static const char *table_name(const struct prop_name *t, int n, int id)
{
	int i;

	for (i = 0; i < n; i++)
		if (t[i].id == id)
			return t[i].name;
	return NULL;
}

int em_user_fill_out(struct video_user_work_t *w, const struct video_entity_job_t *job)
{
	int i, n = 0, cnt = em_props_count(&job->out_prop);
	int type = w->type;

	for (i = 0; i < cnt; i++) {
		const struct video_property_t *p = &job->out_prop.p[i];
		const char *name = NULL;
		int pch = 0;

		if (type == TYPE_ENCODER || type == TYPE_H26X_ENC || type == TYPE_JPEG_ENC) {
			name = long_name(p->id);
		} else if (type == TYPE_DECODER) {
			name = table_name(dec_out, ARRAY_LEN(dec_out), p->id);
			if (!name)
				continue;
		} else if (type == TYPE_AU_GRAB) {
			name = table_name(au_out, ARRAY_LEN(au_out), p->id);
			if (!name)
				continue;
			pch = p->pch;
		} else {
			break;
		}
		if (n >= MAX_PROCESS_PROPERTIES - 1)
			return -1;
		set_out(&w->out_param[n++], name, p->id, pch, p->value);
	}
	set_out(&w->out_param[n], "null", 0, 0, EM_PROPERTY_NULL_VALUE);
	return n;
}

/* ---- capture ---- */

int em_cap_build_property(const struct video_data_cap_t *d, int pch,
			  struct video_properties_t *props)
{
	static const int src_type_sensor = 2;	/* ID_SRC_TYPE: AD/sensor input */
	int i = 0;

#define CAP_ADD(id, v) do { i = em_props_add(props, i, pch, id, v); if (i < 0) return -1; } while (0)
	CAP_ADD(ID_SRC_XY, d->src_xy);
	CAP_ADD(ID_SRC_DIM, d->src_dim);
	CAP_ADD(ID_SRC_BG_DIM, d->src_bg_dim);
	CAP_ADD(ID_DST_FMT, d->dst_fmt);
	CAP_ADD(ID_DST_BG_DIM, d->dst_bg_dim);
	CAP_ADD(ID_DST_XY, d->dst_xy);
	CAP_ADD(ID_DST_DIM, d->dst_dim);
	CAP_ADD(ID_BUF_OFFSET, d->buf_offset);
	CAP_ADD(ID_BUF_SIZE, d->buf_size);
	CAP_ADD(ID_TARGET_FRAME_RATE, d->target_frame_rate);
	CAP_ADD(ID_FPS_RATIO, d->fps_ratio);
	CAP_ADD(ID_SRC_TYPE, src_type_sensor);
	CAP_ADD(ID_CAP_FEATURE, d->cap_feature);
	CAP_ADD(ID_CAP_EXTEND_H, d->ext_manual_h);
	CAP_ADD(ID_CAP_EXTEND_V, d->ext_manual_v);
	CAP_ADD(ID_FLIP_ROTATE, d->flip_rotate);
	CAP_ADD(ID_MD_OFFSET, d->md_offset);
#undef CAP_ADD
	if (i >= (int)props->max_p_num)
		return -1;
	em_props_end(props, i);
	return i;
}

static int is_one_of(int id, const unsigned short *ids, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (ids[i] == id)
			return 1;
	return 0;
}

int em_cap_merge_buf_out(const struct video_properties_t *in, const struct video_properties_t *out,
			 struct video_properties_t *buf_prop)
{
	static const unsigned short from_in[] = { ID_DST_DIM, ID_CAP_FEATURE, ID_SRC_TYPE };
	static const unsigned short from_out[] = { ID_FLIP_STATUS, ID_BUF_CLEAN, ID_YUV_RANGE,
						   ID_FRAME_INTERLACE };
	int i, n = 0, cnt, pch = em_props_count(in) ? in->p[0].pch : 0;

	cnt = em_props_count(in);
	for (i = 0; i < cnt; i++) {
		if (!is_one_of(in->p[i].id, from_in, ARRAY_LEN(from_in)))
			continue;
		if (n >= (int)buf_prop->max_p_num)
			return -1;
		buf_prop->p[n++] = in->p[i];
	}
	cnt = em_props_count(out);
	for (i = 0; i < cnt; i++) {
		if (!is_one_of(out->p[i].id, from_out, ARRAY_LEN(from_out)))
			continue;
		if (n >= (int)buf_prop->max_p_num)
			return -1;
		buf_prop->p[n] = out->p[i];
		buf_prop->p[n++].pch = (unsigned int)pch;
	}
	if (n >= (int)buf_prop->max_p_num)
		return -1;
	em_props_end(buf_prop, n);
	return n;
}

/* ---- pre/postprocess order ---- */

void em_process_order(const int *high_priority, int n, int *order)
{
	int i, j;

	for (i = 0; i < n; i++)
		order[i] = i;
	/* insertion sort: stable, n is small */
	for (i = 1; i < n; i++) {
		int k = order[i];

		for (j = i; j > 0 && high_priority[order[j - 1]] < high_priority[k]; j--)
			order[j] = order[j - 1];
		order[j] = k;
	}
}
