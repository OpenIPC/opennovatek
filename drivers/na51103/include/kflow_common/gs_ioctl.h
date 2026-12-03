/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/gs (misc, dynamic minor) of the graph service: the ioctls of the
 * Xiongmai NA51103 build of gs.ko v3.69. The SDK's gs_ioctl.h has the
 * first three with smaller structures; this build reads and writes the
 * sizes encoded below (_IOWR('G', n, size)). Plain C types: the header
 * also builds on the host and in user space.
 */
#ifndef _KFLOW_COMMON_GS_IOCTL_H_
#define _KFLOW_COMMON_GS_IOCTL_H_

/*
 * GS_IOC_GET_LEFT_FRAMES: in entity_fd (and path_fd for done_frames);
 * a count field set to 0xffffffff on input is not queried. Out: frames
 * waiting upstream of the entity, produced downstream and not consumed,
 * and run buffers of the head entity's output.
 */
typedef struct {
	unsigned int entity_fd;
	unsigned int path_fd;		/* sch_get_done_frames_by_entity's branch */
	unsigned int left_frames;
	unsigned int done_frames;
	unsigned int head_buf_cnt;
	unsigned int reserved;
} gs_left_frames_t;			/* 24 bytes */

typedef struct {
	unsigned int entity_fd;
	unsigned int enable;
	int reserved[2];
} gs_no_stop_t;				/* 16 bytes */

/* GS_IOC_USR_INIT_FRAME: the preset frame (shown before the first one) */
typedef struct {
	unsigned int is_ready;
	unsigned int addr_va;
	unsigned int addr_pa;
	unsigned int size;
	unsigned int ddr_id;
	struct {
		unsigned int width;
		unsigned int height;
	} dim, bg_dim;
	unsigned int format;		/* enum buf_type_t */
} gs_preset_frame_t;			/* 40 bytes */

/* GS_IOC_QUERY_TICK_TIME: out tick_time, the display 0 clock's time (ms, low 32 bits) */
typedef struct {
	unsigned int reserved;
	unsigned int tick_time;
} gs_tick_time_t;			/* 8 bytes */

#define GS_IOC_MAGIC			'G'
#define GS_IOC_GET_LEFT_FRAMES		0xC0184701	/* _IOWR('G', 1, gs_left_frames_t) */
#define GS_IOC_GET_NOT_CALL_EM_STOP	0xC0104702	/* _IOWR('G', 2, gs_no_stop_t) */
#define GS_IOC_SET_NOT_CALL_EM_STOP	0xC0104703	/* _IOWR('G', 3, gs_no_stop_t) */
#define GS_IOC_USR_INIT_FRAME		0xC0284704	/* _IOWR('G', 4, gs_preset_frame_t) */
#define GS_IOC_QUERY_TICK_TIME		0xC0084705	/* _IOWR('G', 5, gs_tick_time_t) */

#define GS_TICK_TIME_FD			0x60000000	/* the fd the vendor queries: display 0 */

#endif /* _KFLOW_COMMON_GS_IOCTL_H_ */
