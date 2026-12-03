// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_osg: the handle-based kdrv_osg_* interface (no user on these
 * boards except kdrv_osg_get(OSG_KDRV_PARAM_HW_INFO) from kflow_osg).
 *
 * A handle (chip * engines + engine) collects a target, then per job an
 * operation cfg (graph, mask or mosaic) and GEN_NODE, which adds a job
 * from the current target and the last cfg set. kdrv_osg_trigger() puts
 * the collected jobs to the engine as one head and returns its trigger id;
 * the DONE_CB callback gets (trigger id, 0 or -1, 0) when they are done.
 */
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include "osg_int.h"

struct osg_node {
	struct list_head node;
	struct osg_drv_job_cfg cfg;
};

struct osg_handle {
	spinlock_t lock;
	bool open;
	u32 chip, eng;
	struct osg_drv_dst_img dst;
	struct osg_drv_graph_cfg graph;
	struct osg_drv_mask_cfg mask;
	struct osg_drv_mosaic_cfg mosaic;
	int last_op;			/* op of the last cfg set, -1 none */
	struct list_head nodes;		/* osg_node */
	osg_drv_cb cb;
	u32 ser_num;			/* last trigger id */
	u32 in_flight;
};

struct osg_trig {
	struct osg_drv_job_head head;
	struct osg_handle *h;
	u32 trig_id;
	u32 n;
	struct osg_drv_job_cfg cfg[];
};

static struct osg_handle handles[OSG_MAX_ENG];

static struct osg_handle *osg_handle_get(u32 handle)
{
	if (handle >= OSG_MAX_ENG)
		return NULL;
	return &handles[handle];
}

INT32 kdrv_osg_open(UINT32 chip, UINT32 eng)
{
	struct osg_handle *h;
	unsigned long flags;
	u32 idx;

	if (eng >= osg_max_eng_num || !osg_engine_present(chip, eng)) {
		osg_err("no engine %u/%u\n", chip, eng);
		return -1;
	}
	idx = chip * osg_max_eng_num + eng;
	h = osg_handle_get(idx);
	if (!h)
		return -1;
	spin_lock_irqsave(&h->lock, flags);
	h->open = true;
	h->chip = chip;
	h->eng = eng;
	spin_unlock_irqrestore(&h->lock, flags);
	return idx;
}
EXPORT_SYMBOL(kdrv_osg_open);

static void osg_drop_nodes(struct osg_handle *h, bool all)
{
	struct osg_node *n, *t;

	list_for_each_entry_safe_reverse(n, t, &h->nodes, node) {
		list_del(&n->node);
		kfree(n);
		if (!all)
			break;
	}
}

INT32 kdrv_osg_close(UINT32 handle)
{
	struct osg_handle *h = osg_handle_get(handle);
	unsigned long flags;

	if (!h)
		return -1;
	spin_lock_irqsave(&h->lock, flags);
	if (!h->open) {
		spin_unlock_irqrestore(&h->lock, flags);
		return -1;
	}
	osg_drop_nodes(h, true);
	h->open = false;
	h->last_op = -1;
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}
EXPORT_SYMBOL(kdrv_osg_close);

INT32 kdrv_osg_set(UINT32 handle, enum osg_kdrv_param_id id, void *p)
{
	struct osg_handle *h = osg_handle_get(handle);
	struct osg_node *n;
	unsigned long flags;
	INT32 ret = 0;

	if (!h)
		return -1;
	if (!p && id != OSG_KDRV_PARAM_GEN_NODE && id != OSG_KDRV_PARAM_FLUSH_NODE &&
	    id != OSG_KDRV_PARAM_FLUSH_ALL_NODE && id != OSG_KDRV_PARAM_DONE_CB)
		return -1;
	n = id == OSG_KDRV_PARAM_GEN_NODE ? kzalloc(sizeof(*n), GFP_ATOMIC) : NULL;
	spin_lock_irqsave(&h->lock, flags);
	if (!h->open) {
		ret = -1;
		goto out;
	}
	switch (id) {
	case OSG_KDRV_PARAM_GEN_NODE:
		if (!n || h->last_op < 0) {
			ret = -1;
			break;
		}
		n->cfg.op = h->last_op;
		n->cfg.dst_img = h->dst;
		if (h->last_op == OSG_DRV_GRAPH)
			n->cfg.graph = h->graph;
		else if (h->last_op == OSG_DRV_MASK)
			n->cfg.mask = h->mask;
		else
			n->cfg.mosaic = h->mosaic;
		list_add_tail(&n->node, &h->nodes);
		n = NULL;
		break;
	case OSG_KDRV_PARAM_FLUSH_NODE:
		osg_drop_nodes(h, false);
		break;
	case OSG_KDRV_PARAM_FLUSH_ALL_NODE:
		osg_drop_nodes(h, true);
		break;
	case OSG_KDRV_PARAM_DST_IMG:
		h->dst = *(struct osg_drv_dst_img *)p;
		break;
	case OSG_KDRV_PARAM_MOSAIC_CFG:
		h->mosaic = *(struct osg_drv_mosaic_cfg *)p;
		h->last_op = OSG_DRV_MOSAIC;
		break;
	case OSG_KDRV_PARAM_MASK_CFG:
		h->mask = *(struct osg_drv_mask_cfg *)p;
		h->last_op = OSG_DRV_MASK;
		break;
	case OSG_KDRV_PARAM_GRAPH_CFG:
		h->graph = *(struct osg_drv_graph_cfg *)p;
		h->last_op = OSG_DRV_GRAPH;
		break;
	case OSG_KDRV_PARAM_DONE_CB:
		h->cb = (osg_drv_cb)p;
		break;
	default:
		ret = -1;
	}
out:
	spin_unlock_irqrestore(&h->lock, flags);
	kfree(n);
	if (ret)
		osg_err("handle %u: set 0x%x failed\n", handle, id);
	return ret;
}
EXPORT_SYMBOL(kdrv_osg_set);

INT32 kdrv_osg_get(UINT32 handle, enum osg_kdrv_param_id id, void *p)
{
	struct osg_handle *h;
	unsigned long flags;
	INT32 ret = 0;

	if (!p)
		return -1;
	if (id == OSG_KDRV_PARAM_HW_INFO) {
		struct osg_drv_hw_info *hi = p;
		int n = osg_engine_count();

		hi->eng_num = osg_max_eng_num;
		hi->chip_num = n / osg_max_eng_num;
		hi->reserved = 0;
		return 0;
	}
	h = osg_handle_get(handle);
	if (!h)
		return -1;
	spin_lock_irqsave(&h->lock, flags);
	if (!h->open) {
		ret = -1;
		goto out;
	}
	switch (id) {
	case OSG_KDRV_PARAM_DST_IMG:
		*(struct osg_drv_dst_img *)p = h->dst;
		break;
	case OSG_KDRV_PARAM_MOSAIC_CFG:
		*(struct osg_drv_mosaic_cfg *)p = h->mosaic;
		break;
	case OSG_KDRV_PARAM_MASK_CFG:
		*(struct osg_drv_mask_cfg *)p = h->mask;
		break;
	case OSG_KDRV_PARAM_GRAPH_CFG:
		*(struct osg_drv_graph_cfg *)p = h->graph;
		break;
	case OSG_KDRV_PARAM_DONE_CB:
		*(osg_drv_cb *)p = h->cb;
		break;
	case OSG_KDRV_PARAM_TRIG_STS: {
		struct osg_drv_trig_sts *s = p;

		s->ser_num = h->ser_num;
		s->sts = h->in_flight ? 1 : 0;
		break;
	}
	default:
		ret = -1;
	}
out:
	spin_unlock_irqrestore(&h->lock, flags);
	return ret;
}
EXPORT_SYMBOL(kdrv_osg_get);

static void osg_trig_done(struct osg_drv_job_head *head)
{
	struct osg_trig *t = container_of(head, struct osg_trig, head);
	struct osg_handle *h = t->h;
	unsigned long flags;
	osg_drv_cb cb;
	int ok = 1;
	u32 i;

	for (i = 0; i < t->n; i++)
		if (t->cfg[i].sts != OSG_DRV_STS_DONE)
			ok = 0;
	spin_lock_irqsave(&h->lock, flags);
	cb = h->cb;
	if (h->in_flight)
		h->in_flight--;
	spin_unlock_irqrestore(&h->lock, flags);
	if (cb)
		cb(t->trig_id, ok ? 0 : (u32)-1, 0);
	kfree(t);
}

INT32 kdrv_osg_trigger(UINT32 handle, void *p_param)
{
	struct osg_handle *h = osg_handle_get(handle);
	struct osg_node *n, *tmp;
	struct osg_trig *t;
	unsigned long flags;
	u32 cnt = 0, i = 0;
	INT32 id;

	if (!h)
		return -1;
	spin_lock_irqsave(&h->lock, flags);
	list_for_each_entry(n, &h->nodes, node)
		cnt++;
	spin_unlock_irqrestore(&h->lock, flags);
	if (!cnt)
		return -1;
	t = kzalloc(struct_size(t, cfg, cnt), GFP_ATOMIC);
	if (!t)
		return -1;
	spin_lock_irqsave(&h->lock, flags);
	if (!h->open) {
		spin_unlock_irqrestore(&h->lock, flags);
		kfree(t);
		return -1;
	}
	INIT_LIST_HEAD(&t->head.job_list_root);
	list_for_each_entry_safe(n, tmp, &h->nodes, node) {
		if (i == cnt)
			break;
		t->cfg[i] = n->cfg;
		list_add_tail(&t->cfg[i].list, &t->head.job_list_root);
		list_del(&n->node);
		kfree(n);
		i++;
	}
	t->n = i;
	t->h = h;
	t->trig_id = ++h->ser_num;
	t->head.chip = h->chip;
	t->head.eng = h->eng;
	t->head.num = i;
	t->head.id = t->trig_id;
	t->head.callback = osg_trig_done;
	h->in_flight++;
	id = t->trig_id;
	spin_unlock_irqrestore(&h->lock, flags);

	if (osg_drv_ctl_put_job(&t->head) != OSG_DRV_STS_OK) {
		spin_lock_irqsave(&h->lock, flags);
		h->in_flight--;
		spin_unlock_irqrestore(&h->lock, flags);
		kfree(t);
		return -1;
	}
	return id & 0x7fffffff;
}
EXPORT_SYMBOL(kdrv_osg_trigger);

int osg_kdrv_init(void)
{
	int i;

	for (i = 0; i < OSG_MAX_ENG; i++) {
		spin_lock_init(&handles[i].lock);
		INIT_LIST_HEAD(&handles[i].nodes);
		handles[i].last_op = -1;
	}
	return 0;
}

void osg_kdrv_exit(void)
{
	unsigned long flags;
	int i;

	for (i = 0; i < OSG_MAX_ENG; i++) {
		spin_lock_irqsave(&handles[i].lock, flags);
		osg_drop_nodes(&handles[i], true);
		spin_unlock_irqrestore(&handles[i].lock, flags);
	}
}
