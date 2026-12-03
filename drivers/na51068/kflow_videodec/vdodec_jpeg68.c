// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videodec, NA51068: the JPEG backend (vdodec_int.h) over
 * NA51068's kdrv_jpg interface, as the vendor kdrv_jpg.ko 1.00.022 exports
 * it and the vendor kflow_videodec.ko 0x01000F00 uses it:
 *
 *   id = kdrv_videodec_jpeg_open(chip, 0x3300)       0 or < 0: failed
 *   kdrv_videodec_jpeg_set(0, VDODEC_SET_CB_FUNC, &ops)  once, ops.callback only
 *   kdrv_videodec_jpeg_trigger(id, &p)                p: KDRV_VDODEC_PARAM, kept
 *                                                     until the callback
 *   ops.callback(&p, NULL)                            p.uiWidth / uiHeight /
 *                                                     yuv_fmt / errorcode filled
 *   kdrv_videodec_jpeg_close(id)
 *
 * The functions are taken by name when kdrv_jpg is loaded (it loads before
 * this module in vg_boot.sh), so the module loads, and decodes H.26x,
 * without it; JPEG jobs then fail. By name, not through the prototypes of
 * <kdrv_videojpeg/kdrv_videodec_jpeg.h>: NA51103's header there gives
 * the trigger a third argument, NA51068's does not.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/spinlock.h>
#include <linux/seq_file.h>
#include "../../na51103/kflow_videodec/vdodec_int.h"

#define JPEG68_SET_CB_FUNC	4	/* VDODEC_SET_CB_FUNC */

struct jpeg68_ops {
	INT32 (*open)(UINT32 chip, UINT32 engine);
	INT32 (*close)(UINT32 handle);
	INT32 (*trigger)(UINT32 handle, VOID *param);
	INT32 (*set)(UINT32 handle, UINT32 id, VOID *param);
};

static const char *const jpeg68_names[4] = {
	"kdrv_videodec_jpeg_open", "kdrv_videodec_jpeg_close",
	"kdrv_videodec_jpeg_trigger", "kdrv_videodec_jpeg_set",
};

static struct jpeg68_ops jops;
static int jops_ok;
static DEFINE_SPINLOCK(jops_lock);

static INT32 jpeg68_callback(VOID *param, VOID *unused);
static KDRV_CALLBACK_FUNC jpeg68_cb_ops = { .callback = jpeg68_callback };

static void jpeg68_put(void)
{
	void **f = (void **)&jops;
	int i;

	for (i = 0; i < 4; i++)
		if (f[i])
			__symbol_put(jpeg68_names[i]);
	memset(&jops, 0, sizeof(jops));
}

static const struct jpeg68_ops *jpeg68(void)
{
	unsigned long flags;
	void **f = (void **)&jops;
	int i, all = 1;

	if (READ_ONCE(jops_ok))
		return &jops;
	spin_lock_irqsave(&jops_lock, flags);
	if (!jops_ok) {
		for (i = 0; i < 4; i++) {
			f[i] = __symbol_get(jpeg68_names[i]);
			all &= f[i] != NULL;
		}
		if (all && jops.set(0, JPEG68_SET_CB_FUNC, &jpeg68_cb_ops) == 0)
			WRITE_ONCE(jops_ok, 1);
		else
			jpeg68_put();
	}
	spin_unlock_irqrestore(&jops_lock, flags);
	return jops_ok ? &jops : NULL;
}

int vdodec_jpeg_open(unsigned int chip)
{
	const struct jpeg68_ops *j = jpeg68();
	int id;

	if (!j) {
		vd_err("JPEG decoding needs kdrv_jpg.ko\n");
		return -1;
	}
	id = j->open(chip, KDRV_VDODEC_ENGINE_JPEG);
	if (id <= 0) {
		vd_err("kdrv_jpeg_open fail(%d)\n", id);
		return -1;
	}
	return id;
}

int vdodec_jpeg_close(unsigned int id)
{
	const struct jpeg68_ops *j = jpeg68();

	return j ? j->close(id) : -1;
}

int vdodec_jpeg_start(struct vdodec_item *it, struct vdodec_chn *c, struct video_entity_job_t *job)
{
	const struct jpeg68_ops *j = jpeg68();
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

	/* on the list before the trigger: the callback may come at once */
	it->state = VDODEC_JOB_TRIGGERED;
	vdodec_item_link(it);
	vd_log(1, "chn(%u): kdrv_jpeg_trig, jid(%u), id(%#x)\n", it->chn, job->id, c->kdrv_id);
	ret = j->trigger(c->kdrv_id, &it->d.jpeg);
	if (ret) {
		vd_err("chn(%u): kdrv_jpeg_trig fail(%d)\n", it->chn, ret);
		vdodec_item_unlink(it);
		it->state = VDODEC_JOB_PUTJOB;
	}
	return ret;
}

/* kdrv_jpg is done with p, the block of one of our items */
static INT32 jpeg68_callback(VOID *param, VOID *unused)
{
	KDRV_VDODEC_PARAM *p = param;
	struct vdodec_item *it;
	struct vdodec_chn *c;
	unsigned long flags;

	if (!p) {
		vd_err("Error: jpeg_result is null\n");
		return 0;
	}
	it = vdodec_item_find_job(p->job_id);
	if (!it || &it->d.jpeg != p || !it->job) {
		vd_err("can not find job item id %u\n", p->job_id);
		return 0;
	}
	if (it->state != VDODEC_JOB_TRIGGERED) {
		vd_err("Error job %u should not callback from kdrv_jpegdec, state(%d)\n", p->job_id,
		       it->state);
		return 0;
	}
	it->job->status = JOB_STATUS_FAIL;
	if (p->errorcode == 0) {
		if (vdodec_jpeg_out_props(&it->job->out_prop, p) >= 0)
			it->job->status = JOB_STATUS_FINISH;
		c = vdodec_chn_of(it->chip, it->chn);
		spin_lock_irqsave(&vdodec_chn_lock, flags);
		c->cb.jpeg = *p;
		spin_unlock_irqrestore(&vdodec_chn_lock, flags);
	}
	vdodec_finish(it);
	return 0;
}

void vdodec_jpeg_init(void)
{
	jpeg68();
}

void vdodec_jpeg_exit(void)
{
	if (jops_ok) {
		/* no callback into this module once it is gone */
		jops.set(0, JPEG68_SET_CB_FUNC, NULL);
		jpeg68_put();
		jops_ok = 0;
	}
}

void vdodec_jpeg_show_set(struct seq_file *m, const struct vdodec_chn *c)
{
	const KDRV_VDODEC_PARAM *j = &c->set.jpeg;

	seq_printf(m, "      INIT: fd(%#x) job_id(%u)\n", j->fd, j->job_id);
	seq_printf(m, "      IN_BUF: jpeg_hdr_addr(%#x) size(%u)\n", j->jpeg_hdr_addr, j->bs_size);
	seq_printf(m, "      OUT_BUF: y_addr(%#x) raw_size(%u)\n", j->y_addr, j->raw_size);
}

void vdodec_jpeg_show_cb(struct seq_file *m, const struct vdodec_chn *c)
{
	const KDRV_VDODEC_PARAM *j = &c->cb.jpeg;

	seq_printf(m, "      Callback: job_id(%u) dst_fmt(%#08x) errorcode(%#x)\n", j->job_id,
		   vdodec_vpd_buf_type(j->yuv_fmt), j->errorcode);
	seq_printf(m, "                out_dim(%ux%u) out_bg_dim(%ux%u)\n", j->uiWidth, j->uiHeight,
		   (j->uiWidth + 15) & ~15u, (j->uiHeight + 15) & ~15u);
}
