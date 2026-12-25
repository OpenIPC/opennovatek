// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_ai: the bookkeeping behind /dev/kflow_ai_net (see
 * kflow_ai_state.h). The caller serialises the calls.
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "kflow_ai_state.h"

void kai_reset(struct kai_state *s)
{
	memset(s, 0, sizeof(*s));
}

struct kai_net *kai_net(struct kai_state *s, kai_u32 id)
{
	return id < KFLOW_AI_NET_MAX ? &s->net[id] : NULL;
}

void kai_vers(struct kai_state *s, VENDOR_AIS_FLOW_VERS *v)
{
	(void)s;
	v->rv = 0;
}

void kai_get_num(struct kai_state *s, VENDOR_AIS_FLOW_ID *id)
{
	(void)s;
	id->ai_support_net_max = KFLOW_AI_NET_MAX;
}

int kai_map(struct kai_state *s, const VENDOR_AIS_FLOW_MAP_MEM_INFO *m)
{
	struct kai_net *n = kai_net(s, m->net_id);

	if (!n)
		return -1;
	n->map = m->parm;
	n->mapped = 1;
	n->parsed = 0;
	return 0;
}

int kai_unmap(struct kai_state *s, kai_u32 net_id)
{
	struct kai_net *n = kai_net(s, net_id);

	if (!n)
		return -1;
	n->mapped = 0;
	n->parsed = 0;
	memset(&n->map, 0, sizeof(n->map));
	return 0;
}

static kai_u32 cap(kai_u32 v, kai_u32 max)
{
	return v > max ? max : v;
}

void kai_core_init(struct kai_state *s, VENDOR_AIS_FLOW_CORE_INFO *c)
{
	kai_u32 nue2 = (c->info >> 16) & 0xff, cnn = (c->info >> 8) & 0xff, nue = c->info & 0xff;

	c->info = cap(nue2, 1) << 16 | cap(cnn, 2) << 8 | cap(nue, 1);
	s->core_info = c->info;
	s->core_inited = 1;
}

void kai_core_uninit(struct kai_state *s)
{
	s->core_inited = 0;
}

int kai_new_joblist(struct kai_state *s, const VENDOR_AIS_FLOW_JOBLIST_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!n || !j->max_job_cnt || j->max_job_cnt > KAI_MAX_JOBS)
		return -1;
	n->has_list = 1;
	n->max_job_cnt = j->max_job_cnt;
	n->job_cnt = j->job_cnt;
	n->bind_cnt = j->bind_cnt;
	n->pushing = 0;
	return 0;
}

int kai_del_joblist(struct kai_state *s, const VENDOR_AIS_FLOW_JOBLIST_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!n)
		return -1;
	n->has_list = 0;
	n->max_job_cnt = n->job_cnt = n->bind_cnt = 0;
	n->pushing = 0;
	return 0;
}

int kai_job_ok(struct kai_state *s, kai_u32 proc_id, kai_u32 job_id)
{
	struct kai_net *n = kai_net(s, proc_id);

	return s->net_inited && n && n->has_list && job_id < n->max_job_cnt;
}

void kai_lock_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	j->rv = 0;
	j->wait_ms = kai_job_ok(s, j->proc_id, j->job_id) ? 0 : -1;
}

void kai_reset_net(struct kai_state *s, kai_u32 net_id)
{
	struct kai_net *n = kai_net(s, net_id);

	if (n)
		memset(n, 0, sizeof(*n));
}

void kai_net_init(struct kai_state *s)
{
	s->net_inited = 1;
}

void kai_net_uninit(struct kai_state *s)
{
	kai_u32 i;

	for (i = 0; i < KFLOW_AI_NET_MAX; i++)
		kai_reset_net(s, i);
	s->net_inited = 0;
}
