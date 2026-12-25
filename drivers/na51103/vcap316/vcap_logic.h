/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_vcap316: the hardware-independent part, also built on the host
 * (tests/vcap316_test.c): LLI command words, scaler math, DMA geometry,
 * job properties and their checks, per-path register values, frame status
 * decoding, frame-rate control and the VI register values. Everything
 * follows docs/vcap316-hw.md; [inf] there means it is inferred.
 */
#ifndef _VCAP316_LOGIC_H_
#define _VCAP316_LOGIC_H_

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/string.h>
#endif
#include <kflow_common/em.h>
#include <kflow_videocapture/vcap316.h>
#include "vcap_reg.h"

/* ---- LLI commands ---- */

static inline u32 vcap_lli_ctrl_reg(u32 op, u32 ch, u32 be, u32 off)
{
	return op << 29 | (ch & 0x1f) << 24 | (be & 0xf) << 20 | (off & 0xfffff);
}

static inline u32 vcap_lli_ctrl_ptr(u32 op, u32 ch, u32 path, u32 target)
{
	return op << 29 | (ch & 0x1f) << 24 | (path & 3) << 22 | (target & 0x1ffff);
}

static inline u32 vcap_lli_op(u32 ctrl)
{
	return ctrl >> 29;
}

/* byte enables of a path's halfword in a shared word: even paths low, odd high */
static inline u32 vcap_half_be(int p)
{
	return (p & 1) ? 0xc : 0x3;
}

static inline u32 vcap_half_val(int p, u32 v)
{
	return (p & 1) ? (v & 0xffff) << 16 : (v & 0xffff);
}

/* the NULL (park) command of a path: a masked write of 0 to its SUBCH halfword */
static inline u32 vcap_lli_null_ctrl(int ch, int p)
{
	return vcap_lli_ctrl_reg(LLI_OP_NULL, ch, vcap_half_be(p), VCAP_CH_BASE(ch) + (p / 2) * 4);
}

/* masked register write as UPDATE performs it (bit n of be = byte n) */
static inline u32 vcap_be_mask(u32 be)
{
	u32 m = 0;
	int i;

	for (i = 0; i < 4; i++)
		if (be & (1u << i))
			m |= 0xffu << (8 * i);
	return m;
}

/* ---- scaler ---- */

#define VCAP_SD_RULES		VCAP_IOC_SCALER_RULE_MAX
#define VCAP_SD_ONE		0x1000	/* 4.12 fixed point */

u32 vcap_sd_h_divisor(u32 src, u32 dst);
u32 vcap_sd_v_divisor(u32 src, u32 dst, int yuv420);
u32 vcap_sd_h_average(u32 src, u32 dst);
u32 vcap_sd_v_average(u32 src, u32 dst, int yuv420);
u32 vcap_sd_step(u32 src, u32 dst);
int vcap_sd_rule_index(u32 src, u32 dst);
void vcap_sd_default_rules(struct vcap_ioc_scaler_rule_t *rules);
u32 vcap_sd_coef_word(short a, short b);

/* ---- DMA geometry ---- */

struct vcap_dma_geo {
	u32 addr0, addr1, skip, uvofs;
	u32 line_px;		/* DMA_W */
};

int vcap_dma_geometry(u32 base, int yuv420, int sce, u32 bg_w, u32 bg_h, u32 x, u32 y,
		      u32 w, int interleave, struct vcap_dma_geo *g);

/* ---- job properties ---- */

/* dst_fmt (enum buf_type_t) */
#define VCAP_FMT_YUV420		0x10
#define VCAP_FMT_YUV420_SCE	0x11
#define VCAP_FMT_YUV420_MB	0x12
#define VCAP_FMT_YUV422		0x20
#define VCAP_FMT_YUV422_SCE	0x21
#define VCAP_FMT_YUV422_MB	0x22

/* cap_feature [3:0] */
#define VCAP_METHOD_FRAME	0
#define VCAP_METHOD_TWO_FRAMES	1
#define VCAP_METHOD_FIELD	2
#define VCAP_METHOD_TWO_FIELDS	3

struct vcap_job_prm {
	u32 src_x, src_y, src_w, src_h, src_bg_w, src_bg_h;
	u32 fmt;
	u32 dst_x, dst_y, dst_w, dst_h, bg_w, bg_h;
	u32 crop_x, crop_y, crop_w, crop_h;
	u32 cap_feature, target_fps, fps_ratio, ext_h, ext_v, flip_rotate;
	u32 buf_offset, buf_size, md_offset;
};

void vcap_job_parse(const struct video_property_t *p, unsigned int max, struct vcap_job_prm *jp);

enum {
	VCAP_JOB_OK = 0,
	VCAP_JOB_ERR_ADDR,	/* no buffer address */
	VCAP_JOB_ERR_FMT,	/* dst_fmt not supported */
	VCAP_JOB_ERR_METHOD,
	VCAP_JOB_ERR_ALIGN,	/* buffer address + offset not 8-aligned */
	VCAP_JOB_ERR_DIM,	/* picture outside the background */
	VCAP_JOB_ERR_SIZE,	/* buffer too small */
};
int vcap_job_check(const struct vcap_job_prm *jp, u32 addr_pa, u32 buf_size);
const char *vcap_job_err_str(int err);

/* the input a path captures from (after VI down-sampling) */
struct vcap_in {
	u32 width, height;	/* frame size (both fields when interlaced) */
	int prog;
	u32 fps;
};

/* what one frame of a path needs: the normal table's values */
struct vcap_frame_regs {
	u32 addr0, addr1, skip, uvofs;
	u32 subch;
};

enum {
	VCAP_PATH_OK = 0,
	VCAP_PATH_ERR_SC,	/* source crop outside the input */
	VCAP_PATH_ERR_RATIO,	/* scaling over 16x down or up-scaling */
	VCAP_PATH_ERR_TC,	/* target crop outside the scaler output */
	VCAP_PATH_ERR_DIM,	/* sizes not supported */
	VCAP_PATH_ERR_FMT,
};

/* SCALER_SET_PARAM settings of a path that override the rule table */
struct vcap_sd_override {
	u32 coef_adj;		/* 0 auto, 1 manual H and V, 2 manual V, 3 manual H */
	u32 map_adj;		/* 0 auto, 1 manual */
	u32 map_select;
	u32 hstep_offset;	/* 0: 0x800 - hstep / 2 */
	short h_coef[4], v_coef[4];
};

/* border extension: cap_feature [23:20] 0 off, 1 manual, 2 auto */
#define VCAP_EXT_MANUAL		1
#define VCAP_EXT_AUTO		2

/*
 * Per-path channel register values for a job: writes the path's SC, SD,
 * TC, EXT, SD_OUT and DMA_W/DMA_CW words into chreg (a copy of the
 * channel's 0x240-byte block) and returns the frame's DMA values.
 */
int vcap_path_compute(const struct vcap_in *in, const struct vcap_job_prm *jp, u32 pa,
		      const struct vcap_ioc_scaler_rule_t *rules,
		      const struct vcap_sd_override *ov, int p, u32 *chreg,
		      struct vcap_frame_regs *fr);
void vcap_ext_sides(const struct vcap_job_prm *jp, u32 sc_w, u32 sc_h, u32 *out_w, u32 *out_h,
		    u32 *l, u32 *r, u32 *t, u32 *b);

/* ---- frame status ---- */

enum { VCAP_FRAME_NOT_READY = 0, VCAP_FRAME_OK, VCAP_FRAME_FAIL, VCAP_FRAME_ID_MISMATCH };

/* errors as frame_filter bits (VCAP_IOC host frame filter numbering) */
#define VCAP_ERR_VI_FIFO_FULL		(1 << 0)
#define VCAP_ERR_PIXEL_LACK		(1 << 1)
#define VCAP_ERR_PIXEL_FATAL_LACK	(1 << 2)
#define VCAP_ERR_LINE_LACK		(1 << 3)
#define VCAP_ERR_CM_OVF			(1 << 4)
#define VCAP_ERR_SD_FAIL		(1 << 5)
#define VCAP_ERR_SD_JOB_OVF		(1 << 6)
#define VCAP_ERR_DMA_OVF		(1 << 7)
#define VCAP_ERR_COUNT			8

int vcap_status_decode(u32 s0_data, u32 s0_ctrl, u32 s1_ctrl, int ch, int p, u32 frame_filter,
		       u32 *errs);

/* ---- frame-rate control ---- */

struct vcap_fps {
	u32 acc, thres;		/* thres 0: every frame */
};

void vcap_fps_setup(struct vcap_fps *f, u32 src_fps, u32 target_fps, u32 fps_ratio);
int vcap_fps_take(struct vcap_fps *f);

/* ---- VI ---- */

u32 vcap_vi_mode_ch_mask(int vi_mode);
u32 vcap_tdm_ch_mask(int tdm);
/*
 * Whether an ioctl structure's version is one this /dev/vcap0 serves:
 * VCAP_IOC_VERSION, and on a chip header that names one,
 * VCAP_IOC_VERSION_OLD (an older vendor build's structures, same layout).
 */
bool vcap_ioc_version_ok(u32 version);
u32 vcap_tdm_hw(int tdm);
u32 vcap_vi_ch_cfg(const struct vcap_input_ch_t *c);
u32 vcap_vi_ch_size(const struct vcap_input_ch_t *c, int tdm);
void vcap_vi_input(const struct vcap_input_ch_t *c, int tdm, struct vcap_in *in);
int vcap_norm_format(u32 ioc_format, u32 latch_dual, int tdm, int ch);

/* ---- motion and tamper detection ---- */

#define VCAP_MD_ROW_BYTES	64	/* EVT / LVL: 2 bits a MB, 256 MBs a row */
#define VCAP_MD_PARAM_MAX	18	/* MD_SET_PARAM pids 0..17 */
#define VCAP_TD_PARAM_MAX	5	/* TD_SET_PARAM pids 0..4 */
/* EVT bits, active low: a 0 bit is the event (the vendor's vendor_md_get_result) */
#define VCAP_MD_EVT_LEARN	1	/* learning-based (GMM) event */
#define VCAP_MD_EVT_DIFF	2	/* difference-based event */

struct vcap_md_region {
	u32 x_start, y_start, x_num, y_num, size;
};

static inline unsigned long long vcap_md_gau_size(u32 x_max, u32 y_max)
{
	return (unsigned long long)x_max * y_max * 32 + 16;
}

static inline unsigned long long vcap_md_evt_size(u32 y_max)
{
	return (unsigned long long)y_max * VCAP_MD_ROW_BYTES;
}

/* MB rectangle [start, start + num) inside 0..max (no wrap) */
static inline int vcap_md_span_ok(u32 start, u32 num, u32 max)
{
	return start <= max && num <= max - start;
}

void vcap_md_region_auto(u32 w, u32 h, u32 user_size, u32 hw_tdm, int sub, u32 x_max,
			 u32 y_max, struct vcap_md_region *r);
int vcap_md_region_check(const struct vcap_md_region *r);
u32 vcap_md_reg_start(const struct vcap_md_region *r);
u32 vcap_md_reg_mb(const struct vcap_md_region *r);
/* MD parameter (pid 0..17, level 0..3) and tamper parameter (pid 0..4) fields */
int vcap_md_param_set(u32 *chreg, u32 pid, u32 level, u32 val);
int vcap_md_param_get(const u32 *chreg, u32 pid, u32 level, u32 *val);
int vcap_td_param_set(u32 *chreg, u32 pid, u32 val);
int vcap_td_param_get(const u32 *chreg, u32 pid, u32 *val);
void vcap_md_defaults(u32 *chreg);
u32 vcap_md_map_get(const u8 *map, u32 x, u32 y);
void vcap_md_map_set(u8 *map, u32 x, u32 y, u32 v);

/* ---- fds: 0x10000000 | chip << 20 | engine (vi * 4 + ch) << 12 | minor (path) ---- */

static inline u32 vcap_fd(int chip, int vcap_ch, int path)
{
	return EM_FD(TYPE_CAPTURE, chip, vcap_ch, path);
}

#endif /* _VCAP316_LOGIC_H_ */
