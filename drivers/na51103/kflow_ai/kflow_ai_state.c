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

int kai_map(struct kai_state *s, VENDOR_AIS_FLOW_MAP_MEM_INFO *m)
{
	struct kai_net *n = kai_net(s, m->net_id);

	if (!n)
		return -1;
	/*
	 * The vendor maps the parameter block into the kernel and reports
	 * where (kerl_parm). Nothing here reads the network's memory, so
	 * the kernel's view is the caller's own block.
	 */
	m->parm.kerl_parm = m->parm.user_parm;
	n->map = m->parm;
	n->mapped = 1;
	return 0;
}

int kai_unmap(struct kai_state *s, kai_u32 net_id)
{
	struct kai_net *n = kai_net(s, net_id);

	if (!n)
		return -1;
	n->mapped = 0;
	n->parsed = 0;
	n->cpu_stop++;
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
	s->cpu_stop++;
}

int kai_new_joblist(struct kai_state *s, VENDOR_AIS_FLOW_JOBLIST_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!n)
		return -1;
	n->has_list = 1;
	n->max_job_cnt = j->max_job_cnt;
	n->job_cnt = j->job_cnt;
	n->bind_cnt = j->bind_cnt;
	n->set_jobs = n->binds = 0;
	n->pushed = n->pending = 0;
	n->pushing = 0;
	return 0;
}

int kai_del_joblist(struct kai_state *s, VENDOR_AIS_FLOW_JOBLIST_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!n)
		return -1;
	n->has_list = 0;
	n->cpu_stop++;
	n->max_job_cnt = n->job_cnt = n->bind_cnt = 0;
	n->set_jobs = n->binds = n->pushed = n->pending = 0;
	n->pushing = 0;
	return 0;
}

static int job_ok(struct kai_state *s, struct kai_net *n, kai_u32 job_id)
{
	return s->net_inited && n && n->has_list && job_id < n->max_job_cnt;
}

int kai_set_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!job_ok(s, n, j->job_id))
		return -1;		/* the vendor logs it and returns 0 */
	n->set_jobs++;
	return 0;
}

int kai_bind_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!job_ok(s, n, j->job_id))
		return -1;
	n->binds++;
	return 0;
}

/* UNBIND_JOB is the vendor's kflow_ai_core_sum_job: jobs and binds in the list */
void kai_sum_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	j->info = n ? n->set_jobs : 0;
	j->info2 = n ? n->binds : 0;
}

void kai_lock_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!job_ok(s, n, j->job_id)) {
		j->rv = 0;
		j->wait_ms = -1;
	} else {
		j->rv = 0;
		j->wait_ms = 0;
	}
}

int kai_push_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	if (!n)
		return 0;
	if (j->job_id == KFLOW_AI_JOB_BEGIN) {
		n->pushing = 1;
		n->pushed = 0;
		return 0;
	}
	if (j->job_id == KFLOW_AI_JOB_END) {
		if (n->pushing && n->pushed && !n->pending) {
			n->pending = 1;
			n->procs++;
		}
		n->pushing = 0;
		return 1;
	}
	if (j->job_id >= 0xf0000000)
		return 0;
	if (!job_ok(s, n, j->job_id)) {
		j->wait_ms = -1;
		return 0;
	}
	if (n->pushing) {
		if (!n->pushed)
			n->first_job = j->job_id;
	} else if (!n->pending) {
		/*
		 * libvendor_ai starts a run by pushing the network's head jobs
		 * one by one (two for the App's detectors) and then pulls it
		 * once: the jobs pushed until that pull are one run.
		 */
		n->first_job = j->job_id;
		n->pending = 1;
		n->procs++;
	}
	n->last_job = j->job_id;
	n->pushed++;
	j->wait_ms = 0;
	return !n->pushing;
}

int kai_pull_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	struct kai_net *n = kai_net(s, j->proc_id);

	j->rv = 0;
	if (!n)
		return 0;
	if (j->job_id != KFLOW_AI_JOB_PULL)
		return 0;		/* begin / end / ready */
	if (!n->pending)
		return 1;		/* nothing to pull yet: the vendor waits */
	n->pending--;
	n->fails++;
	/* no engine ran it: the network failed (the vendor's p_net->rv == -1) */
	j->rv = -3;
	j->wait_ms = 0;
	j->job_id = n->first_job;
	j->info = KFLOW_AI_PULL_FAIL;
	return 0;
}

kai_u32 kai_cpu_token(struct kai_state *s, kai_u32 proc_id)
{
	struct kai_net *n = kai_net(s, proc_id);

	return s->cpu_stop + (n ? n->cpu_stop : 0);
}

int kai_cpu_stopped(struct kai_state *s, kai_u32 proc_id, kai_u32 token)
{
	struct kai_net *n = kai_net(s, proc_id);

	return !n || *(volatile kai_u32 *)&s->cpu_stop + *(volatile kai_u32 *)&n->cpu_stop != token;
}

void kai_cpu_stop(struct kai_state *s, kai_u32 proc_id)
{
	struct kai_net *n = kai_net(s, proc_id);

	if (n)
		n->cpu_stop++;
	else
		s->cpu_stop++;
}

int kai_pull_ready(struct kai_state *s, kai_u32 proc_id)
{
	struct kai_net *n = kai_net(s, proc_id);

	return !n || *(volatile kai_u32 *)&n->pending != 0;
}

void kai_reset_net(struct kai_state *s, kai_u32 net_id)
{
	struct kai_net *n = kai_net(s, net_id);
	kai_u32 stop;

	if (n) {
		stop = n->cpu_stop + 1;	/* its waiters stop too */
		memset(n, 0, sizeof(*n));
		n->cpu_stop = stop;
	}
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
	s->cpu_stop++;
}
