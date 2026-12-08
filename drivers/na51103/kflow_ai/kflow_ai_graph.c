// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_ai: the job graph and its runs (kflow_ai_graph.h). Free of
 * kernel calls; the caller serialises the calls.
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "kflow_ai_graph.h"

void kai_graph_init(struct kai_graph *g, u32 max_jobs, u32 max_binds, struct kai_job *job,
		    u32 *bind_from, u32 *bind_to, u32 *csr)
{
	u32 i;

	memset(g, 0, sizeof(*g));
	g->max_jobs = max_jobs;
	g->max_binds = max_binds;
	g->job = job;
	g->bind_from = bind_from;
	g->bind_to = bind_to;
	g->csr = csr;
	g->last_job = KAI_JOB_NONE;
	for (i = 0; i < max_jobs; i++) {
		memset(&job[i], 0, sizeof(job[i]));
		job[i].layer = KAI_JOB_NONE;
	}
}

int kai_graph_set(struct kai_graph *g, u32 job_id, u32 layer, u32 engine_id, u32 engine_op)
{
	struct kai_job *j;

	if (job_id >= g->max_jobs || g->running)
		return -1;
	j = &g->job[job_id];
	if (!j->set)
		g->nset++;
	j->set = 1;
	j->layer = layer;
	j->engine_id = engine_id;
	j->engine_op = engine_op;
	g->dirty = 1;
	return 0;
}

int kai_graph_clr(struct kai_graph *g, u32 job_id)
{
	struct kai_job *j;
	u32 i, k;

	if (job_id >= g->max_jobs || g->running)
		return -1;
	j = &g->job[job_id];
	if (j->set)
		g->nset--;
	memset(j, 0, sizeof(*j));
	j->layer = KAI_JOB_NONE;
	/* and its binds, either way */
	for (i = k = 0; i < g->nbind; i++) {
		if (g->bind_from[i] == job_id || g->bind_to[i] == job_id)
			continue;
		g->bind_from[k] = g->bind_from[i];
		g->bind_to[k++] = g->bind_to[i];
	}
	g->nbind = k;
	g->dirty = 1;
	return 0;
}

int kai_graph_bind(struct kai_graph *g, u32 job_id, u32 next_id)
{
	if (job_id >= g->max_jobs || next_id >= g->max_jobs || job_id == next_id ||
	    g->nbind >= g->max_binds || g->running)
		return -1;
	g->bind_from[g->nbind] = job_id;
	g->bind_to[g->nbind++] = next_id;
	g->dirty = 1;
	return 0;
}

/* a bind between two set jobs: the others (a job not set, or cleared) never run */
static int bind_live(const struct kai_graph *g, u32 i)
{
	return g->job[g->bind_from[i]].set && g->job[g->bind_to[i]].set;
}

/*
 * Whether the set jobs make a cycle: such a run could never end. Kahn's
 * order over the csr, job.state as the "taken" mark and job.wait as the
 * parents left (run_start sets both again).
 */
static int has_cycle(struct kai_graph *g)
{
	u32 i, k, taken = 0, again = 1;

	for (i = 0; i < g->max_jobs; i++) {
		g->job[i].wait = g->job[i].nparent;
		g->job[i].state = 0;
	}
	while (again) {
		again = 0;
		for (i = 0; i < g->max_jobs; i++) {
			struct kai_job *j = &g->job[i];

			if (!j->set || j->state || j->wait)
				continue;
			j->state = 1;
			taken++;
			again = 1;
			for (k = 0; k < j->nchild; k++)
				g->job[g->csr[j->child + k]].wait--;
		}
	}
	for (i = 0; i < g->max_jobs; i++) {
		g->job[i].wait = 0;
		g->job[i].state = KAI_JS_IDLE;
	}
	return taken != g->nset;
}

/*
 * Parent / child counts, children grouped by parent, dest jobs: of the
 * binds between set jobs only (a bind to or from a job never set would
 * leave its other end waiting for ever); whether they make a cycle.
 */
static void build(struct kai_graph *g)
{
	u32 i, at = 0;

	for (i = 0; i < g->max_jobs; i++) {
		g->job[i].nparent = 0;
		g->job[i].nchild = 0;
	}
	for (i = 0; i < g->nbind; i++) {
		if (!bind_live(g, i))
			continue;
		g->job[g->bind_from[i]].nchild++;
		g->job[g->bind_to[i]].nparent++;
	}
	g->ndest = 0;
	for (i = 0; i < g->max_jobs; i++) {
		g->job[i].child = at;
		at += g->job[i].nchild;
		g->job[i].wait = 0;	/* reused as the fill position below */
		if (g->job[i].set && !g->job[i].nchild)
			g->ndest++;
	}
	for (i = 0; i < g->nbind; i++) {
		struct kai_job *p = &g->job[g->bind_from[i]];

		if (bind_live(g, i))
			g->csr[p->child + p->wait++] = g->bind_to[i];
	}
	g->cyclic = has_cycle(g);
	g->dirty = 0;
}

static void run_start(struct kai_graph *g)
{
	u32 i;

	if (g->dirty)
		build(g);
	for (i = 0; i < g->max_jobs; i++) {
		struct kai_job *j = &g->job[i];

		j->wait = j->nparent;
		j->state = j->set ? KAI_JS_WAIT : KAI_JS_IDLE;
		j->sw = 0;
	}
	g->running = 1;
	g->dest_left = g->ndest;
	g->last_job = KAI_JOB_NONE;
	g->rv = 0;
	g->runs++;
}

int kai_run_push(struct kai_graph *g, u32 job_id, u32 *ready, int max)
{
	struct kai_job *j;

	if (job_id >= g->max_jobs || !g->job[job_id].set)
		return -1;
	if (!g->running) {
		if (g->dirty)
			build(g);
		if (g->cyclic)
			return -1;
		/*
		 * A job with parents cannot start a run: it would wait for
		 * parents nobody pushed (a late push of a job of a run that
		 * failed before it, say), and the run would never end.
		 */
		if (g->job[job_id].nparent)
			return 0;
		run_start(g);
	}
	j = &g->job[job_id];
	/* a job already in the run (a parent made it ready, or pushed twice) */
	if (j->state != KAI_JS_WAIT || j->wait || max < 1)
		return 0;
	j->state = KAI_JS_READY;
	ready[0] = job_id;
	return 1;
}

int kai_run_done(struct kai_graph *g, u32 job_id, int status, u32 *ready, int max, int *over)
{
	struct kai_job *j;
	int n = 0;
	u32 k;

	*over = 0;
	if (job_id >= g->max_jobs || !g->running)
		return 0;
	j = &g->job[job_id];
	if (j->state != KAI_JS_RUN && j->state != KAI_JS_READY)
		return 0;
	j->state = KAI_JS_DONE;
	g->jobs_run++;
	g->last_job = job_id;
	if (status && !g->rv)
		g->rv = status;
	if (!g->rv) {
		for (k = 0; k < j->nchild; k++) {
			struct kai_job *c = &g->job[g->csr[j->child + k]];

			if (c->state != KAI_JS_WAIT || !c->wait)
				continue;
			if (--c->wait)
				continue;
			if (n < max) {
				c->state = KAI_JS_READY;
				ready[n++] = g->csr[j->child + k];
			} else {
				g->rv = -1;	/* the caller's array: cannot happen with max_jobs */
			}
		}
	}
	if (!j->nchild && g->dest_left)
		g->dest_left--;
	if (g->rv || !g->dest_left) {
		/* over: failed runs end at once, the jobs still running are dropped */
		u32 i;
		int busy = 0;

		for (i = 0; i < g->max_jobs; i++)
			if (g->job[i].state == KAI_JS_RUN)
				busy = 1;
		if (!g->rv || !busy) {
			g->running = 0;
			*over = 1;
			if (g->rv)
				g->failed_runs++;
			else
				g->done_runs++;
			return 0;
		}
		return 0;
	}
	return n;
}

void kai_run_abort(struct kai_graph *g)
{
	u32 i;

	for (i = 0; i < g->max_jobs; i++) {
		g->job[i].state = KAI_JS_IDLE;
		g->job[i].sw = 0;
	}
	if (g->running)
		g->failed_runs++;
	g->running = 0;
}
