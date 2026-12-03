/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Entity manager (vendor em.ko, kflow_common/em): the part of its API that
 * usr_proc uses to run user-triggered jobs.
 *
 * em.ko is not replaced yet and its vendor build does not load on 5.10;
 * open_usr_proc takes these functions with symbol_get() at run time, so
 * the prototypes are declared here only for that and for a later open em.
 *
 * struct video_user_work_t is 2200 bytes in the Xiongmai NA51103 build, as
 * in the NA51068 SDK (32 properties each way); offsets are checked by
 * static asserts in usr_proc/usr_main.c. Plain C types: the header also
 * builds on the host.
 */
#ifndef _KFLOW_COMMON_EM_H_
#define _KFLOW_COMMON_EM_H_

#define MAX_PROCESS_PROPERTIES		32
#define MAX_EM_USER_PARAM_NAME_LEN	21

/*
 * One job property: usr_proc fills name and value (pch for per-channel
 * audio properties); em resolves the name to id and returns output
 * properties by id. An entry with id 0 ends a list em returns; usr_proc
 * ends its input list with an empty name.
 */
struct video_user_param_t {			/* 32 bytes */
	char name[MAX_EM_USER_PARAM_NAME_LEN + 1];
	unsigned short id;
	unsigned int pch;
	unsigned int value;
};

struct em_callback_func {
	/* status of the job, the struct video_user_work_t */
	int (*callback_job)(int status, void *user_work);
	int (*reserve_buf)(unsigned int addr_pa, int ddr_id, unsigned int fd);
	int (*free_buf)(unsigned int addr_pa, int ddr_id);
};

struct video_entity_job_t;

struct video_user_work_t {
	int type;			/* 0x000 em entity type (fd >> 24) */
	int priority;			/* 0x004 */
	int need_stop;			/* 0x008 */
	unsigned int fd;		/* 0x00c */
	unsigned int chip;		/* 0x010 */
	unsigned int engine;		/* 0x014 */
	unsigned int minor;		/* 0x018 */
	unsigned int param_ver;		/* 0x01c */

	/* bufinfo.buf[0] */
	unsigned int in_ddr_id;		/* 0x020 */
	unsigned int in_addr_pa;
	unsigned int in_addr_va;
	unsigned int in_size;
	unsigned int out_ddr_id;	/* 0x030 */
	unsigned int out_addr_pa;
	unsigned int out_addr_va;
	unsigned int out_size;

	/* bufinfo.buf[1] */
	unsigned int in_ddr_id2;	/* 0x040 */
	unsigned int in_addr_pa2;
	unsigned int in_addr_va2;
	unsigned int in_size2;
	unsigned int out_ddr_id2;	/* 0x050 */
	unsigned int out_addr_pa2;
	unsigned int out_addr_va2;
	unsigned int out_size2;

	struct video_user_param_t in_param[MAX_PROCESS_PROPERTIES];	/* 0x060 */
	struct video_user_param_t out_param[MAX_PROCESS_PROPERTIES];	/* 0x460 */
	struct video_entity_job_t *first_job;	/* 0x860 */
	struct video_user_work_t *next;		/* 0x864 job group */
	unsigned long long root_time;		/* 0x868 */

	struct em_callback_func em_cb_func;	/* 0x870 */
	int (*user_cb_func)(void *cb_info, void *user_data);	/* 0x87c */
	void *user_data;			/* 0x880 */
	unsigned long long bypass_timestamp;	/* 0x888 */

	struct {
		void *p_data;			/* 0x890 appended after the last input property */
		int data_size;
	} extra_in_data;
};

/*
 * Output property ids usr_proc reads back from em (out_param, or in_param
 * for capture); the names are what the callbacks report them as.
 */
#define EM_PROP_DST_FMT		0x100	/* [7:0] main, [15:8] sub-yuv buf type */
#define EM_PROP_DST_DIM		0x102	/* w << 16 | h */
#define EM_PROP_DST_BG_DIM	0x103
#define EM_PROP_SUB_YUV		0x500
#define EM_PROP_POC_INFO	0x510
#define EM_PROP_SUB_YUV_RATIO	0x517	/* numerator << 16 | denominator */
#define EM_PROP_BS_LENGTH	0x700
#define EM_PROP_BS_INFO		0x701
#define EM_PROP_FRAME_TYPE	0x704
#define EM_PROP_SLICE_TYPE	0x809
#define EM_PROP_SPS_OFFSET	0x812	/* .. 0x816: sps, pps, vps, bs offset, svc layer */
#define EM_PROP_INTRA_16_MB	0x830	/* .. 0x834: mb counts */
#define EM_PROP_INTRA_32_CU	0x840	/* .. 0x847: cu counts */
#define EM_PROP_PSNR_Y		0x850	/* .. 0x852 */
#define EM_PROP_QP		0x853
#define EM_PROP_EVBR_STATE	0x854
#define EM_PROP_MOTION_RATIO	0x855
#define EM_PROP_AU_BUF_OFFSET	0xc05	/* per channel (pch) */
#define EM_PROP_AU_BUF_LENGTH	0xc06

#define SIG_FORCE_KEYFRAME	0x464B4559	/* 'FKEY' */
#define SIG_SOURCE_OUT		0x534F5554	/* 'SOUT' */

/* fd = type << 24 | ...; 0 on error */
unsigned int em_alloc_fd(int type, int chip, int engine, int minor);
int em_free_fd(unsigned int fd);
int em_signal(int fd, int sig, void *param);
int em_stopjob(int fd);
/*
 * Queues the job group starting at user_work; returns < 0 on error. Without
 * em_cb_func.callback_job em completes the job before returning.
 */
int em_user_putjob(struct video_user_work_t *user_work);

#endif /* _KFLOW_COMMON_EM_H_ */
