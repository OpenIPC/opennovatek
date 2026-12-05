/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: what the library's parts share. The chip layer (src/<chiparch>,
 * the kernel interface) is behind the hd_chip_* functions declared here, so
 * another chip (NA51068) can come in as another directory.
 */
#ifndef HDAL_INT_H
#define HDAL_INT_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "hdal.h"

#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))
#define HD_ALIGN_UP(x, a)	(((x) + (a) - 1) / (a) * (a))
#define HD_ALIGN_DOWN(x, a)	((x) / (a) * (a))

#define HDAL_LOG(fmt, ...)	hd_printf("libhdal: " fmt "\n", ##__VA_ARGS__)
#define HDAL_ERR(fmt, ...) \
	do { if (g_hd_mask_err & HD_LOG_MASK_COMMON) hd_printf("libhdal: %s: " fmt "\n", __func__, ##__VA_ARGS__); } while (0)

/* ---- system calls (hd_sys.c; tests/fake_sys.c on the host) ---- */
int hd_sys_open(const char *path, int flags);
int hd_sys_close(int fd);
/* dump_len: bytes of arg to trace when the command's size field is smaller */
int hd_sys_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len);
void *hd_sys_mmap(size_t len, int fd, uint64_t off);
int hd_sys_munmap(void *p, size_t len);
ssize_t hd_sys_read(int fd, void *buf, size_t len);
int hd_sys_poll_in(int fd, int timeout_ms);
int hd_sys_access(const char *path);

/* ---- units, ports, bindings (bind.c) ---- */

enum hd_unit {
	HD_UNIT_VIDEODEC,
	HD_UNIT_VIDEOPROC,
	HD_UNIT_VIDEOOUT,
	HD_UNIT_COUNT,
};

/* a port of a unit device */
struct hd_port {
	unsigned char opened;
	unsigned char started;
	/* output ports: the input this one is bound to (one destination) */
	HD_IN_ID bound_to;
	/* input ports: the output bound to it */
	HD_OUT_ID bound_from;
};

/* One bound chain, start (videodec) to end (videoout input). */
#define HD_LINE_MAX_MEMBERS	4
struct hd_line_member {
	enum hd_unit unit;
	unsigned int dev;	/* device index in its unit */
	unsigned int in;	/* 0-based ports */
	unsigned int out;
};

struct hd_line {
	int nr;
	struct hd_line_member m[HD_LINE_MAX_MEMBERS];
	int idx;		/* line index in its group (the vpd line_idx) */
};

int hd_unit_dev(enum hd_unit u, HD_DAL dal, unsigned int *dev);
int hd_path_split(HD_PATH_ID path, enum hd_unit *u, unsigned int *dev, unsigned int *in, unsigned int *out);
struct hd_port *hd_port_in(enum hd_unit u, unsigned int dev, unsigned int in);
struct hd_port *hd_port_out(enum hd_unit u, unsigned int dev, unsigned int out);
HD_RESULT hd_bind_init(enum hd_unit u);
HD_RESULT hd_bind_uninit(enum hd_unit u);
HD_RESULT hd_bind_open(enum hd_unit u, HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *path);
HD_RESULT hd_bind_close(HD_PATH_ID path);
HD_RESULT hd_bind_bind(enum hd_unit u, HD_OUT_ID out_id, HD_IN_ID dest);
HD_RESULT hd_bind_unbind(enum hd_unit u, HD_OUT_ID out_id);
HD_RESULT hd_bind_start(enum hd_unit u, HD_PATH_ID *paths, unsigned int n);
HD_RESULT hd_bind_stop(enum hd_unit u, HD_PATH_ID *paths, unsigned int n);
/* the started line a videodec output belongs to, and its group's graph id */
int hd_bind_dec_line(unsigned int dev, unsigned int out, int *line_idx, int *graph_id);
int hd_bind_is_running(enum hd_unit u, unsigned int dev, unsigned int port_out);
void hd_bind_lock(void);
void hd_bind_unlock(void);

/* ---- per-unit configuration the graph builder reads ---- */

struct hd_dec_cfg {
	int set;			/* PATH_CONFIG given */
	HD_VIDEODEC_PATH_CONFIG path;
	HD_VIDEO_CODEC codec;		/* HD_VIDEODEC_PARAM_IN */
	int codec_set;
	unsigned int sub_ratio;		/* sub-yuv ratio, default 2 */
	/* user trigger */
	int usr_fd;
	unsigned long usr_queue;
};

struct hd_proc_cfg {
	HD_VIDEOPROC_DEV_CONFIG dev;
	int dev_set;
	HD_VIDEOPROC_IN in;
	int in_set;
	HD_VIDEOPROC_OUT out[HD_VP_MAX_OUT];
	int out_set[HD_VP_MAX_OUT];
	HD_VIDEOPROC_CROP in_crop, in_crop_psr;
	int usr_fd;
	unsigned long usr_queue;
};

struct hd_out_win {
	HD_VIDEOOUT_WIN_ATTR win;
	int win_set;
	HD_VIDEOOUT_WIN_PSR_ATTR psr;
	int psr_set;
	int usr_fd;
};

#define HD_VIDEODEC_PORTS	64
#define HD_VIDEOPROC_DEVS	512
#define HD_VIDEOOUT_DEVS	3
#define HD_VIDEOOUT_PORTS	64

struct hd_dec_cfg *hd_dec_cfg(unsigned int out);
struct hd_proc_cfg *hd_proc_cfg(unsigned int dev);
struct hd_out_win *hd_out_win(unsigned int dev, unsigned int in);

/* ---- common (hd_common.c) ---- */
int hd_common_ready(void);
int hd_mem_alloc_blk(const char *pool_name, UINT32 size, unsigned int ddr, UINTPTR *pa);
int hd_mem_free_blk(UINTPTR pa, unsigned int ddr);
void *hd_mem_map(int cached, UINTPTR pa, UINT32 size);
int hd_mem_unmap(void *va);
UINT32 hd_frame_size(UINT32 w, UINT32 h, HD_VIDEO_PXLFMT fmt);

/* ---- the chip layer (src/<chiparch>) ---- */

/* start-up: devices, version check, platform information */
HD_RESULT hd_chip_init(void);
void hd_chip_uninit(void);
int hd_chip_vpd_fd(void);
int hd_chip_ms_fd(void);
HD_RESULT hd_chip_mem_init(const HD_COMMON_MEM_INIT_CONFIG *cfg);
HD_RESULT hd_chip_pool_info(HD_COMMON_MEM_POOL_INFO *info);
int hd_chip_pool_name(HD_COMMON_MEM_POOL_TYPE type, unsigned int ddr, char *buf, size_t len);
int hd_chip_ddr_of_pa(UINTPTR pa, unsigned int *ddr);
UINT64 hd_chip_time_us(void);

/* the display (videoout device control) */
HD_RESULT hd_chip_vout_init(void);
HD_RESULT hd_chip_vout_syscaps(unsigned int dev, HD_VIDEOOUT_SYSCAPS *caps);
HD_RESULT hd_chip_vout_set_dev_config(unsigned int dev, HD_VIDEOOUT_DEV_CONFIG *cfg);
HD_RESULT hd_chip_vout_get_mode(unsigned int dev, HD_VIDEOOUT_MODE *mode);
HD_RESULT hd_chip_vout_set_mode(unsigned int dev, const HD_VIDEOOUT_MODE *mode);
HD_RESULT hd_chip_vout_fb_fmt(unsigned int dev, HD_FB_FMT *fmt, int set);
HD_RESULT hd_chip_vout_fb_enable(unsigned int dev, HD_FB_ENABLE *en, int set);
HD_RESULT hd_chip_vout_fb_attr(unsigned int dev, HD_FB_ATTR *attr, int set);
HD_RESULT hd_chip_vout_fb_dim(unsigned int dev, HD_FB_DIM *dim, int set);
HD_RESULT hd_chip_vout_clear_win(unsigned int dev, const HD_VIDEOOUT_CLEAR_WIN *cw);
void hd_chip_vout_plane_dim(unsigned int dev, UINT32 *w, UINT32 *h);

/* graphs: build and apply the description of one group (an end device) */
struct hd_group_desc {
	unsigned int end_dev;		/* videoout device */
	int graph_id;			/* 0: none yet */
	const struct hd_line *lines;
	int nr_lines;
};
HD_RESULT hd_chip_graph_apply(struct hd_group_desc *g);
HD_RESULT hd_chip_graph_release(struct hd_group_desc *g);
void hd_chip_graph_forget_dev(enum hd_unit u, unsigned int dev, unsigned int out);

/* bitstreams into bound decoders */
struct hd_chip_bs {
	int line_idx, graph_id;
	const void *buf;
	UINT32 len;
	UINT32 time_align, time_diff;
	UINT64 timestamp;
	UINT32 user_flag, user_reserved;
	INT32 fail_jobs, time_ofs;	/* out */
};
HD_RESULT hd_chip_send_bs(struct hd_chip_bs *bs, unsigned int n, INT32 wait_ms);

/* user triggers */
int hd_chip_usr_fd(unsigned int em_type, unsigned int chip, unsigned int engine, unsigned int minor);
int hd_chip_usr_queue(unsigned long *handle);
void hd_chip_usr_close(int fd, unsigned long queue);
HD_RESULT hd_chip_trigger_decode(unsigned int out, const HD_VIDEODEC_BS *bs, HD_VIDEO_FRAME *frame, INT32 wait_ms);
HD_RESULT hd_chip_trigger_vpe(unsigned int dev, unsigned int out, const HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *outf, INT32 wait_ms);
HD_RESULT hd_chip_trigger_lcd(unsigned int dev, unsigned int in, const HD_VIDEO_FRAME *frame, INT32 wait_ms);

#endif
