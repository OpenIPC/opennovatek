/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_vcap316_common: the interface it exports (vendor vcap316_common.ko
 * 0.4.3, docs/vcap316-sw.md section 2): the host hooks for
 * open_vcap316_host0, the input-device API for AD-chip drivers
 * (vcap_input_*, input version 0x301) and the kdrv API behind /dev/vcap0
 * (vcap_kdrv_*). Layouts are the NA51103 build's.
 */
#ifndef _KFLOW_VIDEOCAPTURE_VCAP316_H_
#define _KFLOW_VIDEOCAPTURE_VCAP316_H_

#include <kflow_videocapture/vcap_ioctl.h>

/* VCAP_INPUT_VERSION, VCAP_KDRV_VERSION: vcap316_chip.h */

#define VCAP_INPUT_DEV_MAX		32	/* registry slots: vcap * 4 + vi */
#define VCAP_INPUT_CH_MAX		4

/* internal channel format codes (struct vcap_input_ch_t.format) */
enum {
	VCAP_INPUT_FMT_BT656 = 0,
	VCAP_INPUT_FMT_BT1120 = 1,
	VCAP_INPUT_FMT_BT656DH = 2,
	VCAP_INPUT_FMT_BT656DE = 3,
	VCAP_INPUT_FMT_CSI_16BIT = 5,
	VCAP_INPUT_FMT_BT1120DE = 7,
};

/* vcap_input_device_notify() types */
enum {
	VCAP_INPUT_NOTIFY_SIGNAL_LOSS = 0,
	VCAP_INPUT_NOTIFY_SIGNAL_PRESENT,
	VCAP_INPUT_NOTIFY_FRAMERATE_CHANGE,
	VCAP_INPUT_NOTIFY_NORM_CHANGE,
};

struct vcap_input_ch_t {		/* 0x4c bytes */
	int norm;			/* 0x00 */
	int active;			/* 0x04 */
	int width;			/* 0x08 capture width */
	int height;			/* 0x0c */
	int org_width;			/* 0x10 */
	int org_height;			/* 0x14 */
	int format;			/* 0x18 VCAP_INPUT_FMT_* */
	int prog;			/* 0x1c 0 interlace, 1 progressive */
	int field_order;		/* 0x20 0 any, 1 odd first, 2 even first */
	int data_range;			/* 0x24 0 256, 1 240 levels */
	int yc_swap;			/* 0x28 0 none, 1 YC, 2 CbCr, 3 both */
	int ds2;			/* 0x2c 1/2 down-sample */
	int h_scaling;			/* 0x30 0 off, 1 1/2 average, 2 1/2 skip, 3 1/4 skip */
	int fps;			/* 0x34 */
	int timeout_ms;			/* 0x38 */
	int vch_id;			/* 0x3c */
	int vlos;			/* 0x40 1: video loss */
	int data_src;			/* 0x44 0 VI, 1 pattern generator */
	int csi_ch_src;			/* 0x48 */
};

struct vcap_input_dev_t {		/* 0x1b8 bytes on 32-bit */
	int index;			/* 0x00 */
	char name[32];			/* 0x04 */
	unsigned int sema;		/* 0x24 owner's lock (a kwrap SEM_HANDLE) */
	int sema_inited;		/* 0x28 */
	int attached;			/* 0x2c -1, or the VI the capture side attached */
	int used;			/* 0x30 1 while the capture side holds it */
	int shared;			/* 0x34 */
	int is_dup;			/* 0x38 twin of another VI */
	int vi_norm;			/* 0x3c */
	int vi_idx;			/* 0x40 registry slot, vcap * 4 + vi */
	int vi_src;			/* 0x44 VCAP_IOC_VI_SRC_* */
	int vi_fmt;			/* 0x48 VCAP_IOC_VI_FMT_* */
	int tdm;			/* 0x4c VCAP_IOC_VI_TDM_* */
	int id_extract;			/* 0x50 */
	int latch_edge;			/* 0x54 */
	int data_swap[2];		/* 0x58 */
	int clk_inv[2];			/* 0x60 */
	int clk_dly[2];			/* 0x68 */
	int clk_div[2];			/* 0x70 */
	int clk_pin[2];			/* 0x78 */
	struct vcap_input_ch_t ch[VCAP_INPUT_CH_MAX];	/* 0x80 */
	int (*module_get)(void);	/* 0x1b0 */
	void (*module_put)(void);	/* 0x1b4 */
};

/*
 * Platform data that open_vcap316_host0 hands to vcap_drv_lli_init()
 * (dev.platform_data): its module parameters. Private between the two
 * modules; the word order is the vendor's.
 */
struct vcap_host_pdata {
	int sys_mode;			/* 0 normal, 1 KDRV (HOST_INIT builds the device) */
	int power_mode;			/* 0 auto power-down, 1 keep */
	int vi_mode[4];
	int mclk_src;			/* 0 PLL19, 1 PLL0 */
	int mclk_freq;
	int tclk_freq;
	int sync_time_div;
	int md_enable;
	int md_buf_src;
	int md_x_max;
	int md_y_max;
	int chid_chk_en;
	int chid_chk_thres;
	int patgen_en;
	int patgen_clk;
	int patgen_norm;
	int ts_sync_time;		/* s, 0 off */
	int power_mode_raw;
};

#if defined(__KERNEL__)
#include <linux/types.h>

struct platform_device;
struct proc_dir_entry;
struct proc_ops;

/* host hooks (open_vcap316_host0) */
int vcap_drv_lli_init(struct platform_device *pdev);
int vcap_drv_lli_remove(struct platform_device *pdev);

/* /proc/vcap316 helpers; proc_ops instead of the 4.19 file_operations */
struct proc_dir_entry *vcap_proc_create_entry(const char *name, umode_t mode,
					      struct proc_dir_entry *parent,
					      const struct proc_ops *fops, void *data);
void vcap_proc_remove_entry(struct proc_dir_entry *e);

/* input devices (AD-chip drivers) */
u32 vcap_input_get_version(void);
int vcap_input_device_register(struct vcap_input_dev_t *dev);
void vcap_input_device_deregister(struct vcap_input_dev_t *dev);
int vcap_input_device_proc_init(struct vcap_input_dev_t *dev);
void vcap_input_device_proc_remove(struct vcap_input_dev_t *dev);
int vcap_input_device_notify(int id, int ch, int type);
int vcap_input_device_set_data_swap(int id, int vport, int swap);
int vcap_input_device_set_clk_inv(int id, int vport, int inv);
int vcap_input_device_set_clk_delay(int id, int vport, int dly);
int vcap_input_device_set_clk_divider(int id, int vport, int div);
#if VCAP_IOC_HAS_CSI
int vcap_input_device_set_csi_ch_src(int id, int ch, int src);
#endif
struct proc_dir_entry *vcap_input_proc_create_entry(const char *name, umode_t mode,
						    struct proc_dir_entry *parent,
						    const struct proc_ops *fops, void *data);
void vcap_input_proc_remove_entry(struct proc_dir_entry *e);

/*
 * kdrv API: the ioctl structures with their version word (0x301), the
 * index bytes as arguments. 0 or -1.
 */
u32 vcap_kdrv_get_version(void);
int vcap_kdrv_get_hw_ability(struct vcap_ioc_hw_ability_t *ability);
int vcap_kdrv_get_hw_limit(struct vcap_ioc_hw_limit_t *limit);
int vcap_kdrv_host_init(u8 host, struct vcap_ioc_host_t *cfg);
void vcap_kdrv_host_uninit(u8 host);
int vcap_kdrv_host_get_scaler_rule(u8 host, struct vcap_ioc_host_scaler_rule_t *rule);
int vcap_kdrv_host_set_scaler_rule(u8 host, struct vcap_ioc_host_scaler_rule_t *rule);
int vcap_kdrv_host_get_frame_filter(u8 host, struct vcap_ioc_host_frame_filter_t *f);
int vcap_kdrv_host_set_frame_filter(u8 host, struct vcap_ioc_host_frame_filter_t *f);
u32 vcap_kdrv_vg_fd_make(u8 chip, u8 vcap, u8 vi, u8 ch, u8 path);
int vcap_kdrv_vg_fd_convert(u32 fd, u8 *chip, u8 *vcap, u8 *vi, u8 *ch, u8 *path);
int vcap_kdrv_vg_get_info(u8 host, struct vcap_ioc_vg_info_t *info);
int vcap_kdrv_vi_register(u8 chip, u8 vcap, u8 vi, struct vcap_ioc_vi_t *cfg);
void vcap_kdrv_vi_deregister(u8 chip, u8 vcap, u8 vi);
int vcap_kdrv_get_vi_info(u8 chip, u8 vcap, u8 vi, struct vcap_ioc_vi_t *cfg);
int vcap_kdrv_get_vi_vport_param(u8 chip, u8 vcap, u8 vi, u8 vport, u32 pid,
				 struct vcap_ioc_vi_vport_param_t *p);
int vcap_kdrv_set_vi_vport_param(u8 chip, u8 vcap, u8 vi, u8 vport, u32 pid,
				 struct vcap_ioc_vi_vport_param_t *p);
int vcap_kdrv_get_vi_ch_norm(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_vi_ch_norm_t *n);
int vcap_kdrv_set_vi_ch_norm(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_vi_ch_norm_t *n);
int vcap_kdrv_get_vi_ch_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			      struct vcap_ioc_vi_ch_param_t *p);
int vcap_kdrv_set_vi_ch_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			      struct vcap_ioc_vi_ch_param_t *p);
int vcap_kdrv_get_vi_ch_path_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
				   struct vcap_ioc_path_param_t *p);
int vcap_kdrv_set_vi_ch_path_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
				   struct vcap_ioc_path_param_t *p);
int vcap_kdrv_get_scaler_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			       struct vcap_ioc_path_param_t *p);
int vcap_kdrv_set_scaler_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			       struct vcap_ioc_path_param_t *p);
int vcap_kdrv_get_dma_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_dma_param_t *p);
int vcap_kdrv_set_dma_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_dma_param_t *p);
int vcap_kdrv_get_palette_color(u8 chip, u8 vcap, struct vcap_ioc_palette_t *p);
int vcap_kdrv_set_palette_color(u8 chip, u8 vcap, struct vcap_ioc_palette_t *p);
int vcap_kdrv_set_md_ctrl(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_ctrl_t *p);
int vcap_kdrv_get_md_info(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_info_t *p);
int vcap_kdrv_get_md_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			   struct vcap_ioc_md_param_t *p);
int vcap_kdrv_set_md_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			   struct vcap_ioc_md_param_t *p);
int vcap_kdrv_set_md_mb_level(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_mb_level_t *p);
int vcap_kdrv_md_buffer_assign(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_buf_t *p);
int vcap_kdrv_md_buffer_release(u8 chip, u8 vcap, u8 vi, u8 ch);
int vcap_kdrv_set_md_reset(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_ctrl_t *p);
int vcap_kdrv_get_md_mb_size(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_mb_size_t *p);
int vcap_kdrv_set_md_mb_size(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_mb_size_t *p);
int vcap_kdrv_get_td_info(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_td_info_t *p);
int vcap_kdrv_get_td_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			   struct vcap_ioc_td_param_t *p);
int vcap_kdrv_set_td_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			   struct vcap_ioc_td_param_t *p);
int vcap_kdrv_set_mask_ctrl(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_mask_ctrl_t *p);
int vcap_kdrv_get_mask_win(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_mask_win_t *p);
int vcap_kdrv_set_mask_win(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_mask_win_t *p);
int vcap_kdrv_get_patgen_info(u8 chip, u8 vcap, struct vcap_ioc_patgen_info_t *p);
int vcap_kdrv_get_patgen_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p);
int vcap_kdrv_set_patgen_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p);
#if VCAP_IOC_HAS_MISC
int vcap_kdrv_get_misc_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p);
int vcap_kdrv_set_misc_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p);
#endif

#if !defined(CONFIG_64BIT)
_Static_assert(sizeof(struct vcap_input_ch_t) == 0x4c, "vcap_input_ch_t");
_Static_assert(sizeof(struct vcap_input_dev_t) == 0x1b8, "vcap_input_dev_t");
#endif
#endif /* __KERNEL__ */

#endif /* _KFLOW_VIDEOCAPTURE_VCAP316_H_ */
