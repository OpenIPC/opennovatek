// SPDX-License-Identifier: GPL-2.0
/*
 * open_gs: the graph-building API used by vpd (graphs, versions, links,
 * buffer pools and their layouts, apply lists, per-entity settings).
 * Builds in the kernel and on the host; see gs_core.h for the locking.
 */
#include "gs_core.h"

#ifndef HOST_TEST
#include <linux/module.h>
#define GS_EXPORT(sym)	EXPORT_SYMBOL(sym)
#else
#define GS_EXPORT(sym)
#endif

struct gs_state gs;

static void gs_strlcpy(char *dst, const char *src, int n)
{
	int i;

	for (i = 0; i < n - 1 && src && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
}

void gs_core_init(void)
{
	memset(&gs, 0, sizeof(gs));
	gs_list_init(&gs.graphs);
	gs_list_init(&gs.vers);
	gs_list_init(&gs.pools);
	gs_list_init(&gs.apls);
	gs_list_init(&gs.jobs);
	gs_list_init(&gs.orphans);
	gs_list_init(&gs.actions);
	gs_list_init(&gs.resvs);
	gs_list_init(&gs.groups);
	gs_list_init(&gs.copies);
	gs.next_ver_id = 1;
	gs.next_job_id = 1;
	gs.next_rb_id = 1;
	gs.waitbuf_timeout = 0;
	gs.apply_timeout_ms = GS_VER_FINISH_MS;
	gs.inited = 1;
}

/* ---- lookups ---- */

static struct gs_graph *graph_of(GRAPH_HDL h)
{
	struct gs_graph *g = h;
	struct gs_list *l;

	if (!g)
		return NULL;
	gs_for_each(l, &gs.graphs)
		if (gs_entry(l, struct gs_graph, link) == g && g->magic == GS_GRAPH_MAGIC)
			return g;
	return NULL;
}

struct gs_ver *gs_ver_by_id(int id)
{
	struct gs_list *l;

	if (id <= 0)
		return NULL;
	gs_for_each(l, &gs.vers) {
		struct gs_ver *v = gs_entry(l, struct gs_ver, all);

		if (v->id == id)
			return v;
	}
	return NULL;
}

int gs_pool_valid(struct gs_pool *p)
{
	struct gs_list *l;

	if (!p)
		return 0;
	gs_for_each(l, &gs.pools)
		if (gs_entry(l, struct gs_pool, link) == p)
			return p->magic == GS_POOL_MAGIC;
	return 0;
}

static struct gs_layout *layout_of(POOL_LAYOUT_HDL h)
{
	struct gs_layout *lo = h;
	struct gs_list *l;

	if (!lo)
		return NULL;
	gs_for_each(l, &gs.pools) {
		struct gs_pool *p = gs_entry(l, struct gs_pool, link);

		if (p->layout == lo && lo->magic == GS_LAYOUT_MAGIC)
			return lo;
	}
	return NULL;
}

static struct gs_apl *apl_of(APPLY_LIST_HDL h)
{
	struct gs_apl *a = h;
	struct gs_list *l;

	if (!a)
		return NULL;
	gs_for_each(l, &gs.apls)
		if (gs_entry(l, struct gs_apl, link) == a && a->magic == GS_APL_MAGIC)
			return a;
	return NULL;
}

struct gs_enode *gs_find_enode(struct gs_ver *v, ENTITY_FD fd)
{
	struct gs_list *l;

	gs_for_each(l, &v->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		if (e->fd == fd)
			return e;
	}
	return NULL;
}

struct gs_bnode *gs_find_bnode(struct gs_ver *v, const char *name)
{
	struct gs_list *l;

	gs_for_each(l, &v->bnodes) {
		struct gs_bnode *b = gs_entry(l, struct gs_bnode, link);

		if (!strncmp(b->name, name, GS_MAX_NAME_LEN))
			return b;
	}
	return NULL;
}

/* the entity node of fd in a graph's current version */
struct gs_enode *gs_find_running_enode(ENTITY_FD fd)
{
	struct gs_list *l;

	gs_for_each(l, &gs.graphs) {
		struct gs_graph *g = gs_entry(l, struct gs_graph, link);
		struct gs_enode *e;

		if (!g->curr || g->curr->state != VS_RUNNING)
			continue;
		e = gs_find_enode(g->curr, fd);
		if (e)
			return e;
	}
	return NULL;
}

static int fd_valid(ENTITY_FD fd)
{
	return fd && EM_FD_TYPE(fd) && em_fd_exist((int)fd);
}

/* a version is busy while jobs, buffers or its notification are out */
static int ver_busy(struct gs_ver *v)
{
	return v->jobs || v->rbs || v->notify_pending || v->state == VS_STOPPING;
}

/* ---- init ---- */

int gs_init(void)
{
	if (!gs.inited)
		gs_core_init();
#ifndef HOST_TEST
	/* (re)attach gs's buffer operations to em, e.g. after a test replaced them */
	gs_em_ops_attach();
#endif
	return 0;
}
GS_EXPORT(gs_init);

static void free_ver(struct gs_ver *v);
static void free_pool(struct gs_pool *p);

/* frees everything; the caller made sure nothing runs (module unload) */
void gs_core_exit(void)
{
	struct gs_list *l, *n;

	/* jobs no entity gave back, actions never run, frames of finished versions */
	gs_for_each_safe(l, n, &gs.jobs) {
		gs_list_del(l);
		GS_FREE(gs_entry(l, struct gs_job, link));
		gsp_module_hold(0);	/* the job's reference (rmmod -f) */
	}
	gs_for_each_safe(l, n, &gs.actions) {	/* a copy's is on gs.copies */
		gs_list_del(l);
		GS_FREE(gs_entry(l, struct gs_action, link));
	}
	gs_for_each_safe(l, n, &gs.groups) {	/* their jobs went with gs.jobs */
		gs_list_del(l);
		GS_FREE(gs_entry(l, struct gs_grp, link));
	}
	gs_for_each_safe(l, n, &gs.orphans) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);
		int i;

		for (i = 0; i < EM_MAX_BUF_COUNT; i++)
			if (rb->hdr[i])
				ms_buf_free(rb->hdr[i], MS_GS);
		gs_list_del(l);
		GS_FREE(rb->stamp);
		GS_FREE(rb);
	}
	gs_for_each_safe(l, n, &gs.copies) {	/* their jobs went with gs.jobs */
		gs_list_del(l);
		GS_FREE(gs_entry(l, struct gs_copy, link));
	}
	gs_for_each_safe(l, n, &gs.graphs) {
		struct gs_graph *g = gs_entry(l, struct gs_graph, link);
		struct gs_list *vl, *vn;

		gs_for_each_safe(vl, vn, &g->vers)
			free_ver(gs_entry(vl, struct gs_ver, link));
		gs_list_del(&g->link);
		g->magic = 0;
		GS_FREE(g);
	}
	gs_for_each_safe(l, n, &gs.apls) {
		struct gs_apl *a = gs_entry(l, struct gs_apl, link);

		gs_list_del(&a->link);
		a->magic = 0;
		GS_FREE(a);
	}
	gs_for_each_safe(l, n, &gs.pools)
		free_pool(gs_entry(l, struct gs_pool, link));
	gs_for_each_safe(l, n, &gs.resvs) {
		gs_list_del(l);
		GS_FREE(gs_entry(l, struct gs_resv, link));
	}
	gs.inited = 0;
}

int gs_exit(void)
{
	/* the module's exit frees the graphs (gs_core_exit); nothing to do for callers */
	return 0;
}
GS_EXPORT(gs_exit);

/* ---- graphs and versions ---- */

static struct gs_ver *new_ver(struct gs_graph *g, int ver_no)
{
	struct gs_ver *v = GS_ZALLOC_SLEEP(sizeof(*v));
	unsigned long flags;

	if (!v)
		return NULL;
	v->magic = GS_VER_MAGIC;
	v->id = gs.next_ver_id++;
	if (gs.next_ver_id <= 0)
		gs.next_ver_id = 1;
	v->ver_no = ver_no;
	v->graph = g;
	gs_strlcpy(v->name, g->name, GS_NAME_LEN);
	gs_list_init(&v->enodes);
	gs_list_init(&v->bnodes);
	/*
	 * Under the spinlock: the scheduler, the notification worker and the
	 * job callbacks walk gs.vers holding only that, not the API mutex.
	 */
	gsp_lock(&flags);
	gs_list_add_tail(&v->link, &g->vers);
	gs_list_add_tail(&v->all, &gs.vers);
	gsp_unlock(flags);
	return v;
}

GRAPH_HDL gs_create_graph(fn_graph_notify_t fn_graph_notify, void *private_data, char *name)
{
	struct gs_graph *g;
	unsigned long flags;

	gsp_api_lock();
	g = GS_ZALLOC_SLEEP(sizeof(*g));
	if (!g)
		goto out;
	g->magic = GS_GRAPH_MAGIC;
	g->notify = fn_graph_notify;
	g->priv = private_data;
	if (name)
		gs_strlcpy(g->name, name, GS_NAME_LEN);
	gs_list_init(&g->vers);
	gs_list_init(&g->link);
	/* version 0: empty, the graph's current one until the first apply */
	g->curr = new_ver(g, 0);
	if (!g->curr) {
		GS_FREE(g);
		g = NULL;
		goto out;
	}
	g->curr->state = VS_RUNNING;
	gsp_lock(&flags);
	gs_list_add_tail(&g->link, &gs.graphs);
	gsp_unlock(flags);
	gsp_log(1, "create graph %s\n", g->name);
out:
	gsp_api_unlock();
	if (!g)
		gsp_log(0, "gs_create_graph: out of memory\n");
	return g;
}
GS_EXPORT(gs_create_graph);

static void bnode_set_pools(struct gs_bnode *b, struct gs_pool **pools)
{
	int i;

	for (i = 0; i < EM_MAX_BUF_COUNT; i++)
		if (b->pool[i])
			b->pool[i]->users--;
	for (i = 0; i < EM_MAX_BUF_COUNT; i++) {
		b->pool[i] = pools ? pools[i] : NULL;
		if (b->pool[i])
			b->pool[i]->users++;
	}
}

static void free_ver(struct gs_ver *v)
{
	struct gs_list *l, *n;
	unsigned long flags;

	gs_for_each_safe(l, n, &v->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		gs_list_del(&e->link);
		GS_FREE(e);
	}
	gs_for_each_safe(l, n, &v->bnodes) {
		struct gs_bnode *b = gs_entry(l, struct gs_bnode, link);
		struct gs_list *rl, *rn;

		/* only at unload can buffers still be here */
		gs_for_each_safe(rl, rn, &b->rbs) {
			struct gs_rb *rb = gs_entry(rl, struct gs_rb, link);
			int i;

			for (i = 0; i < EM_MAX_BUF_COUNT; i++)
				if (rb->hdr[i])
					ms_buf_free(rb->hdr[i], MS_GS);
			gs_list_del(&rb->link);
			GS_FREE(rb->stamp);
			GS_FREE(rb);
		}
		bnode_set_pools(b, NULL);
		gs_list_del(&b->link);
		GS_FREE(b);
	}
	if (v->apl) {
		int i;

		for (i = 0; i < v->apl->nver; i++)
			if (v->apl->ver[i] == v) {
				v->apl->ver[i] = v->apl->ver[--v->apl->nver];
				break;
			}
	}
	gsp_lock(&flags);	/* off gs.vers as new_ver() put it there */
	gs_list_del(&v->link);
	gs_list_del(&v->all);
	v->magic = 0;
	gsp_unlock(flags);
	GS_FREE(v);
}

int gs_destroy_graph(GRAPH_HDL graph)
{
	struct gs_graph *g;
	struct gs_list *l, *n;
	unsigned long flags;
	int ret = GS_OK;

	gsp_api_lock();
	g = graph_of(graph);
	if (!g) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	gsp_lock(&flags);
	gs_for_each(l, &g->vers) {
		struct gs_ver *v = gs_entry(l, struct gs_ver, link);

		/* the running version must be empty: apply an empty one first */
		if (ver_busy(v) || (v == g->curr && v->nenode)) {
			ret = GS_OLD_VERSION_NOT_FINISH;
			break;
		}
	}
	if (ret == GS_OK)
		gs_list_del(&g->link);
	gsp_unlock(flags);
	if (ret != GS_OK)
		goto out;
	gs_for_each_safe(l, n, &g->vers)
		free_ver(gs_entry(l, struct gs_ver, link));
	g->magic = 0;
	GS_FREE(g);
out:
	gsp_api_unlock();
	if (ret)
		gsp_log(0, "gs_destroy_graph(%p): %d\n", graph, ret);
	return ret;
}
GS_EXPORT(gs_destroy_graph);

int gs_change_graph_name(GRAPH_HDL graph, char *name)
{
	struct gs_graph *g;
	int ret = GS_INVALID_ARGUMENT;

	gsp_api_lock();
	g = graph_of(graph);
	if (g && name) {
		gs_strlcpy(g->name, name, GS_NAME_LEN);
		ret = GS_OK;
	}
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_change_graph_name);

int gs_new_graph_version(GRAPH_HDL graph, int ver_no)
{
	struct gs_graph *g;
	struct gs_ver *v;
	int ret;

	gsp_api_lock();
	g = graph_of(graph);
	if (!g || ver_no == 0) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	v = new_ver(g, ver_no);
	ret = v ? v->id : GS_INTERNAL_ERROR;
	if (v)
		gsp_log(1, "new graph version %s ver %d id %d\n", g->name, ver_no, v->id);
out:
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_new_graph_version);

int gs_del_graph_version(int graph_ver_id)
{
	struct gs_ver *v;
	unsigned long flags;
	int ret = GS_OK;

	gsp_api_lock();
	v = gs_ver_by_id(graph_ver_id);
	if (!v) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	gsp_lock(&flags);
	if (v == v->graph->curr)
		ret = GS_WRONG_GRAPH;
	else if (ver_busy(v))
		ret = GS_OLD_VERSION_NOT_FINISH;
	else if (v->graph->prev == v)
		v->graph->prev = NULL;
	gsp_unlock(flags);
	if (ret == GS_OK)
		free_ver(v);
out:
	gsp_api_unlock();
	if (ret)
		gsp_log(1, "gs_del_graph_version(%d): %d\n", graph_ver_id, ret);
	return ret;
}
GS_EXPORT(gs_del_graph_version);

int gs_get_ver_id(GRAPH_HDL graph, int ver_no)
{
	struct gs_graph *g;
	struct gs_list *l;
	int ret = -1;

	gsp_api_lock();
	g = graph_of(graph);
	if (!g) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	gs_for_each(l, &g->vers) {
		struct gs_ver *v = gs_entry(l, struct gs_ver, link);

		if (v->ver_no == ver_no) {
			ret = v->id;
			break;
		}
	}
out:
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_get_ver_id);

int gs_get_graph_ver_no(int graph_ver_id, GRAPH_HDL *graph, int *ver_no)
{
	struct gs_ver *v;
	int ret = GS_INVALID_ARGUMENT;

	gsp_api_lock();
	v = gs_ver_by_id(graph_ver_id);
	if (v) {
		if (graph)
			*graph = v->graph;
		if (ver_no)
			*ver_no = v->ver_no;
		ret = GS_OK;
	}
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_get_graph_ver_no);

/* ---- links ---- */

static struct gs_enode *new_enode(struct gs_ver *v, ENTITY_FD fd)
{
	struct gs_enode *e = GS_ZALLOC_SLEEP(sizeof(*e));

	if (!e)
		return NULL;
	e->ver = v;
	e->fd = fd;
	e->ratio_in = 30;		/* the vendor's default 30:30 */
	e->ratio_out = 30;
	e->dst_idx = -1;
	e->src_idx = -1;
	if (em_query_entity_name((int)fd, e->name, GS_NAME_LEN) < 0 || !e->name[0])
		snprintf(e->name, GS_NAME_LEN, "fd_%x", fd);
	e->name[GS_NAME_LEN - 1] = 0;
	gs_list_add_tail(&e->link, &v->enodes);
	v->nenode++;
	return e;
}

static int bnode_has(struct gs_enode **arr, int n, struct gs_enode *e)
{
	int i;

	for (i = 0; i < n; i++)
		if (arr[i] == e)
			return i;
	return -1;
}

int gs_add_link(int graph_ver_id, ENTITY_FD src_entity_fd, ENTITY_FD dst_entity_fd,
		BUFFER_POOL_HDL buf_pool_hdl[], void *p_buffer_info, char *buf_name,
		BUFFER_HDL *ret_bnode_hdl)
{
	struct gs_pool *pools[EM_MAX_BUF_COUNT];
	struct gs_enode *src, *dst;
	struct gs_bnode *b;
	struct gs_ver *v;
	int ret = GS_OK, i, si, di;

	gsp_api_lock();
	v = gs_ver_by_id(graph_ver_id);
	if (!v || !fd_valid(src_entity_fd) || !fd_valid(dst_entity_fd) || !buf_pool_hdl ||
	    !p_buffer_info || !buf_name || !buf_name[0]) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	for (i = 0; i < EM_MAX_BUF_COUNT; i++) {
		pools[i] = buf_pool_hdl[i];
		if (pools[i] && !gs_pool_valid(pools[i])) {
			ret = GS_INVALID_ARGUMENT;
			goto out;
		}
	}
	if (!pools[0]) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	if (v->state != VS_IDLE) {
		/* the scheduler may be walking it: build a new version instead */
		ret = GS_WRONG_GRAPH;
		goto out;
	}
	src = gs_find_enode(v, src_entity_fd);
	dst = gs_find_enode(v, dst_entity_fd);
	if ((src && src->out && strncmp(src->out->name, buf_name, GS_MAX_NAME_LEN)) ||
	    (dst && dst->in && strncmp(dst->in->name, buf_name, GS_MAX_NAME_LEN))) {
		/* an entity has one input and one output buffer */
		ret = GS_LINK_CONFLICT;
		goto out;
	}
	b = gs_find_bnode(v, buf_name);
	if (b && src && dst && bnode_has(b->src, b->nsrc, src) >= 0 &&
	    bnode_has(b->dst, b->ndst, dst) >= 0) {
		ret = GS_DUPLICATED_LINK;
		goto out;
	}
	if (b && ((!src && b->nsrc >= GS_MAX_PARALLEL) || (!dst && b->ndst >= GS_MAX_PARALLEL))) {
		ret = GS_OUT_OF_RANGE;
		goto out;
	}
	if (!src)
		src = new_enode(v, src_entity_fd);
	if (!dst)
		dst = src_entity_fd == dst_entity_fd ? src : new_enode(v, dst_entity_fd);
	if (!b) {
		b = GS_ZALLOC_SLEEP(sizeof(*b));
		if (b) {
			gs_strlcpy(b->name, buf_name, GS_NAME_LEN);
			b->ver = v;
			gs_list_init(&b->rbs);
			gs_list_add_tail(&b->link, &v->bnodes);
		}
	}
	if (!src || !dst || !b) {
		ret = GS_INTERNAL_ERROR;
		goto out;
	}
	si = bnode_has(b->src, b->nsrc, src);
	if (si < 0) {
		if (b->nsrc >= GS_MAX_PARALLEL) {
			ret = GS_OUT_OF_RANGE;
			goto out;
		}
		si = b->nsrc;
		b->src[b->nsrc++] = src;
	}
	di = bnode_has(b->dst, b->ndst, dst);
	if (di < 0) {
		if (b->ndst >= GS_MAX_PARALLEL) {
			ret = GS_OUT_OF_RANGE;
			goto out;
		}
		di = b->ndst;
		b->dst[b->ndst++] = dst;
	}
	src->out = b;
	src->src_idx = si;
	dst->in = b;
	dst->dst_idx = di;
	if (src->in && src->in == src->out)
		src->flags |= EN_ONSITE;
	if (dst->in && dst->in == dst->out)
		dst->flags |= EN_ONSITE;
	bnode_set_pools(b, pools);
	memcpy(&b->info, p_buffer_info, sizeof(b->info));
	if (ret_bnode_hdl)
		*ret_bnode_hdl = b;
	gsp_log(1, "link %s(%x) -> [%s] -> %s(%x) ver %d\n", src->name, src->fd, b->name,
		dst->name, dst->fd, v->ver_no);
out:
	gsp_api_unlock();
	if (ret)
		gsp_log(0, "gs_add_link(%d, %x, %x, %s): %d\n", graph_ver_id, src_entity_fd,
			dst_entity_fd, buf_name ? buf_name : "(null)", ret);
	return ret;
}
GS_EXPORT(gs_add_link);

/* ---- pools and layouts ---- */

int gs_create_hybrid_buffer_pool(mspool_info_t *mspool_info, int no, unsigned int start_pa)
{
	ms_pool_attribute_t attr[GS_MAX_HYBRID_NUM];
	unsigned long ptr[GS_MAX_HYBRID_NUM];
	int flag[GS_MAX_HYBRID_NUM];
	struct gs_pool *agent = NULL;
	unsigned long flags;
	int i, ret;

	if (!mspool_info || no < 1 || no > GS_MAX_HYBRID_NUM)
		return GS_INVALID_ARGUMENT;
	for (i = 0; i < no; i++) {
		mspool_info_t *m = &mspool_info[i];

		if (m->ddr_vch > 8 || (i == 0 && !m->size) || m->type < POOL_FIXED_SIZE ||
		    m->type > POOL_VAR_SIZE || !m->name) {
			gsp_log(0, "gs_create_hybrid_buffer_pool: bad pool %d (ddr %u size %u type %d)\n",
				i, m->ddr_vch, m->size, m->type);
			return GS_INVALID_ARGUMENT;
		}
	}
	memset(ptr, 0, sizeof(ptr));
	for (i = 0; i < no; i++) {
		attr[i].name = mspool_info[i].name;
		attr[i].ddr_no = (int)mspool_info[i].ddr_vch;
		attr[i].type = mspool_info[i].type == POOL_FIXED_SIZE ? MS_FIXED_BUF : MS_VARLEN_BUF;
		attr[i].size = mspool_info[i].size;
		flag[i] = mspool_info[i].flag;
	}
	gsp_api_lock();
	ret = ms_pool_create(ptr, no, attr, flag, start_pa);
	if (ret < 0) {
		gsp_api_unlock();
		gsp_log(0, "ms_pool_create(%s, %d) failed: %d\n", mspool_info[0].name, no, ret);
		return GS_INTERNAL_ERROR;
	}
	for (i = 0; i < no; i++) {
		mspool_info_t *m = &mspool_info[i];
		struct gs_pool *p;

		m->pool = NULL;
		if (!ptr[i])
			continue;
		p = GS_ZALLOC_SLEEP(sizeof(*p));
		if (!p) {
			ret = GS_INTERNAL_ERROR;
			break;
		}
		p->magic = GS_POOL_MAGIC;
		gs_strlcpy(p->name, m->name, GS_NAME_LEN);
		p->type = m->type;
		p->size = m->size;
		p->ddr = m->ddr_vch;
		p->option = m->option;
		p->flag = m->flag;
		p->ms_pool = (void *)ptr[i];
		p->last_notify_ver = -1;
		if (!agent)
			agent = p;
		p->agent = agent;
		agent->hybrid_count++;
		gsp_lock(&flags);
		gs_list_add_tail(&p->link, &gs.pools);
		gsp_unlock(flags);
		m->pool = p;
	}
	gsp_api_unlock();
	return ret < 0 ? ret : GS_OK;
}
GS_EXPORT(gs_create_hybrid_buffer_pool);

static void free_pool(struct gs_pool *p)
{
	gs_list_del(&p->link);
	if (p->layout) {
		p->layout->magic = 0;
		GS_FREE(p->layout);
	}
	p->magic = 0;
	GS_FREE(p);
}

int gs_destroy_buffer_pool(BUFFER_POOL_HDL buf_pool)
{
	struct gs_pool *p = buf_pool;
	struct gs_list *l;
	unsigned long flags;
	ms_pool_t *mp;
	int ret = GS_OK;

	gsp_api_lock();
	if (!gs_pool_valid(p)) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	if (p->users) {
		/* still linked in a graph version: delete those first */
		ret = GS_RESOURCE_LEAK;
		goto out;
	}
	mp = p->ms_pool;
	if (ms_pool_destroy(&mp) < 0)
		gsp_log(0, "ms_pool_destroy(%s) failed\n", p->name);
	gsp_lock(&flags);
	gs_for_each(l, &gs.pools) {
		struct gs_pool *o = gs_entry(l, struct gs_pool, link);

		if (o->agent == p)
			o->agent = o;	/* the group loses its first member */
	}
	free_pool(p);
	gsp_unlock(flags);
out:
	gsp_api_unlock();
	if (ret)
		gsp_log(0, "gs_destroy_buffer_pool(%p): %d\n", buf_pool, ret);
	return ret;
}
GS_EXPORT(gs_destroy_buffer_pool);

POOL_LAYOUT_HDL gs_new_pool_layout(BUFFER_POOL_HDL buf_pool)
{
	struct gs_pool *p = buf_pool;
	struct gs_layout *lo = NULL;

	gsp_api_lock();
	if (!gs_pool_valid(p))
		goto out;
	lo = GS_ZALLOC_SLEEP(sizeof(*lo));
	if (!lo)
		goto out;
	lo->magic = GS_LAYOUT_MAGIC;
	lo->type = p->type;
	lo->pool = p;
	if (p->layout) {
		/* the vendor overwrote (leaked) the previous one */
		p->layout->magic = 0;
		GS_FREE(p->layout);
	}
	p->layout = lo;
out:
	gsp_api_unlock();
	if (!lo)
		gsp_log(0, "gs_new_pool_layout(%p) failed\n", buf_pool);
	return lo;
}
GS_EXPORT(gs_new_pool_layout);

int gs_del_pool_layout(POOL_LAYOUT_HDL layout)
{
	struct gs_layout *lo;
	int ret = GS_INVALID_ARGUMENT;

	gsp_api_lock();
	lo = layout_of(layout);
	if (lo) {
		lo->pool->layout = NULL;
		lo->magic = 0;
		GS_FREE(lo);
		ret = GS_OK;
	}
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_del_pool_layout);

int gs_reset_pool_layout(POOL_LAYOUT_HDL layout)
{
	struct gs_layout *lo;
	int ret = GS_INVALID_ARGUMENT;

	gsp_api_lock();
	lo = layout_of(layout);
	if (lo) {
		memset(lo->item, 0, sizeof(lo->item));
		lo->pool->layout_modified = 1;
		ret = GS_OK;
	}
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_reset_pool_layout);

int gs_set_ms_extra_layout(BUFFER_POOL_HDL src_pool_hdl, BUFFER_POOL_HDL extra_pool_hdl,
			   unsigned int size, unsigned int count)
{
	int ret = GS_OK;

	/* the vendor build checks its arguments and does nothing else; so does this */
	gsp_api_lock();
	if (!gs_pool_valid(src_pool_hdl) || !gs_pool_valid(extra_pool_hdl) || !size || !count)
		ret = GS_INVALID_ARGUMENT;
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_set_ms_extra_layout);

static int set_layout_item(POOL_LAYOUT_HDL layout, int type, unsigned int size,
			   unsigned int count_or_id, unsigned int win, int idx, int hybridid)
{
	struct gs_layout *lo;
	int ret = GS_OK;

	gsp_api_lock();
	lo = layout_of(layout);
	if (!lo || lo->type != type || !size || (type == POOL_VAR_SIZE && !win)) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	if (idx < 0 || idx >= GS_LAYOUT_ITEMS) {
		ret = GS_OUT_OF_RANGE;
		goto out;
	}
	if (lo->item[idx].valid) {
		ret = GS_INVALID_ARGUMENT;	/* "this item index is already set" */
		goto out;
	}
	lo->hybridid = hybridid;
	lo->item[idx].valid = 1;
	lo->item[idx].size = size;
	lo->item[idx].count_or_id = count_or_id;
	lo->item[idx].win_size = win;
	lo->pool->layout_modified = 1;
out:
	gsp_api_unlock();
	if (ret)
		gsp_log(0, "pool layout item %d (size %u): %d\n", idx, size, ret);
	return ret;
}

int gs_change_fix_pool_layout_count(POOL_LAYOUT_HDL pool_layout, unsigned int size,
				    unsigned int count, int idx, int hybridid)
{
	return set_layout_item(pool_layout, POOL_FIXED_SIZE, size, count, 0, idx, hybridid);
}
GS_EXPORT(gs_change_fix_pool_layout_count);

int gs_change_var_pool_layout_count(POOL_LAYOUT_HDL pool_layout, unsigned int size,
				    unsigned int win_size, ENTITY_FD entity, int idx, int hybridid)
{
	return set_layout_item(pool_layout, POOL_VAR_SIZE, size, entity, win_size, idx, hybridid);
}
GS_EXPORT(gs_change_var_pool_layout_count);

int gs_get_pool_fragment_entry(BUFFER_POOL_HDL buf_pool, fragment_t fragment_ary[], int *p_count)
{
	struct gs_pool *p = buf_pool;
	int ret;

	gsp_api_lock();
	if (!gs_pool_valid(p) || !fragment_ary || !p_count)
		ret = GS_INVALID_ARGUMENT;
	else
		ret = ms_get_fixed_pool_usage_in_order(p->ms_pool, p_count, fragment_ary);
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_get_pool_fragment_entry);

/*
 * Hand the pools' layouts to ms. A fixed pool alone (hybridid 0) changes
 * by itself; pools of one hybrid id and DDR change in one call. Clears
 * layout_modified. Returns 0 or the first ms error.
 */
static int change_fixed(struct gs_pool **pp, int n, int ver)
{
	ms_hybrid_pool_info_t info[GS_MAX_HYBRID_NUM];
	ms_fixed_pool_layout_t fl[GS_MAX_HYBRID_NUM];
	ms_fixed_buf_des_t *des[GS_MAX_HYBRID_NUM];
	int i, k, ret;

	for (i = 0; i < n; i++) {
		struct gs_layout *lo = pp[i]->layout;
		int m = 0;

		des[i] = GS_ZALLOC_SLEEP(sizeof(ms_fixed_buf_des_t) * (GS_LAYOUT_ITEMS + 1));
		if (!des[i]) {
			while (i--)
				GS_FREE(des[i]);
			return GS_INTERNAL_ERROR;
		}
		for (k = 0; lo && k < GS_LAYOUT_ITEMS; k++) {
			if (!lo->item[k].valid)
				continue;
			des[i][m].size = lo->item[k].size;
			des[i][m].nr = lo->item[k].count_or_id;
			m++;
		}
		fl[i].fbds = des[i];
		fl[i].user_layout = 0;
		info[i].layout_pool = pp[i]->ms_pool;
		info[i].layout_attr = &fl[i];
	}
	ret = ms_fixed_pool_layout_change(info, n, ver);
	for (i = 0; i < n; i++)
		GS_FREE(des[i]);
	return ret;
}

static int change_var(struct gs_pool *p, int ver)
{
	ms_varlen_buf_des_t *des;
	ms_varlen_pool_layout_t vl;
	int k, m = 0, ret;

	des = GS_ZALLOC_SLEEP(sizeof(*des) * (GS_LAYOUT_ITEMS + 1));
	if (!des)
		return GS_INTERNAL_ERROR;
	for (k = 0; p->layout && k < GS_LAYOUT_ITEMS; k++) {
		if (!p->layout->item[k].valid)
			continue;
		des[m].size = p->layout->item[k].size;
		des[m].window_size = p->layout->item[k].win_size;
		des[m].slot_id = p->layout->item[k].count_or_id;
		m++;
	}
	vl.vbds = des;
	ret = ms_varlen_pool_layout_change(p->ms_pool, &vl, ver);
	GS_FREE(des);
	return ret;
}

int gs_change_layouts(struct gs_pool *pools[], int n, int ver)
{
	struct gs_pool *grp[GS_MAX_HYBRID_NUM];
	int i, j, ret = 0, r;

	for (i = 0; i < n; i++) {
		struct gs_pool *p = pools[i];
		int ng = 0;

		if (!p || !p->layout_modified)
			continue;
		if (p->type == POOL_VAR_SIZE) {
			r = change_var(p, ver);
			p->layout_modified = 0;
			if (r < 0 && !ret)
				ret = r;
			continue;
		}
		grp[ng++] = p;
		p->layout_modified = 0;
		if (p->layout && p->layout->hybridid) {
			for (j = i + 1; j < n && ng < GS_MAX_HYBRID_NUM; j++) {
				struct gs_pool *q = pools[j];

				if (q && q->layout_modified && q->type == POOL_FIXED_SIZE && q->layout &&
				    q->layout->hybridid == p->layout->hybridid && q->ddr == p->ddr) {
					grp[ng++] = q;
					q->layout_modified = 0;
				}
			}
		}
		r = change_fixed(grp, ng, ver);
		gsp_log(1, "layout change %s (+%d) ver %d: %d\n", p->name, ng - 1, ver, r);
		if (r < 0 && !ret)
			ret = r;
	}
	return ret;
}

int sch_change_pool_layout(void *pool_hdl[], int num, int ver)
{
	struct gs_pool *pp[GS_MAX_HYBRID_NUM];
	int i, ret;

	if (!pool_hdl || num < 1 || num > GS_MAX_HYBRID_NUM)
		return -1;
	gsp_api_lock();
	for (i = 0; i < num; i++) {
		pp[i] = pool_hdl[i];
		if (!gs_pool_valid(pp[i])) {
			gsp_api_unlock();
			return -1;
		}
		pp[i]->layout_modified = 1;
	}
	ret = gs_change_layouts(pp, num, ver);
	gsp_api_unlock();
	return ret < 0 ? -1 : 0;
}
GS_EXPORT(sch_change_pool_layout);

/* ---- apply lists ---- */

APPLY_LIST_HDL gs_create_apply_list(void)
{
	struct gs_apl *a;

	gsp_api_lock();
	a = GS_ZALLOC_SLEEP(sizeof(*a));
	if (a) {
		a->magic = GS_APL_MAGIC;
		gs_list_add_tail(&a->link, &gs.apls);
	}
	gsp_api_unlock();
	return a;
}
GS_EXPORT(gs_create_apply_list);

int gs_destroy_apply_list(APPLY_LIST_HDL apply_list)
{
	struct gs_apl *a;
	int i, ret = GS_OK;

	gsp_api_lock();
	a = apl_of(apply_list);
	if (!a) {
		ret = GS_INVALID_ARGUMENT;
	} else {
		for (i = 0; i < a->nver; i++)
			a->ver[i]->apl = NULL;
		gs_list_del(&a->link);
		a->magic = 0;
		GS_FREE(a);
	}
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_destroy_apply_list);

int gs_add_graph_to_apply_list(APPLY_LIST_HDL apply_list, int graph_ver_id)
{
	struct gs_apl *a;
	struct gs_ver *v;
	int i, ret = GS_OK;

	gsp_api_lock();
	a = apl_of(apply_list);
	v = gs_ver_by_id(graph_ver_id);
	if (!a || !v) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	if (v->apl && v->apl != a) {
		gsp_log(0, "Warning! reassign graph_ver to different apply_list\n");
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	for (i = 0; i < a->nver; i++)
		if (a->ver[i] == v)
			goto out;
	for (i = 0; i < a->nver; i++)
		if (a->ver[i]->graph == v->graph) {
			/* one version of a graph per apply: the later one wins */
			a->ver[i]->apl = NULL;
			a->ver[i] = v;
			v->apl = a;
			goto out;
		}
	if (a->nver >= (int)(sizeof(a->ver) / sizeof(a->ver[0]))) {
		ret = GS_OUT_OF_RANGE;
		goto out;
	}
	a->ver[a->nver++] = v;
	v->apl = a;
out:
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_add_graph_to_apply_list);

/* pools of v's buffer nodes, each once */
static int ver_pools(struct gs_ver *v, struct gs_pool **pp, int max)
{
	struct gs_list *l;
	int n = 0, i, k;

	gs_for_each(l, &v->bnodes) {
		struct gs_bnode *b = gs_entry(l, struct gs_bnode, link);

		for (i = 0; i < EM_MAX_BUF_COUNT; i++) {
			if (!b->pool[i])
				continue;
			for (k = 0; k < n; k++)
				if (pp[k] == b->pool[i])
					break;
			if (k == n && n < max)
				pp[n++] = b->pool[i];
		}
	}
	return n;
}

int gs_apply(APPLY_LIST_HDL apply_list)
{
	struct gs_pool *pp[64];
	struct gs_apl *a;
	unsigned long flags;
	int i, n, ret = GS_OK;

	gsp_api_lock();
	a = apl_of(apply_list);
	if (!a) {
		gsp_api_unlock();
		return GS_INVALID_ARGUMENT;
	}
	a->applying = 1;
	gs.apply_id++;
	for (i = 0; i < a->nver; i++) {
		struct gs_ver *v = a->ver[i];
		struct gs_graph *g = v->graph;
		struct gs_ver *old = g->curr;

		if (v == old)
			continue;
		if (v->state == VS_STOPPING || v->jobs || v->rbs || v->notify_pending) {
			gsp_log(0, "apply %s ver %d: still finishing its last run\n", v->name,
				v->ver_no);
			ret = GS_OLD_VERSION_NOT_FINISH;
			continue;
		}
		if (old && old->state == VS_STOPPING) {
			/* the version before is still being stopped: refused, as the vendor */
			gsp_log(0, "apply %s ver %d: ver %d not finished\n", v->name, v->ver_no,
				old->ver_no);
			ret = GS_OLD_VERSION_NOT_FINISH;
			continue;
		}
		n = ver_pools(v, pp, 64);
		if (gs_change_layouts(pp, n, v->ver_no) < 0)
			gsp_log(0, "apply %s ver %d: pool layout change failed\n", v->name,
				v->ver_no);
		gsp_lock(&flags);
		v->apply_id = gs.apply_id;
		gs_ver_switch_locked(old, v);
		gsp_unlock(flags);
		gsp_log(1, "apply %s ver %d (id %d) replaces ver %d\n", g->name, v->ver_no, v->id,
			old ? old->ver_no : -1);
	}
	for (i = 0; i < a->nver; i++)
		a->ver[i]->apl = NULL;
	a->nver = 0;
	a->applying = 0;
	gsp_api_unlock();
	gs_kick();
	gsp_wake_notify();
	return ret;
}
GS_EXPORT(gs_apply);

/* ---- per-entity settings ---- */

static struct gs_enode *ver_enode(int graph_ver_id, ENTITY_FD fd, struct gs_ver **pv)
{
	struct gs_ver *v = gs_ver_by_id(graph_ver_id);

	if (pv)
		*pv = v;
	if (!v || !fd_valid(fd))
		return NULL;
	return gs_find_enode(v, fd);
}

/* the head of e's chain: follow the first source upstream */
static struct gs_enode *head_of(struct gs_enode *e)
{
	int guard = 0;

	while (e->in && e->in->nsrc && e->in->src[0] != e && guard++ < 64)
		e = e->in->src[0];
	return e;
}

int gs_set_flow_ratio(int graph_ver_id, ENTITY_FD entity, int method, int input_rate,
		      int output_rate)
{
	struct gs_enode *e;
	unsigned long flags;
	int ret = GS_OK;

	if (method != METHOD_BY_TIMESTAMP && method != METHOD_BY_RATIO)
		return GS_INVALID_ARGUMENT;
	if (method == METHOD_BY_RATIO && (input_rate < 1 || output_rate < 1))
		return GS_INVALID_ARGUMENT;
	gsp_api_lock();
	e = ver_enode(graph_ver_id, entity, NULL);
	if (!e) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	gsp_lock(&flags);
	if (method == METHOD_BY_TIMESTAMP) {
		head_of(e)->flags |= EN_TIMESTAMP_FILLER;
	} else {
		e->ratio_in = input_rate;
		e->ratio_out = output_rate;
		e->ratio_acc = 0;
	}
	gsp_unlock(flags);
out:
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_set_flow_ratio);

int gs_set_buffer_count(int graph_ver_id, char *buf_name, int count, int max_min)
{
	struct gs_ver *v;
	struct gs_list *l;
	unsigned long flags;
	int ret = GS_OK;

	if (!buf_name || count < 0)
		return GS_INVALID_ARGUMENT;
	gsp_api_lock();
	v = gs_ver_by_id(graph_ver_id);
	if (!v) {
		ret = GS_INVALID_ARGUMENT;
		goto out;
	}
	gsp_lock(&flags);
	gs_for_each(l, &v->bnodes) {
		struct gs_bnode *b = gs_entry(l, struct gs_bnode, link);

		if (strncmp(b->name, buf_name, GS_MAX_NAME_LEN))
			continue;
		if (max_min == MAX_BUF_COUNT)
			b->max_cnt = count;
		else if (max_min == MIN_BUF_COUNT)
			b->min_cnt = count;
		else
			b->real_cnt = count;
	}
	gsp_unlock(flags);
out:
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_set_buffer_count);

int gs_set_reference_clock(int graph_ver_id, ENTITY_FD entity, int fps_or_interval)
{
	struct gs_enode *e;
	struct gs_ver *v;
	unsigned long flags;
	int ret = GS_OK;

	gsp_api_lock();
	e = ver_enode(graph_ver_id, entity, &v);
	if (!v)
		ret = GS_INVALID_ARGUMENT;
	else if (!e)
		ret = GS_INTERNAL_ERROR;	/* the vendor's -5 for an fd not in the version */
	if (e) {
		gsp_lock(&flags);
		e->flags |= EN_REF_CLOCK;
		e->clk_fps = fps_or_interval;
		gsp_unlock(flags);
	}
	gsp_api_unlock();
	return ret;
}
GS_EXPORT(gs_set_reference_clock);

static int set_bool(struct gs_enode *e, unsigned int flag, int value)
{
	if (value == 1)
		e->flags |= flag;
	else if (value == 0)
		e->flags &= ~flag;
	else
		return GS_INVALID_ARGUMENT;
	return GS_OK;
}

int gs_set_entity_mode(int graph_ver_id, ENTITY_FD entity, int mode, int value1, int value2)
{
	struct gs_enode *e;
	unsigned long flags;
	int ret = GS_OK;

	gsp_api_lock();
	e = ver_enode(graph_ver_id, entity, NULL);
	if (!e) {
		gsp_api_unlock();
		return GS_INVALID_ARGUMENT;
	}
	gsp_lock(&flags);
	switch (mode) {
	case MODE_FLOW_BY_TICK:
		ret = set_bool(e, EN_FLOW_BY_TICK, value1);
		break;
	case MODE_ENODE_STATUS:
		if (value1 < ENODE_ENABLE || value1 > ENODE_DIRECT_CB_WITH_BUF)
			ret = GS_INVALID_ARGUMENT;
		else
			e->status = value1;
		break;
	case MODE_ACCEPT_DIFF_VER_INPUT:
		/* the vendor build refuses it too (it panics): accepted, no effect */
		gsp_log(0, "MODE_ACCEPT_DIFF_VER_INPUT is not supported\n");
		break;
	case MODE_DO_NOT_CARE_CALLBACK_FAIL:
		ret = set_bool(e, EN_NOT_CARE_CB_FAIL, value1);
		break;
	case MODE_ENTITY_NON_BLOCKING:
		ret = set_bool(e, EN_NON_BLOCKING, value1);
		break;
	case MODE_DIR_STOP_WHEN_APPLY:
		ret = set_bool(e, EN_STOP_WHEN_APPLY, value1);
		break;
	case MODE_NEED_INBUF:
		ret = set_bool(e, EN_NEED_INBUF, value1);
		break;
	case MODE_JOB_FLOW_PRIORITY:
		if (value1 == PRIO_HIGH)
			e->flags |= EN_HIGH_PRIO;
		else
			e->flags &= ~EN_HIGH_PRIO;
		break;
	case MODE_TICK_ONE_JOB:
		ret = set_bool(e, EN_TICK_ONE_JOB, value1);
		break;
	case MODE_LOW_FRAMERATE:
		ret = set_bool(e, EN_LOW_FRAMERATE, value1);
		break;
	case MODE_JOB_SEQUENCE:
		e->flags &= ~(EN_SEQ_FIRST | EN_SEQ_LAST);
		e->flags |= value1 == 1 ? EN_SEQ_FIRST : EN_SEQ_LAST;
		break;
	case MODE_NEED_TWO_JOB:
		ret = set_bool(e, EN_NEED_TWO_JOB, value1);
		break;
	default:
		ret = GS_INVALID_ARGUMENT;
		break;
	}
	gsp_unlock(flags);
	gsp_api_unlock();
	(void)value2;
	return ret;
}
GS_EXPORT(gs_set_entity_mode);

int gs_set_entity_group_action(int graph_ver_id, ENTITY_FD entity, unsigned int id, int priority)
{
	struct gs_enode *e;
	unsigned long flags;

	gsp_api_lock();
	e = ver_enode(graph_ver_id, entity, NULL);
	if (e) {
		gsp_lock(&flags);
		e->group_id = id;
		e->group_prio = priority;
		if (id)
			e->flags |= EN_GROUP;
		else
			e->flags &= ~EN_GROUP;
		gsp_unlock(flags);
	}
	gsp_api_unlock();
	return e ? GS_OK : GS_INVALID_ARGUMENT;
}
GS_EXPORT(gs_set_entity_group_action);

int gs_query_entity_fd(ENTITY_FD entity_fd, int up_down, ENTITY_FD *out_fd_ary, int max_count)
{
	struct gs_list *gl, *l;
	unsigned long flags;
	int n = 0, i;

	if (!out_fd_ary || (up_down != UPPER_STREAM && up_down != DOWN_STREAM))
		return GS_INVALID_ARGUMENT;
	gsp_lock(&flags);
	gs_for_each(gl, &gs.graphs) {
		struct gs_graph *g = gs_entry(gl, struct gs_graph, link);

		if (!g->curr)
			continue;
		gs_for_each(l, &g->curr->enodes) {
			struct gs_enode *e = gs_entry(l, struct gs_enode, link);
			struct gs_bnode *b;

			if (!entity_fd) {
				/* fd 0: the heads (UPPER_STREAM) or the tails (DOWN_STREAM) */
				if ((up_down == UPPER_STREAM ? e->in : e->out) != NULL)
					continue;
				if (n >= max_count) {
					n = GS_PARTIAL_FDS;
					goto out;
				}
				out_fd_ary[n++] = e->fd;
				continue;
			}
			if (e->fd != entity_fd)
				continue;
			b = up_down == UPPER_STREAM ? e->in : e->out;
			if (!b)
				continue;
			for (i = 0; i < (up_down == UPPER_STREAM ? b->nsrc : b->ndst); i++) {
				struct gs_enode *o = up_down == UPPER_STREAM ? b->src[i] : b->dst[i];

				if (o == e)
					continue;
				if (n >= max_count) {
					n = GS_PARTIAL_FDS;
					goto out;
				}
				out_fd_ary[n++] = o->fd;
			}
		}
	}
out:
	gsp_unlock(flags);
	return n;
}
GS_EXPORT(gs_query_entity_fd);
