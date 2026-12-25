/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Entity manager (vendor em.ko, kflow_common/em; open_em.ko here): the
 * interface between the HDAL flow modules. Entities (capture, encoders,
 * vpe, display, audio, ...) register with em; em hands them jobs, either
 * from the graph service (gs, em_putjob) or from user triggers (usr_proc,
 * em_user_putjob), and passes the finished jobs back.
 *
 * Layouts are those of the Xiongmai NA51103 build of em v3.15 (the
 * NA51068 SDK's video_entity.h, job.h, common.h and em_api.h with this
 * build's differences, noted below); the offsets are pinned by static
 * asserts in em/em_main.c. Plain C types: the header also builds on the
 * host.
 */
#ifndef _KFLOW_COMMON_EM_H_
#define _KFLOW_COMMON_EM_H_

#include <nvt_abi.h>

/* ---- entity fd ---- */

/*
 * This build packs an fd as type[31:24] chip[23:20] engine[19:12]
 * minor[11:0] (the SDK: chip[19:16] engine[15:8] minor[7:0]).
 */
#define EM_FD(type, chip, engine, minor) \
	((((unsigned int)(type) & 0xff) << 24) | (((unsigned int)(chip) & 0xf) << 20) | \
	 (((unsigned int)(engine) & 0xff) << 12) | ((unsigned int)(minor) & 0xfff))
#define EM_FD_TYPE(fd)		(((unsigned int)(fd) >> 24) & 0xff)
#define EM_FD_CHIP(fd)		(((unsigned int)(fd) >> 20) & 0xf)
#define EM_FD_ENGINE(fd)	(((unsigned int)(fd) >> 12) & 0xff)
#define EM_FD_MINOR(fd)		((unsigned int)(fd) & 0xfff)

#define EM_MAX_ENGINES		255	/* engines per entity */
#define EM_MAX_MINORS		4095	/* minors per engine */
#define EM_MAX_CHANNELS		1024	/* chips * engines * minors */
#define EM_AUTO_MINORS		5	/* em_alloc_fd(.., -1) uses the last 5 minors */
#define ALLOC_AUTO		-1

/* entity types (enum entity_type_t) */
#define TYPE_CAPTURE		0x10
#define TYPE_DECODER		0x20
#define TYPE_ENCODER		0x30
#define TYPE_H26X_ENC		0x31
#define TYPE_JPEG_ENC		0x33
#define TYPE_VPE		0x40
#define TYPE_OSG		0x41
#define TYPE_DI			0x42
#define TYPE_DISPLAY0		0x60
#define TYPE_DISPLAY1		0x61
#define TYPE_DISPLAY2		0x62
#define TYPE_DISPLAY3		0x63
#define TYPE_DATAIN		0x70
#define TYPE_DATAOUT		0x71
#define TYPE_AU_RENDER		0x80
#define TYPE_AU_GRAB		0x81
#define TYPE_IVS		0x90
#define TYPE_3DNR		0x91

/* ---- properties ---- */

#define MAX_PROCESS_PROPERTIES		32
#define MAX_HUGE_PROPERTIES		140
#define MAX_EM_USER_PARAM_NAME_LEN	21
#define EM_PROPERTY_NULL_VALUE		0xfefefefe

/* 8 bytes: word 0 is pch[7:0] | id[31:8]; a list ends at the first id 0 */
struct video_property_t {
	unsigned int pch : 8;
	unsigned int id : 24;
	unsigned int value;
};

struct video_properties_t {
	unsigned int max_p_num;
	struct video_property_t *p;
};

/* well-known property ids (enum ve_wellknown_property_id, XM additions) */
#define ID_NULL			0x000
#define ID_SRC_FMT		0x001
#define ID_SRC_XY		0x002
#define ID_SRC_DIM		0x003
#define ID_SRC_BG_DIM		0x004
#define ID_SRC_TYPE		0x007
#define ID_SRC_FRAME_RATE	0x008
#define ID_DST_FMT		0x100
#define ID_DST_XY		0x101
#define ID_DST_DIM		0x102
#define ID_DST_BG_DIM		0x103
#define ID_DUP_DST_BG_DIM	0x108
#define ID_CAP_FEATURE		0x200
#define ID_TARGET_FRAME_RATE	0x201
#define ID_CAP_EXTEND_H		0x202
#define ID_CAP_EXTEND_V		0x203
#define ID_FRAME_INTERLACE	0x400
#define ID_FPS_RATIO		0x401
#define ID_FLIP_STATUS		0x402
#define ID_FLIP_ROTATE		0x403
#define ID_BUF_OFFSET		0x404
#define ID_BUF_SIZE		0x405
#define ID_BUF_CLEAN		0x406
#define ID_MD_OFFSET		0x408
#define ID_YUV_RANGE		0x512
#define ID_H26X_PARAM_ADDR	0x810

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

/* ---- buffers ---- */

#define EM_MAX_BUF_COUNT	4
#define TYPE_FIX_MEM		0x2002
#define EM_BEHAVIOR_NO_RESERVE	(1 << 1)	/* buf[0].behavior_bitmap: em does not reserve it */

/*
 * Addresses in em's buffer descriptions: 32 bits in the AArch32 build (the
 * vendor layout, offsets below), unsigned long in AArch64, where a kernel
 * virtual address does not fit 32 bits and the vendor's aarch64 modules
 * keep the physical address in 8 bytes too (kflow_videodec reads a job's
 * in-buffer va, pa, ddr_id at 128, 136, 144). em_va_t for kernel virtual
 * addresses, em_pa_t for physical ones (DRAM is the first GiB on both).
 */
#if NVT_ABI_64
typedef unsigned long em_va_t;
typedef unsigned long em_pa_t;
#else
typedef unsigned int em_va_t;
typedef unsigned int em_pa_t;
#endif

struct video_buf_t {			/* 0x34 bytes (AArch32) */
	int mtype;			/* 0x00 memory type */
	int btype;			/* 0x04 buffer format (buf_type_t) */
	em_va_t addr_va;		/* 0x08 */
	em_pa_t addr_pa;		/* 0x0c */
	unsigned int ddr_id;		/* 0x10 */
	struct {			/* 0x14 buffer properties, passed downstream */
		unsigned int max_p_num;
		void *p;
	} buf_prop;
	int need_realloc_val;		/* 0x1c */
	unsigned int size;		/* 0x20 */
	unsigned short width;		/* 0x24 */
	unsigned short height;		/* 0x26 */
	unsigned int behavior_bitmap;	/* 0x28 */
	unsigned int vari_win_size;	/* 0x2c */
	em_va_t buf_header_addr;	/* 0x30 */
};

struct video_bufinfo_t {		/* 0xdc bytes (SDK 0xd8) */
	int fd;				/* 0x00 */
	int count;			/* 0x04 */
	unsigned int reserved;		/* 0x08 XM: one word more, use unknown */
	struct video_buf_t buf[EM_MAX_BUF_COUNT];	/* 0x0c */
};

/* ---- jobs ---- */

#define JOB_STATUS_FAIL		-1
#define JOB_STATUS_ONGOING	0
#define JOB_STATUS_FINISH	1

#define PRIORITY_NORMAL		0
#define PRIORITY_HIGH		1
#define PRIORITY_FORCE		2	/* put to the entity at once */

#define FLAGS_PUTJOB		(1 << 0)	/* handed to the entity */
#define FLAGS_ROOTJOB		(1 << 1)	/* first job of a chain */
#define FLAGS_USER_DONE		(1 << 2)	/* user (trigger) job finished */
#define FLAGS_TRIGGER_MODE	(1 << 3)	/* from em_user_putjob */

#define JOB_FLOW_LOG_NUM	32

struct em_list {			/* a struct list_head, plain C for the host */
	struct em_list *next, *prev;
};

struct video_entity_job_t {		/* 0x2d0 bytes */
	unsigned int id;		/* 0x000 job id */
	unsigned int ver;		/* 0x004 property version */
	int fd;				/* 0x008 entity fd */
	void *entity;			/* 0x00c struct video_entity_t * */
	int priority;			/* 0x010 PRIORITY_* */
	int status;			/* 0x014 JOB_STATUS_*, set by the entity */
	int group_id;			/* 0x018 */
	int (*callback)(void *job);	/* 0x01c the entity calls it when done (root job) */
	int (*src_callback)(void *job);	/* 0x020 em calls it after its own handling */
	unsigned int reserved_24;	/* 0x024 */
	unsigned long long root_time;	/* 0x028 */
	struct video_entity_job_t *next_job;	/* 0x030 chain */
	struct video_properties_t in_prop;	/* 0x034 */
	struct video_properties_t out_prop;	/* 0x03c */
	struct video_bufinfo_t in_buf;	/* 0x044 */
	struct video_bufinfo_t out_buf;	/* 0x120 */
	void *em_user_priv;		/* 0x1fc user job: its struct video_user_work_t */
	void *container;		/* 0x200 em-private */
	int reserved1;			/* 0x204 */
	struct em_list putjob_list;	/* 0x208 em-private */
	struct em_list callback_list;	/* 0x210 em-private */
	unsigned int internal_flags;	/* 0x218 FLAGS_* */
	unsigned int flow_log[JOB_FLOW_LOG_NUM];	/* 0x21c */
	unsigned int flow_log_idx;	/* 0x29c */
	unsigned int finished_jiffies;	/* 0x2a0 */
	unsigned int is_trigger_mode : 2;	/* 0x2a4 */
	unsigned int is_cb_not_put_next : 2;
	unsigned int reserved_bits : 28;
	unsigned int reserved[10];	/* 0x2a8 */
};

/* ---- entities ---- */

struct video_entity_ops_t {
	int (*putjob)(void *job);	/* struct video_entity_job_t *; may run in atomic context */
	int (*stop)(unsigned int fd);
	int reserved0[3];
	int (*register_clock)(void *clk);
	int reserved1[4];
};

#define REALTIME_TASKLET	0x3699
#define REALTIME_KTHREAD	0x6788
#define EM_ENTITY_NAME_LEN	32

struct video_entity_t {			/* 0x450 bytes; zero it before registering */
	int type;			/* 0x000 TYPE_* */
	char name[EM_ENTITY_NAME_LEN];	/* 0x004 */
	int chips;			/* 0x024 0 means 1 */
	int engines;			/* 0x028 */
	int minors;			/* 0x02c */
	struct video_entity_ops_t *ops;	/* 0x030 */
	/* em-private from here */
	char ch_used[EM_MAX_CHANNELS];	/* 0x034 */
	void *func;			/* 0x434 */
	struct em_list entity_list;	/* 0x438 */
	void *root_node;		/* 0x440 */
	int realtime;			/* 0x444 REALTIME_* */
	int reserved2[2];		/* 0x448 */
};

/* notifications (enum notify_type) */
enum notify_type {
	VG_NO_NEW_JOB = 0,
	VG_HW_DELAYED,
	VG_FRAME_DROP,
	VG_SIGNAL_LOSS,
	VG_SIGNAL_PRESENT,
	VG_FRAMERATE_CHANGE,
	VG_HW_CONFIG_CHANGE,
	VG_TAMPER_ALARM,
	VG_TAMPER_ALARM_RELEASE,
	VG_AUDIO_BUFFER_UNDERRUN,
	VG_AUDIO_BUFFER_OVERRUN,
	VG_NOTIFY_TYPE_COUNT
};

/* buffer handling, registered by gs */
struct buffer_operations {
	int (*buffer_reserve_func)(void *job, int index, int dir, unsigned int bitmap);
	int (*buffer_free_func)(void *binfo, int index, unsigned int bitmap);
	int (*buffer_alloc_func)(void *job, int dir, void *binfo);
	int (*buffer_realloc_func)(void *p_video_bufinfo, int job_id);
	/* used_size: pointer-sized (the address of unsigned int used[2] in this build) */
	int (*buffer_complete_func)(void *p_video_bufinfo, long used_size);
	void *(*buffer_va_to_pa)(void *va);
	int (*entity_clock_tick)(void *clk_data, unsigned int last_jiffies, void *last_job);
};

/* registered by vpd */
struct vpd_operations {
	int (*entity_notify_handler)(enum notify_type type, int fd);
};

/* pre/postprocess hooks (em_queue_preprocess, em_queue_postprocess) */
typedef int (*em_process_fn)(int fd, int ver, void *in_prop, void *out_prop,
			     void *in_buf0, void *out_buf0, void *in_buf1, void *out_buf1,
			     unsigned int root_time, void *priv_param);

#define MAX_BUFFER_INDEX	32
struct entity_buffer_info_t {
	unsigned int offset[MAX_BUFFER_INDEX];
	unsigned short width[MAX_BUFFER_INDEX];
	unsigned short height[MAX_BUFFER_INDEX];
	unsigned int fmt[MAX_BUFFER_INDEX];
};

/* ---- user (trigger) jobs ---- */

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

#define EM_MAX_EXTRA_DATA	1024

struct video_user_work_t {
	int type;			/* 0x000 em entity type (fd >> 24) */
	int priority;			/* 0x004 */
	int need_stop;			/* 0x008 0, or 3: stop the fd 100 ms after putting */
	unsigned int fd;		/* 0x00c 0: em allocates one (engine and minor needed) */
	unsigned int chip;		/* 0x010 */
	unsigned int engine;		/* 0x014 */
	unsigned int minor;		/* 0x018 */
	unsigned int param_ver;		/* 0x01c */

	/* bufinfo.buf[0] */
	unsigned int in_ddr_id;		/* 0x020 */
	unsigned int in_addr_pa;
	em_va_t in_addr_va;
	unsigned int in_size;
	unsigned int out_ddr_id;	/* 0x030 */
	unsigned int out_addr_pa;
	em_va_t out_addr_va;
	unsigned int out_size;

	/* bufinfo.buf[1] */
	unsigned int in_ddr_id2;	/* 0x040 */
	unsigned int in_addr_pa2;
	em_va_t in_addr_va2;
	unsigned int in_size2;
	unsigned int out_ddr_id2;	/* 0x050 */
	unsigned int out_addr_pa2;
	em_va_t out_addr_va2;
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

#define SIG_FORCE_KEYFRAME	0x464B4559	/* 'FKEY' */
#define SIG_SOURCE_OUT		0x534F5554	/* 'SOUT' */

/* ---- /dev/em ioctls ---- */

#define EM_IOCTL_VA_TO_PA	0x5050	/* unsigned int: user va in, pa out */
#define EM_IOCTL_QUERY_ID_SET	0x5564	/* struct em_param_name[EM_QUERY_SET_LEN] */
#define EM_IOCTL_QUERY_STR	0x5565	/* struct em_param_name */
#define EM_IOCTL_TEST_CASES	0x5570	/* vendor self test, not implemented */

#define EM_QUERY_SET_LEN	MAX_HUGE_PROPERTIES
#define EM_QUERY_NAME_LEN	50

struct em_param_name {			/* 84 bytes, SDK struct video_param_t */
	char name[EM_QUERY_NAME_LEN];	/* in (QUERY_ID_SET; "" ends the set), out (QUERY_STR) */
	int vch;
	int id;				/* out (QUERY_ID_SET), in (QUERY_STR) */
	unsigned int value;
	int type;			/* entity type, in */
	unsigned int reserved[4];
};

/* ---- API (exported by open_em) ---- */

#ifdef __KERNEL__
/* fds */
unsigned int em_alloc_fd(int type, int chip, int engine, int minor);
int em_free_fd(unsigned int fd);
unsigned int em_query_fd(int type, int chip, int engine, int minor);
int em_fd_exist(int fd);
int em_query_entity_name(int fd, char *name, int n_size);
unsigned int em_query_entity_fd(char *name);
void em_get_entity_info_by_fd(int fd, void **pp_entity, void **pp_entity_container);

/* entities */
int video_entity_register(struct video_entity_t *entity);
int video_entity_deregister(struct video_entity_t *entity);
int video_entity_notify(struct video_entity_t *entity, int fd, enum notify_type type, int count);
int video_preprocess(struct video_entity_job_t *ongoing_job, void *param);
int video_postprocess(struct video_entity_job_t *finish_job, void *param);
void *video_reserve_buffer(struct video_entity_job_t *job, int dir);
void *video_reserve_buffer_with_buf_index(struct video_entity_job_t *job, int dir, int buf_index);
int video_free_buffer(void *rev_handle);
int video_process_tick(void *clk, unsigned int last_process_jiffies,
		       struct video_entity_job_t *last_process_job);
int video_scaling(int format, unsigned int src_phys_addr, unsigned int src_width,
		  unsigned int src_height, unsigned int dst_phys_addr, unsigned int dst_width,
		  unsigned int dst_height);
int video_scaling2(int format, unsigned int src_phys_addr, unsigned int src_width,
		   unsigned int src_height, unsigned int src_bg_width, unsigned int src_bg_height,
		   unsigned int dst_phys_addr, unsigned int dst_width, unsigned int dst_height,
		   unsigned int dst_bg_width, unsigned int dst_bg_height);

/* jobs */
int em_putjob(struct video_entity_job_t *job);
int em_stopjob(int fd);
int em_signal(int fd, int sig, void *param);
/*
 * Queues the job group starting at user_work; returns < 0 on error. Without
 * em_cb_func.callback_job em completes the job before returning.
 */
int em_user_putjob(struct video_user_work_t *user_work);
unsigned int em_get_entity_fail_count(int fd);
unsigned int em_query_buffer(unsigned int fd);

/* parameters and properties */
int em_set_param(int fd, int ver, void *param);
int em_destroy_param(int fd, int ver);
int em_set_property(int fd, int ver, void *properties);
int em_destroy_property(int fd, int ver);
unsigned int em_query_propertyid(int type, void *property_str);
int em_query_propertystr(int type, int id, void *property_str);
unsigned int em_get_property_value(struct video_properties_t *prop, int id, int pch);
void em_print_properties(struct video_properties_t *properties);
int em_get_bufinfo(int fd, int ver, struct video_bufinfo_t *in_info,
		   struct video_bufinfo_t *out_info);
int em_get_entity_buffer_info(struct video_entity_job_t *job, int dir, int fd, int ver,
			      struct entity_buffer_info_t *info);
int em_get_entity_spec(int entity_type, void *p_spec);
const void *em_get_align_level_table(int *p_type_count);

/* pre/postprocess hooks: one-shot, run for the fd's next job */
int em_check_preprocess(int fd);
int em_check_postprocess(int fd);
int em_queue_preprocess(int fd, int high_priority, em_process_fn func, void *priv_param);
int em_queue_postprocess(int fd, int high_priority, em_process_fn func, void *priv_param);
int em_dequeue_preprocess(int fd, em_process_fn func);
int em_dequeue_postprocess(int fd, em_process_fn func);
/* ours: fn on the newest job of fd at its entity (under a spinlock); -1 if none */
int em_peek_putjob(int fd, em_process_fn fn, void *priv_param);

/* registration by gs and vpd */
int em_register_buffer_ops(struct buffer_operations *ops);
int em_register_vpd_ops(struct vpd_operations *ops);
int em_register_clock(int fd, void *clk);
int em_sync_tuning_setup_latency_range(int from_fd, int to_fd);
int em_sync_tuning_target_register(int fd, int target_fd, int threshold);

int em_function_init(void);
void em_function_cleanup(void);
#endif /* __KERNEL__ */


/*
 * ==== Additions for the per-type entity handling (appended; the layouts
 * above are unchanged) ====
 */
#include "h26x_param.h"

/* more well-known property ids (names: em_query_propertystr()) */
#define ID_SRC_XY2		0x005
#define ID_SRC_DIM2		0x006
#define ID_DST_XY2		0x104
#define ID_DST_DIM2		0x105
#define ID_VPE_FEATURE		0x300
#define ID_HOLE_XY		0x301
#define ID_HOLE_DIM		0x302
#define ID_CAS_SCL_RATIO	0x304
#define ID_CAS_SCL_OFFSET	0x305
#define ID_SUB_RATIO_THLD	0x306	/* numerator << 16 | denominator */
#define ID_VPE_SLICE		0x30e	/* AArch64: 0x80000000 | slice, or none */
#define ID_TIMESTAMP_H		0x409
#define ID_TIMESTAMP_L		0x40a
#define ID_FLOW_CONTROL		0x40b
#define ID_TS_USER_FLAG		0x40c
#define ID_SUB_YUV		0x500
#define ID_YUV_WIDTH_THRESHOLD	0x501
#define ID_POC_INFO		0x510
#define ID_MAX_REF_NUM		0x511
#define ID_SUB_BG_DIM		0x513
#define ID_SIDE_INFO_OFFSET	0x514
#define ID_SIDE_INFO_SIZE	0x515
#define ID_DEC_OUT_MODE		0x516
#define ID_SUB_YUV_FRAC		0x517
#define ID_DISP1_XY		0x600
#define ID_DISP1_DIM		0x601
#define ID_DISP_FEATURE		0x602
#define ID_BITSTREAM_SIZE	0x700
#define ID_BITSTREAM_OFFSET	0x701
#define ID_DIDN_MODE		0x703
#define ID_IDENTIFIER		0x705
#define ID_ENC_FEATURE		0x800
#define ID_RESTART_INTERVAL	0x801
#define ID_IMAGE_QUALITY	0x802
#define ID_IDR_INTERVAL		0x803
#define ID_SRC_OUT_BUF_PA	0x804	/* h26x preprocess: SIG_SOURCE_OUT value */
#define ID_VUI_FORMAT_PARAM	0x806
#define ID_VUI_SAR_PARAM	0x807
#define ID_SLICE_TYPE		0x809
#define ID_PROFILE		0x80a
#define ID_CHECKSUM		0x80b
#define ID_FORCE_INTRA		0x80c	/* h26x preprocess: SIG_FORCE_KEYFRAME pending */
#define ID_H26X_PARAM_ADDR2	0x811
#define ID_QP_VALUE		0x853
#define ID_RC_MODE		0x900
#define ID_I_QP_VALUE		0x901
#define ID_P_QP_VALUE		0x902
#define ID_RC_FEATURE		0x903
#define ID_QP_OFFSET		0x904
#define ID_AQ			0x905
#define ID_EVBR_QP		0x906
#define ID_BITRATE		0x907
#define ID_JPEG_VBR_MODE	0x908
#define ID_MIN_QP_VALUE		0x909
#define ID_MAX_QP_VALUE		0x90a
#define ID_FRAME_RATE_BASE	0x90b
#define ID_FRAME_RATE_INCR	0x90c
#define ID_AU_BLOCK_SIZE	0xc01
#define ID_AU_FRAME_SAMPLES	0xc02
#define ID_AU_CHANNEL_BMP	0xc03
#define ID_AU_CHANNEL_BMP2	0xc04
#define ID_AU_BUF_OFFSET	0xc05
#define ID_AU_BUF_LENGTH	0xc06
#define ID_AU_BS_OFFSET		0xc07
#define ID_AU_BS_LENGTH		0xc08
#define ID_AU_SAMPLE_RATE	0xc09
#define ID_AU_SAMPLE_BITS	0xc0a
#define ID_AU_TRACKS		0xc0b
#define ID_AU_RESAMPLE_RATIO	0xc0c
#define ID_AU_VIDEO_LATENCY	0xc0d	/* audio render preprocess */
#define ID_AU_TYPE_BUFLEN	0xc0e
#define ID_AU_DEC_TYPE		0xc0f
#define ID_OSG_PARAM_1		0xd00
#define ID_IVS_TYPE		0xe01	/* no name in the vendor table */

/* buf.mtype: buffers gs reallocates (pre) and completes (post) for the encoders */
#define TYPE_VARI_MEM		0x2001

/* slice_type values em itself writes */
#define EM_SLICE_TYPE_AUDIO_BS	5
#define EM_SLICE_TYPE_RAW	6

/*
 * em_set_param(fd, ver, data): the data of each entity type, as vpd fills
 * them. Every field holds EM_PROPERTY_NULL_VALUE when "not set" (the
 * corresponding property is then left out). Sizes are those of this build
 * (the type table's data sizes); where they differ from the NA51068 SDK the
 * differences are noted.
 */
struct video_data_cap_t {		/* TYPE_CAPTURE, 0x4c bytes */
	unsigned int pool_dim;
	unsigned int pch;
	unsigned int dst_fmt;
	unsigned int dst_bg_dim;
	unsigned int dst_xy;
	unsigned int dst_dim;
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int src_xy;
	unsigned int src_dim;
	unsigned int src_bg_dim;
	unsigned int target_frame_rate;
	unsigned int fps_ratio;
	unsigned int cap_feature;
	unsigned int ext_manual_h;
	unsigned int ext_manual_v;
	unsigned int flip_rotate;
	unsigned int dummy_skip;	/* not a property */
	unsigned int md_offset;
};

struct video_data_decode_t {		/* TYPE_DECODER, 0x30 bytes (SDK 0x28) */
	unsigned int pch;		/* channel of all its properties */
	unsigned int dst_xy;
	unsigned int dst_bg_dim;
	unsigned int sub_bg_dim;
	unsigned int bitstream_size;
	unsigned int dst_fmt;
	unsigned int yuv_width_threshold;
	unsigned int sub_yuv_ratio;	/* property sub_yuv (0x500) */
	unsigned int max_ref_num;
	unsigned int src_fmt;
	unsigned int dec_out_mode;	/* XM */
	unsigned int sub_yuv_frac;	/* XM */
};

#define EM_MAX_ROI_QP_NUMBER	8
struct video_data_h26x_enc_t {		/* TYPE_H26X_ENC, 0x234 bytes */
	unsigned int pch;		/* channel of all its properties */
	unsigned int src_fmt;
	unsigned int src_bg_dim;
	unsigned int src_xy;
	unsigned int src_dim;
	unsigned int enc_feature;
	unsigned int idr_interval;
	unsigned int src_frame_rate;
	unsigned int fps_ratio;
	unsigned int rc_mode;
	unsigned int rc_feature;
	unsigned int i_qp_value;
	unsigned int p_qp_value;
	unsigned int bitrate;
	unsigned int vui_format_param;
	unsigned int vui_sar_param;
	unsigned int didn_mode;
	unsigned int slice_type;
	unsigned int profile;
	unsigned int checksum;		/* not a property */
	unsigned int flip_rotate;
	unsigned int qp_offset;
	unsigned int aq_value;
	unsigned int evbr_qp;
	/*
	 * hdal_params.ver != 0: em passes only src_fmt/src_bg_dim/src_xy/src_dim
	 * and h26x_param_addr (the kernel address of hdal_params, whose
	 * param_ver em sets to the em_set_param() version); the other fields
	 * above are then ignored.
	 */
	h26x_param_set hdal_params;	/* 0x60, 468 bytes */
};

struct video_data_jpeg_e_t {		/* TYPE_JPEG_ENC, 0x3c bytes (SDK 0x38, other order) */
	unsigned int pch;		/* channel of all its properties */
	unsigned int src_fmt;
	unsigned int src_bg_dim;
	unsigned int src_xy;
	unsigned int src_dim;
	unsigned int enc_feature;	/* not a property */
	unsigned int restart_interval;
	unsigned int flip_rotate;
	unsigned int vbr_mode;		/* jpeg_vbr_mode */
	unsigned int bitrate;
	unsigned int qp_value;		/* image quality, as property qp_value (0x853) */
	unsigned int min_qp_value;
	unsigned int max_qp_value;
	unsigned int frame_rate_base;
	unsigned int frame_rate_incr;
};

#define EM_SMALL_PCH_COUNT	(1 + 1)
#define EM_LARGE_PCH_COUNT	(32 + 1)

struct vpe_pch_param {			/* 140 bytes */
	unsigned int pch;		/* em's job uses the entry with pch 0 */
	unsigned int src_fmt;
	unsigned int src_xy;
	unsigned int src_dim;
	unsigned int src_bg_dim;
	unsigned int src_x_offset;	/* not used by em */
	unsigned int dst_fmt;
	unsigned int dst_xy;
	unsigned int dst_dim;
	unsigned int dst_bg_dim;
	unsigned int dup_dst_bg_dim;
	unsigned int vpe_feature;
	unsigned int didn_mode;		/* not used by em */
	unsigned int image_quality;
	unsigned int false_color;	/* not used by em */
	unsigned int flip_rotate;	/* [3:0] 1/2 (rotate): rotated alignment table */
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int auto_aspect_ratio;	/* not used by em */
	unsigned int sub_ratio_thld;
	unsigned int src_xy2;		/* not used by em */
	unsigned int src_dim2;		/* not used by em */
	unsigned int dst_xy2;
	unsigned int dst_dim2;
	unsigned int hole_xy;
	unsigned int hole_dim;
	unsigned int cas_scl_ratio;
	unsigned int cas_scl_offset;
	/* not properties: the source window in decoder (crop) coordinates */
	unsigned int crop_xy;
	unsigned int crop_dim;
	unsigned int crop_bg_dim;
	unsigned int crop_xy2;
	unsigned int crop_dim2;
	unsigned int crop_bg_dim2;
	unsigned int copy_raw_enable;	/* not used by em */
};

struct video_data_vpe_t {		/* TYPE_VPE, 0x124 bytes */
	unsigned int pool_dim;
	unsigned int pch;
	unsigned int max_pch_index;
	struct vpe_pch_param pch_param[EM_SMALL_PCH_COUNT];
};

struct di_pch_param {			/* 32 bytes */
	unsigned int pch;
	unsigned int src_fmt;
	unsigned int src_dim;
	unsigned int src_bg_dim;
	unsigned int dst_fmt;
	unsigned int dst_dim;
	unsigned int dst_bg_dim;
	unsigned int didn_mode;
};

struct video_data_di_t {		/* TYPE_DI, 0x2c bytes */
	unsigned int pool_dim;
	unsigned int pch;
	unsigned int max_pch_index;	/* NULL value: no properties */
	struct di_pch_param pch_param;
};

struct video_data_osg_t {		/* TYPE_OSG, 0xc bytes */
	unsigned int src_bg_dim;
	unsigned int src_fmt;
	unsigned int osg_param_1;
};

struct video_data_display0_t {		/* TYPE_DISPLAY0..3, 0x20 bytes */
	unsigned int src_bg_dim;
	unsigned int src_dim;
	unsigned int src_xy;
	unsigned int disp1_dim;
	unsigned int disp1_xy;
	unsigned int src_fmt;
	unsigned int src_frame_rate;
	unsigned int feature;		/* [4:0] latency drop */
};

struct video_data_adec_t {		/* TYPE_AU_RENDER, 0x24 bytes */
	unsigned int sample_rate;
	unsigned int sample_bits;
	unsigned int tracks;
	unsigned int encode_type;	/* au_dec_type */
	unsigned int ch_bmp;
	unsigned int ch_bmp2;
	unsigned int bitstream_size;
	unsigned int block_size;
	unsigned int resample_ratio;
};

struct aenc_pch_param {			/* 24 bytes */
	unsigned int pch;		/* NULL value ends the list */
	unsigned int encode_type;
	unsigned int bitrate;
	unsigned int buf_offset;
	unsigned int buf_length;	/* must be the same for every channel */
	unsigned int enctype_buflen;	/* property au_type_len of the channel */
};

struct video_data_aenc_t {		/* TYPE_AU_GRAB, 0x338 bytes */
	unsigned int pch;
	unsigned int sample_rate;
	unsigned int sample_bits;
	unsigned int tracks;
	unsigned int ch_bmp;
	unsigned int ch_bmp2;
	unsigned int max_pch_index;	/* last pch_param[] index; NULL value: none */
	unsigned int frame_samples;
	struct aenc_pch_param pch_param[EM_LARGE_PCH_COUNT];
};

struct video_data_datain_t {		/* TYPE_DATAIN, 0x1c bytes (SDK 0x10) */
	unsigned int pch;		/* channel of all its properties */
	unsigned int slice_type;
	unsigned int dim;		/* src_dim */
	unsigned int bg_dim;		/* src_bg_dim (XM) */
	unsigned int fmt;		/* not used by em */
	unsigned int side_info_offset;	/* XM; both only when side_info_size != 0 */
	unsigned int side_info_size;	/* XM */
};

struct video_data_dataout_t {		/* TYPE_DATAOUT, 0x14 bytes */
	unsigned int identifier;
	unsigned int slice_type;
	unsigned int bs_size;
	unsigned int frame_rate;
	unsigned int md_offset;
};

struct video_data_ivs_t {		/* TYPE_IVS, 0x24 bytes */
	unsigned int ivs_type;
	unsigned int src_fmt;
	unsigned int src_bg_dim;
	unsigned int user_param[6];	/* not properties */
};

struct video_data_dnr_t {		/* TYPE_3DNR, 8 bytes; em makes no properties */
	unsigned int src_bg_dim;
	unsigned int src_fmt;
};

/* ---- entity spec and alignment tables (em_get_entity_spec, em_get_align_level_table) ---- */

#define EM_MAX_BUFTYPE_COUNT	0x99	/* buffer types (vpd_buf_type_t) 0..0x98 */
#define EM_BUFTYPE_WORDS	((EM_MAX_BUFTYPE_COUNT + 31) / 32)
#define EM_AUDIO_TYPE_WORDS	1

/* bit arrays of buffer (or audio codec) types */
#define EM_SPEC_IS_TYPE_SUPPORT(array, t) \
	((unsigned int)(t) < EM_MAX_BUFTYPE_COUNT && ((array)[(t) / 32] & (1u << ((t) % 32))))

struct em_dim {
	unsigned int w, h;
};

struct em_rect {
	unsigned int x, y, w, h;
};

enum em_spec_support {
	EM_SPEC_NOT_SUPPORT = 0,
	EM_SPEC_SUPPORT = 1,
	EM_SPEC_CAN_SUPPORT_BUT_NOT_IMPLEMENT = 2,
};

/* one entry of em_get_align_level_table(), 60 bytes */
struct em_spec_buf_align_level {
	int type;			/* buffer type */
	struct em_dim src_bg_level;
	struct em_rect src_level;
	struct em_dim dst_bg_level;
	struct em_rect dst_level;
	struct em_dim rt_src_bg_level;	/* rotated buffers */
};

struct em_spec_info_codec {		/* TYPE_H26X_ENC, TYPE_JPEG_ENC: 0x30 bytes */
	int is_support;			/* enum em_spec_support */
	struct em_dim min_dim;
	struct em_dim max_dim;
	struct em_dim align_level;
	unsigned int type_support[EM_BUFTYPE_WORDS];
};

struct em_spec_info_decode {		/* TYPE_DECODER: 0x90 bytes */
	struct em_spec_info_codec h264d;
	struct em_spec_info_codec h265d;
	struct em_spec_info_codec jpegd;
};

struct em_spec_info_cap {		/* TYPE_CAPTURE: 0x34 bytes */
	unsigned int out_type_support[EM_BUFTYPE_WORDS];
	struct em_dim max_scale_down_ratio;
	struct em_dim max_quality_scale_down_ratio;
	struct em_rect src_crop_level;
};

struct em_spec_info_vpe {		/* TYPE_VPE: 0x4c bytes */
	struct em_dim min_dim;
	struct em_dim max_dim;
	unsigned int in_type_support[EM_BUFTYPE_WORDS];
	unsigned int out_type_support[EM_BUFTYPE_WORDS];
	unsigned int pattern_in_type_support[EM_BUFTYPE_WORDS];
};

struct em_spec_info_lcd {		/* TYPE_DISPLAY0..3: 0x14 bytes */
	unsigned int in_type_support[EM_BUFTYPE_WORDS];
};

struct em_spec_info_osg {		/* TYPE_OSG: 0x28 bytes */
	unsigned int type_support[EM_BUFTYPE_WORDS];
	unsigned int img_type_support[EM_BUFTYPE_WORDS];
};

struct em_spec_info_di {		/* TYPE_DI: 0x28 bytes */
	unsigned int in_type_support[EM_BUFTYPE_WORDS];
	unsigned int out_type_support[EM_BUFTYPE_WORDS];
};

#define EM_SPEC_MAX_AU_DESCRIPT_LENGTH	23
#define EM_SPEC_MAX_AU_SSP_COUNT	10
struct em_spec_info_au {		/* TYPE_AU_GRAB: 0x144 bytes */
	unsigned int codec_type_support[EM_AUDIO_TYPE_WORDS];
	struct {
		int in_enable;
		int out_enable;
		char dev_description[EM_SPEC_MAX_AU_DESCRIPT_LENGTH + 1];
	} ssp_info[EM_SPEC_MAX_AU_SSP_COUNT];
};

#endif /* _KFLOW_COMMON_EM_H_ */
