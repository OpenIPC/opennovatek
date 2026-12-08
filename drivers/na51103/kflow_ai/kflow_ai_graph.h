/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_ai's job graph and runs, free of kernel calls (host-tested).
 *
 * libvendor_ai describes a network to kflow as jobs (SET_JOB: a job id,
 * the layer it runs -- its mode-control entry -- and the engine) and binds
 * (BIND_JOB: job -> next job), then runs it: it pushes the head jobs
 * (PUSH_JOB) and pulls once (PULL_JOB), which returns when every job
 * without a next job has finished (the vendor's kflow_ai_core semantics,
 * kflow_ai_core.h of Novatek's GPL kflow headers: parent / child counts,
 * src / dest counts, a job becomes ready once all its parents are done).
 *
 * A run: kai_run_push() of a head starts the run if none is going on and
 * makes the job ready; the caller starts ready jobs on their engines and
 * reports each one's end with kai_run_done(), which makes its children
 * ready as their last parent ends. The run is over when every dest job
 * has ended, or at the first failure. The caller serialises the calls.
 */
#ifndef _KFLOW_AI_GRAPH_H_
#define _KFLOW_AI_GRAPH_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
#include <kdrv_ai/kdrv_ai_ll.h>

#define KAI_JOB_NONE		0xFFFFFFFFu

enum kai_job_state {
	KAI_JS_IDLE = 0,	/* not part of a run (yet) */
	KAI_JS_WAIT,		/* waiting for its parents */
	KAI_JS_READY,		/* handed to the caller to start */
	KAI_JS_RUN,		/* started */
	KAI_JS_DONE,
};

struct kai_job {
	u32 layer;		/* mode-control entry, KAI_JOB_NONE: not set */
	u32 engine_id;		/* the core's engine: 0 CNN, 1 NUE, 2 NUE2, 8 CPU, 9 DSP */
	u32 engine_op;
	u16 nparent, nchild;
	u16 wait;		/* parents still to end in this run */
	u8 state;
	u8 set;
	u8 sw;			/* a CPU / DSP job: 1 waiting for a worker, 2 handed to one */
	u32 child;		/* first of its children in the graph's csr */
};

struct kai_graph {
	u32 max_jobs, max_binds;
	struct kai_job *job;	/* max_jobs */
	u32 *bind_from, *bind_to;	/* max_binds edges, as bound */
	u32 *csr;		/* max_binds: children, grouped by parent */
	u32 nbind;
	u32 nset;		/* jobs set */
	u32 ndest;		/* set jobs without children */
	unsigned int dirty:1;	/* binds changed since the csr was built */
	unsigned int cyclic:1;	/* the set jobs' binds make a cycle: no run */
	/* the run */
	unsigned int running:1;
	u32 dest_left;		/* dest jobs still to end */
	u32 last_job;		/* the last job to end */
	int rv;			/* 0, or the first failure */
	u32 runs, done_runs, failed_runs, jobs_run;
};

/* the arrays come from the caller, sized max_jobs / max_binds */
void kai_graph_init(struct kai_graph *g, u32 max_jobs, u32 max_binds, struct kai_job *job,
		    u32 *bind_from, u32 *bind_to, u32 *csr);
int kai_graph_set(struct kai_graph *g, u32 job_id, u32 layer, u32 engine_id, u32 engine_op);
int kai_graph_clr(struct kai_graph *g, u32 job_id);
int kai_graph_bind(struct kai_graph *g, u32 job_id, u32 next_id);

/*
 * PUSH_JOB of job_id: starts a run if none goes on and job_id has no
 * parents (a job with parents does not start one). Fills ready[] (up to
 * max) with the jobs to start now; returns their count, or -1 for a job
 * that is not set or a graph whose binds make a cycle (the vendor answers
 * wait_ms -1).
 */
int kai_run_push(struct kai_graph *g, u32 job_id, u32 *ready, int max);
/*
 * A started job ended (status 0, or negative: the run fails). Fills
 * ready[] with the jobs that became ready (none once the run failed);
 * *over is set when the run is over (every dest job ended, or failed).
 */
int kai_run_done(struct kai_graph *g, u32 job_id, int status, u32 *ready, int max, int *over);
/* drop the run (reset / close): jobs back to idle */
void kai_run_abort(struct kai_graph *g);

#endif
