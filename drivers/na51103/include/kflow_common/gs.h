/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Graph service (vendor gs.ko, kflow_common/gs; open_gs.ko here): the
 * frame pipeline. vpd describes graphs of em entity fds linked by buffers
 * from ms pools; gs keeps the versions of each graph, allocates the
 * buffers, puts jobs to the entities through em and passes their output
 * downstream.
 *
 * The 30 gs_* exports of the Xiongmai NA51103 build, with the prototypes of
 * the NA51068 SDK's graph_service_if.h. Plain C types: the
 * header also builds on the host.
 */
#ifndef _KFLOW_COMMON_GS_H_
#define _KFLOW_COMMON_GS_H_

#include <kflow_common/ms.h>
#include <kflow_common/em.h>

#define GS_MAX_HYBRID_NUM		5
#define GS_MAX_HYBRID_POOL_MEMBERS	4
#define GS_MAX_NAME_LEN			31
#define MAX_PRIVATE_POOL_COUNT		3
#define DONT_CARE			0xFF5417FF
#define ENTITY_LOWEST_PRIORITY		0xFA5417AF
#define REMOVE_OLD_VER			0
#define KEEP_OLD_VER			1
#define POOL_FIXED_SIZE			0
#define POOL_VAR_SIZE			1
#define AS_INPUT			0
#define AS_OUTPUT			1
#define METHOD_BY_TIMESTAMP		0
#define METHOD_BY_RATIO			1
#define GRAPH_VER_IDLE			0
#define GRAPH_VER_START			1
#define MAX_BUF_COUNT			0
#define MIN_BUF_COUNT			1
#define REAL_BUF_COUNT			2	/* buffers allocated in the ms pool */
#define UPPER_STREAM			0
#define DOWN_STREAM			1

typedef enum entity_mode_tag {
	MODE_NONE = 0,
	MODE_FLOW_BY_TICK = 1,			/* value1: TRUE, FALSE */
	MODE_ENODE_STATUS = 2,			/* value1: ENODE_* */
	MODE_ACCEPT_DIFF_VER_INPUT = 3,
	MODE_DO_NOT_CARE_CALLBACK_FAIL = 4,
	MODE_ENTITY_NON_BLOCKING = 5,
	MODE_DIR_STOP_WHEN_APPLY = 6,
	MODE_NEED_INBUF = 7,
	MODE_JOB_FLOW_PRIORITY = 8,		/* value1: PRIO_NORMAL, PRIO_HIGH */
	MODE_TICK_ONE_JOB = 9,
	MODE_LOW_FRAMERATE = 10,
	MODE_JOB_SEQUENCE = 11,			/* value1: 0 last, 1 first */
	MODE_NEED_TWO_JOB
} entity_mode_t;

#define PRIO_NORMAL			0
#define PRIO_HIGH			1

#define POOL_OPTION_CAN_FROM_FREE_AT_APPLY	(1 << 0)
#define POOL_OPTION_NOT_CLEAR_LAYOUT		(2 << 0)

/* entity node status (MODE_ENODE_STATUS) */
#define ENODE_ENABLE			0	/* normal operation */
#define ENODE_NO_PJ			1	/* disabled, no putjob */
#define ENODE_DIRECT_CB			2	/* disabled, called back at once */
#define ENODE_DIRECT_CB_WITH_BUF	3	/* buffers taken, no putjob */

typedef int (*fn_graph_notify_t)(int status, int graph_ver_id, void *private_data);
typedef unsigned int ENTITY_FD;
typedef void *GRAPH_HDL;
typedef void *BUFFER_HDL;
typedef void *APPLY_LIST_HDL;
typedef void *BUFFER_POOL_HDL;
typedef void *POOL_LAYOUT_HDL;

typedef struct mspool_info_tag {
	BUFFER_POOL_HDL pool;		/* out */
	unsigned int ddr_vch;
	unsigned int size;
	int type;			/* POOL_FIXED_SIZE, POOL_VAR_SIZE */
	char *name;
	int option;			/* POOL_OPTION_* */
	int flag;
	int priv_date;			/* vpd: its pool type */
} mspool_info_t;

/* error codes */
#define GS_OK				0
#define GS_CANNOT_FIND_GRAPH_VER	(-1)
#define GS_INVALID_ARGUMENT		(-2)
#define GS_DUPLICATED_LINK		(-3)
#define GS_LINK_CONFLICT		(-4)
#define GS_INTERNAL_ERROR		(-5)
#define GS_WRONG_GRAPH			(-6)
#define GS_OUT_OF_RANGE			(-7)
#define GS_RESOURCE_LEAK		(-8)
#define GS_OLD_VERSION_NOT_FINISH	(-9)
#define GS_PARTIAL_FDS			(-10)

/* gs_print_graph() modes */
#define MODE_GRAPH			0
#define MODE_PERF			1
#define MODE_STAT			2
#define MODE_GRAPH_OLD_STYLE		3

#ifdef __KERNEL__
int gs_init(void);
int gs_exit(void);
GRAPH_HDL gs_create_graph(fn_graph_notify_t fn_graph_notify, void *private_data, char *name);
int gs_destroy_graph(GRAPH_HDL graph);
int gs_change_graph_name(GRAPH_HDL graph, char *name);
int gs_new_graph_version(GRAPH_HDL graph, int ver_no);
int gs_del_graph_version(int graph_ver_id);
int gs_get_ver_id(GRAPH_HDL graph, int ver_no);
int gs_get_graph_ver_no(int graph_ver_id, GRAPH_HDL *graph, int *ver_no);
int gs_add_link(int graph_ver_id, ENTITY_FD src_entity_fd, ENTITY_FD dst_entity_fd,
		BUFFER_POOL_HDL buf_pool_hdl[], void *p_buffer_info, char *buf_name,
		BUFFER_HDL *ret_bnode_hdl);
int gs_create_hybrid_buffer_pool(mspool_info_t *mspool_info, int no, unsigned int start_pa);
int gs_destroy_buffer_pool(BUFFER_POOL_HDL buf_pool);
POOL_LAYOUT_HDL gs_new_pool_layout(BUFFER_POOL_HDL buf_pool);
int gs_del_pool_layout(POOL_LAYOUT_HDL layout);
int gs_reset_pool_layout(POOL_LAYOUT_HDL layout);
int gs_set_ms_extra_layout(BUFFER_POOL_HDL src_pool_hdl, BUFFER_POOL_HDL extra_pool_hdl,
			   unsigned int size, unsigned int count);
int gs_change_fix_pool_layout_count(POOL_LAYOUT_HDL pool_layout, unsigned int size,
				    unsigned int count, int idx, int hybridid);
int gs_change_var_pool_layout_count(POOL_LAYOUT_HDL pool_layout, unsigned int size,
				    unsigned int win_size, ENTITY_FD entity, int idx, int hybridid);
int gs_get_pool_fragment_entry(BUFFER_POOL_HDL buf_pool, fragment_t fragment_ary[], int *p_count);
APPLY_LIST_HDL gs_create_apply_list(void);
int gs_destroy_apply_list(APPLY_LIST_HDL apply_list);
int gs_add_graph_to_apply_list(APPLY_LIST_HDL apply_list, int graph_ver_id);
int gs_apply(APPLY_LIST_HDL apply_list);
int gs_set_flow_ratio(int graph_ver_id, ENTITY_FD entity, int method, int input_rate,
		      int output_rate);
int gs_set_buffer_count(int graph_ver_id, char *buf_name, int count, int max_min);
int gs_set_reference_clock(int graph_ver_id, ENTITY_FD entity, int fps_or_interval);
int gs_set_entity_mode(int graph_ver_id, ENTITY_FD entity, int mode, int value1, int value2);
int gs_set_entity_group_action(int graph_ver_id, ENTITY_FD entity, unsigned int id, int priority);
int gs_query_entity_fd(ENTITY_FD entity_fd, int up_down, ENTITY_FD *out_fd_ary, int max_count);
void gs_print_all_structure_values(void);
#endif /* __KERNEL__ */

/*
 * The scheduler exports (the SDK's scheduler_if.h, with this build's
 * prototypes where they differ: sch_get_done_frames_by_entity takes a
 * path fd, sch_get_timesync_ongoing_version and sch_query_current_tick_time
 * are XM additions). vpd uses sch_get_timesync_ongoing_version,
 * sch_reset_entity and sch_set_reserve_tag; /dev/gs the frame counts,
 * the no-em-stop switch and the tick time.
 */
#define GS_SCH_IN			0	/* sch_find_buffer_by_fd() in_out */
#define GS_SCH_OUT			1

#ifdef __KERNEL__
struct video_properties_t;
/* apply the pending layouts of these pools now (layout version ver) */
int sch_change_pool_layout(void *pool_hdl[], int num, int ver);
/* 0: the fd's jobs are moving; -1: not in a running graph, or a job is stuck */
int sch_check_job_schduler(ENTITY_FD entity_fd);
/*
 * Newest produced buffer of the fd's input (GS_SCH_IN) or output
 * (GS_SCH_OUT) buffer node: returns buf[buf_idx].addr_pa (0: none) and
 * fills, when not NULL, its size, up to p_buf_property->max_p_num of its
 * properties, and its frame time (ms).
 */
unsigned int sch_find_buffer_by_fd(ENTITY_FD entity_fd, int in_out, int buf_idx,
				   unsigned int *p_buf_size,
				   struct video_properties_t *p_buf_property,
				   unsigned long long *p_frame_time);
/* frames waiting upstream of the fd (in its input buffer nodes); 0 or < 0 */
int sch_get_left_frames_by_entity(ENTITY_FD entity_fd, unsigned int *p_count);
/*
 * frames produced downstream of the fd and not consumed yet, following
 * path_fd's branch where the graph forks (0: the first branch)
 */
int sch_get_done_frames_by_entity(ENTITY_FD entity_fd, ENTITY_FD path_fd, unsigned int *p_count);
/* run buffers alive in the output of the fd's head entity */
int sch_get_head_buf_cnt_by_entity(ENTITY_FD entity_fd, unsigned int *p_count);
/* variable-size buffers allocated for the fd's output */
int sch_get_var_allocate_count_by_entity(ENTITY_FD entity_fd, unsigned int *p_count);
/* *p_enable: 1 = gs does not call em_stopjob for this fd at apply/reset */
int sch_get_no_call_em_stop(ENTITY_FD entity_fd, unsigned int *p_enable);
int sch_set_no_call_em_stop(ENTITY_FD entity_fd, unsigned int *p_enable);
/*
 * 1 if a flow-by-tick job of the graph's (GRAPH_HDL) entities ticked by
 * clock_fd (0: any clock) is at an entity, its graph version number in
 * *p_ver_no; 0 if none.
 */
int sch_get_timesync_ongoing_version(GRAPH_HDL graph, ENTITY_FD clock_fd, int *p_ver_no);
/* tick time (ms) of the reference clock of entity_fd; 0 if it has none */
unsigned long long sch_query_current_tick_time(ENTITY_FD entity_fd);
/* em_stopjob for the fd, and its downstream entities with is_downstream_all; 0 or -1 */
int sch_reset_entity(ENTITY_FD entity_fd, int is_downstream_all);
/*
 * Tag (is_set 1) or untag the run buffer at addr_pa: a tagged buffer
 * outlives the graph version switch until untagged. 0 done, 1 already
 * tagged, 0xffffffff no such buffer.
 */
unsigned int sch_set_reserve_tag(unsigned int addr_pa, int is_set);
#endif /* __KERNEL__ */

#endif /* _KFLOW_COMMON_GS_H_ */
