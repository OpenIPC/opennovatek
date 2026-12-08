// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: graphs. VPD_SET_GRAPH stores a description in one of eight
 * slots; VPD_APPLY turns the slots it names into new gs graph versions
 * (em fds for the entities, their parameters through em_set_param(), one
 * gs link per line link with the entity's output pools, the entity
 * features as gs modes), sets the pool layouts and applies them together.
 * A version replaced by a newer one is deleted when gs reports it idle.
 *
 * A slot keeps the description its applied version was built from
 * (adesc, an) apart from the latest one VPD_SET_GRAPH stored (desc, n):
 * a graph may be set again while applied, and everything that looks at
 * the applied version (pool layouts, lookups, /proc) indexes priv by the
 * description it was built from. VPD_APPLY builds candidate versions
 * (cpriv) and commits each one only once gs has switched to it.
 */
#include <linux/compat.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <comm/util/info.h>
#include "vpd_int.h"

#define VPD_SMALL_GRAPH_MAX	98304
#define VPD_LARGE_GRAPH_UNIT	30720	/* per max_channels */
#define VPD_UPDATE_MAX		(sizeof(vpd_update_entity_t) + 8192)

/* em fd and parameters of one entity in one version */
struct vpd_epriv {
	unsigned int fd;
	int ver;
	void *pools[VPD_MAX_BUFFER_NUM];
};

struct vpd_version {
	struct list_head node;
	int ver_no;
	int ver_id;
	int n;
	unsigned int *fds;
};

struct vpd_slot {
	void *desc;			/* the latest description, vpd_graph_t first */
	unsigned int len;
	int n;				/* its entities */
	void *adesc;			/* the applied version's description (may be desc) */
	int an;				/* its entities: priv[0..an) */
	struct vpd_epriv *priv;		/* of the applied version */
	int applied;
	struct vpd_epriv *cpriv;	/* candidate version during VPD_APPLY: priv[0..n) */
	int cver_no, cver_id;
	GRAPH_HDL gs_graph;
	int ver_no;			/* current version */
	int ver_id;
	struct list_head old;		/* versions waiting for gs to go idle */
	char name[20];
};

static struct vpd_slot slots[VPD_MAX_GRAPH_ID + 1];
static unsigned int *fd_table;		/* vpd_fd_slot() -> em fd */
static int ver_counter;
static struct workqueue_struct *vpd_wq;
static struct work_struct retire_work;

/* ---- em fds ---- */

unsigned int vpd_em_fd(unsigned int em_type, int chip, int engine, int minor)
{
	int s = vpd_fd_slot(em_type, chip, engine, minor);

	if (s < 0 || s >= VPD_FD_SLOTS)
		return 0;
	if (!fd_table[s])
		fd_table[s] = em_alloc_fd(em_type, chip, engine, minor);
	return fd_table[s];
}

/* ---- descriptions ---- */

static vpd_graph_t *hdr(struct vpd_slot *s)
{
	return s->desc;
}

static int entity_index(void *desc, vpd_entity_t *e)
{
	vpd_entity_t *p = NULL;
	int i = 0;

	while ((p = vpd_graph_next_entity(desc, p))) {
		if (p == e)
			return i;
		i++;
	}
	return -1;
}

unsigned int vpd_graph_max_len(unsigned int type)
{
	if (type == GRAPH_ENCODE || type == GRAPH_DISPLAY || type == GRAPH_FILE_ENC)
		return VPD_LARGE_GRAPH_UNIT * (max_channels > 0 ? max_channels : 1);
	return VPD_SMALL_GRAPH_MAX;
}

static int pick_slot(int id)
{
	int i;

	if (VPD_GRAPH_ID(id))
		return VPD_GRAPH_ID(id) <= VPD_MAX_GRAPH_ID ? VPD_GRAPH_ID(id) : -1;
	for (i = 1; i <= VPD_MAX_GRAPH_ID; i++)
		if (!slots[i].desc || !hdr(&slots[i])->valid)
			return i;
	return -1;
}

static long set_graph(void __user *arg)
{
	vpd_graph_t h;
	struct vpd_slot *s;
	void *desc;
	int idx, n, id;

	if (copy_from_user(&h, arg, sizeof(h)))
		return -EFAULT;
	/*
	 * a converted 32-bit description was held to this limit at its own
	 * size (vpd_compat.c); its native form here is a little longer. A
	 * 32-bit caller's native-numbered VPD_SET_GRAPH is held to it here.
	 */
	if (h.len < (int)sizeof(h) ||
	    (!vpd_converted_call() && (unsigned int)h.len >= vpd_graph_max_len(h.type))) {
		vpd_err("set_graph: size %d (max %u)\n", h.len, vpd_graph_max_len(h.type));
		return -EINVAL;
	}
	desc = kvmalloc(h.len, GFP_KERNEL);
	if (!desc)
		return -ENOMEM;
	if (copy_from_user(desc, arg, h.len)) {
		kvfree(desc);
		return -EFAULT;
	}
	n = vpd_graph_check(desc, h.len, 4096);
	if (n < 0) {
		vpd_err("set_graph: bad description (%d)\n", n);
		kvfree(desc);
		return -EINVAL;
	}
	mutex_lock(&vpd_lock);
	idx = pick_slot(h.id);
	if (idx < 0) {
		mutex_unlock(&vpd_lock);
		vpd_err("set_graph: no free graph (max %d)\n", VPD_MAX_GRAPH_ID);
		kvfree(desc);
		return -ENOSPC;
	}
	s = &slots[idx];
	id = (h.id & 0xffff0000) | idx;
	((vpd_graph_t *)desc)->id = id;
	((vpd_graph_t *)desc)->valid = n ? 1 : 0;
	if (s->desc != s->adesc)
		kvfree(s->desc);	/* else the applied version still uses it */
	s->desc = desc;
	s->len = h.len;
	s->n = n;
	mutex_unlock(&vpd_lock);
	vpd_dbg("set_graph: graph %d type %u, %d entities\n", idx, h.type, n);
	if (put_user(id, (int __user *)((char __user *)arg + offsetof(vpd_graph_t, id))))
		return -EFAULT;
	return 0;
}

/* ---- applying ---- */

/* gs calls it from a work item; the empty version 0 comes as (0, 0, NULL) */
static int gs_notify(int status, int graph_ver_id, void *priv)
{
	vpd_dbg("gs notify: status %d ver_id %#x\n", status, graph_ver_id);
	if (status == GRAPH_VER_IDLE && vpd_wq)
		queue_work(vpd_wq, &retire_work);
	return 0;
}

/* 0 when gs deleted the version (and its parameters are gone), else gs's error */
static int retire_version(struct vpd_version *v, int force)
{
	int i, ret;

	ret = gs_del_graph_version(v->ver_id);
	if (ret == GS_OLD_VERSION_NOT_FINISH && !force)
		return ret;	/* still running: next idle notification */
	if (ret < 0 && ret != GS_CANNOT_FIND_GRAPH_VER)
		vpd_err("gs_del_graph_version %#x failed (%d)\n", v->ver_id, ret);
	for (i = 0; i < v->n; i++)
		if (v->fds[i])
			em_destroy_param(v->fds[i], v->ver_no);
	list_del(&v->node);
	kfree(v->fds);
	kfree(v);
	return 0;
}

/*
 * A replaced version is deleted once gs reports a version idle: gs refuses
 * (GS_OLD_VERSION_NOT_FINISH) a version that still has jobs, which is
 * then tried again at the next notification.
 */
int vpd_graph_retire(void)
{
	struct vpd_version *v, *n;
	int i, left = 0;

	for (i = 1; i <= VPD_MAX_GRAPH_ID; i++)
		list_for_each_entry_safe(v, n, &slots[i].old, node)
			left += retire_version(v, 0) != 0;
	return left;
}

static void retire_work_fn(struct work_struct *w)
{
	mutex_lock(&vpd_lock);
	vpd_graph_retire();
	mutex_unlock(&vpd_lock);
}

static void graph_name(struct vpd_slot *s, int idx)
{
	const char *fmt = "Empty_%d";

	if (hdr(s)->valid) {
		switch (hdr(s)->type) {
		case GRAPH_ENCODE: case GRAPH_DISPLAY: case GRAPH_FILE_ENC:
			fmt = "Video_%d";
			break;
		case GRAPH_AU_GRAB:
			fmt = "Au_Grab_%d";
			break;
		case GRAPH_AU_RENDER:
			fmt = "Au_Render_%d";
			break;
		case GRAPH_AU_LIVESOUND:
			fmt = "Au_Livesound_%d";
			break;
		}
	}
	snprintf(s->name, sizeof(s->name), fmt, idx);
}

static int util_graph_type(unsigned int type)
{
	switch (type) {
	case GRAPH_DISPLAY:
		return TYPE_DISPLAY;
	case GRAPH_ENCODE: case GRAPH_FILE_ENC:
		return TYPE_ENCODE;
	case GRAPH_AU_GRAB: case GRAPH_AU_RENDER: case GRAPH_AU_LIVESOUND:
		return TYPE_AUDIO;
	}
	return -1;
}

/*
 * An entity's sn: type [31:24], then chip, engine and minor. NA51103's
 * vpd takes chip [23:20], engine [19:12], minor [11:0]; NA51068's
 * (vpem_create_entity()) chip [19:16], engine [15:8], minor [7:0] -- its
 * HDAL's HDMI audio render is sn 0x80000101, engine 1 minor 1.
 */
#ifdef CHIP_NA51068
#define SN_CHIP(sn)	(((sn) >> 16) & 0xf)
#define SN_ENGINE(sn)	(((sn) >> 8) & 0xff)
#define SN_MINOR(sn)	((sn) & 0xff)
#else
#define SN_CHIP(sn)	(((sn) >> 20) & 0xf)
#define SN_ENGINE(sn)	(((sn) >> 12) & 0xff)
#define SN_MINOR(sn)	((sn) & 0xfff)
#endif

#ifdef CHIP_NA51068
/*
 * The em fd of an entity sn a graph has set up, 0 for none (nothing is
 * allocated). NA51068's user ABI names entities by sn (an SDK em fd), and
 * the em fds here are packed otherwise: the two agree only for engine 0.
 */
unsigned int vpd_sn_em_fd(unsigned int sn)
{
	unsigned int em_type = vpd_em_type(sn >> 24);
	int s;

	if (!em_type)
		return 0;
	s = vpd_fd_slot(em_type, SN_CHIP(sn), SN_ENGINE(sn), SN_MINOR(sn));
	if (s < 0 || s >= VPD_FD_SLOTS)
		return 0;
	return READ_ONCE(fd_table[s]);
}
#endif

static int setup_entity(struct vpd_slot *s, vpd_entity_t *e, struct vpd_epriv *p, int ver_no)
{
	static struct vpd_em_data d;	/* under vpd_lock */
	unsigned int sn = e->sn, em_type = vpd_em_type(sn >> 24);
	int i, gtype;

	p->fd = em_type ? vpd_em_fd(em_type, SN_CHIP(sn), SN_ENGINE(sn), SN_MINOR(sn)) : 0;
	if (!p->fd) {
		vpd_err("%s entity sn %#x: no em fd (type, engine or minor out of range, or em full)\n",
			vpd_entity_type_name(e->type), sn);
		return -1;
	}
	p->ver = ver_no;
	for (i = 0; i < VPD_MAX_BUFFER_NUM; i++)
		p->pools[i] = e->pool[i].enable ?
			vpd_pool_handle(e->pool[i].type, e->pool[i].ddr_id) : NULL;
	util_set_bindfd_by_fd(p->fd, e->ap_bindfd);
	gtype = util_graph_type(hdr(s)->type);
	if (gtype >= 0)
		util_set_graph_type_by_fd(p->fd, gtype);
	if (e->type == VPD_VPE_N_ENTITY_TYPE)
		return 0;	/* no parameters (the vendor has no vpe_n data either) */
	if (vpd_build_em_data(e, &d) < 0) {
		vpd_err("%s fd %#x: bad entity data (%d)\n", vpd_entity_type_name(e->type), p->fd, d.err);
		return -1;
	}
	if (d.pch >= 0)
		util_set_pch_by_fd(p->fd, d.pch);
	if (d.vch >= 0)
		util_set_vch_by_fd(p->fd, d.vch);
	if (em_set_param(p->fd, ver_no, d.w) < 0)
		vpd_err("set %s fd %#x parameters failed\n", vpd_entity_type_name(e->type), p->fd);
	return 0;
}

static void apply_features(int ver_id, vpd_entity_t *e, struct vpd_epriv *p)
{
	struct vpd_gs_mode modes[16];
	vpd_pool_t *pool = &e->pool[0];
	int i, n, f = e->feature;
	unsigned int in = pool->gs_flow_rate & 0xffff, out = (unsigned int)pool->gs_flow_rate >> 16;

	if (!f)
		return;
	if (in && out && out / in <= 1000 && in / out <= 1000)
		gs_set_flow_ratio(ver_id, p->fd, METHOD_BY_RATIO, in, out);
	else
		gs_set_flow_ratio(ver_id, p->fd, METHOD_BY_TIMESTAMP, 0, 0);
	if ((f & (VPD_FLAG_OUTBUF_MAX_CNT | VPD_FLAG_INBUF_MAX_CNT)) && pool->max_counts) {
		gs_set_buffer_count(ver_id, pool->name, pool->max_counts, MAX_BUF_COUNT);
		gs_set_buffer_count(ver_id, pool->name, (pool->count_decuple + 9) / 10,
				    REAL_BUF_COUNT);
	}
	n = vpd_feature_modes(f, modes);
	for (i = 0; i < n; i++)
		gs_set_entity_mode(ver_id, p->fd, modes[i].mode, modes[i].value1, 0);
	if ((f & VPD_FLAG_GROUP) && e->group_id != (int)VPLIB_NULL_VALUE)
		gs_set_entity_group_action(ver_id, p->fd, e->group_id, vpd_group_priority(e));
	/*
	 * the clock the flow-by-tick nodes follow (a display: vpe windows
	 * drawn on each of its ticks), at the entity's src_frame_rate
	 */
	if (f & VPD_FLAG_REFERENCE_CLOCK) {
		int fps = vpd_reference_clock_fps(e);

		if (gs_set_reference_clock(ver_id, p->fd, fps) < 0)
			vpd_err("fd %#x: gs_set_reference_clock(%d) failed\n", p->fd, fps);
		else
			vpd_dbg("fd %#x: reference clock %d fps\n", p->fd, fps);
	}
	/* Not done: VPD_FLAG_SYNC_TUNING (capture info) */
	if (f & VPD_FLAG_SYNC_TUNING)
		vpd_dbg("fd %#x: sync tuning not set (not implemented)\n", p->fd);
}

static void entity_binfo(vpd_entity_t *e, struct vpd_epriv *p, struct video_bufinfo_t *b)
{
	int i;

	memset(b, 0, sizeof(*b));
	b->fd = p->fd;
	if (e->pool[0].type == VPD_END_POOL)
		return;
	for (i = 0; i < VPD_MAX_BUFFER_NUM; i++) {
		vpd_pool_t *pl = &e->pool[i];

		if (!pl->enable)
			continue;
		b->count++;
		b->buf[i].btype = vpd_buf_type(pl->dst_fmt);
		b->buf[i].mtype = vpd_pool_is_variable(pl->type) ? 0x2001 : TYPE_FIX_MEM;
		b->buf[i].ddr_id = pl->ddr_id;
		b->buf[i].size = pl->size;
		b->buf[i].width = pl->width;	/* the vendor leaves them 0; gs uses them as the template */
		b->buf[i].height = pl->height;
		b->buf[i].vari_win_size = pl->win_size;
	}
}

static int apply_lines(struct vpd_slot *s, struct vpd_epriv *priv, int ver_id)
{
	static struct vpd_line line;	/* under vpd_lock */
	struct video_bufinfo_t binfo;
	int first = 1, i, j, ret;

	while (vpd_graph_next_line(s->desc, &line, first)) {
		first = 0;
		for (i = 0; i < (int)line.link_nr; i++) {
			vpd_entity_t *ein = line.in[i], *eout = line.out[i];
			int a = entity_index(s->desc, ein), b = entity_index(s->desc, eout);
			struct vpd_epriv *pin, *pout;
			BUFFER_POOL_HDL pools[VPD_MAX_BUFFER_NUM];

			if (a < 0 || b < 0)
				return -1;
			pin = &priv[a];
			pout = &priv[b];
			if (!pin->pools[0])
				continue;	/* no output pool: no link (as the vendor) */
			entity_binfo(ein, pin, &binfo);
			for (j = 0; j < VPD_MAX_BUFFER_NUM; j++)
				pools[j] = ein->pool[j].enable ? pin->pools[j] : NULL;
			ret = gs_add_link(ver_id, pin->fd, pout->fd, pools, &binfo,
					  ein->pool[0].name, NULL);
			if (ret < 0 && ret != GS_DUPLICATED_LINK)
				vpd_err("gs_add_link %#x -> %#x (%s) failed (%d)\n",
					pin->fd, pout->fd, ein->pool[0].name, ret);
			if (vpd_feature_on_link(ein->type, 0))
				apply_features(ver_id, ein, pin);
			if (vpd_feature_on_link(eout->type, 1))
				apply_features(ver_id, eout, pout);
		}
	}
	return 0;
}

static void keep_old_version(struct vpd_slot *s)
{
	struct vpd_version *v;
	int i;

	if (!s->applied)
		return;
	v = kzalloc(sizeof(*v), GFP_KERNEL);
	if (v)
		v->fds = kcalloc(s->an ? s->an : 1, sizeof(*v->fds), GFP_KERNEL);
	if (!v || !v->fds) {
		kfree(v);
		gs_del_graph_version(s->ver_id);	/* cannot track it: drop at once */
		return;
	}
	v->ver_no = s->ver_no;
	v->ver_id = s->ver_id;
	v->n = s->an;
	for (i = 0; i < s->an && s->priv; i++)
		v->fds[i] = s->priv[i].fd;
	list_add_tail(&v->node, &s->old);
}

/*
 * A candidate gs version of slot idx from its latest description (cpriv,
 * cver_no, cver_id); 0, or < 0 with nothing left behind. The applied
 * version is not touched until commit_candidate().
 */
static int apply_graph(int idx)
{
	struct vpd_slot *s = &slots[idx];
	struct vpd_epriv *priv;
	vpd_entity_t *e = NULL;
	int i = 0, ver_no, ver_id;

	if (!s->desc)
		return -EINVAL;
	graph_name(s, idx);
	if (!s->gs_graph) {
		s->gs_graph = gs_create_graph(gs_notify, s, s->name);
		if (!s->gs_graph) {
			vpd_err("gs_create_graph %s failed\n", s->name);
			return -EIO;
		}
	} else {
		gs_change_graph_name(s->gs_graph, s->name);
	}
	priv = kcalloc(s->n ? s->n : 1, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	ver_no = ++ver_counter;
	if (ver_counter >= 0x7fff0000)
		ver_counter = 0;
	ver_id = gs_new_graph_version(s->gs_graph, ver_no);
	if (ver_id < 0) {
		vpd_err("gs_new_graph_version %s %d failed (%d)\n", s->name, ver_no, ver_id);
		kfree(priv);
		return -EIO;
	}
	while ((e = vpd_graph_next_entity(s->desc, e))) {
		if (setup_entity(s, e, &priv[i], ver_no) < 0)
			goto fail;
		i++;
	}
	if (apply_lines(s, priv, ver_id) < 0)
		vpd_err("%s: bad line\n", s->name);
	s->cpriv = priv;
	s->cver_no = ver_no;
	s->cver_id = ver_id;
	return 0;
fail:
	while (--i >= 0)
		em_destroy_param(priv[i].fd, ver_no);
	gs_del_graph_version(ver_id);
	kfree(priv);
	printm("VP", "## Apply fail! %s %d ##\n", s->name, ver_no);
	return -EINVAL;
}

/* gs runs the candidate: it becomes the applied version, the one before is retired */
static void commit_candidate(struct vpd_slot *s)
{
	keep_old_version(s);
	kfree(s->priv);
	s->priv = s->cpriv;
	s->an = s->n;
	if (s->adesc != s->desc)
		kvfree(s->adesc);
	s->adesc = s->desc;
	s->ver_no = s->cver_no;
	s->ver_id = s->cver_id;
	s->applied = 1;
	s->cpriv = NULL;
	if (!quiet)
		pr_info("vpd: apply %s version %d\n", s->name, s->ver_no);
	printm("VP", "## Apply %s %d ##\n", s->name, s->ver_no);
}

/* the candidate was not applied (or gs refused it), its gs version is deleted: its parameters go */
static void drop_candidate(struct vpd_slot *s)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (s->cpriv[i].fd)
			em_destroy_param(s->cpriv[i].fd, s->cver_no);
	kfree(s->cpriv);
	s->cpriv = NULL;
	printm("VP", "## Apply refused %s %d ##\n", s->name, s->cver_no);
}

/*
 * Pool layouts: every pool gets, for each enabled, non-duplicate entity
 * pool of the applied graphs (or their candidates) that uses it, one
 * entry of that entity's buffer size and count (window size for variable
 * pools).
 */
static void set_pool_layouts(void)
{
	static int idx[VPD_POOL_TYPE_COUNT][VPD_MAX_DDR_NUM];	/* under vpd_lock */
	unsigned int t, ddr;
	int g;

	memset(idx, 0, sizeof(idx));
	for (t = 0; t < VPD_POOL_TYPE_COUNT; t++)
		for (ddr = 0; ddr < VPD_MAX_DDR_NUM; ddr++)
			if (vpd_pool_layout(t, ddr))
				gs_reset_pool_layout(vpd_pool_layout(t, ddr));
	for (g = 1; g <= VPD_MAX_GRAPH_ID; g++) {
		struct vpd_slot *s = &slots[g];
		struct vpd_epriv *priv = s->cpriv ? s->cpriv : s->priv;
		void *desc = s->cpriv ? s->desc : s->adesc;
		int max = s->cpriv ? s->n : s->an;
		vpd_entity_t *e = NULL;
		int n = 0, i;

		if ((!s->cpriv && !s->applied) || !((vpd_graph_t *)desc)->valid)
			continue;
		while (n < max && (e = vpd_graph_next_entity(desc, e))) {
			for (i = 0; i < VPD_MAX_BUFFER_NUM; i++) {
				vpd_pool_t *pl = &e->pool[i];
				void *layout;

				if (!pl->enable || pl->is_duplicate == 1 || pl->type >= VPD_END_POOL ||
				    pl->ddr_id >= VPD_MAX_DDR_NUM)
					continue;
				layout = vpd_pool_layout(pl->type, pl->ddr_id);
				if (!layout)
					continue;
				if (vpd_pool_is_variable(pl->type))
					gs_change_var_pool_layout_count(layout, pl->size, pl->win_size,
									priv[n].fd,
									idx[pl->type][pl->ddr_id]++,
									vpd_pool_hybrid_id(pl->type));
				else
					gs_change_fix_pool_layout_count(layout, pl->size,
									pl->count_decuple / 10,
									idx[pl->type][pl->ddr_id]++,
									vpd_pool_hybrid_id(pl->type));
			}
			n++;
		}
	}
}

/*
 * As the vendor: graphs are applied together, and an apply_graph() failure
 * fails the ioctl (-1). Unlike the vendor, a version gs refuses to switch
 * to (GS_OLD_VERSION_NOT_FINISH: the one before is still stopping) is
 * dropped and fails it too, so VPD's applied version stays the one gs runs.
 */
static long apply(void __user *arg)
{
	vpd_graph_list_t list;
	APPLY_LIST_HDL al;
	int i, ret = 0, gret = GS_OK, dropped = 0;

	if (copy_from_user(&list, arg, sizeof(list)))
		return -EFAULT;
	mutex_lock(&vpd_lock);
	al = gs_create_apply_list();
	if (!al) {
		mutex_unlock(&vpd_lock);
		vpd_err("gs_create_apply_list failed\n");
		return -1;
	}
	for (i = 0; i <= VPD_MAX_GRAPH_ID; i++) {
		if (!((unsigned int)list.array[0] & (1u << i)))
			continue;
		if (!slots[i].desc) {
			ret = -EFAULT;
			goto out;
		}
		if (slots[i].cpriv || apply_graph(i) < 0) {
			ret = -1;
			goto out;
		}
		gs_add_graph_to_apply_list(al, slots[i].cver_id);
	}
	set_pool_layouts();
	gret = gs_apply(al);
out:
	gs_destroy_apply_list(al);
	for (i = 0; i <= VPD_MAX_GRAPH_ID; i++) {
		struct vpd_slot *s = &slots[i];

		if (!s->cpriv)
			continue;
		if (!ret && gret == GS_OK) {
			commit_candidate(s);
			continue;
		}
		/* deletes the version unless gs switched to it (GS_WRONG_GRAPH: it is current) */
		if (gs_del_graph_version(s->cver_id) == GS_WRONG_GRAPH && !ret) {
			commit_candidate(s);
			continue;
		}
		drop_candidate(s);
		dropped = 1;
	}
	if (!ret && gret != GS_OK) {
		vpd_err("apply: gs refused a version switch (%d)\n", gret);
		ret = -1;
	}
	if (dropped && !ret)
		ret = -1;
	if (dropped)
		set_pool_layouts();	/* back to the versions that run */
	if (!ret)
		vpd_disp_applied();	/* the clear windows waiting for it */
	mutex_unlock(&vpd_lock);
	return ret;
}

/* ---- lookups ---- */

static int type_matches(unsigned int have, unsigned int want)
{
	if (want == VPD_H26X_ENC_ENTITY_TYPE || want == VPD_MJPEGE_ENTITY_TYPE)
		return have == VPD_H26X_ENC_ENTITY_TYPE || have == VPD_MJPEGE_ENTITY_TYPE;
	return have == want;
}

/* the em fd of the first entity of a type on a line of an applied graph, 0 if none */
static unsigned int line_fd(int id, int line_idx, unsigned int type, int *ver)
{
	static struct vpd_line line;	/* under vpd_lock */
	int g = VPD_GRAPH_ID(id), first = 1, i, k;
	struct vpd_slot *s;

	if (g < 1 || g > VPD_MAX_GRAPH_ID)
		return 0;
	s = &slots[g];
	if (!s->applied)
		return 0;
	while (vpd_graph_next_line(s->adesc, &line, first)) {
		first = 0;
		if ((int)line.line_idx != line_idx)
			continue;
		for (i = 0; i < (int)line.link_nr; i++) {
			vpd_entity_t *es[2] = { line.in[i], line.out[i] };

			for (k = 0; k < 2; k++)
				if (type_matches(es[k]->type, type)) {
					int n = entity_index(s->adesc, es[k]);

					if (n < 0 || n >= s->an)
						return 0;
					if (ver)
						*ver = s->priv[n].ver;
					return s->priv[n].fd;
				}
		}
	}
	return 0;
}

unsigned int vpd_channel_fd(int id, int line_idx, int which)
{
	static const unsigned int types[3] = {
		VPD_DOUT_ENTITY_TYPE, VPD_DIN_ENTITY_TYPE, VPD_DEC_ENTITY_TYPE,
	};

	if (which < 0 || which > 2)
		return 0;
	return line_fd(id, line_idx, types[which], NULL);	/* caller holds vpd_lock */
}

static long get_fd(void __user *arg)
{
	vpd_get_fd_t g;

	if (copy_from_user(&g, arg, sizeof(g)))
		return -EFAULT;
	mutex_lock(&vpd_lock);
	g.get_fd = line_fd(g.channel_fd.id, g.channel_fd.line_idx, g.type, NULL);
	mutex_unlock(&vpd_lock);
	if (copy_to_user(arg, &g, sizeof(g)))
		return -EFAULT;
	return 0;
}

static long query_graph(void __user *arg)
{
	vpd_query_graph_t q;
	int i, v;

	if (copy_from_user(&q, arg, sizeof(q)))
		return -EFAULT;
	if (VPD_GRAPH_ID(q.id))
		return 0;
	mutex_lock(&vpd_lock);
	for (i = 0; i <= VPD_MAX_GRAPH_ID; i++) {
		if (!slots[i].desc || hdr(&slots[i])->valid != 1)
			continue;
		v = (q.id & 0xffff0000) | i;
		if (put_user(v, (int __user *)(unsigned long)q.g_array + i)) {
			mutex_unlock(&vpd_lock);
			return -EFAULT;
		}
	}
	mutex_unlock(&vpd_lock);
	return 0;
}

static long update_entity(void __user *arg)
{
	static struct vpd_em_data d;	/* under vpd_lock */
	vpd_update_entity_t *u;
	vpd_entity_t *e;
	int len, size, ver = 0, ret = 0;
	unsigned int fd;

	if (get_user(len, (int __user *)((char __user *)arg + offsetof(vpd_update_entity_t, len))))
		return -EFAULT;
	if (len < (int)sizeof(*u) || len > (int)VPD_UPDATE_MAX)
		return -EINVAL;
	u = kmalloc(len, GFP_KERNEL);
	if (!u)
		return -ENOMEM;
	if (copy_from_user(u, arg, len)) {
		ret = -EFAULT;
		goto out_free;
	}
	e = &u->entity;
	size = vpd_entity_data_size(e->type);
	if (u->magic != VPD_ENTITY_MAGIC_NUM || size < 0 ||
	    u->entity_offs < offsetof(vpd_update_entity_t, entity_offs) ||
	    u->entity_offs > (unsigned int)len ||
	    (unsigned int)len - u->entity_offs < (unsigned int)size ||
	    offsetof(vpd_update_entity_t, entity_offs) + size > (unsigned int)len) {
		vpd_err("update_entity: bad entity (magic %#x type %u)\n", u->magic, e->type);
		ret = -EINVAL;
		goto out_free;
	}
	switch (e->type) {
	case VPD_CAP_ENTITY_TYPE: case VPD_DEC_ENTITY_TYPE: case VPD_VPE_1_ENTITY_TYPE:
	case VPD_H26X_ENC_ENTITY_TYPE:
		break;
	default:
		goto out_free;	/* the vendor ignores the others */
	}
	/* vpd_entity_data() expects the data right after the vpd_entity_t */
	memmove(vpd_entity_data(e), (char *)u + u->entity_offs, size);
	mutex_lock(&vpd_lock);
	fd = line_fd(u->channel_fd.id, u->channel_fd.line_idx, e->type, &ver);
	if (!fd) {
		mutex_unlock(&vpd_lock);
		vpd_dbg("update_entity: no %s on graph %#x line %d\n",
			vpd_entity_type_name(e->type), u->channel_fd.id, u->channel_fd.line_idx);
		goto out_free;
	}
	if (vpd_build_em_data(e, &d) < 0)
		vpd_err("update_entity: bad %s data (%d)\n", vpd_entity_type_name(e->type), d.err);
	else if (em_set_param(fd, ver, d.w) < 0)
		vpd_err("update_entity: em_set_param fd %#x failed\n", fd);
	util_set_bindfd_by_fd(fd, e->ap_bindfd);
	mutex_unlock(&vpd_lock);
out_free:
	kfree(u);
	return ret;
}

static long request_keyframe(void __user *arg)
{
	vpd_channel_fd_t c;
	unsigned int fd;

	if (copy_from_user(&c, arg, sizeof(c)))
		return -EFAULT;
	mutex_lock(&vpd_lock);
	fd = line_fd(c.id, c.line_idx, VPD_H26X_ENC_ENTITY_TYPE, NULL);
	mutex_unlock(&vpd_lock);
	if (!fd) {
		printm("VP", "request keyframe: no encoder on graph %#x line %d\n", c.id, c.line_idx);
		return -1;
	}
	return em_signal(fd, SIG_FORCE_KEYFRAME, NULL) < 0 ? -1 : 0;
}

static long alloc_usr_proc_fd(void __user *arg)
{
	vpd_usr_proc_fd_t u;
	unsigned int t;

	if (copy_from_user(&u, arg, sizeof(u)))
		return -EFAULT;
	t = vpd_em_type(u.type);
	mutex_lock(&vpd_lock);
	u.fd = t ? vpd_em_fd(t, u.chip, u.engine, u.minor) : 0;
	mutex_unlock(&vpd_lock);
	if (copy_to_user(arg, &u, sizeof(u)))
		return -EFAULT;
	/*
	 * The vendor returns the fd; but an audio entity's (types 0x80, 0x81)
	 * has bit 31 set, and a negative return is an error to libc: the
	 * HDAL (audiocap_init_p) then sees errno, not the fd it reads from
	 * the structure. Those return 0.
	 */
	return (int)u.fd < 0 ? 0 : u.fd;
}

long vpd_ioctl_graph(unsigned int cmd, void __user *arg)
{
	switch (cmd) {
	case VPD_SET_GRAPH:		return set_graph(arg);
	case VPD_APPLY:			return apply(arg);
	case VPD_QUERY_GRAPH:		return query_graph(arg);
	case VPD_GET_FD:		return get_fd(arg);
	case VPD_UPDATE_ENTITY_SETTING:	return update_entity(arg);
	case VPD_REQUEST_KEYFRAME:	return request_keyframe(arg);
	case VPD_ALLOC_USR_PROC_FD:	return alloc_usr_proc_fd(arg);
	}
	return -ENOTTY;
}

/* ---- em notifications ---- */

int vpd_entity_notify(enum notify_type type, int fd)
{
	vpd_sig_info_t sig;
	int info = vpd_notify_info_type(type);

	if (!info) {
		printm("VP", "notify type %d of fd %#x not passed on\n", type, fd);
		return 0;
	}
	memset(&sig, 0, sizeof(sig));
	sig.info_type = info;
	sig.general_notify.entity_type = vpd_entity_type_of_em(EM_FD_TYPE(fd));
	sig.general_notify.gmlib_vch = util_get_vch_by_fd(fd);
	return vpd_send_sig(&sig);
}

/* ---- /proc ---- */

int vpd_proc_graph_show(struct seq_file *m, void *v)
{
	int i, j;

	mutex_lock(&vpd_lock);
	seq_puts(m, "graph name             valid type entities version ver_id\n");
	for (i = 1; i <= VPD_MAX_GRAPH_ID; i++) {
		struct vpd_slot *s = &slots[i];
		vpd_entity_t *e = NULL;

		if (!s->desc)
			continue;
		seq_printf(m, "%5d %-16s %5d %4u %8d %7d %#x\n", i, s->name, hdr(s)->valid,
			   hdr(s)->type, s->n, s->applied ? s->ver_no : 0, s->applied ? s->ver_id : 0);
		j = 0;
		while ((e = vpd_graph_next_entity(s->desc, e))) {
			seq_printf(m, "      %-9s sn %#010x fd %#010x feature %#x pool %s\n",
				   vpd_entity_type_name(e->type), e->sn,
				   s->applied && s->desc == s->adesc && j < s->an ? s->priv[j].fd : 0,
				   e->feature,
				   e->pool[0].enable ? e->pool[0].name : "-");
			j++;
		}
	}
	mutex_unlock(&vpd_lock);
	return 0;
}

/* ---- init ---- */

int vpd_graph_init(void)
{
	int i;

	for (i = 0; i <= VPD_MAX_GRAPH_ID; i++)
		INIT_LIST_HEAD(&slots[i].old);
	fd_table = vzalloc(VPD_FD_SLOTS * sizeof(*fd_table));
	if (!fd_table)
		return -ENOMEM;
	INIT_WORK(&retire_work, retire_work_fn);
	vpd_wq = alloc_ordered_workqueue("vpd_retire", 0);
	if (!vpd_wq) {
		vfree(fd_table);
		return -ENOMEM;
	}
	return 0;
}

void vpd_graph_exit(void)
{
	struct vpd_version *v, *n;
	int i;

	destroy_workqueue(vpd_wq);
	vpd_wq = NULL;
	for (i = 0; i <= VPD_MAX_GRAPH_ID; i++) {
		struct vpd_slot *s = &slots[i];

		list_for_each_entry_safe(v, n, &s->old, node)
			retire_version(v, 1);
		if (s->applied)
			gs_del_graph_version(s->ver_id);
		if (s->gs_graph)
			gs_destroy_graph(s->gs_graph);
		kfree(s->priv);
		if (s->adesc != s->desc)
			kvfree(s->adesc);
		kvfree(s->desc);
		memset(s, 0, sizeof(*s));
	}
	vfree(fd_table);
}
