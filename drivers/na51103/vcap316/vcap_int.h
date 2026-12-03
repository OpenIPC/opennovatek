/* SPDX-License-Identifier: GPL-2.0 */
/* open_vcap316_common: internal state shared by its files. */
#ifndef _VCAP316_INT_H_
#define _VCAP316_INT_H_

#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/kfifo.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/spinlock.h>
#include <kflow_common/em.h>
#include <kflow_videocapture/vcap316.h>
#include "vcap_logic.h"

#define VCAP_HOST_MAX		1

extern int vcap_dbg;
#define vcap_err(fmt, ...)	pr_err("[VCAP_ERR] " fmt, ##__VA_ARGS__)
#define vcap_wrn(fmt, ...)	pr_warn("[VCAP_WRN] " fmt, ##__VA_ARGS__)
#define vcap_info(fmt, ...)	pr_info("[VCAP_INF] " fmt, ##__VA_ARGS__)
#define vcap_log(l, fmt, ...) do { \
	if (vcap_dbg >= (l)) \
		pr_info("[VCAP_DBG] " fmt, ##__VA_ARGS__); \
} while (0)

/* LLI SRAM layout per existing channel and path (vendor convention) */
#define VCAP_NORMAL_TABS	4	/* 8 slots each */
#define VCAP_NORMAL_SLOTS	8
#define VCAP_NULL_TABS		5	/* 1 slot each */
#define VCAP_PATH_SLOTS		(VCAP_NORMAL_TABS * VCAP_NORMAL_SLOTS + VCAP_NULL_TABS)
#define VCAP_UPD_SLOTS		12	/* 11 UPDATEs and the chain command */
#define VCAP_UPD_PER_TAB	11
#define VCAP_UPD_TABS_MAX	64	/* update tables one frame may take */
#define VCAP_REP_MAX		8	/* dummy jobs a frame may stand for */

/* job item states (as /proc and the panic dump name them) */
enum { ITEM_STANDBY = 1, ITEM_ONGOING = 2, ITEM_FINISH = 3, ITEM_FAIL = 4 };

/* path states (the channel status nibbles) */
enum { PATH_IDLE = 0, PATH_INITED, PATH_START, PATH_STOP };

struct vcap_md_buf {
	u32 pa, size, ddr_id;
	void *va;
	bool own;				/* allocated by the driver */
};

struct vcap_item {
	struct list_head node;			/* the (engine, minor) list */
	struct video_entity_job_t *job;
	struct vcap_item *root;			/* first item of the job chain */
	int pending;				/* root: items of the chain not called back yet */
	int ch, path;
	int state;
	bool processed;				/* root: called back, waiting for the chain */
	bool dummy;				/* a repeat of the frame before (up-conversion) */
	bool held;				/* group job waiting for older versions */
	u32 repeat;				/* repeat_status: dummies that follow it */
	struct vcap_item *chain;		/* next item of the job chain */
	struct list_head group_node;		/* root: h->group_list */
	u32 cap_time, sys_time;
	u32 fps;				/* the channel's input, at completion */
	int prog;
	struct vcap_job_prm prm;
};

/* one frame handed to the hardware */
struct vcap_table {
	struct list_head node;
	int normal;				/* first slot */
	int entry_null;				/* the null slot turned into NEXT_CMD to it */
	int tail_null;				/* where the chain parks afterwards */
	int n_upd;
	int upd[VCAP_UPD_TABS_MAX];		/* update tables (pool indices) */
	struct vcap_item *item;			/* NULL: dummy frame, not written */
	int nrep;
	struct vcap_item *rep[VCAP_REP_MAX];	/* completed as repeats of item */
	u32 link_time;
};

struct vcap_path {
	int state;
	DECLARE_KFIFO(fifo, struct vcap_item *, 16);
	struct list_head linked;		/* struct vcap_table, oldest first */
	int nlinked;
	int park;				/* the null slot the chain ends on */
	int normal_base, null_base;		/* first slots */
	u32 normal_used, null_used;		/* bitmaps */
	struct vcap_table tabs[VCAP_NORMAL_TABS];
	struct vcap_fps fps;
	u32 fps_src, fps_target, fps_ratio;
	u32 up_acc;				/* up-conversion accumulator */
	/* statistics (diagnostic/channel per path) */
	u32 done, fail, dummy, null_frame, jump, mismatch, timeout;
};

#define VCAP_CH_WORDS		(VCAP_CH_STRIDE / 4)

enum {	/* per-channel diagnostic counters */
	DIAG_VI_NOCLK, DIAG_VI_FIFO_FULL, DIAG_PIXEL_LACK, DIAG_PIXEL_FATAL_LACK,
	DIAG_LINE_LACK, DIAG_CM_OVF, DIAG_SD_FAIL, DIAG_SD_JOB_OVF, DIAG_DMA_OVF,
	DIAG_GRAB_TIMEOUT, DIAG_LL_MISMATCH, DIAG_MAX
};

struct vcap_ch {
	bool exists;				/* LLI slots allocated (host vi_mode) */
	bool active;				/* VI set up and the channel started */
	int vi, sub;
	struct vcap_input_ch_t icfg;		/* the input channel when started */
	struct vcap_in in;
	u32 want[VCAP_CH_WORDS];		/* parameter registers, as wanted */
	u32 hw[VCAP_CH_WORDS];			/* as the hardware has (or will have) them */
	struct vcap_path path[VCAP_PATH_MAX];
	u32 timeout_ms, timeout_cnt;
	u32 diag[DIAG_MAX];
	u32 frame_cnt;
	/* motion and tamper detection */
	bool md_req;				/* MD_CTRL on */
	bool md_on;				/* running (0x6438 bit) */
	u32 md_size_user;			/* MD_SET_MB_SIZE, 0 auto */
	struct vcap_md_region md_rgn;
	struct vcap_md_buf md_gau, md_evt, md_lvl;
	u32 md_frames, md_tamper_frames;
	bool td_alarm;
};

struct vcap_host;

struct vcap_dev {
	struct vcap_host *host;
	void __iomem *base;
	int irq;
	struct clk *clk[VCAP_PLAT_CLKS];	/* vcap_plat.c: aclk_m0..2, mclk, patclk, ... */
	bool sram_on;
	spinlock_t *lock;			/* the host's */
	struct vcap_ch ch[VCAP_CH_MAX];
	bool vi_setup[VCAP_VI_MAX];
	int upd_base, upd_count;
	unsigned long *upd_used;
	u32 lk_off[VCAP_CH_WORDS], lk_val[VCAP_CH_WORDS];	/* link_frame()'s scratch (host lock) */
	u32 tick_ms;
	u32 ts_sync_ms, ts_last;
	u32 hw_cap;
	/* global diagnostics */
	u32 irqs, ticks, dma_err, ll_err, ts_ovf, demux_nr[VCAP_VI_MAX * 2];
	u32 patgen_start, patgen_end;
	/* pattern generator */
	u32 pg_enable, pg_norm, pg_mode, pg_fix, pg_seed;
	u32 palette[8];
	struct proc_dir_entry *proc_dir, *proc_cfg, *proc_diag;
	struct timer_list watchdog;		/* the sync tick must keep coming */
	u32 wd_ticks, fatal_resets;
	int sel_ch;				/* proc channel selector */
	u32 misc_md_ts;
	u32 md_buf_src, md_x_max, md_y_max;	/* HOST_INIT's MD word */
	bool md_support;
};

struct vcap_host {
	int id;
	char name[16];
	struct platform_device *pdev;
	struct vcap_host_pdata pd;
	struct mutex mlock;			/* configuration: ioctl, proc */
	spinlock_t lock;			/* device and job state, irq-safe */
	struct vcap_dev *dev;			/* NULL until constructed */
	bool sys_inited;
	struct vcap_ioc_scaler_rule_t rules[VCAP_SD_RULES];
	u32 frame_filter;
	u32 sync_time_unit;			/* ms per sync tick */
	struct tasklet_struct tasklet;		/* LLI building */
	struct miscdevice misc;
	struct proc_dir_entry *proc_dir;

	/* em entity (vcap_vg.c) */
	struct video_entity_t entity;
	struct video_entity_ops_t ops;
	bool registered;
	struct list_head minor_list[VCAP_CH_MAX][VCAP_PATH_MAX];
	u32 last_fd[VCAP_CH_MAX][VCAP_PATH_MAX];
	struct tasklet_struct cb_tasklet;
	struct proc_dir_entry *vg_dir;
	u32 notify_pending[VCAP_CH_MAX];	/* VG_HW_DELAYED to send, per path bit */
	struct list_head group_list;		/* group roots not called back yet */
};

extern struct vcap_host *vcap_hosts[VCAP_HOST_MAX];
extern struct kmem_cache *vcap_item_cache;
extern int vcap_frame_filter_param, vcap_vi_dup, vcap_cap_pinctrl;
extern int vcap_vg_buf_clean, vcap_vg_timestamp, vcap_vg_repeat_dummy;
extern int vcap_vg_group_mode, vcap_vg_group_thres;
extern struct proc_dir_entry *vcap_proc_root;

/* vcap_dev.c */
int vcap_dev_construct(struct vcap_host *h);
void vcap_dev_deconstruct(struct vcap_host *h);
void vcap_host_tasklet(unsigned long data);
int vcap_dev_putjob(struct vcap_host *h, int ch, int p, struct vcap_item *it);
int vcap_dev_stop(struct vcap_host *h, int ch, int p);
void vcap_dev_set_palette(struct vcap_dev *d, int i, u32 c);
void vcap_dev_patgen_apply(struct vcap_dev *d);
void vcap_dev_vi_clk_apply(struct vcap_dev *d, int vi, int vport);
u32 vcap_dev_patgen_clk(u32 norm);

/* vcap_plat.c: the chip's own (clocks, SRAM, pinmux, input mux, limits) */
bool vcap_plat_available(struct vcap_host *h);
void vcap_plat_clocks(struct vcap_dev *d, struct device *dev, bool on);
void vcap_plat_sram(bool on);
void vcap_plat_vi_pinmux(struct vcap_dev *d, struct vcap_input_dev_t *in);
void vcap_plat_hw_ability(struct vcap_ioc_hw_ability_t *a);
void vcap_plat_hw_limit(struct vcap_ioc_hw_limit_t *l);
void vcap_dev_clear_diag(struct vcap_dev *d, int ch);
void vcap_dev_fatal_reset(struct vcap_host *h);
u32 vcap_rd(struct vcap_dev *d, u32 off);
void vcap_wr(struct vcap_dev *d, u32 off, u32 v);

/* vcap_md.c */
#define VCAP_MD_WORD(w)	(((w) >= CH_MD_BASE / 4 && (w) < CH_MD_END / 4) || \
			 ((w) >= CH_MD_DMA(0) / 4 && (w) < CH_MD_DMA(4) / 4))
#define NOTIFY_TAMPER_ON	BIT(8)
#define NOTIFY_TAMPER_OFF	BIT(9)
void vcap_md_ch_init(struct vcap_dev *d, int ch);
void vcap_md_ch_start(struct vcap_dev *d, int ch);
void vcap_md_ch_stop(struct vcap_dev *d, int ch);
void vcap_md_ch_started(struct vcap_dev *d, int ch);
void vcap_md_frame(struct vcap_host *h, int ch, bool md_done, bool tamper);
void vcap_md_free(struct vcap_host *h, struct vcap_dev *d);
int vcap_md_ctrl(struct vcap_host *h, int ch, bool en);
int vcap_md_info(struct vcap_host *h, int ch, struct vcap_ioc_md_info_t *p);
int vcap_md_param(struct vcap_host *h, int ch, bool set, bool td, u32 pid, u32 level, u32 *val);
int vcap_md_mb_level(struct vcap_host *h, int ch, const struct vcap_ioc_md_mb_level_t *p);
int vcap_md_buf_assign(struct vcap_host *h, int ch, const struct vcap_ioc_md_buf_t *p);
int vcap_md_buf_release(struct vcap_host *h, int ch);
int vcap_md_reset(struct vcap_host *h, int ch);
int vcap_md_mb_size(struct vcap_host *h, int ch, bool set, u32 *size);
int vcap_td_info(struct vcap_host *h, int ch, struct vcap_ioc_td_info_t *p);

/* vcap_vg.c */
int vcap_vg_init(struct vcap_host *h);
void vcap_vg_close(struct vcap_host *h);
void vcap_vg_item_done(struct vcap_host *h, struct vcap_item *it, int state, u32 cap_time);
void vcap_vg_group_release(struct vcap_host *h);
void vcap_vg_notify(struct vcap_host *h, int ch, int path, int type);
int vcap_vg_proc_init(struct vcap_host *h);
void vcap_vg_proc_remove(struct vcap_host *h);

/* vcap_input.c */
int vcap_input_init(void);
void vcap_input_exit(void);
struct vcap_input_dev_t *vcap_input_get(int idx);
int vcap_input_get_ch(int idx, int ch, struct vcap_input_ch_t *out);
void vcap_input_module_get(int idx);
void vcap_input_module_put(int idx);
void vcap_input_apply_clk(int idx);

/* vcap_kdrv.c */
void vcap_kdrv_mask_fill(int vch, u32 *want);
int vcap_kdrv_vi_twin(int vi);
void vcap_kdrv_sd_override(int vch, int p, struct vcap_sd_override *ov);
int vcap_kdrv_init(void);
void vcap_kdrv_exit(void);

/* vcap_misc.c */
int vcap_misc_register(struct vcap_host *h);
void vcap_misc_deregister(struct vcap_host *h);

/* vcap_proc.c */
int vcap_proc_host_init(struct vcap_host *h);
void vcap_proc_host_remove(struct vcap_host *h);
int vcap_proc_dev_init(struct vcap_host *h);
void vcap_proc_dev_remove(struct vcap_host *h);

#endif /* _VCAP316_INT_H_ */
