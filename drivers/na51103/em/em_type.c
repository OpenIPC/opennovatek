// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: the per-entity-type steps in the kernel: parameters to
 * properties, prepare_job_in and merge_buf_out on jobs, the pre/postprocess
 * steps the entities call (buffer reallocation and completion through gs,
 * the h26x force-keyframe/source-out signals, the audio latency), and the
 * spec, alignment and buffer layout queries. The property transformations
 * themselves are in em_type_prop.c.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <nvt_abi.h>
#include "em_int.h"
#include <nvt_abi.h>

/* the em_set_param() data sizes of the vendor's type table, the spec sizes it fills */
static_assert(sizeof(struct video_data_cap_t) == 0x4c, "cap data");
static_assert(sizeof(struct video_data_decode_t) == 0x30, "decode data");
NVT_ABI_SIZE(struct video_data_h26x_enc_t, 0x234, 0x240);
static_assert(sizeof(struct video_data_jpeg_e_t) == 0x3c, "jpeg data");
static_assert(sizeof(struct video_data_vpe_t) == 0x124, "vpe data");
static_assert(sizeof(struct video_data_di_t) == 0x2c, "di data");
static_assert(sizeof(struct video_data_osg_t) == 0xc, "osg data");
static_assert(sizeof(struct video_data_display0_t) == 0x20, "display data");
static_assert(sizeof(struct video_data_adec_t) == 0x24, "audio render data");
static_assert(sizeof(struct video_data_aenc_t) == 0x338, "audio grab data");
static_assert(sizeof(struct video_data_datain_t) == 0x1c, "datain data");
static_assert(sizeof(struct video_data_dataout_t) == 0x14, "dataout data");
static_assert(sizeof(struct video_data_ivs_t) == 0x24, "ivs data");
static_assert(sizeof(struct video_data_dnr_t) == 0x8, "3dnr data");
static_assert(sizeof(struct em_spec_buf_align_level) == 60, "align level");
static_assert(sizeof(struct em_spec_info_codec) == 0x30, "codec spec");
static_assert(sizeof(struct em_spec_info_decode) == 0x90, "decode spec");
static_assert(sizeof(struct em_spec_info_cap) == 0x34, "cap spec");
static_assert(sizeof(struct em_spec_info_vpe) == 0x4c, "vpe spec");
static_assert(sizeof(struct em_spec_info_au) == 0x144, "audio spec");

static const char *ename(struct video_entity_job_t *j)
{
	return j->entity ? ((struct video_entity_t *)j->entity)->name : "?";
}

/* ---- parameters ---- */

int em_type_build(const struct em_type *t, struct em_param *d, int pch)
{
	em_props_end(&d->user_prop, 0);
	d->count = em_build_property(t->type, d->drv, d->ver, pch, &d->user_prop);
	if (d->count < 0) {
		em_err("em_set_param: type %#x (%s) ver %d: %s\n", t->type, em_type_name(t->type),
		       d->ver, t->type == TYPE_AU_GRAB ?
		       "too many properties, or channels of different buffer lengths" :
		       "too many properties");
		d->count = 0;
		em_props_end(&d->user_prop, 0);
		return -1;
	}
	return 0;
}

void em_type_build_data(const struct em_type *t, struct em_param *d)
{
	if (em_type_steps(t->type) & EM_T_DATA)
		em_build_data(t->type, d->drv, &d->user_prop);
}

/* ---- prepare_job_in / merge_buf_out ---- */

int em_type_prepare(struct video_entity_job_t *job)
{
	const struct video_properties_t *up =
		(const struct video_properties_t *)&job->in_buf.buf[0].buf_prop;
	struct em_container *c = job->container;
	int type = EM_FD_TYPE(job->fd), n = -1;
	struct em_prepare ctx;
	struct em_param *d;
	unsigned long flags;

	if (em_props_count(&job->in_prop)) {
		em_err("Error %s jid(%u) fd(0x%x) ver(%u) EMPTY property\n", ename(job), job->id,
		       job->fd, job->ver);
		return -1;
	}
	memset(&ctx, 0, sizeof(ctx));
	ctx.in = &job->in_prop;
	ctx.up = up->p ? up : NULL;
	ctx.in_buf_size = job->in_buf.buf[0].size;
	spin_lock_irqsave(&em_param_lock, flags);
	d = em_param_find(c, job->ver);
	if (d) {
		ctx.ver = &d->user_prop;
		ctx.drv = d->drv;
		n = em_prepare_job_in(type, &ctx);
	}
	spin_unlock_irqrestore(&em_param_lock, flags);
	if (!d) {
		em_err("Error %s jid(%u) fd(0x%x) ver(%u) NULL property\n", ename(job), job->id,
		       job->fd, job->ver);
		return -1;
	}
	if (ctx.warn & EM_W_UNEXPECTED)
		em_log(0, "Error Parameters %s id %#x (jid %u fd 0x%x)\n", em_type_name(type),
		       ctx.first_bad_id, job->id, job->fd);
	if (ctx.warn & EM_W_COLLISION)
		em_err("Error %s jid(%u) fd(0x%x) ver(%u), property %#x collision\n", ename(job),
		       job->id, job->fd, job->ver, ctx.first_bad_id);
	if (ctx.warn & EM_W_ALIGN)
		em_err("Error %s jid(%u): upstream dst_dim not aligned\n", ename(job), job->id);
	if (ctx.warn & EM_W_CROP)
		em_err("%s jid(%u) fd(0x%x): crop window with a ZERO background, please check setting\n",
		       ename(job), job->id, job->fd);
	if (ctx.warn & EM_W_SMALL)
		em_log(0, "%s jid(%u): VPE input below the minimum 64x64\n", ename(job), job->id);
	if (ctx.warn & EM_W_FMT)
		em_log(0, "%s jid(%u): unknown source format, default alignment\n", ename(job),
		       job->id);
	if (ctx.warn & EM_W_SUB_RATIO)
		em_log(0, "%s jid(%u): zero sub_ratio_thld, 2/3 used\n", ename(job), job->id);
	if (n < 0) {
		em_err("Error %s jid(%u) fd(0x%x) ver(%u): job_in properties overflow or refused\n",
		       ename(job), job->id, job->fd, job->ver);
		return -1;
	}
	return 0;
}

int em_type_merge(struct video_entity_job_t *job)
{
	struct video_buf_t *b = &job->out_buf.buf[0];
	struct video_properties_t bp = { b->buf_prop.max_p_num, b->buf_prop.p };
	unsigned int flags = 0;

	if (!bp.p || !bp.max_p_num)
		return 0;
	if (em_merge_buf_out(EM_FD_TYPE(job->fd), &job->in_prop, &job->out_prop, &bp, &flags) < 0) {
		em_err("%s buf_idx overflow, jid(%u)\n", ename(job), job->id);
		return -1;
	}
	if (flags & EM_MERGE_CB_NOT_PUT_NEXT)
		job->is_cb_not_put_next = 1;
	return 0;
}

/* ---- pre/postprocess (video_preprocess/video_postprocess) ---- */

/* through gs: the encoders' variable-size output buffer */
static int realloc_out(struct video_entity_job_t *job)
{
	if (!em_buf_ops.buffer_realloc_func) {
		em_err("Error buffer_realloc_func\n");
		return -1;
	}
	return em_buf_ops.buffer_realloc_func(&job->out_buf, job->id);
}

/*
 * gs's buffer_complete_func gets the used sizes of buf[0] and buf[1]; the
 * vendor passed a pointer to them in the int argument.
 */
static int complete_out(struct video_entity_job_t *job, unsigned int used[2])
{
	if (!em_buf_ops.buffer_complete_func)
		return 0;
	return em_buf_ops.buffer_complete_func(&job->out_buf, (long)used);
}

/* h26x signals, per channel of the encoder entity */
#define H26X_CHANNELS	256
static unsigned char h26x_force_key[H26X_CHANNELS];
static unsigned int h26x_source_out[H26X_CHANNELS];

static int h26x_channel(struct video_entity_t *e, unsigned int fd)
{
	int idx = ((int)EM_FD_CHIP(fd) * e->engines + (int)EM_FD_ENGINE(fd)) * e->minors +
		  (int)EM_FD_MINOR(fd);

	if (idx < 0 || idx >= H26X_CHANNELS) {
		em_err("Error supoprt h26xe idx %d, fd(%#x) eng(%d) minor(%d)\n", idx, fd,
		       e->engines, e->minors);
		return -1;
	}
	return idx;
}

static int h26x_pre(struct video_entity_job_t *job, void *param)
{
	struct video_buf_t *b = &job->out_buf.buf[0];
	int ret = 0, idx, force;
	unsigned int src_out;

	if (b->need_realloc_val && b->mtype == TYPE_VARI_MEM) {
		ret = realloc_out(job);
		if (ret < 0) {
			em_log(0, "[ERROR]REALLOC: %s jid(%u) DDR(%d) win size fail!\n", ename(job),
			       job->id, b->ddr_id);
			return -1;
		}
		if (!b->addr_pa || (b->ddr_id <= 1 && !b->addr_va)) {
			em_log(0, "[ERROR]REALLOC: %s jid(%u) DDR(%d) addr fail!\n", ename(job),
			       job->id, b->ddr_id);
			return -1;
		}
	}
	em_log(1, "REALLOC(%d):%s jid(%u) va=0x%lx\n", b->need_realloc_val, ename(job), job->id,
	       (unsigned long)b->addr_va);
	idx = h26x_channel(job->entity, job->fd);
	if (idx < 0)
		return -1;
	force = xchg(&h26x_force_key[idx], 0);
	src_out = xchg(&h26x_source_out[idx], 0);
	if (force)
		em_log(1, "force intra %s fd 0x%x job(%u)\n", ename(job), job->fd, job->id);
	if (src_out)
		em_log(1, "source out %s fd 0x%x job(%u)\n", ename(job), job->fd, job->id);
	if (param)
		em_h26x_pre_param(param, force, src_out);
	return ret;
}

/* param: the bitstream length */
static int h26x_post(struct video_entity_job_t *job, void *param)
{
	unsigned int bs = (unsigned int)(unsigned long)param, used[2] = { 0, 0 };
	struct video_buf_t *b = &job->out_buf.buf[0];

	if (bs == EM_PROPERTY_NULL_VALUE)
		em_err("[ERROR]COMPLETE: %s jid(%u) va(0x%lx) bs_size(0x%x) fail!\n", ename(job),
		       job->id, (unsigned long)b->addr_va, bs);
	else
		em_used_size(bs, b->size, used);
	if (b->mtype == TYPE_VARI_MEM && complete_out(job, used) < 0) {
		em_err("[ERROR][EM]em_complete_buffer fail!\n");
		return -1;
	}
	return 0;
}

static int jpeg_pre(struct video_entity_job_t *job, void *param)
{
	struct video_buf_t *b = &job->out_buf.buf[0];
	int ret = 0;

	if (b->need_realloc_val && b->mtype == TYPE_VARI_MEM) {
		ret = realloc_out(job);
		if (ret < 0) {
			em_log(0, "[ERROR]REALLOC: %s jid(%u) DDR(%d) win size fail!\n", ename(job),
			       job->id, b->ddr_id);
			return -1;
		}
		if (!b->addr_va) {
			em_log(0, "[ERROR]REALLOC: %s jid(%u) addr fail!\n", ename(job), job->id);
			return -1;
		}
	}
	em_log(1, "REALLOC(%d):%s jid(%u) va=0x%lx\n", b->need_realloc_val, ename(job), job->id,
	       (unsigned long)b->addr_va);
	return ret;
}

/* the bitstream length is the job's output bitstream_size */
static int jpeg_post(struct video_entity_job_t *job, void *param)
{
	unsigned int bs = em_props_value(&job->out_prop, ID_BITSTREAM_SIZE, 0), used[2] = { 0, 0 };
	struct video_buf_t *b = &job->out_buf.buf[0];

	if (bs == EM_PROPERTY_NULL_VALUE)
		em_err("[ERROR]COMPLETE: %s jid(%u) va(0x%lx) bs_size(0x%x) fail!\n", ename(job),
		       job->id, (unsigned long)b->addr_va, bs);
	else
		em_used_size(bs, b->size, used);
	em_log(1, "postprocess %s id(%u) buf_sz(%u, %u) bs_len(%u) used_sz(%u, %u)\n", ename(job),
	       job->id, b->size, job->out_buf.buf[1].size, bs, used[0], used[1]);
	if (b->mtype == TYPE_VARI_MEM && complete_out(job, used)) {
		em_err("[ERROR][EM]em_complete_buffer fail!\n");
		return -1;
	}
	return 0;
}

static int datain_pre(struct video_entity_job_t *job, void *param)
{
	struct video_buf_t *b = &job->out_buf.buf[0];
	int ret = 0;

	if (b->mtype == TYPE_FIX_MEM)
		return 0;
	if (b->need_realloc_val)
		ret = realloc_out(job);
	em_log(1, "ALLOC(%d):%s id(%u) va=0x%lx 0x%lx\n", b->need_realloc_val, ename(job), job->id,
	       (unsigned long)b->addr_va, (unsigned long)job->out_buf.buf[1].addr_va);
	return ret;
}

static int datain_post(struct video_entity_job_t *job, void *param)
{
	unsigned int bs = em_props_value(&job->out_prop, ID_BITSTREAM_SIZE, 0), used[2];
	struct video_buf_t *b = &job->out_buf.buf[0];

	if (bs == EM_PROPERTY_NULL_VALUE) {
		em_err("[ERROR][EM]em_complete_buffer with NULL_VALUE used_size!\n");
		return -1;
	}
	em_used_size(bs, b->size, used);
	if (used[1] > job->out_buf.buf[1].size)
		em_err("%s id(%u) buf_sz(%u, %u) bs_len(%u): buf1 size overflow\n", ename(job),
		       job->id, b->size, job->out_buf.buf[1].size, bs);
	if (b->mtype != TYPE_FIX_MEM && complete_out(job, used)) {
		em_err("[ERROR][EM]em_complete_buffer fail!\n");
		return -1;
	}
	return 0;
}

/* audio render: the video latency of its sync-tuning target (lip sync) */
static int adec_pre(struct video_entity_job_t *job, void *param)
{
	struct em_container *c = job->container, *t = c ? c->sync_target : NULL;
	long long lat = 0;

	if (t) {
		lat = (long long)(t->latest_src_root_time - t->last_root_time);
		if (lat > 5000) {
			em_log(2, "video latency %lld = %llu - %llu\n", lat, t->latest_src_root_time,
			       t->last_root_time);
			lat = 0;
			t->latest_src_root_time = 0;
		}
	}
	if (param)
		em_adec_pre_param(param, (unsigned int)lat);
	return 0;
}

int em_type_preprocess(struct video_entity_job_t *job, void *param)
{
	switch (EM_FD_TYPE(job->fd)) {
	case TYPE_H26X_ENC:
		return h26x_pre(job, param);
	case TYPE_JPEG_ENC:
		return jpeg_pre(job, param);
	case TYPE_DATAIN:
		return datain_pre(job, param);
	case TYPE_AU_RENDER:
		return adec_pre(job, param);
	case TYPE_VPE:
	case TYPE_DI:
	case TYPE_IVS:
		return 1;	/* nothing to do; the vendor's return value */
	default:
		return 0;
	}
}

int em_type_postprocess(struct video_entity_job_t *job, void *param)
{
	switch (EM_FD_TYPE(job->fd)) {
	case TYPE_H26X_ENC:
		return h26x_post(job, param);
	case TYPE_JPEG_ENC:
		return jpeg_post(job, param);
	case TYPE_DATAIN:
		return datain_post(job, param);
	case TYPE_IVS:
		return 1;
	default:
		return 0;
	}
}

/* ---- signals ---- */

int em_signal(int fd, int sig, void *param)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	int idx;

	if (!e || !(em_type_steps(e->type) & EM_T_SIGNAL))
		return 0;
	/* only the h26x encoder has signals */
	idx = h26x_channel(e, fd);
	if (idx < 0)
		return -1;
	if (sig == SIG_FORCE_KEYFRAME) {
		em_log(1, "Force Key %s fd 0x%x\n", e->name, fd);
		WRITE_ONCE(h26x_force_key[idx], 1);
	} else if (sig == SIG_SOURCE_OUT && param) {
		em_log(1, "Source out %s fd 0x%x\n", e->name, fd);
		WRITE_ONCE(h26x_source_out[idx], *(unsigned int *)param);
	}
	return 1;
}
EXPORT_SYMBOL(em_signal);

/* ---- queries ---- */

int em_get_entity_spec(int entity_type, void *p_spec)
{
	int ret = em_type_spec(entity_type, p_spec);

	if (ret == -1)
		em_err("Spec info struct is NULL\n");
	return ret < 0 ? -1 : 0;
}
EXPORT_SYMBOL(em_get_entity_spec);

const void *em_get_align_level_table(int *p_type_count)
{
	if (p_type_count)
		*p_type_count = EM_ALIGN_LEVEL_COUNT;
	return em_align_levels;
}
EXPORT_SYMBOL(em_get_align_level_table);

int em_get_entity_buffer_info(struct video_entity_job_t *job, int dir, int fd, int ver,
			      struct entity_buffer_info_t *info)
{
	struct em_container *c;
	struct em_param *d;
	unsigned long flags;
	int ret = -1;

	if (!job || !info || !job->entity) {
		em_err("%s error to find entity by fd %#x\n", __func__, fd);
		return -1;
	}
	c = job->container;
	if (!c)
		c = em_container_get(job->entity, fd, false);
	if (!c) {
		em_err("%s error to find container by fd %#x\n", __func__, fd);
		return -1;
	}
	spin_lock_irqsave(&em_param_lock, flags);
	d = em_param_find(c, ver);
	if (d)
		ret = em_buffer_info(EM_FD_TYPE(fd), dir, &job->in_prop, &job->out_prop,
				     &d->user_prop, info);
	spin_unlock_irqrestore(&em_param_lock, flags);
	if (!d)
		em_err("%s error to find user_prop by fd %#x ver %d\n", __func__, fd, ver);
	return ret;
}
EXPORT_SYMBOL(em_get_entity_buffer_info);

/* ---- scaling through a vpe user job ---- */

static void scale_param(struct video_user_param_t *p, const char *name, unsigned int v)
{
	strscpy(p->name, name, sizeof(p->name));
	p->value = v;
}

/*
 * One vpe job from (src, src_w x src_h) to (dst, dst_w x dst_h), same
 * format, synchronous (up to 3 s); process context. The vendor's request
 * asked for an automatic engine with fd 0, which its own em_user_putjob()
 * refuses, so it always failed; here engine 0 with an automatic minor is
 * used.
 */
int video_scaling(int format, unsigned int src_phys_addr, unsigned int src_width,
		  unsigned int src_height, unsigned int dst_phys_addr, unsigned int dst_width,
		  unsigned int dst_height)
{
	unsigned int src = (src_width << 16) | (src_height & 0xffff);
	unsigned int dst = (dst_width << 16) | (dst_height & 0xffff);
	struct video_user_work_t *w;
	int i = 0, ret;

	w = kzalloc(sizeof(*w), GFP_KERNEL);
	if (!w) {
		em_log(0, "Error. No memory for video_scaling!\n");
		return -1;
	}
	scale_param(&w->in_param[i++], "src_fmt", (unsigned int)format);
	scale_param(&w->in_param[i++], "src_xy", 0);
	scale_param(&w->in_param[i++], "src_dim", src);
	scale_param(&w->in_param[i++], "src_bg_dim", src);
	scale_param(&w->in_param[i++], "dst_xy", 0);
	scale_param(&w->in_param[i++], "dst_dim", dst);
	scale_param(&w->in_param[i++], "dst_bg_dim", dst);
	scale_param(&w->in_param[i++], "dst_fmt", (unsigned int)format);
	scale_param(&w->in_param[i++], "vpe_feature", 0);
	w->type = TYPE_VPE;
	w->priority = PRIORITY_FORCE;
	w->engine = 0;
	w->minor = (unsigned int)ALLOC_AUTO;
	w->in_addr_pa = src_phys_addr;
	w->in_size = 2 * src_width * src_height;
	w->out_addr_pa = dst_phys_addr;
	w->out_size = 2 * dst_width * dst_height;
	em_log(1, "scaling fmt(0x%x) src(%u,%u) dst(%u,%u) in(%#x) out(%#x)\n", format, src_width,
	       src_height, dst_width, dst_height, src_phys_addr, dst_phys_addr);
	ret = em_user_putjob(w);
	if (ret < 0)
		em_err("Error video_scaling fmt(0x%x) src(%u,%u) dst(%u,%u) in(%#x) out(%#x)!\n",
		       format, src_width, src_height, dst_width, dst_height, src_phys_addr,
		       dst_phys_addr);
	kfree(w);
	return ret < 0 ? -1 : 0;
}
EXPORT_SYMBOL(video_scaling);

/* the vendor's only prints "should be token out" (and returns 0) */
int video_scaling2(int format, unsigned int src_phys_addr, unsigned int src_width,
		   unsigned int src_height, unsigned int src_bg_width, unsigned int src_bg_height,
		   unsigned int dst_phys_addr, unsigned int dst_width, unsigned int dst_height,
		   unsigned int dst_bg_width, unsigned int dst_bg_height)
{
	static bool warned;

	if (!warned) {
		warned = true;
		em_err("Error call video_scaling2, should be token out (not implemented)\n");
	}
	return -1;
}
EXPORT_SYMBOL(video_scaling2);
