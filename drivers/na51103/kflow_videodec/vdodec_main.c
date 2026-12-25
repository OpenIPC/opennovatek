// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videodec: the em decoder entity (vendor
 * hdal/kflow_videodec/kflow_videodec.ko). Jobs from em go to the H.264 /
 * H.265 driver (open_h26xdec, kdrv_videodec_h26x_*) or to the JPEG
 * decoder of kdrv_jpg.ko (kdrv_videodec_jpeg_*, taken at run time so this
 * module loads without it); their results come back as the job's output
 * properties. Behaviour: docs/kflow_videodec.md.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/workqueue.h>
#include "vdodec_int.h"

static unsigned int max_minor_num = VDODEC_CHIP_MINORS;
module_param(max_minor_num, uint, 0444);
MODULE_PARM_DESC(max_minor_num, "max minor num");
static unsigned int max_job_array = VDODEC_CHIP_JOB_ARRAY;
module_param(max_job_array, uint, 0444);
MODULE_PARM_DESC(max_job_array, "max list num of job can callback fail.");
static int en_h265 = 1;
module_param(en_h265, int, 0644);
MODULE_PARM_DESC(en_h265, "enable en_h265 decoding");
static int en_h264 = 1;
module_param(en_h264, int, 0644);
MODULE_PARM_DESC(en_h264, "enable en_h264 decoding");
static int en_jpeg = 1;
module_param(en_jpeg, int, 0644);
MODULE_PARM_DESC(en_jpeg, "enable jpeg decoding");
static int dec_dump_error_bs;
module_param(dec_dump_error_bs, int, 0644);
MODULE_PARM_DESC(dec_dump_error_bs, "print the head of the bitstream of a job that fails to start");

int vdodec_log_level;
int vdodec_dump_bs;

struct vdodec_chn *vdodec_chns;
struct vdodec_chip_list vdodec_chip_lists[VDODEC_MAX_CHIP];
DEFINE_SPINLOCK(vdodec_chn_lock);

static struct vdodec_item *items;
static DEFINE_SPINLOCK(item_lock);

/* jobs that failed in putjob, called back from a work item */
struct vdodec_fail {
	struct video_entity_job_t *job;
	struct list_head list;
	int used;
};
static struct vdodec_fail *fails;
static LIST_HEAD(fail_list);
static DEFINE_SPINLOCK(fail_lock);
static struct workqueue_struct *cb_wq;
static void fail_work_fn(struct work_struct *w);
static DECLARE_DELAYED_WORK(fail_work, fail_work_fn);

static int registered;

static int vdodec_putjob(void *p);
static int vdodec_stop(unsigned int fd);

static struct video_entity_ops_t driver_ops = {
	.putjob = vdodec_putjob,
	.stop = vdodec_stop,
};

static struct video_entity_t decode_entity = {
	.type = TYPE_DECODER,
	.name = "decode",
	.chips = VDODEC_MAX_CHIP,
	.engines = 1,
	.ops = &driver_ops,
};

/* ---- channels and job items ---- */

struct vdodec_chn *vdodec_chn_of(unsigned int chip, unsigned int chn)
{
	/* as the vendor: minors past 63 use the next chip's slots */
	unsigned int idx = VDODEC_IDX(chip, chn);

	return idx < VDODEC_CHANNELS ? &vdodec_chns[idx] : NULL;
}

static struct vdodec_item *item_get(void)
{
	struct vdodec_item *it = NULL;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&item_lock, flags);
	for (i = 0; i < VDODEC_ITEMS; i++) {
		if (!items[i].used) {
			it = &items[i];
			memset(it, 0, sizeof(*it));
			it->used = 1;
			INIT_LIST_HEAD(&it->list);
			break;
		}
	}
	spin_unlock_irqrestore(&item_lock, flags);
	return it;
}

void vdodec_item_put(struct vdodec_item *it)
{
	unsigned long flags;

	spin_lock_irqsave(&item_lock, flags);
	it->used = 0;
	it->job = NULL;
	it->res_out = NULL;
	it->ref_pa = ~0u;
	spin_unlock_irqrestore(&item_lock, flags);
}

/* in use and still waiting for its callback */
struct vdodec_item *vdodec_item_find_job(unsigned int job_id)
{
	struct vdodec_item *it = NULL;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&item_lock, flags);
	for (i = 0; i < VDODEC_ITEMS; i++) {
		if (items[i].used && items[i].state != VDODEC_JOB_CALLBACK_DONE &&
		    items[i].job_id == job_id) {
			it = &items[i];
			break;
		}
	}
	spin_unlock_irqrestore(&item_lock, flags);
	return it;
}

static struct vdodec_item *item_find_ref(unsigned int pa, unsigned int job_id)
{
	struct vdodec_item *it = NULL;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&item_lock, flags);
	for (i = 0; i < VDODEC_ITEMS; i++) {
		if (items[i].used && items[i].ref_pa == pa && items[i].job_id == job_id) {
			it = &items[i];
			break;
		}
	}
	spin_unlock_irqrestore(&item_lock, flags);
	return it;
}

void vdodec_item_link(struct vdodec_item *it)
{
	struct vdodec_chip_list *cl = &vdodec_chip_lists[it->chip];
	unsigned long flags;

	spin_lock_irqsave(&cl->lock, flags);
	list_add_tail(&it->list, &cl->head);
	spin_unlock_irqrestore(&cl->lock, flags);
}

void vdodec_item_unlink(struct vdodec_item *it)
{
	struct vdodec_chip_list *cl = &vdodec_chip_lists[it->chip];
	unsigned long flags;

	spin_lock_irqsave(&cl->lock, flags);
	list_del_init(&it->list);
	spin_unlock_irqrestore(&cl->lock, flags);
}

/* ---- kdrv_jpg, taken when first needed ---- */

#if !VDODEC_CHIP_OWN_JPEG
/* NA51103's kdrv_jpg interface; NA51068 has its own (na51068/kflow_videodec/vdodec_jpeg68.c) */

static struct vdodec_jpeg_ops jops;
static int jops_ok;
static DEFINE_SPINLOCK(jops_lock);
static INT32 jpegdec_callback(VOID *result, VOID *user_data);
static KDRV_CALLBACK_FUNC jpeg_cb_ops = { .callback = jpegdec_callback };

static void jpeg_put_syms(void)
{
	if (jops.open)
		symbol_put(kdrv_videodec_jpeg_open);
	if (jops.close)
		symbol_put(kdrv_videodec_jpeg_close);
	if (jops.trigger)
		symbol_put(kdrv_videodec_jpeg_trigger);
	if (jops.get)
		symbol_put(kdrv_videodec_jpeg_get);
	if (jops.set)
		symbol_put(kdrv_videodec_jpeg_set);
	memset(&jops, 0, sizeof(jops));
}

const struct vdodec_jpeg_ops *vdodec_jpeg(void)
{
	unsigned long flags;

	if (READ_ONCE(jops_ok))
		return &jops;
	spin_lock_irqsave(&jops_lock, flags);
	if (!jops_ok) {
		jops.open = symbol_get(kdrv_videodec_jpeg_open);
		jops.close = symbol_get(kdrv_videodec_jpeg_close);
		jops.trigger = symbol_get(kdrv_videodec_jpeg_trigger);
		jops.get = symbol_get(kdrv_videodec_jpeg_get);
		jops.set = symbol_get(kdrv_videodec_jpeg_set);
		if (jops.open && jops.close && jops.trigger && jops.get && jops.set) {
			jops.set(0, VDODEC_SET_CB_FUNC, &jpeg_cb_ops);
			WRITE_ONCE(jops_ok, 1);
		} else {
			jpeg_put_syms();
		}
	}
	spin_unlock_irqrestore(&jops_lock, flags);
	return jops_ok ? &jops : NULL;
}

int vdodec_jpeg_close(unsigned int id)
{
	const struct vdodec_jpeg_ops *j = vdodec_jpeg();

	return j ? j->close(id) : -1;
}

int vdodec_jpeg_open(unsigned int chip)
{
	const struct vdodec_jpeg_ops *j = vdodec_jpeg();
	unsigned char info[3] = { 0 };
	int id;

	if (!j) {
		vd_err("JPEG decoding needs kdrv_jpg.ko\n");
		return -1;
	}
	id = j->open(chip, KDRV_VDODEC_ENGINE_JPEG);
	if (id < 0 || id == 0) {
		j->get(0, VDODEC_GET_JPEG_INFO, info);
		vd_err("kdrv_jpeg_open fail(%d), please increase jpeg_dec_max_chn(%d) when insert kdrv_jpg.ko\n",
		       id, info[2]);
		return -1;
	}
	return id;
}

void vdodec_jpeg_init(void)
{
	vdodec_jpeg();
}

void vdodec_jpeg_exit(void)
{
	if (jops_ok)
		jpeg_put_syms();
}
#endif

static int kdrv_close(unsigned int id)
{
	if (((id & 0xffffff) >> 8) == KDRV_VDODEC_ENGINE_JPEG)
		return vdodec_jpeg_close(id);
	return kdrv_videodec_h26x_close(id);
}

static int kdrv_open(int codec, unsigned int chip)
{
	unsigned char info[3] = { 0 };
	int id;

	if (codec == VDODEC_CODEC_JPEG)
		return vdodec_jpeg_open(chip);
	id = kdrv_videodec_h26x_open(chip, vdodec_codec_engine(codec));
	if (id < 0 || id == 0) {
		kdrv_videodec_h26x_get(0, H26XD_GET_CHIP_INFO, info);
		vd_err("kdrv_h26x_open fail(%d), please increase max_total_cam_ch(%d) when insert h26xdec.ko\n",
		       id, info[2]);
		return -1;
	}
	return id;
}

/* the channel's kdrv handle for codec, opened or switched as needed */
static int chn_bind(struct vdodec_chn *c, int codec, unsigned int chip, unsigned int fd)
{
	unsigned int eng = vdodec_codec_engine(codec);
	int id;

	if (c->kdrv_id && ((c->kdrv_id & 0xffffff) >> 8) != eng) {
		vd_log(1, "chn(%u): change codec close->open, old_eng(0x%x) new_eng(0x%x)\n",
		       c->chn, (c->kdrv_id & 0xffffff) >> 8, eng);
		if (kdrv_close(c->kdrv_id)) {
			vd_err("kdrv_close fail in vg_put_job, eng_type(0x%x), fd(0x%x), id(0x%x)\n",
			       (c->kdrv_id & 0xffffff) >> 8, fd, c->kdrv_id);
			return -1;
		}
		c->kdrv_id = 0;
	}
	if (!c->kdrv_id) {
		id = kdrv_open(codec, chip);
		if (id < 0)
			return -1;
		c->kdrv_id = (unsigned int)id;
		c->job_fd = fd;
	}
	return 0;
}

/* ---- failed jobs ---- */

static void fail_work_fn(struct work_struct *w)
{
	struct video_entity_job_t *job;
	struct vdodec_fail *f;
	unsigned long flags;

	spin_lock_irqsave(&fail_lock, flags);
	while (!list_empty(&fail_list)) {
		f = list_first_entry(&fail_list, struct vdodec_fail, list);
		list_del_init(&f->list);
		job = f->job;
		f->used = 0;
		spin_unlock_irqrestore(&fail_lock, flags);
		job->status = JOB_STATUS_FAIL;
		vd_log(1, "callback fail, jid(%u)\n", job->id);
		job->callback(job);
		spin_lock_irqsave(&fail_lock, flags);
	}
	spin_unlock_irqrestore(&fail_lock, flags);
}

static void fail_job(struct video_entity_job_t *job)
{
	struct vdodec_fail *f = NULL;
	unsigned long flags;
	unsigned int i;

	if (dec_dump_error_bs && job->in_buf.buf[0].addr_va) {
		const unsigned char *b = (const unsigned char *)(uintptr_t)job->in_buf.buf[0].addr_va;

		vd_err("input_bs: %*ph\n", 32, b);
	}
	if (!job->callback)
		return;
	spin_lock_irqsave(&fail_lock, flags);
	for (i = 0; i < max_job_array; i++) {
		if (!fails[i].used) {
			f = &fails[i];
			f->used = 1;
			f->job = job;
			list_add_tail(&f->list, &fail_list);
			break;
		}
	}
	spin_unlock_irqrestore(&fail_lock, flags);
	if (f) {
		queue_delayed_work(cb_wq, &fail_work, 0);
	} else {
		vd_err("callback fail list is full, forcing to callback this fail job\n");
		job->status = JOB_STATUS_FAIL;
		job->callback(job);
	}
}

/* ---- putjob ---- */

static int codec_enabled(int codec)
{
	switch (codec) {
	case VDODEC_CODEC_JPEG:
		return en_jpeg;
	case VDODEC_CODEC_H264:
		return en_h264;
	case VDODEC_CODEC_H265:
		return en_h265;
	}
	return 0;
}

static void dump_bs(const struct vdodec_item *it)
{
	const KDRV_VDODEC_BUFFER_INFO *b = &it->d.h26x.param.in_bs_buffer;
	unsigned int n = b->size < 64 ? (unsigned int)b->size & ~7u : 64;

	if (!b->addr_va) {
		printm("VD", "dump_curr_bs: invalid bs_start_va!\n");
		return;
	}
	printm("VD", "chn(%u): dump_curr_bs va(0x%lx) size(%d)\n", it->chn, b->addr_va, b->size);
	if (n)
		printm("VD", "%*ph\n", n, (const void *)(uintptr_t)b->addr_va);
}

static int start_h26x(struct vdodec_item *it, struct vdodec_chn *c, struct video_entity_job_t *job)
{
	KDRV_VDODEC_H26X_PARAM *prm = &it->d.h26x.param;
	unsigned int seen, flag = c->user_flag;
	unsigned long flags;
	int ret;

	ret = vdodec_h26x_parse(prm, job, it->codec, &flag, &seen);
	if (ret == VDODEC_ERR_MISSING)
		vd_err("Error missing required input property: %08X\n", seen);
	else if (ret == VDODEC_ERR_ALIGN)
		vd_err("Error DST_BG_DIM(%ux%u) is not match alignment with %s(64x64)\n",
		       prm->hdal_rec_bg_dim >> 16, prm->hdal_rec_bg_dim & 0xffff,
		       it->codec == VDODEC_CODEC_H264 ? "H.264" : "H.265");
	else if (ret == VDODEC_ERR_SUB_RATIO)
		vd_err("Error unsupported SUB_YUV_RATIO\n");
	else if (ret == VDODEC_ERR_SPLIT_BS)
		vd_err("bitstream (%u) longer than its buffers (%u + %u)\n",
		       prm->bs_size, job->in_buf.buf[0].size, job->in_buf.buf[1].size);
	else if (ret == VDODEC_ERR_OUT_SIZE)
		vd_err("output buffer 0x%lx+%u too small for DST_BG_DIM %ux%u and its MB info\n",
		       (unsigned long)job->out_buf.buf[0].addr_pa, job->out_buf.buf[0].size,
		       prm->hdal_rec_bg_dim >> 16, prm->hdal_rec_bg_dim & 0xffff);
	else if (ret)
		vd_err("Error job property is null (id:%u)\n", job->id);
	if (ret) {
		vd_err("chn(%u): h26xdec_parse_in_property_to_job_item fail(%d)\n", it->chn, ret);
		return ret;
	}
	c->user_flag = flag;
	prm->frame_id = job->id;
	prm->codec_type = it->codec;
	prm->fd = (unsigned int)job->fd;
	it->ref_pa = (unsigned int)prm->out_frame_buffer.addr_pa;
	vd_log(2, "h26xd_parse_in_prop: fd(0x%x) job(%u) bs_size(%u) bg_dim(%u, %u) sub_yuv_ratio(%u) max_ref(%u)\n",
	       job->fd, job->id, prm->bs_size, prm->hdal_rec_bg_dim >> 16,
	       prm->hdal_rec_bg_dim & 0xffff, prm->sub_yuv_ratio, prm->hdal_max_ref_num);
	if (vdodec_dump_bs)
		dump_bs(it);

	spin_lock_irqsave(&vdodec_chn_lock, flags);
	c->codec = it->codec;
	c->set.h26x = *prm;
	spin_unlock_irqrestore(&vdodec_chn_lock, flags);

	/* on the list before the trigger: the callback may come at once */
	it->state = VDODEC_JOB_TRIGGERED;
	vdodec_item_link(it);
	ret = kdrv_videodec_h26x_set(c->kdrv_id, H26XD_SET_INIT, &it->d.h26x);
	if (ret) {
		vd_err("chn(%u): kdrv_h26x_set fail(%d)\n", it->chn, ret);
		goto unlink;
	}
	vd_log(1, "chn(%u): kdrv_h26x_trig, jid(%u), kdrv_id(0x%x)\n", it->chn, job->id, c->kdrv_id);
	ret = kdrv_videodec_h26x_trigger(c->kdrv_id, &it->d.h26x);
	if (ret) {
		vd_err("chn(%u): kdrv_h26x_trig fail(%d)\n", it->chn, ret);
		goto unlink;
	}
	return 0;
unlink:
	vdodec_item_unlink(it);
	it->state = VDODEC_JOB_PUTJOB;
	return ret;
}

#if !VDODEC_CHIP_OWN_JPEG
int vdodec_jpeg_start(struct vdodec_item *it, struct vdodec_chn *c, struct video_entity_job_t *job)
{
	const struct vdodec_jpeg_ops *j = vdodec_jpeg();
	unsigned int flag = c->user_flag;
	unsigned long flags;
	int ret;

	if (!j)
		return -1;
	ret = vdodec_jpeg_parse(&it->d.jpeg, job, &flag);
	if (ret) {
		vd_err("chn(%u): jpegdec_parse_in_property_to_job_item fail(%d)\n", it->chn, ret);
		return ret;
	}
	c->user_flag = flag;
	spin_lock_irqsave(&vdodec_chn_lock, flags);
	c->codec = VDODEC_CODEC_JPEG;
	c->set.jpeg = it->d.jpeg;
	spin_unlock_irqrestore(&vdodec_chn_lock, flags);

	it->state = VDODEC_JOB_TRIGGERED;
	vdodec_item_link(it);
	vd_log(1, "chn(%u): kdrv_jpeg_trig, jid(%u), id(%d)\n", it->chn, job->id, c->kdrv_id);
	ret = j->trigger(c->kdrv_id, &it->d.jpeg, it);
	if (ret) {
		vd_err("chn(%u): kdrv_jpeg_trig fail(%d)\n", it->chn, ret);
		vdodec_item_unlink(it);
		it->state = VDODEC_JOB_PUTJOB;
	}
	return ret;
}
#endif

static int vdodec_putjob(void *p)
{
	struct video_entity_job_t *job = p;
	unsigned int fd = (unsigned int)job->fd;
	unsigned int chip = EM_FD_CHIP(fd), chn = EM_FD_MINOR(fd);
	int codec = vdodec_job_codec(job);
	struct vdodec_item *it;
	struct vdodec_chn *c;
	int ret;

	if (codec < 0) {
		vd_err("[VD]unknown bs type, jid(%u)\n", job->id);
		goto fail;
	}
	if (!codec_enabled(codec))
		goto fail;
	vd_log(1, "%s vdodec_putjob, jid(%u)\n", vdodec_codec_name(codec), job->id);
	if (job->next_job) {
		vd_err("Error job %u has multi_job. should never happen for decoder\n", job->id);
		goto fail;
	}
	if (EM_FD_ENGINE(fd)) {
		vd_err("Error to use (chip %u, chn %u) engine %u, must be 0\n", chip, chn,
		       EM_FD_ENGINE(fd));
		goto fail;
	}
	if (!job->callback) {
		vd_err("Error job %u has null callback pointer\n", job->id);
		goto fail;
	}
	c = vdodec_chn_of(chip, chn);
	if (!c || chip >= VDODEC_MAX_CHIP) {
		vd_err("Exceed max chn_data array. chip(%u) chn(%u)\n", chip, chn);
		goto fail;
	}
	it = item_get();
	if (!it) {
		vd_err("can not allocate job item job %u\n", job->id);
		goto fail;
	}
	it->job = job;
	it->job_id = job->id;
	it->chip = chip;
	it->chn = chn;
	it->fd = fd;
	it->codec = codec;
	it->ref_pa = ~0u;
	it->state = VDODEC_JOB_PUTJOB;
	c->chip = chip;
	c->chn = chn;

	if (chn_bind(c, codec, chip, fd))
		goto fail_item;
	ret = codec == VDODEC_CODEC_JPEG ? vdodec_jpeg_start(it, c, job) : start_h26x(it, c, job);
	if (ret)
		goto fail_item;
	return 0;

fail_item:
	vdodec_item_put(it);
fail:
	vd_err("%s vdodec_putjob fail, jid(%u)\n", vdodec_codec_name(codec), job->id);
	fail_job(job);
	return 0;
}

static int vdodec_stop(unsigned int fd)
{
	struct vdodec_chn *c = vdodec_chn_of(EM_FD_CHIP(fd), EM_FD_MINOR(fd));
	unsigned long flags;
	int ret;

	if (!c)
		return -1;
	vd_log(1, "stop decoder %s, fd(0x%x), kdrv_id(0x%x)\n", vdodec_codec_name(c->codec), fd,
	       c->kdrv_id);
	if (!c->kdrv_id)
		return 0;
	ret = kdrv_close(c->kdrv_id);
	if (ret) {
		vd_err("kdrv_close fail, fd(0x%x), id(0x%x)\n", fd, c->kdrv_id);
		return -1;
	}
	spin_lock_irqsave(&vdodec_chn_lock, flags);
	c->kdrv_id = 0;
	if (c->codec != VDODEC_CODEC_JPEG)
		c->max_ref = 0;
	spin_unlock_irqrestore(&vdodec_chn_lock, flags);
	return 0;
}

/* ---- completions ---- */

void vdodec_finish(struct vdodec_item *it)
{
	struct video_entity_job_t *job = it->job;

	job->callback(job);
	it->state = VDODEC_JOB_CALLBACK_DONE;
	vdodec_item_unlink(it);
	vd_log(1, "chn(%u): vg_cb finish, jid(%u) st(%d)\n", it->chn, it->job_id, job->status);
	if (!it->res_out)
		vdodec_item_put(it);
}

static int h26xdec_callback(KDRV_VDODEC_H26X_CB_DATA *r)
{
	struct vdodec_item *it;
	struct vdodec_chn *c;
	unsigned long flags;
	int n;

	if (!r)
		return 0;
	it = vdodec_item_find_job(r->frame_id);
	if (!it) {
		vd_err("can not find job item id %u\n", r->frame_id);
		return 0;
	}
	if (it->state != VDODEC_JOB_TRIGGERED || !it->job) {
		vd_err("Error job %u should not callback from kdrv_h26xdec, state(%d)\n",
		       r->frame_id, it->state);
		return 0;
	}
	it->job->status = JOB_STATUS_FAIL;
	if (r->status == 0) {
		n = vdodec_h26x_out_props(&it->job->out_prop, r);
		if (n < 0)
			vd_err("h26xdec_vg_callback: unusable result (sub_yuv_ratio %u, sub_bg_dim %ux%u): %d\n",
			       r->sub_yuv_ratio, r->sub_bg_dim.w, r->sub_bg_dim.h, n);
		else
			it->job->status = JOB_STATUS_FINISH;
		c = vdodec_chn_of(it->chip, it->chn);
		spin_lock_irqsave(&vdodec_chn_lock, flags);
		c->cb.h26x = *r;
		spin_unlock_irqrestore(&vdodec_chn_lock, flags);
		vd_log(2, "h26xd_vg_cb: frm_id(%u) dst_fmt(%#08x) out_dim(%ux%u) out_bg_dim(%ux%u) poc(%d)\n",
		       r->frame_id, r->dst_fmt, r->out_dim.w, r->out_dim.h, r->out_bg_dim.w,
		       r->out_bg_dim.h, r->poc);
	}
	vdodec_finish(it);
	return 0;
}

static int h26xdec_reserve_buf(unsigned int pa, unsigned int priv, unsigned int frame_id)
{
	struct vdodec_item *it = item_find_ref(pa, frame_id);
	struct vdodec_chn *c;
	unsigned long flags;

	if (!it || !it->job) {
		vd_err("h26xdec_reserve_buffer: can not find job item by phy_addr 0x%x\n", pa);
		return -1;
	}
	it->res_out = video_reserve_buffer(it->job, 1);
	if (!it->res_out) {
		vd_err("video_reserve_buffer fail by phy_addr 0x%x\n", pa);
		return -1;
	}
	c = vdodec_chn_of(it->chip, it->chn);
	spin_lock_irqsave(&vdodec_chn_lock, flags);
	c->cur_ref++;
	if (c->max_ref < c->cur_ref)
		c->max_ref = c->cur_ref;
	spin_unlock_irqrestore(&vdodec_chn_lock, flags);
	return 0;
}

static int h26xdec_free_buf(unsigned int pa, unsigned int priv, unsigned int frame_id)
{
	struct vdodec_item *it = item_find_ref(pa, frame_id);
	struct vdodec_chn *c;
	unsigned long flags;
	void *h;

	if (!it) {
		vd_err("h26xdec_free_buffer: can not find job item by phy_addr 0x%x\n", pa);
		return -1;
	}
	h = it->res_out;
	if (!h) {
		vd_log(1, "res_out(NULL) no need to free!!!\n");
		return 0;
	}
	it->res_out = NULL;
	if (video_free_buffer(h) < 0) {
		vd_err("video_free_buffer fail by phy_addr 0x%x\n", pa);
		return -1;
	}
	c = vdodec_chn_of(it->chip, it->chn);
	spin_lock_irqsave(&vdodec_chn_lock, flags);
	if (c->cur_ref)
		c->cur_ref--;
	spin_unlock_irqrestore(&vdodec_chn_lock, flags);
	/* a reference dropped before its job's callback keeps the item */
	if (it->state == VDODEC_JOB_CALLBACK_DONE)
		vdodec_item_put(it);
	return 0;
}

static KDRV_VDODEC_H26X_CB_OPS h26xdec_cb_ops = {
	.callback = h26xdec_callback,
	.reserve_buf = h26xdec_reserve_buf,
	.free_buf = h26xdec_free_buf,
};

#if !VDODEC_CHIP_OWN_JPEG
static INT32 jpegdec_callback(VOID *result, VOID *user_data)
{
	KDRV_VDOJPGD_RESULT *r = result;
	struct vdodec_item *it = user_data;
	struct vdodec_chn *c;
	unsigned long flags;

	if (!r || !it) {
		vd_err("Error: jpeg_result or its job item is null\n");
		return 0;
	}
	if (!it->job) {
		vd_err("Error job %u has null job pointer\n", r->job_id);
		goto out;
	}
	if (it->state != VDODEC_JOB_TRIGGERED) {
		vd_err("Error job %u should not callback from kdrv_jpegdec, state(%d)\n", r->job_id,
		       it->state);
		goto out;
	}
	it->job->status = JOB_STATUS_FAIL;
	if (r->status == 0) {
		if (vdodec_jpeg_out_props(&it->job->out_prop, r) >= 0)
			it->job->status = JOB_STATUS_FINISH;
		c = vdodec_chn_of(it->chip, it->chn);
		spin_lock_irqsave(&vdodec_chn_lock, flags);
		c->cb.jpeg = *r;
		spin_unlock_irqrestore(&vdodec_chn_lock, flags);
	}
	vdodec_finish(it);
	return 0;
out:
	if (!it->res_out)
		vdodec_item_put(it);
	return 0;
}

/* ---- exported ---- */

int kflow_videodec_jpeg_get(unsigned int fd, int param_id, void *param)
{
	unsigned int chip = EM_FD_CHIP(fd), chn = EM_FD_MINOR(fd);
	const struct vdodec_jpeg_ops *j;
	KFLOW_VDODEC_JPEG_SHIFT *q = param;
	struct vdodec_chn *c;
	KDRV_VDOJPGD_SHIFT s;
	int ret;

	if (EM_FD_ENGINE(fd)) {
		vd_err("Error to use (chip %u, chn %u) engine %u, must be 0\n", chip, chn,
		       EM_FD_ENGINE(fd));
		return 0;
	}
	if (param_id != KFLOW_VDODEC_JPEG_GET_SHIFT || !q) {
		vd_err("fd = %x, parm_id = %d\n", fd, param_id);
		return -1;
	}
	c = vdodec_chn_of(chip, chn);
	if (!c)
		return -1;
	if (!c->kdrv_id) {
		ret = kdrv_open(VDODEC_CODEC_JPEG, chip);
		if (ret < 0)
			return 0;
		c->kdrv_id = (unsigned int)ret;
		c->job_fd = fd;
		c->codec = VDODEC_CODEC_JPEG;
	}
	j = vdodec_jpeg();
	if (!j)
		return 0;
	s.bs_addr_va = q->in[0];
	s.bs_addr_pa = q->in[1];
	s.bs_size = q->in[2];
	s.offset = 0;
	ret = j->get(c->kdrv_id, VDODEC_GET_JPEG_SHIFT_OFFSET, &s);
	q->out = s.offset;
	return ret;
}
EXPORT_SYMBOL(kflow_videodec_jpeg_get);
#endif

/* ---- module ---- */

static int __init vdodec_init(void)
{
	unsigned char info[3] = { 0 };
	int i;

	for (i = 0; i < VDODEC_MAX_CHIP; i++) {
		INIT_LIST_HEAD(&vdodec_chip_lists[i].head);
		spin_lock_init(&vdodec_chip_lists[i].lock);
	}
	vdodec_chns = kvcalloc(VDODEC_CHANNELS, sizeof(*vdodec_chns), GFP_KERNEL);
	items = kvcalloc(VDODEC_ITEMS, sizeof(*items), GFP_KERNEL);
	fails = kvcalloc(max_job_array ? max_job_array : 1, sizeof(*fails), GFP_KERNEL);
	cb_wq = alloc_ordered_workqueue("decoder_cb", WQ_HIGHPRI);
	if (!vdodec_chns || !items || !fails || !cb_wq) {
		vd_err("Fail to allocate vg data!\n");
		goto fail;
	}
	for (i = 0; i < (int)max_job_array; i++)
		INIT_LIST_HEAD(&fails[i].list);

	if (kdrv_videodec_h26x_get(0, H26XD_GET_CHIP_INFO, info) < 0) {
		vd_err("Fail to get module info.\n");
	} else {
		decode_entity.chips = info[0] ? info[0] : 1;
		decode_entity.minors = max_minor_num;
		if (video_entity_register(&decode_entity) == 0)
			registered = 1;
	}
	kdrv_videodec_h26x_set(0, H26XD_SET_CB_FUNC, &h26xdec_cb_ops);
	vdodec_jpeg_init();

	vdodec_proc_init();
	vdodec_ioctl_init();
	pr_info("[VD]Decoder flow v%d.%d.%d.%d (open)\n", VDODEC_VER >> 24, (VDODEC_VER >> 16) & 0xff,
		(VDODEC_VER >> 8) & 0xff, VDODEC_VER & 0xff);
	return 0;
fail:
	if (cb_wq)
		destroy_workqueue(cb_wq);
	kvfree(fails);
	kvfree(items);
	kvfree(vdodec_chns);
	return -ENOMEM;
}

static void __exit vdodec_exit(void)
{
	int i;

	vdodec_ioctl_exit();
	vdodec_proc_exit();
	if (registered)
		video_entity_deregister(&decode_entity);
	/* the vendor leaves its kdrv channels open; close them */
	for (i = 0; i < VDODEC_CHANNELS; i++)
		if (vdodec_chns[i].kdrv_id)
			kdrv_close(vdodec_chns[i].kdrv_id);
	/*
	 * open_h26xdec tears a closed channel down later, calling back for
	 * the pictures it still held: wait for that before the items go
	 * (the vendor's h26xdec does not know the id and closes at once).
	 */
	kdrv_videodec_h26x_set(0, H26XD_SET_FLUSH, NULL);
	cancel_delayed_work_sync(&fail_work);
	fail_work_fn(NULL);
	destroy_workqueue(cb_wq);
	vdodec_jpeg_exit();
	kvfree(fails);
	kvfree(items);
	kvfree(vdodec_chns);
}

module_init(vdodec_init);
module_exit(vdodec_exit);

MODULE_DESCRIPTION("HDAL video decoder flow (em decoder entity), open replacement for kflow_videodec.ko");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
