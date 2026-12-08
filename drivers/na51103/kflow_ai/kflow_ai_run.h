/* SPDX-License-Identifier: GPL-2.0 */
/* open_kflow_ai: the networks' memory and runs (kflow_ai_run.c) */
#ifndef _KFLOW_AI_RUN_H_
#define _KFLOW_AI_RUN_H_

#include <linux/ktime.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <kdrv_ai/kdrv_ai.h>
#include "kflow_ai_state.h"
#include "kflow_ai_graph.h"
#include "kflow_ai_net.h"

struct kai_knet {
	unsigned int id;
	spinlock_t lock;		/* the run (engines' callbacks); ioctls hold kai_lock too */
	VENDOR_AIS_FLOW_MAP_MEM_PARM map;
	void *uparm, *parm, *buf;	/* kernel mappings: user_parm, kerl_parm, user_buff */
	u32 parm_size;
	struct kai_net_mem mem;
	unsigned int mapped:1, parsed:1, has_list:1, input_set:1;
	u32 layers;
	u8 imem[KAI_IMEM_MAX * KAI_NN_DATA_SIZE];	/* the run's input buffers */
	/* the graph and its run */
	struct kai_graph g;
	struct kai_job *jobs;
	struct kdrv_ai_job *kjobs;
	u32 inflight;			/* jobs on an engine: submitted, done() not over */
	wait_queue_head_t idle_wq;	/* inflight back to 0 */
	u32 *bind_from, *bind_to, *csr;
	u32 ready[KAI_MAX_JOBS];
	ktime_t run_t0;
	u32 finish_pending;		/* the run is over: buffer sync, then result */
	u32 result_ready, result_job;
	int result_rv;
	wait_queue_head_t pull_wq;
	/*
	 * CPU / DSP layers ready for user space's workers (WAI_CPU / WAI_DSP):
	 * a queue each, max_jobs long (a job is queued once a run)
	 */
	u32 *swq[2];
	u32 sw_head[2], sw_tail[2];
	wait_queue_head_t cpu_wq;
	u32 stop;			/* bumped: waiters leave */
	/* statistics */
	u64 submitted, oks, fails, run_ns, engine_ns, updates;
};

extern struct kai_knet kai_knets[KFLOW_AI_NET_MAX];

void kai_knet_init_all(void);
int kai_knet_map(struct kai_knet *k, const VENDOR_AIS_FLOW_MAP_MEM_PARM *m);
void kai_knet_unmap(struct kai_knet *k);
int kai_knet_parse(struct kai_knet *k);
int kai_knet_input(struct kai_knet *k, const u8 *imem, int set);
int kai_knet_update(struct kai_knet *k, kai_u32 layer);
int kai_knet_new_list(struct kai_knet *k, kai_u32 max_jobs, kai_u32 binds);
void kai_knet_free_list(struct kai_knet *k);
kai_u32 kai_knet_layer_of(struct kai_knet *k, kai_u32 info);
int kai_knet_push(struct kai_knet *k, kai_u32 job_id);
int kai_knet_pull(struct kai_knet *k, VENDOR_AIS_FLOW_JOB_INFO *j);
/* KAI_SW_CPU / KAI_SW_DSP: WAI_CPU / SIG_CPU's queue, or WAI_DSP / SIG_DSP's */
#define KAI_SW_CPU	0
#define KAI_SW_DSP	1
int kai_knet_cpu_wait(struct kai_knet *k, int dsp, u32 stop);
int kai_knet_cpu_take(struct kai_knet *k, int dsp, kai_u32 *job_id);
int kai_knet_cpu_sig(struct kai_knet *k, int dsp, kai_u32 job_id);
void kai_knet_abort(struct kai_knet *k);
void kai_knet_stop(struct kai_knet *k);

#endif
