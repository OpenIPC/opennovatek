/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_ai's bookkeeping of the user ABI, free of kernel calls
 * (host-tested): the answers to the set-up commands libvendor_ai checks
 * (versions, network count, the core's engines, network init), which
 * networks are mapped / parsed / have a job list. The jobs themselves and
 * the runs are kflow_ai_graph.c's, the memory and engines kflow_ai_run.c's.
 */
#ifndef _KFLOW_AI_STATE_H_
#define _KFLOW_AI_STATE_H_

#include <kflow_ai/kflow_ai_net_abi.h>

/* job ids a job list may use (the App's nets have up to a few hundred jobs) */
#define KAI_MAX_JOBS		1024

struct kai_net {
	unsigned int mapped:1;		/* REMAP_ADDR */
	unsigned int parsed:1;		/* PARS_MODEL */
	unsigned int has_list:1;	/* NEW_JOBLIST */
	unsigned int pushing:1;		/* between PUSH_JOB begin and end */
	VENDOR_AIS_FLOW_MAP_MEM_PARM map;
	kai_u32 max_job_cnt, job_cnt, bind_cnt;
};

struct kai_state {
	struct kai_net net[KFLOW_AI_NET_MAX];
	kai_u32 mem_info;		/* MEM_INFO value[0] */
	kai_u32 core_info;		/* the engines CORE_INIT granted */
	unsigned int core_inited:1;
	unsigned int net_inited:1;	/* NET_INIT: the vendor's g_ai_net_init, for all networks */
	KFLOW_AI_IOC_VERSION lib;	/* SET_VERSION: libvendor_ai's own */
	kai_u32 calls[128];		/* per command number */
};

void kai_reset(struct kai_state *s);
struct kai_net *kai_net(struct kai_state *s, kai_u32 id);
/* VERS: the model's chip / gentool versions (accepted: NA51103's models) */
void kai_vers(struct kai_state *s, VENDOR_AIS_FLOW_VERS *v);
void kai_get_num(struct kai_state *s, VENDOR_AIS_FLOW_ID *id);
int kai_map(struct kai_state *s, const VENDOR_AIS_FLOW_MAP_MEM_INFO *m);
int kai_unmap(struct kai_state *s, kai_u32 net_id);
/* CORE_INIT: cnn up to 2 (CNN, CNN2), nue and nue2 up to 1, as NA51103 has */
void kai_core_init(struct kai_state *s, VENDOR_AIS_FLOW_CORE_INFO *c);
void kai_core_uninit(struct kai_state *s);
int kai_new_joblist(struct kai_state *s, const VENDOR_AIS_FLOW_JOBLIST_INFO *j);
int kai_del_joblist(struct kai_state *s, const VENDOR_AIS_FLOW_JOBLIST_INFO *j);
/* whether a job command may act: networks initialised, a list, the id in it */
int kai_job_ok(struct kai_state *s, kai_u32 proc_id, kai_u32 job_id);
void kai_lock_job(struct kai_state *s, VENDOR_AIS_FLOW_JOB_INFO *j);
void kai_reset_net(struct kai_state *s, kai_u32 net_id);
/*
 * NET_INIT / NET_UNINIT / NET_RESET act on every network, as the vendor's
 * (its NET_INIT allocates the tables of all of them, NET_UNINIT frees
 * them, NET_RESET closes each network and then uninits).
 */
void kai_net_init(struct kai_state *s);
void kai_net_uninit(struct kai_state *s);

#endif
