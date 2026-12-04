/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_ai's bookkeeping, free of kernel calls (host-tested): the
 * networks libvendor_ai opens, their memory, job lists and jobs, and the
 * answers the ioctls give. No engine runs a job: a pushed network is
 * pulled back failed (PULL_JOB info -1, HD_ERR_FAIL), as the vendor's
 * kflow reports a network its engines failed.
 */
#ifndef _KFLOW_AI_STATE_H_
#define _KFLOW_AI_STATE_H_

#include <kflow_ai/kflow_ai_net_abi.h>

/* job ids a job list may use (the App's nets have tens of layers) */
#define KAI_MAX_JOBS		1024

struct kai_net {
	unsigned int id_used:1;		/* GET_ID handed it out (unused by this App) */
	unsigned int mapped:1;		/* REMAP_ADDR */
	unsigned int parsed:1;		/* PARS_MODEL */
	unsigned int has_list:1;	/* NEW_JOBLIST */
	unsigned int pushing:1;		/* between PUSH_JOB begin and end */
	VENDOR_AIS_FLOW_MAP_MEM_PARM map;
	kai_u32 max_job_cnt, job_cnt, bind_cnt;
	kai_u32 set_jobs, binds;
	kai_u32 pushed;			/* jobs pushed since the last begin */
	kai_u32 first_job, last_job;	/* the first and last pushed */
	kai_u32 pending;		/* a run pushed, not yet pulled (0 / 1) */
	kai_u32 cpu_stop;		/* bumped when its CPU / DSP waiters must stop */
	/* statistics */
	kai_u32 procs, fails;
};

struct kai_state {
	struct kai_net net[KFLOW_AI_NET_MAX];
	kai_u32 mem_info;		/* MEM_INFO value[0] */
	kai_u32 core_info;		/* the engines CORE_INIT granted */
	unsigned int core_inited:1;
	unsigned int net_inited:1;	/* NET_INIT: the vendor's g_ai_net_init, for all networks */
	KFLOW_AI_IOC_VERSION lib;	/* SET_VERSION: libvendor_ai's own */
	kai_u32 calls[128];		/* per command number */
	kai_u32 cpu_stop;		/* bumped when every CPU / DSP waiter must stop */
};

void kai_reset(struct kai_state *s);
struct kai_net *kai_net(struct kai_state *s, kai_u32 id);
/* VERS: the model's chip / gentool versions are not checked (no engine runs it) */
void kai_vers(struct kai_state *s, VENDOR_AIS_FLOW_VERS *v);
void kai_get_num(struct kai_state *s, VENDOR_AIS_FLOW_ID *id);
int kai_map(struct kai_state *s, VENDOR_AIS_FLOW_MAP_MEM_INFO *m);
int kai_unmap(struct kai_state *s, kai_u32 net_id);
/* CORE_INIT: cnn up to 2 (CNN, CNN2), nue and nue2 up to 1, as NA51103 has */
void kai_core_init(struct kai_state *s, VENDOR_AIS_FLOW_CORE_INFO *c);
void kai_core_uninit(struct kai_state *s);
int kai_new_joblist(struct kai_state *s, VENDOR_AIS_FLOW_JOBLIST_INFO *j);
int kai_del_joblist(struct kai_state *s, VENDOR_AIS_FLOW_JOBLIST_INFO *j);
int kai_set_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
int kai_bind_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
void kai_sum_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
void kai_lock_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
/*
 * PUSH_JOB: 1 when a PULL_JOB waiter must look again (an end marker, or a
 * job pushed outside begin / end); 0 for anything else, including a
 * proc_id outside the networks.
 */
int kai_push_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
/*
 * PULL_JOB. For KFLOW_AI_JOB_PULL: returns 1 when no pushed network is
 * waiting (the caller waits, as the vendor's queue does), else 0 with the
 * network failed in j: rv -3, info -1 (the vendor's "PULL_JOB fail!",
 * HD_ERR_FAIL), job_id its first job. Begin / end / ready: 0, rv 0.
 */
int kai_pull_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
/*
 * WAI_CPU / WAI_DSP: the library's CPU and DSP threads wait for layers
 * to run. No engine runs a network, so none ever comes: they sleep until
 * the network or the core is closed (the vendor's kflow_ai_cpu_uninit_cb),
 * then get KFLOW_AI_WAI_STOPPED and leave. kai_cpu_token() is what a
 * waiter saves, kai_cpu_stopped() whether it changed since.
 */
kai_u32 kai_cpu_token(struct kai_state *s, kai_u32 proc_id);
int kai_cpu_stopped(struct kai_state *s, kai_u32 proc_id, kai_u32 token);
void kai_cpu_stop(struct kai_state *s, kai_u32 proc_id);	/* KFLOW_AI_NET_MAX: all */
/* a pushed network is waiting to be pulled (read without the lock) */
int kai_pull_ready(struct kai_state *s, kai_u32 proc_id);
void kai_reset_net(struct kai_state *s, kai_u32 net_id);
/*
 * NET_INIT / NET_UNINIT / NET_RESET act on every network, as the vendor's
 * (its NET_INIT allocates the tables of all of them, NET_UNINIT frees
 * them, NET_RESET closes each network and then uninits). Uninit and reset
 * here clear every network: memory, job list, pushed runs; jobs are
 * refused until NET_INIT and a new job list.
 */
void kai_net_init(struct kai_state *s);
void kai_net_uninit(struct kai_state *s);

#endif
