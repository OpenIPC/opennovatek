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
int hd_sys_ioctl_val(int fd, unsigned long cmd, unsigned long val);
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
	HD_UNIT_VIDEOENC,
	HD_UNIT_VIDEOCAP,
	HD_UNIT_AUDIOCAP,
	HD_UNIT_AUDIOOUT,
	HD_UNIT_AUDIOENC,
	HD_UNIT_AUDIODEC,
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

/*
 * One bound chain, from its start (a videodec or videocap output) to its
 * end (a videoout or videoenc input): [start, videoproc, end], or
 * [videocap, videoenc] with nothing between.
 */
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
	unsigned int groupfd;	/* the group's vpd group number (running lines) */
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
int hd_bind_proc_line(unsigned int dev, unsigned int out, int *line_idx, int *graph_id);
int hd_bind_is_running(enum hd_unit u, unsigned int dev, unsigned int port_out);
int hd_bind_running_line(enum hd_unit u, unsigned int dev, unsigned int port, struct hd_line *l, int *graph_id);
HD_RESULT hd_bind_update_crop(unsigned int dev);
HD_RESULT hd_bind_collect_set(UINT32 nu, UINT32 wait_ms);
void hd_bind_collect_get(UINT32 *nu, UINT32 *wait_ms);
void hd_bind_collect_list(UINT32 *nu, UINT32 *list);
void hd_bind_collect_stop(void);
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
	unsigned char push_busy, pull_busy;
	UINT32 reserved_ref;		/* HD_VIDEODEC_STATUS.reserved_ref_frame */
};

struct hd_proc_cfg {
	HD_VIDEOPROC_DEV_CONFIG dev;
	int dev_set;
	HD_VIDEOPROC_IN in;
	int in_set;
	HD_VIDEOPROC_OUT out[HD_VP_MAX_OUT];
	int out_set[HD_VP_MAX_OUT];
	HD_VIDEOPROC_CROP in_crop, in_crop_psr;
	/* user trigger, per output: vpe and di em fds, result queue */
	int usr_fd[HD_VP_MAX_OUT], di_fd[HD_VP_MAX_OUT];
	unsigned long usr_queue[HD_VP_MAX_OUT];
	unsigned char push_busy[HD_VP_MAX_OUT], pull_busy[HD_VP_MAX_OUT];
	HD_VIDEOPROC_VPEMASK_ONEINFO vpemask[HD_VP_MAX_OUT];	/* HD_VIDEOPROC_PARAM_VPEMASK_ATTR */
	/* HD_VIDEOPROC_PARAM_CTRL (DI, 3DNR, SHARP bits) per output, the ctrl path's for the others */
	UINT32 ctrl[HD_VP_MAX_OUT], dev_ctrl;
	HD_VIDEOPROC_PATTERN_SELECT pat_sel[HD_VP_MAX_OUT];	/* the last selection */
	/* a picture hd_videoproc_poll_list() took, for the output's next pull_out_buf */
	HD_VIDEO_FRAME polled[HD_VP_MAX_OUT];
	unsigned char polled_held[HD_VP_MAX_OUT];
};
/* an output's CTRL bits */
UINT32 hd_proc_ctrl(const struct hd_proc_cfg *c, unsigned int out);

struct hd_out_win {
	HD_VIDEOOUT_WIN_ATTR win;
	int win_set;
	HD_VIDEOOUT_WIN_PSR_ATTR psr;
	int psr_set;
	/* user trigger: the display's em fd and a result queue */
	int usr_fd;
	unsigned long usr_queue;
	unsigned char push_busy;
};

/* the parameters of a videoenc path (hd_videoenc_set), what the kernel needs of them */
#define HD_ENC_SET_IN		(1u << 0)
#define HD_ENC_SET_OUT		(1u << 1)
#define HD_ENC_SET_VUI		(1u << 2)
#define HD_ENC_SET_DEBLOCK	(1u << 3)
#define HD_ENC_SET_RC		(1u << 4)
#define HD_ENC_SET_USR_QP	(1u << 5)
#define HD_ENC_SET_SLICE	(1u << 6)
#define HD_ENC_SET_GDR		(1u << 7)
#define HD_ENC_SET_ROI		(1u << 8)
#define HD_ENC_SET_ROW_RC	(1u << 9)
#define HD_ENC_SET_AQ		(1u << 10)

/* JPEG rate control (the vendor's libvendor_media block; defaults only here) */
struct hd_jpeg_rc {
	UINT32 vbr_mode, quality, min_quality, max_quality, bitrate, frame_rate_base, frame_rate_incr;
};

/*
 * HD_VIDEOENC_PARAM_OUT_ENC_PARAM as the library keeps it: the H.26x and the
 * JPEG settings apart (NA51103's HD_VIDEOENC_OUT; NA51068's has a union)
 */
struct hd_enc_out {
	HD_VIDEO_CODEC codec_type;
	HD_H26X_CONFIG h26x;
	HD_JPEG_CONFIG jpeg;
};

struct hd_enc_cfg {
	int opened;
	HD_VIDEOENC_PATH_CONFIG path;
	HD_VIDEOENC_IN in;
	struct hd_enc_out out;
	HD_H26XENC_VUI vui;
	HD_H26XENC_DEBLOCK deblock;
	HD_H26XENC_RATE_CONTROL2 rc;
	HD_H26XENC_USR_QP usr_qp;
	HD_H26XENC_SLICE_SPLIT slice;
	HD_H26XENC_GDR gdr;
	HD_H26XENC_ROI roi;
	HD_H26XENC_ROW_RC row_rc;
	HD_H26XENC_AQ aq;
	HD_H26XENC_REQUEST_IFRAME req_iframe;
	struct hd_jpeg_rc jpeg_rc;
	unsigned int set;		/* HD_ENC_SET_*: what the application set */
	unsigned int changes;		/* sets that changed something */
	unsigned int param_ver, seen_changes;
	/* user trigger: em fds (H.26x, JPEG), result and OSG queues */
	int h26x_fd, jpeg_fd;
	unsigned long queue, osg_queue;
	unsigned char push_busy, pull_busy;
	int out_mode;			/* bound: 0 none yet, 1 recv_list, 2 pull_out_buf */
};

#define HD_VIDEODEC_PORTS	64
#define HD_VIDEOPROC_DEVS	512
#define HD_VIDEOOUT_DEVS	6	/* LCD310, LCD210, virtual displays 2..5 (as the vendor) */
#define HD_VIDEOOUT_PORTS	64
#define HD_VIDEOENC_DEVS	4
#define HD_VIDEOENC_PORTS	128
#define HD_VIDEOCAP_DEVS	64
#define HD_VIDEOCAP_PORTS	8
/*
 * groups (kernel graphs), as the vendor library's: every video end device
 * (videoout, videoenc) takes a slot of the first group in use that has one
 * free, from the moment its first line runs until its last stops; line
 * index = slot * 64 + the end device's input
 */
#define HD_GROUPS		16
#define HD_GROUP_SLOTS		6
#define HD_GROUP_LINES		416

/* audio units (as the vendor's: one audioenc and one audiodec device) */
#define HD_AUDIOCAP_DEVS	16
#define HD_AUDIOCAP_PORTS	16	/* HD_AUDIOCAP_MAX_OUT */
#define HD_AUDIOOUT_DEVS	16
#define HD_AUDIOOUT_PORTS	2	/* HD_AUDIOOUT_MAX_IN */
#define HD_AUDIOENC_DEVS	1
#define HD_AUDIOENC_PORTS	64
#define HD_AUDIODEC_DEVS	1
#define HD_AUDIODEC_PORTS	32

/* an audio device of the platform (its audio information entry n) */
struct hd_au_hw {
	unsigned int chip, dev;		/* the kflow_audioio device */
	unsigned int engine;
	unsigned int rate, bits, channels;	/* channels: 1 mono, 2 stereo */
	unsigned int chnum;		/* TDM channels (record) */
	int tdm;			/* a multi-channel record device */
	unsigned int base;		/* NA51068: the device's first record channel */
};

/* an audiocap device: its kernel device and settings */
struct hd_acap_cfg {
	int fd;				/* em fd (0x81), from the first open */
	unsigned long queue;
	int nopen;
	struct hd_au_hw hw;
	HD_AUDIOCAP_DEV_CONFIG dev;
	HD_AUDIOCAP_DRV_CONFIG drv;
	HD_AUDIOCAP_IN in;
	HD_AUDIOCAP_VOLUME volume;
	HD_AUDIOCAP_OUT out[HD_AUDIOCAP_PORTS];
	HD_AUDIOCAP_AEC aec[HD_AUDIOCAP_PORTS];
	HD_AUDIOCAP_ANR anr[HD_AUDIOCAP_PORTS];
	unsigned char pull_busy;
};

/* an audioout device */
struct hd_aout_cfg {
	int fd;				/* em fd (0x80) */
	unsigned long queue;
	int nopen;
	struct hd_au_hw hw;
	HD_AUDIOOUT_DEV_CONFIG dev;
	HD_AUDIOOUT_DRV_CONFIG drv;
	HD_AUDIOOUT_OUT out;
	HD_AUDIOOUT_IN in[HD_AUDIOOUT_PORTS];
	HD_AUDIOOUT_VOLUME volume;
	unsigned int inflight;		/* pushed frames not played yet */
};

/* an audioenc / audiodec path */
struct hd_aenc_cfg {
	HD_AUDIOENC_PATH_CONFIG path;
	HD_AUDIOENC_IN in;
	HD_AUDIOENC_OUT out;
	int out_mode;			/* bound: 0 none yet, 1 recv_list, 2 pull_out_buf */
};

struct hd_adec_cfg {
	HD_AUDIODEC_PATH_CONFIG path;
	HD_AUDIODEC_IN in;
};

struct hd_acap_cfg *hd_acap_cfg(unsigned int dev);
struct hd_aout_cfg *hd_aout_cfg(unsigned int dev);
struct hd_aenc_cfg *hd_aenc_cfg(unsigned int port);
struct hd_adec_cfg *hd_adec_cfg(unsigned int port);

/* a videocap output path's settings (hd_videocap_set) and user-trigger state */
struct hd_cap_path {
	HD_VIDEOCAP_POOL pool[HD_VIDEOCAP_MAX_DATA_TYPE];
	int pool_set;
	HD_VIDEOCAP_OUT out;
	int out_set;
	HD_VIDEOCAP_CROP crop;		/* HD_VIDEOCAP_PARAM_IN_CROP */
	int usr_fd;
	unsigned long usr_queue;
	unsigned char pull_busy;
	HD_DIM applied;			/* the output size the running graph has */
};

struct hd_cap_path *hd_cap_path(unsigned int dev, unsigned int out);
/* a live-view line (videocap -> videoproc -> videoout) whose capture output size changed since applied */
int hd_cap_lv_line(const struct hd_line *l);
int hd_cap_lv_changed(const struct hd_line *l);
void hd_cap_lv_applied(const struct hd_line *l);
struct hd_dec_cfg *hd_dec_cfg(unsigned int out);
struct hd_enc_cfg *hd_enc_cfg(unsigned int dev, unsigned int port);
struct hd_proc_cfg *hd_proc_cfg(unsigned int dev);
struct hd_out_win *hd_out_win(unsigned int dev, unsigned int in);

/* ---- common (hd_common.c) ---- */
int hd_common_ready(void);
/* the name of a libvendor_media extended pool type (common_set_extended_pool), or NULL */
const char *hd_common_ext_pool_name(unsigned int type);
int hd_mem_alloc_blk(const char *pool_name, UINT32 size, unsigned int ddr, UINTPTR *pa);
int hd_mem_free_blk(UINTPTR pa, unsigned int ddr);
void *hd_mem_map(int cached, UINTPTR pa, UINT32 size);
int hd_mem_unmap(void *va);
UINT32 hd_frame_size(UINT32 w, UINT32 h, HD_VIDEO_PXLFMT fmt);
UINT32 hd_dec_side_offset(UINT32 w, UINT32 h);
UINT32 hd_dec_side_size(UINT32 w, UINT32 h);
/* NA51103 formats the NA51068 header does not name */
#define HD_PXLFMT_NVX4		0x610c4420u	/* the decoder's compressed YUV420 */
#define HD_PXLFMT_MB3		0x510cd420u

/* ---- the chip layer (src/<chiparch>) ---- */

/* an ioctl of one of the chip's HDAL devices, in the ABI of the running kernel */
int hd_chip_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len);

/* start-up: devices, version check, platform information */
HD_RESULT hd_chip_init(int secondary);
void hd_chip_uninit(void);
int hd_chip_vpd_fd(void);
int hd_chip_ms_fd(void);
HD_RESULT hd_chip_mem_init(const HD_COMMON_MEM_INIT_CONFIG *cfg);
HD_RESULT hd_chip_mem_uninit(void);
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
HD_RESULT hd_chip_vout_get_dev_config(unsigned int dev, HD_VIDEOOUT_DEV_CONFIG *cfg);
HD_RESULT hd_chip_vout_edid(unsigned int dev, HD_VIDEOOUT_EDID_DATA *e);
int hd_chip_vout_exists(unsigned int dev);
HD_RESULT hd_chip_vout_writeback(unsigned int dev, HD_VIDEO_FRAME *f, INT32 wait_ms);

/* graphs: build and apply the description of one group (an end device) */
struct hd_group_desc {
	unsigned int groupfd;		/* vpd group number (1..) */
	int graph_id;			/* 0: none yet */
	const struct hd_line *lines;
	int nr_lines;
	const struct hd_line *prev;	/* the lines it was last applied with */
	int nr_prev;
};
/* the member of unit u of a line, or NULL */
const struct hd_line_member *hd_line_member(const struct hd_line *l, enum hd_unit u);
HD_RESULT hd_chip_graph_apply(struct hd_group_desc *g);
HD_RESULT hd_chip_graph_release(struct hd_group_desc *g);
void hd_chip_graph_forget_dev(enum hd_unit u, unsigned int dev, unsigned int out);

/* capture: the host (/dev/vcap0) and the platform's capture channels */
HD_RESULT hd_chip_cap_open(void);
void hd_chip_cap_close(void);
HD_RESULT hd_chip_cap_drv(HD_VIDEOCAP_DRV_PARAM_ID id, void *p, int set);

struct hd_cap_info {			/* videocap device n = the platform's capture channel n */
	unsigned int chip, paths, fps;	/* paths: output paths it has */
	unsigned int w, h;		/* its input */
	unsigned int fd;		/* the em fd of its path 0 */
	unsigned int engine, minor;	/* of that fd (the chip's encoding) */
	unsigned int max_w;		/* the scaler's largest output width */
};
/* 0 and *ci if device dev is a capture channel; refresh: read the platform information first */
int hd_chip_cap_info(unsigned int dev, struct hd_cap_info *ci, int refresh);
/* the highest capture channel index there is, 0 if none (refresh: as above) */
unsigned int hd_chip_cap_last(int refresh);

struct hd_cap_limits {
	unsigned int ratio_h, ratio_v;	/* down-scaling */
	unsigned int crop_wmin, crop_hmin, crop_wmax, crop_hmax;
	unsigned int fmt_ability;	/* VCAP_ABILITY_DMA_FMT bits */
};
void hd_chip_cap_limits(struct hd_cap_limits *l);
/* privacy masks: window win of channel dev set (and on), on / off; the mask palette */
HD_RESULT hd_chip_cap_mask_set(unsigned int dev, unsigned int win, const HD_OSG_MASK_ATTR *m);
HD_RESULT hd_chip_cap_mask_enable(unsigned int dev, unsigned int win, int en);
HD_RESULT hd_chip_cap_palette(unsigned int dev, HD_OSG_PALETTE_TBL *t, int set);
/* is a pixel format one the capture can write */
int hd_chip_cap_fmt_ok(HD_VIDEO_PXLFMT fmt);

/* one picture of a capture path into f's buffer (user trigger), and its result */
struct hd_trig_cap {
	int fd;
	unsigned long queue;
	unsigned int dev, out;
	const struct hd_cap_path *cfg;
	UINT32 path_id;
};
HD_RESULT hd_chip_cap_push(const struct hd_trig_cap *t, const HD_VIDEO_FRAME *f);
HD_RESULT hd_chip_cap_pull(const struct hd_trig_cap *t, HD_VIDEO_FRAME *f, INT32 wait_ms);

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

/* user triggers (unbound paths) */
int hd_chip_usr_fd(unsigned int em_type, unsigned int chip, unsigned int engine, unsigned int minor);
int hd_chip_usr_queue(unsigned long *handle);
void hd_chip_usr_stop(int fd, int clear);
void hd_chip_usr_queue_free(unsigned long queue);
HD_RESULT hd_chip_usr_status(int fd, unsigned long queue, UINT32 *left, UINT32 *done, UINT32 *dti);
HD_RESULT hd_chip_usr_free(UINTPTR pa, unsigned int ddr);
int hd_chip_vpe_minor(unsigned int dev, unsigned int out);

struct hd_trig_dec {
	int fd;
	unsigned long queue;
	HD_VIDEO_CODEC codec;
	UINT32 max_w, max_h;		/* HD_VIDEODEC_PATH_CONFIG */
	UINT32 sub_ratio, max_ref;
};
HD_RESULT hd_chip_dec_push(const struct hd_trig_dec *t, const HD_VIDEODEC_BS *bs, HD_VIDEO_FRAME *f);
HD_RESULT hd_chip_dec_pull(const struct hd_trig_dec *t, HD_VIDEO_FRAME *f, INT32 wait_ms);

struct hd_trig_vpe {
	int fd;
	unsigned long queue;
	HD_DIM in_dim;			/* HD_VIDEOPROC_PARAM_IN (or the crop's coordinates) */
	HD_URECT crop;			/* source rectangle; zero: all */
	HD_URECT dst;			/* HD_VIDEOPROC_PARAM_OUT rect; zero size: the frame's */
	HD_DIM bg;			/* HD_VIDEOPROC_PARAM_OUT bg */
	HD_VIDEO_PXLFMT out_fmt;
	HD_VIDEO_DIR dir;
	unsigned char di, sharp;	/* HD_VIDEOPROC_PARAM_CTRL: deinterlace (fd: the di's), sharpen */
};
HD_RESULT hd_chip_vpe_push(const struct hd_trig_vpe *t, const HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *out);
HD_RESULT hd_chip_vpe_pull(const struct hd_trig_vpe *t, HD_VIDEO_FRAME *f, INT32 wait_ms);

HD_RESULT hd_chip_lcd_push(unsigned int lcd, int fd, unsigned long queue, const HD_VIDEO_FRAME *f);
void hd_chip_lcd_dim(unsigned int lcd, UINT32 *w, UINT32 *h);

/* a buffer of an entity of a running line */
struct hd_line_buf {
	unsigned int linefd;
	unsigned int entity_type;
	unsigned int entity_fd;
	int output;			/* 1: what the entity writes, 0: what it reads */
};
int hd_chip_line_buf(const struct hd_line *l, int graph_id, enum hd_unit u, struct hd_line_buf *lb);
HD_RESULT hd_chip_line_pull(const struct hd_line_buf *lb, HD_VIDEO_FRAME *f, INT32 wait_ms);
HD_RESULT hd_chip_line_release(const struct hd_line_buf *lb, const HD_VIDEO_FRAME *f);

/* ---- the encoder ---- */

HD_RESULT hd_chip_venc_init(void);
void hd_chip_venc_uninit(void);
HD_RESULT hd_chip_venc_open(unsigned int dev, unsigned int port, struct hd_enc_cfg *c);
void hd_chip_venc_close(struct hd_enc_cfg *c);
/* the encoder's limits: HD_OK, or HD_ERR_PARAM with what is wrong logged */
HD_RESULT hd_chip_venc_check_in(const struct hd_enc_cfg *c);
HD_RESULT hd_chip_venc_status(const struct hd_enc_cfg *c, UINT32 *left, UINT32 *done);

/* bound: the dataout of a running encode line */
struct hd_enc_line {
	int line_idx, graph_id;
	HD_VIDEO_CODEC codec;
};
HD_RESULT hd_chip_venc_poll(const struct hd_enc_line *l, HD_VIDEOENC_POLL_LIST *p, unsigned int n, INT32 wait_ms);
HD_RESULT hd_chip_venc_recv(const struct hd_enc_line *l, HD_VIDEOENC_RECV_LIST *r, unsigned int n);
HD_RESULT hd_chip_venc_pull(const struct hd_enc_line *l, HD_VIDEOENC_BS *bs, INT32 wait_ms);
HD_RESULT hd_chip_venc_release(HD_VIDEOENC_BS *bs);
HD_RESULT hd_chip_venc_keyframe(const struct hd_enc_line *l);

/* unbound: one picture encoded by a user trigger */
HD_RESULT hd_chip_venc_push(struct hd_enc_cfg *c, const HD_VIDEO_FRAME *f, HD_VIDEOENC_BS *bs);
HD_RESULT hd_chip_venc_user_pull(struct hd_enc_cfg *c, HD_VIDEOENC_BS *bs, INT32 wait_ms);
/* the bitstream buffer a push without one took from the pool, back */
HD_RESULT hd_chip_venc_free_bs(const HD_VIDEOENC_BS *bs);

/* a crop changed on a running line: send the vpe entity's new settings */
HD_RESULT hd_chip_graph_update_vpe(struct hd_group_desc *g, const struct hd_line *l);

/* ---- audio (na51103: /dev/kflow_audioio, the vpd's audio entities) ---- */

/* 0 and *hw if the platform has audio entry n (tx: playback, else record) */
int hd_chip_au_hw(int tx, unsigned int n, struct hd_au_hw *hw);
/* the audio entries there are (as the vendor's DEVCOUNT) */
unsigned int hd_chip_au_count(int tx);
HD_RESULT hd_chip_au_init(void);	/* counted: one per audio unit init */
void hd_chip_au_uninit(void);
UINT32 hd_chip_au_align(void);
/* a device's em fd, result queue and kflow open */
HD_RESULT hd_chip_au_open(int tx, const struct hd_au_hw *hw, int *fd, unsigned long *queue);
void hd_chip_au_close(int fd, unsigned long queue);
/* KFLOW_AUDIOIO_IOC_GET/SET_BASIC_PARAM */
HD_RESULT hd_chip_au_get_basic(int tx, const struct hd_au_hw *hw, UINT32 *rate, UINT32 *bits, UINT32 *mode);
HD_RESULT hd_chip_au_set_basic(int tx, const struct hd_au_hw *hw, UINT32 rate, UINT32 bits, UINT32 mode,
			       UINT32 minor, UINT32 target_rate);
HD_RESULT hd_chip_au_volume(const struct hd_au_hw *hw, UINT32 volume);
/* DRV_CONFIG of the audio devices (tx: audioout's, else audiocap's): applied where the chip takes one */
HD_RESULT hd_chip_au_drv_config(int tx, const void *cfg);
HD_RESULT hd_chip_au_livesound(const struct hd_au_hw *rx, unsigned int rx_ch, const struct hd_au_hw *tx, int on);
/* user triggers: one buffer played / recorded */
HD_RESULT hd_chip_au_render(int fd, unsigned long queue, unsigned int dev, const HD_AUDIO_FRAME *f);
/* a played frame's result from the queue: 1 taken, 0 none within wait_ms, -1 failed */
int hd_chip_au_render_done(unsigned long queue, INT32 wait_ms);
HD_RESULT hd_chip_au_grab(int fd, unsigned long queue, const struct hd_au_hw *hw, unsigned int ch,
			  const HD_AUDIOCAP_IN *in, HD_AUDIO_FRAME *f, INT32 wait_ms);
/* bound recording (audiocap -> audioenc): the dataout of a running line */
struct hd_aenc_line {
	int line_idx, graph_id;
	HD_AUDIO_CODEC codec;
};
HD_RESULT hd_chip_aenc_poll(const struct hd_aenc_line *l, HD_AUDIOENC_POLL_LIST *p, unsigned int n, INT32 wait_ms);
HD_RESULT hd_chip_aenc_recv(const struct hd_aenc_line *l, HD_AUDIOENC_RECV_LIST *r, unsigned int n);
HD_RESULT hd_chip_aenc_pull(const struct hd_aenc_line *l, HD_AUDIO_BS *bs, INT32 wait_ms);
HD_RESULT hd_chip_aenc_release(HD_AUDIO_BS *bs);

/* ---- 2D graphics (hd_gfx.c; na51103: /dev/kflow_gfx) ---- */
/* a picture window as the engines take it: the address of its first pixel in each plane */
struct hd_gfx_win {
	UINTPTR addr[3];
	UINT32 lofs[3];
	UINT32 w, h;
	HD_VIDEO_PXLFMT fmt;
	unsigned int ddr;
};
enum hd_gfx_age_op { HD_GFX_AGE_COPY, HD_GFX_AGE_RECT, HD_GFX_AGE_LINE, HD_GFX_AGE_ROTATE };
struct hd_gfx_age_job {
	int src1;			/* copy, rotate: s1 */
	struct hd_gfx_win s1;
	unsigned int rot_mode;		/* rotate: 1..7 (90, 180, 270, mirror-y, mirror-y + 90, mirror-x, mirror-y + 270) */
	int blend;			/* copy: s1 blended over the destination by its alpha */
	int pattern;			/* rect, line: a colour of s2's size and format */
	struct hd_gfx_win s2;
	UINT32 color;
	struct hd_gfx_win d;
};
int hd_chip_gfx_open(void);
void hd_chip_gfx_close(void);
int hd_chip_gfx_fmt_ok(int age, HD_VIDEO_PXLFMT f);
HD_RESULT hd_chip_gfx_scale(const struct hd_gfx_win *in, const struct hd_gfx_win *out, unsigned int n);
HD_RESULT hd_chip_gfx_age(enum hd_gfx_age_op op, const struct hd_gfx_age_job *j, unsigned int n);
/*
 * A chip whose vendor library draws rotations, rectangles and lines its own
 * way (NA51068: hdal_chip.h defines HDAL_GFX_CHIP_DRAW) gets them whole:
 * the pictures (whole) and the request's geometry, after the API's checks.
 */
enum hd_gfx_draw_op { HD_GFX_DOP_ROTATE, HD_GFX_DOP_RECT, HD_GFX_DOP_LINE, HD_GFX_DOP_COPY };
struct hd_gfx_draw {
	enum hd_gfx_draw_op op;
	struct hd_gfx_win src, dst;	/* whole pictures (src: rotate; copy: the source region) */
	INT32 x0, y0, x1, y1;		/* rotate, copy: x0, y0 the destination position; line: the ends */
	UINT32 w, h;			/* rect */
	UINT32 color;			/* copy: the colour key (0: none) */
	int hollow;			/* rect */
	int blend;			/* copy: alpha 1 */
	unsigned int rot_mode;		/* rotate: as hd_gfx_age_job's */
};
/* HD_OK, or the vendor's result for a request the chip's engine has not */
HD_RESULT hd_chip_gfx_draw_check(const struct hd_gfx_draw *d);
HD_RESULT hd_chip_gfx_draw(const struct hd_gfx_draw *d);

/* ---- on-screen graphics (hd_osg.c; na51103: /dev/kflow_osg) ---- */
/* a path of a stamp or mask port (its input or output byte past the unit's ports) */
int hd_osg_is_path(HD_PATH_ID path);
HD_RESULT hd_osg_vout_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *path);
HD_RESULT hd_osg_vout_close(HD_PATH_ID path);
HD_RESULT hd_osg_vout_start(HD_PATH_ID path, int start);
HD_RESULT hd_osg_vout_set(HD_PATH_ID path, HD_VIDEOOUT_PARAM_ID id, void *p);
HD_RESULT hd_osg_vout_get(HD_PATH_ID path, HD_VIDEOOUT_PARAM_ID id, void *p);
/* a virtual display (2..5): the frame through the OSG with the display's started windows */
HD_RESULT hd_osg_vout_push(unsigned int dev, unsigned int win, unsigned long queue, HD_VIDEO_FRAME *f,
			   HD_VIDEO_FRAME *outf);
HD_RESULT hd_osg_vout_pull(unsigned int dev, unsigned long queue, HD_VIDEO_FRAME *f, INT32 wait_ms);
void hd_osg_vout_uninit(void);
/* videoenc: a channel's stamps and masks (the encoder's own OSD) */
HD_RESULT hd_osg_venc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *path);
HD_RESULT hd_osg_venc_close(HD_PATH_ID path);
HD_RESULT hd_osg_venc_start(HD_PATH_ID path, int start);
HD_RESULT hd_osg_venc_set(HD_PATH_ID path, HD_VIDEOENC_PARAM_ID id, void *p);
HD_RESULT hd_osg_venc_get(HD_PATH_ID path, HD_VIDEOENC_PARAM_ID id, void *p);
HD_RESULT hd_chip_venc_osd(const struct hd_enc_cfg *c, unsigned int idx, int enable, const HD_OSG_STAMP_IMG *img,
			   const HD_OSG_STAMP_ATTR *at);
HD_RESULT hd_chip_venc_mask(const struct hd_enc_cfg *c, unsigned int idx, int enable, const HD_OSG_MASK_ATTR *m,
			    const HD_OSG_MOSAIC_ATTR *z);
HD_RESULT hd_chip_venc_mask_pal(const struct hd_enc_cfg *c, HD_OSG_PALETTE_TBL *t, int set);

/* a graphic window and a mask / mosaic window as the OSG takes them */
struct hd_osg_graph {
	UINT32 type;			/* hd_chip_osg_type() */
	UINT32 w, h;
	UINTPTR pa;
	unsigned int ddr;
	UINT32 x, y, alpha, align;
};
struct hd_osg_mwin {
	int mosaic, hollow;
	UINT32 pos[4][2];		/* top left, top right, bottom right, bottom left */
	UINT32 alpha;			/* 0..255 */
	UINT32 pal, border, blk;
};
int hd_chip_osg_type(HD_VIDEO_PXLFMT f);
HD_RESULT hd_chip_osg_windows(unsigned int chip, unsigned int minor, const struct hd_osg_graph *g, unsigned int n);
HD_RESULT hd_chip_osg_masks(unsigned int chip, unsigned int minor, const struct hd_osg_mwin *m, unsigned int n);
HD_RESULT hd_chip_osg_palette(int mask, int set, HD_PALETTE_TBL *t);
HD_RESULT hd_chip_osg_push(unsigned int chip, unsigned int minor, unsigned long queue, const HD_VIDEO_FRAME *f,
			   UINTPTR user);
HD_RESULT hd_chip_osg_pull(unsigned long queue, INT32 wait_ms, HD_VIDEO_FRAME *f, UINTPTR *user);
/* a videoproc output's VPE mask windows */
HD_RESULT hd_chip_vpe_mask_set(unsigned int dev, unsigned int out, const HD_VIDEOPROC_VPEMASK_ONEINFO *m);
HD_RESULT hd_chip_vpe_mask_get(unsigned int dev, unsigned int out, HD_VIDEOPROC_VPEMASK_ONEINFO *m);
/* patterns, the scaling work buffer, the UV swap of an output's vpe (/dev/kflow_vpe) */
HD_RESULT hd_chip_vpe_pattern_img(int set, unsigned int k, HD_VIDEOPROC_PATTERN_IMG *p);
HD_RESULT hd_chip_vpe_pattern_sel_set(unsigned int dev, unsigned int out, const HD_VIDEOPROC_PATTERN_SELECT *s,
				      UINT32 img_w, UINT32 img_h, HD_VIDEO_PXLFMT in_fmt, const HD_VIDEOPROC_OUT *o);
HD_RESULT hd_chip_vpe_pattern_sel_get(unsigned int dev, unsigned int out, HD_VIDEOPROC_PATTERN_SELECT *s);
HD_RESULT hd_chip_vpe_sca_buf(int set, unsigned int dev, unsigned int out, HD_VIDEOPROC_SCA_BUF_INFO *b);
HD_RESULT hd_chip_vpe_uv_swap_off(unsigned int dev, unsigned int out);

#endif
