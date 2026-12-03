// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: entity types, registration, fds, per-fd containers, versioned
 * parameters and properties, notifications.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <comm/util/info.h>
#include <kflow_common/ms.h>
#include "em_int.h"

DEFINE_SPINLOCK(em_entity_lock);
DEFINE_SPINLOCK(em_ops_lock);
DEFINE_SPINLOCK(em_container_lock);
DEFINE_SPINLOCK(em_param_lock);
DEFINE_SPINLOCK(em_process_lock);
LIST_HEAD(em_entities);
struct vpd_operations *em_vpd_ops;
unsigned int em_notify_counts[VG_NOTIFY_TYPE_COUNT];

/* ---- entity types ---- */

static int cap_build(struct em_param *d, int pch);
static int generic_prepare_job_in(struct video_entity_job_t *job);
static int cap_merge(struct video_entity_job_t *job);

#define T(i, t, rt, mp, sz, bi) \
	{ .index = i, .type = t, .realtime = rt, .max_p = mp, .drv_sz = sz, .has_binfo = bi, \
	  .prepare_job_in = generic_prepare_job_in }

/* indices, types, realtime attribute, property counts and data sizes of the vendor table */
static struct em_type types[] = {
	T(0, TYPE_CAPTURE, 1, 16, 0x4c, 1),
	T(1, TYPE_DECODER, 1, 16, 0x30, 1),
	T(2, TYPE_ENCODER, 1, 16, 0, 0),
	T(3, TYPE_H26X_ENC, 1, 16, 0x234, 1),
	T(4, TYPE_JPEG_ENC, 0, 16, 0x3c, 1),
	T(5, TYPE_VPE, 1, 32, 0x124, 1),
	T(6, TYPE_DI, 1, 16, 0x2c, 1),
	T(7, TYPE_OSG, 1, 16, 0xc, 1),
	T(8, TYPE_DISPLAY0, 1, 16, 0x20, 0),
	T(9, TYPE_DISPLAY1, 1, 16, 0x20, 0),
	T(10, TYPE_DISPLAY2, 1, 16, 0x20, 0),
	T(11, TYPE_DISPLAY3, 1, 16, 0x20, 0),
	T(12, TYPE_AU_RENDER, 0, 16, 0x24, 1),
	T(13, TYPE_AU_GRAB, 0, 32, 0x338, 1),
	T(14, TYPE_DATAIN, 0, 16, 0x1c, 1),
	T(15, TYPE_DATAOUT, 0, 16, 0x14, 1),
	T(16, TYPE_IVS, 0, 16, 0x24, 1),
	T(17, TYPE_3DNR, 0, 16, 0x8, 1),
};
#undef T

const struct em_type *em_type_find(int type)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(types); i++)
		if (types[i].type == type)
			return &types[i];
	return NULL;
}

static void types_init(void)
{
	struct em_type *t = (struct em_type *)em_type_find(TYPE_CAPTURE);

	t->build_property = cap_build;
	t->merge_buf_out = cap_merge;
	/* the generic encoder type has no job handling in the vendor table either */
	((struct em_type *)em_type_find(TYPE_ENCODER))->prepare_job_in = NULL;
}

/* ---- containers ---- */

struct em_container *em_container_get(struct video_entity_t *e, unsigned int fd, bool create)
{
	struct rb_node **link, *parent = NULL;
	struct em_container *c, *n;
	unsigned long flags;

	spin_lock_irqsave(&em_container_lock, flags);
	link = &entity_root(e)->rb_node;
	while (*link) {
		parent = *link;
		c = rb_entry(parent, struct em_container, node);
		if (fd < c->fd)
			link = &parent->rb_left;
		else if (fd > c->fd)
			link = &parent->rb_right;
		else
			goto out;
	}
	c = NULL;
	if (!create)
		goto out;
	n = ms_cache_alloc(em_cache.container, sizeof(*n));
	if (!n) {
		em_err("container allocation failed, fd 0x%x\n", fd);
		goto out;
	}
	memset(n, 0, sizeof(*n));
	n->fd = fd;
	n->entity = e;
	INIT_LIST_HEAD(&n->pre_list);
	INIT_LIST_HEAD(&n->post_list);
	INIT_LIST_HEAD(&n->params);
	rb_link_node(&n->node, parent, link);
	rb_insert_color(&n->node, entity_root(e));
	c = n;
out:
	spin_unlock_irqrestore(&em_container_lock, flags);
	return c;
}

/* drops what a previous user of the fd left: parameters, hooks, counters */
static void container_clear(struct em_container *c)
{
	struct em_process *p, *pn;
	struct em_param *d, *dn;
	LIST_HEAD(procs);
	LIST_HEAD(params);
	unsigned long flags;

	spin_lock_irqsave(&em_process_lock, flags);
	list_splice_init(&c->pre_list, &procs);
	list_splice_init(&c->post_list, &procs);
	spin_unlock_irqrestore(&em_process_lock, flags);
	spin_lock_irqsave(&em_param_lock, flags);
	list_splice_init(&c->params, &params);
	spin_unlock_irqrestore(&em_param_lock, flags);
	list_for_each_entry_safe(p, pn, &procs, list)
		ms_cache_free(em_cache.process, p);
	list_for_each_entry_safe(d, dn, &params, list)
		ms_cache_free(em_cache.param, d);
	c->fail_count = 0;
	c->sync_target_fd = 0;
	c->sync_target = NULL;
	c->latency_target = NULL;
	memset(c->notify, 0, sizeof(c->notify));
	memset(&c->cb, 0, sizeof(c->cb));
}

/* jobs at the entity or queued, a completion running, or reserved buffers */
static bool container_busy(struct em_container *c)
{
	struct em_buf_handle *h;
	unsigned long flags;
	bool busy;

	spin_lock_irqsave(&em_stat_lock, flags);
	busy = c->put_job_count || c->list_count || c->ongoing_callback;
	spin_unlock_irqrestore(&em_stat_lock, flags);
	if (busy)
		return true;
	spin_lock_irqsave(&em_buf_lock, flags);
	list_for_each_entry(h, &em_buf_handles, list)
		if (h->container == c) {
			busy = true;
			break;
		}
	spin_unlock_irqrestore(&em_buf_lock, flags);
	return busy;
}

/*
 * At deregistration. A container still in use (a job or buffer handle
 * points at it) is left allocated, with a warning: freeing it would leave
 * those pointers dangling.
 */
void em_containers_free(struct video_entity_t *e)
{
	struct rb_root *root = entity_root(e);
	struct rb_node *n;
	unsigned long flags;
	int busy = 0;

	for (;;) {
		struct em_container *c;

		spin_lock_irqsave(&em_container_lock, flags);
		n = rb_first(root);
		if (n)
			rb_erase(n, root);
		spin_unlock_irqrestore(&em_container_lock, flags);
		if (!n)
			break;
		c = rb_entry(n, struct em_container, node);
		if (container_busy(c)) {
			busy++;
			continue;
		}
		container_clear(c);
		ms_cache_free(em_cache.container, c);
	}
	if (busy)
		pr_warn("em: %s deregistered with %d fd(s) still in use; their state is kept\n",
			e->name, busy);
}


/* ---- entities ---- */

/* lockless readers are fine: entities only come and go at module load/unload */
static struct video_entity_t *entity_by_type(int type)
{
	struct video_entity_t *e;
	struct list_head *l;

	for_each_entity(e, l)
		if (e->type == type)
			return e;
	return NULL;
}

struct video_entity_t *em_entity_by_fd(unsigned int fd)
{
	struct video_entity_t *e;
	unsigned long flags;

	spin_lock_irqsave(&em_entity_lock, flags);
	e = entity_by_type(EM_FD_TYPE(fd));
	spin_unlock_irqrestore(&em_entity_lock, flags);
	return e;
}

int video_entity_register(struct video_entity_t *entity)
{
	const struct em_type *t;
	unsigned long flags;

	if (!entity)
		return -1;
	if (entity->engines > EM_MAX_ENGINES || entity->minors > EM_MAX_MINORS) {
		em_err("Error %s engines %d minors %d over max engines %d minors %d\n",
		       entity->name, entity->engines, entity->minors, EM_MAX_ENGINES, EM_MAX_MINORS);
		return -1;
	}
	if (!entity->chips)
		entity->chips = 1;
	if (entity->chips < 0 || entity->engines <= 0 || entity->minors <= 0 ||
	    entity->chips * entity->engines * entity->minors > EM_MAX_CHANNELS) {
		em_err("Error %s chip(%d) engine(%d) minor(%d) over max %d\n", entity->name,
		       entity->chips, entity->engines, entity->minors, EM_MAX_CHANNELS);
		return -1;
	}
	t = em_type_find(entity->type);
	if (!t) {
		em_err("Error install function. entity(%s) type(%#x)\n", entity->name, entity->type);
		return -1;
	}
	if (!entity->ops || !entity->ops->putjob || !entity->ops->stop) {
		em_err("Error %s: no putjob/stop ops\n", entity->name);
		return -1;
	}
	spin_lock_irqsave(&em_entity_lock, flags);
	if (entity_by_type(entity->type)) {
		spin_unlock_irqrestore(&em_entity_lock, flags);
		em_err("Error %s: type %#x is registered already\n", entity->name, entity->type);
		return -1;
	}
	memset(entity->ch_used, 0, sizeof(entity->ch_used));
	entity->func = (void *)t;
	*entity_root(entity) = RB_ROOT;
	entity->realtime = t->realtime ? REALTIME_TASKLET : REALTIME_KTHREAD;
	list_add_tail(entity_link(entity), &em_entities);
	spin_unlock_irqrestore(&em_entity_lock, flags);
	em_log(1, "register %s type %#x %d/%d/%d\n", entity->name, entity->type, entity->chips,
	       entity->engines, entity->minors);
	return 0;
}
EXPORT_SYMBOL(video_entity_register);

int video_entity_deregister(struct video_entity_t *entity)
{
	unsigned long flags;

	if (!entity || !entity->func)
		return 0;
	spin_lock_irqsave(&em_entity_lock, flags);
	list_del_init(entity_link(entity));
	spin_unlock_irqrestore(&em_entity_lock, flags);
	/* the vendor left the containers behind; nothing can reach them any more */
	em_containers_free(entity);
	entity->func = NULL;
	return 0;
}
EXPORT_SYMBOL(video_entity_deregister);

/* ---- fds ---- */

unsigned int em_alloc_fd(int type, int chip, int engine, int minor)
{
	struct video_entity_t *e;
	unsigned long flags;
	unsigned int fd;
	int idx;

	spin_lock_irqsave(&em_entity_lock, flags);
	e = entity_by_type(type);
	if (!e) {
		spin_unlock_irqrestore(&em_entity_lock, flags);
		printm("EM", "Error, Module registers to em failed! Please check the module insert flow.\n");
		return 0;
	}
	if (chip < 0 || chip >= e->chips) {
		spin_unlock_irqrestore(&em_entity_lock, flags);
		em_err("Error to allocate %s chip %d, entity->chips %d\n", e->name, chip, e->chips);
		return 0;
	}
	if (type == TYPE_VPE && minor >= e->minors - EM_AUTO_MINORS && engine != ALLOC_AUTO)
		pr_warn("em: VPE (per chip) reserves its last %d channels for automatic fds\n",
			EM_AUTO_MINORS);
	idx = em_fd_slot(e->ch_used, e->chips, e->engines, e->minors, chip, engine, minor);
	if (idx < 0) {
		spin_unlock_irqrestore(&em_entity_lock, flags);
		if (idx == -2)
			em_err("Error %s: automatic engine with a fixed minor\n", e->name);
		else
			em_log(1, "%s chip %d engine %d minor %d: no free channel\n", e->name, chip,
			       engine, minor);
		return 0;
	}
	e->ch_used[idx] = 1;
	fd = EM_FD(type, chip, (idx / e->minors) % e->engines, idx % e->minors);
	spin_unlock_irqrestore(&em_entity_lock, flags);

	if (!em_container_get(e, fd, true)) {
		spin_lock_irqsave(&em_entity_lock, flags);
		e->ch_used[idx] = 0;
		spin_unlock_irqrestore(&em_entity_lock, flags);
		return 0;
	}
	printm("EM", "fd 0x%x\n", fd);
	return fd;
}
EXPORT_SYMBOL(em_alloc_fd);

int em_free_fd(unsigned int fd)
{
	struct video_entity_t *e;
	struct em_container *c;
	unsigned long flags;
	bool freed = false;
	int idx;

	spin_lock_irqsave(&em_entity_lock, flags);
	e = entity_by_type(EM_FD_TYPE(fd));
	if (e && EM_FD_CHIP(fd) < e->chips && EM_FD_ENGINE(fd) < e->engines &&
	    EM_FD_MINOR(fd) < e->minors) {
		idx = (EM_FD_CHIP(fd) * e->engines + EM_FD_ENGINE(fd)) * e->minors + EM_FD_MINOR(fd);
		freed = e->ch_used[idx];
		e->ch_used[idx] = 0;
		printm("EM", "em_free_fd 0x%x\n", fd);
	}
	spin_unlock_irqrestore(&em_entity_lock, flags);
	/*
	 * The vendor kept the fd's parameters and hooks for its next owner.
	 * They are dropped here, unless jobs or buffers of the fd are still out
	 * (their completion needs them); a later em_alloc_fd() then finds them.
	 */
	if (freed) {
		c = em_container_get(e, fd, false);
		if (c && !container_busy(c))
			container_clear(c);
		else if (c)
			em_log(1, "em_free_fd 0x%x: still in use, state kept\n", fd);
	}
	return 0;
}
EXPORT_SYMBOL(em_free_fd);

unsigned int em_query_fd(int type, int chip, int engine, int minor)
{
	if (engine == ALLOC_AUTO || minor == ALLOC_AUTO) {
		em_err("Can't query dynamic fd. type(0x%x)\n", type);
		return 0;
	}
	return EM_FD(type, chip, engine, minor);
}
EXPORT_SYMBOL(em_query_fd);

int em_fd_exist(int fd)
{
	return em_entity_by_fd(fd) != NULL;
}
EXPORT_SYMBOL(em_fd_exist);

int em_query_entity_name(int fd, char *name, int n_size)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	char s[54];

	if (!e || !name || n_size <= 0) {
		em_err("%s error to find entity by fd %#x\n", __func__, fd);
		return -1;
	}
	snprintf(s, sizeof(s), "%s_%u_%u_%u", e->name, EM_FD_CHIP(fd), EM_FD_ENGINE(fd),
		 EM_FD_MINOR(fd));
	strscpy(name, s, n_size);
	util_set_name_by_fd(fd, name);
	return 0;
}
EXPORT_SYMBOL(em_query_entity_name);

/* "<entity name>_<chip>_<engine>_<minor>" back to an fd, 0 if unknown */
unsigned int em_query_entity_fd(char *name)
{
	struct video_entity_t *e;
	struct list_head *l;
	unsigned int chip, engine, minor, fd = 0;
	unsigned long flags;
	const char *p;
	int n;

	if (!name)
		return 0;
	/* the entity name may contain '_' itself: the numbers are the last three fields */
	for (p = name + strlen(name), n = 0; p > name && n < 3; )
		if (*--p == '_')
			n++;
	if (n != 3 || sscanf(p + 1, "%u_%u_%u", &chip, &engine, &minor) != 3)
		return 0;
	n = p - name;
	spin_lock_irqsave(&em_entity_lock, flags);
	for_each_entity(e, l)
		if (strlen(e->name) == n && !strncmp(e->name, name, n)) {
			fd = EM_FD(e->type, chip, engine, minor);
			break;
		}
	spin_unlock_irqrestore(&em_entity_lock, flags);
	return fd;
}
EXPORT_SYMBOL(em_query_entity_fd);

void em_get_entity_info_by_fd(int fd, void **pp_entity, void **pp_entity_container)
{
	struct video_entity_t *e;
	struct em_container *c;

	if (!pp_entity || !pp_entity_container)
		return;
	*pp_entity = NULL;
	*pp_entity_container = NULL;
	e = em_entity_by_fd(fd);
	if (!e) {
		pr_err("em: Can't find entiy_info by fd(%#x)\n", fd);
		return;
	}
	c = em_container_get(e, fd, false);
	if (c) {
		*pp_entity = e;
		*pp_entity_container = c;
	}
}
EXPORT_SYMBOL(em_get_entity_info_by_fd);

/* fd's container, created if needed; NULL (logged) if fd has no entity */
static struct em_container *fd_container(int fd, const char *who)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_container *c;

	if (!e) {
		em_err("%s: Error find entity fd 0x%x\n", who, fd);
		return NULL;
	}
	c = em_container_get(e, fd, true);
	if (!c)
		em_err("%s: wrong container fd(0x%x)\n", who, fd);
	return c;
}

/* ---- notifications ---- */

int video_entity_notify(struct video_entity_t *entity, int fd, enum notify_type type, int count)
{
	struct em_container *c;

	if (!entity || !fd)
		return -1;
	if ((unsigned int)type >= VG_NOTIFY_TYPE_COUNT)
		return -2;
	if (em_vpd_ops) {
		if (type < VG_SIGNAL_LOSS)
			return -3;
		em_notify_counts[type]++;
		if (em_vpd_ops->entity_notify_handler)
			em_vpd_ops->entity_notify_handler(type, fd);
	}
	c = em_container_get(entity, fd, false);
	if (!c)
		return 0;
	c->notify[type].total += count;
	c->notify[type].interval += count;
	return 0;
}
EXPORT_SYMBOL(video_entity_notify);

int em_register_vpd_ops(struct vpd_operations *ops)
{
	em_vpd_ops = ops;
	return 0;
}
EXPORT_SYMBOL(em_register_vpd_ops);

/* ---- sync tuning ---- */

int em_sync_tuning_target_register(int fd, int target_fd, int threshold)
{
	struct em_container *c = fd_container(fd, __func__);

	if (!c)
		return -1;
	c->sync_target_fd = target_fd;
	c->sync_target = NULL;
	c->sync_threshold = threshold;
	return 0;
}
EXPORT_SYMBOL(em_sync_tuning_target_register);

int em_sync_tuning_setup_latency_range(int from_fd, int to_fd)
{
	struct em_container *from = fd_container(from_fd, __func__);
	struct em_container *to = fd_container(to_fd, __func__);

	if (!from || !to)
		return -1;
	from->latency_target = to;
	to->latest_src_root_time = 0;
	return 0;
}
EXPORT_SYMBOL(em_sync_tuning_setup_latency_range);

/* ---- parameters and properties ---- */

struct em_param *em_param_find(struct em_container *c, int ver)
{
	struct em_param *d;

	list_for_each_entry(d, &c->params, list)
		if (d->ver == ver)
			return d;
	return NULL;
}

/* the data of (fd, ver), a new one if there is none yet; under em_param_lock */
static struct em_param *param_get(struct em_container *c, int ver, int drv_sz, int max_p)
{
	struct em_param *d = em_param_find(c, ver);

	if (d)
		return d;
	if (sizeof(*d) + drv_sz + max_p * sizeof(struct video_property_t) > EM_PARAM_BYTES) {
		em_err("Warning! EM param size(%zu) > cache size(%d)\n",
		       sizeof(*d) + drv_sz + max_p * sizeof(struct video_property_t),
		       EM_PARAM_BYTES);
		return NULL;
	}
	d = ms_cache_alloc(em_cache.param, EM_PARAM_BYTES);
	if (!d)
		return NULL;
	memset(d, 0, sizeof(*d) + drv_sz);
	d->ver = ver;
	d->user_prop.max_p_num = max_p;
	d->user_prop.p = (struct video_property_t *)(d->drv + ALIGN(drv_sz, 8));
	d->user_prop.p[0].id = 0;
	list_add_tail(&d->list, &c->params);
	return d;
}

static int cap_build(struct em_param *d, int pch)
{
	d->count = em_cap_build_property((const struct video_data_cap_t *)d->drv, pch,
					 &d->user_prop);
	return d->count < 0 ? -1 : 0;
}

int em_set_param(int fd, int ver, void *param)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	const struct em_type *t;
	struct em_container *c;
	struct em_param *d;
	unsigned long flags;
	int pch, ret = -1;

	if (!e || !param) {
		em_err("em_set_param: Error find entity fd 0x%x\n", fd);
		return -1;
	}
	t = entity_type(e);
	if (!t->build_property) {
		em_err("em_set_param: type %#x (%s) parameters are not implemented by open_em\n",
		       t->type, em_type_name(t->type));
		return -1;
	}
	c = em_container_get(e, fd, false);
	if (!c) {
		em_err("em_set_param: Error NULL %s container\n", e->name);
		return -1;
	}
	pch = util_get_pch_by_fd(fd);
	spin_lock_irqsave(&em_param_lock, flags);
	/* the vendor's 16 entries do not hold all 17 capture properties and the end mark */
	d = param_get(c, ver, t->drv_sz, max(t->max_p, MAX_PROCESS_PROPERTIES));
	if (d) {
		memcpy(d->drv, param, t->drv_sz);
		ret = t->build_property(d, pch);
	}
	spin_unlock_irqrestore(&em_param_lock, flags);
	return ret;
}
EXPORT_SYMBOL(em_set_param);

/*
 * The vendor sized the property array by the type (16 for most); user jobs
 * carry up to 32 properties, so this keeps room for 32 for every type.
 */
int em_set_property(int fd, int ver, void *properties)
{
	struct video_properties_t *src = properties;
	struct video_entity_t *e = em_entity_by_fd(fd);
	const struct em_type *t;
	struct em_container *c;
	struct em_param *d;
	unsigned long flags;
	int ret = -1;

	if (!e || !src) {
		em_err("em_set_property: Error find entity fd 0x%x\n", fd);
		return -1;
	}
	t = entity_type(e);
	c = em_container_get(e, fd, true);
	if (!c)
		return -1;
	spin_lock_irqsave(&em_param_lock, flags);
	d = param_get(c, ver, t->drv_sz, max(t->max_p, MAX_PROCESS_PROPERTIES));
	if (d) {
		d->count = em_props_copy(&d->user_prop, src);
		ret = d->count < 0 ? -1 : 0;
	}
	spin_unlock_irqrestore(&em_param_lock, flags);
	if (ret < 0)
		em_err("em_set_property: fd 0x%x ver %d: too many properties\n", fd, ver);
	return ret;
}
EXPORT_SYMBOL(em_set_property);

int em_destroy_param(int fd, int ver)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_container *c;
	struct em_param *d;
	unsigned long flags;

	if (!e)
		return -1;
	c = em_container_get(e, fd, false);
	if (!c)
		return -1;
	spin_lock_irqsave(&em_param_lock, flags);
	d = em_param_find(c, ver);
	if (d)
		list_del(&d->list);
	spin_unlock_irqrestore(&em_param_lock, flags);
	if (!d)
		return -1;
	ms_cache_free(em_cache.param, d);
	return 0;
}
EXPORT_SYMBOL(em_destroy_param);

int em_destroy_property(int fd, int ver)
{
	return em_destroy_param(fd, ver);
}
EXPORT_SYMBOL(em_destroy_property);

/* the job's input properties: its version's parameters, as the vendor capture does */
static int generic_prepare_job_in(struct video_entity_job_t *job)
{
	struct em_container *c = job->container;
	struct em_param *d;
	unsigned long flags;
	int n = -1;

	if (em_props_count(&job->in_prop)) {
		em_err("Error jid(%u) fd(0x%x) ver(%u) EMPTY property\n", job->id, job->fd, job->ver);
		return -1;
	}
	spin_lock_irqsave(&em_param_lock, flags);
	d = em_param_find(c, job->ver);
	if (d)
		n = em_props_copy(&job->in_prop, &d->user_prop);
	spin_unlock_irqrestore(&em_param_lock, flags);
	if (n < 0)
		em_err("Error jid(%u) fd(0x%x) ver(%u) NULL property\n", job->id, job->fd, job->ver);
	return n < 0 ? -1 : 0;
}

static int cap_merge(struct video_entity_job_t *job)
{
	struct video_buf_t *b = &job->out_buf.buf[0];
	struct video_properties_t bp = { b->buf_prop.max_p_num, b->buf_prop.p };

	if (!bp.p || !bp.max_p_num)
		return 0;
	if (em_cap_merge_buf_out(&job->in_prop, &job->out_prop, &bp) < 0) {
		em_err("cap buf_idx overflow, jid(%u)\n", job->id);
		return -1;
	}
	return 0;
}

unsigned int em_query_propertyid(int type, void *property_str)
{
	return em_prop_id(property_str);
}
EXPORT_SYMBOL(em_query_propertyid);

int em_query_propertystr(int type, int id, void *property_str)
{
	return property_str ? em_prop_name(id, property_str) : -1;
}
EXPORT_SYMBOL(em_query_propertystr);

unsigned int em_get_property_value(struct video_properties_t *prop, int id, int pch)
{
	return em_props_value(prop, id, pch);
}
EXPORT_SYMBOL(em_get_property_value);

void em_print_properties(struct video_properties_t *properties)
{
	char name[EM_QUERY_NAME_LEN];
	int i, n = em_props_count(properties);

	for (i = 0; i < n; i++) {
		struct video_property_t *p = &properties->p[i];

		if (em_prop_name(p->id, name) < 0)
			printk(KERN_INFO "   ch%d UnknownID(0x%03x): 0x%08x\n", p->pch, p->id, p->value);
		else
			printk(KERN_INFO "   ch%d %15s(0x%03x):0x%08x\n", p->pch, name, p->id, p->value);
	}
}
EXPORT_SYMBOL(em_print_properties);

/* every vendor get_binfo() just returns 0: nothing is filled in */
int em_get_bufinfo(int fd, int ver, struct video_bufinfo_t *in_info,
		   struct video_bufinfo_t *out_info)
{
	struct video_entity_t *e;

	if (!ver) {
		pr_err("em: Error ver number %d\n", ver);
		return -1;
	}
	e = em_entity_by_fd(fd);
	if (!e) {
		em_err("Error entity fd 0x%x\n", fd);
		return -1;
	}
	return entity_type(e)->has_binfo ? 0 : -1;
}
EXPORT_SYMBOL(em_get_bufinfo);

/* used by gs only: not implemented (see README) */
int em_get_entity_buffer_info(struct video_entity_job_t *job, int dir, int fd, int ver,
			      struct entity_buffer_info_t *info)
{
	static bool warned;

	if (!warned) {
		warned = true;
		em_err("em_get_entity_buffer_info is not implemented by open_em\n");
	}
	return -1;
}
EXPORT_SYMBOL(em_get_entity_buffer_info);

/* the per-type capability tables are not implemented (no NA51103 module imports these) */
int em_get_entity_spec(int entity_type, void *p_spec)
{
	return -1;
}
EXPORT_SYMBOL(em_get_entity_spec);

const void *em_get_align_level_table(int *p_type_count)
{
	if (p_type_count)
		*p_type_count = 0;
	return NULL;
}
EXPORT_SYMBOL(em_get_align_level_table);

/* no type has a signal handler here; the vendor's h26x one (SIG_FORCE_KEYFRAME) is missing */
int em_signal(int fd, int sig, void *param)
{
	static bool warned;

	if (!em_entity_by_fd(fd))
		return 0;
	if (EM_FD_TYPE(fd) == TYPE_H26X_ENC && !warned) {
		warned = true;
		em_err("em_signal(%#x) on h26x fd %#x: not implemented by open_em\n", sig, fd);
	}
	return 0;
}
EXPORT_SYMBOL(em_signal);

int em_entity_init(void)
{
	types_init();
	return 0;
}

void em_entity_exit(void)
{
}
