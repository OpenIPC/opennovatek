/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef HDAL_FAKE_SYS_H
#define HDAL_FAKE_SYS_H

#include <stdio.h>
#include <stdlib.h>

#include "kapi.h"

struct fake_kernel {
	/*
	 * The vpd build the fake kernel is (AArch32: VPD_ABI_V2132 or _V2133; 0:
	 * from FAKE_VPD_BUILD=v2.132|v2.133, default v2.132). It takes only that
	 * build's structures and says its build as the vendor module does
	 * (/sys/module/vpd/version), unless a test sets the sysfs answers itself.
	 */
	int build;
	int xm;				/* v2.132: Xiongmai's vpd (FAKE_VPD_BUILD=v2.132-xm): its 752-byte encoder trigger */
	int sysfs_set;			/* the two below as the test set them (NULL: no such file) */
	const char *sys_vpd_version;	/* /sys/module/vpd/version */
	const char *sys_open_build;	/* /sys/module/open_vpd/parameters/vendor_build */
	unsigned char raw[6144];	/* the last trigger / VG / pull / release argument as it came */
	unsigned long raw_cmd;
	unsigned int version;		/* 0: the right one */
	int mp_done;			/* unused (the displays: below) */
	/*
	 * The displays: LCD310 is set up (its frame buffers exist) unless
	 * lcd0_absent; LCD210 once lcd1_up (a SET_MP_INIT on /dev/hdal_lcd200_0
	 * sets it). The last arguments of the display ioctls, and what the
	 * driver answers.
	 */
	int lcd0_absent, lcd1_up;
	unsigned char lcd200_mp[184], lcd300_mp[272];
	unsigned int lcd_indim_otype[2][2];	/* per display: what GET_INDIM_OTYPE answers, SET stores */
	unsigned int lcd_infmt[2][3], lcd_plane_state[2][3], lcd_blend[2][3], lcd_ckey[2][5];
	unsigned int lcd_chipstate, lcd_dispdev[2], lcd_chscale[7], lcd200_info[5];
	int nr_lcd_ioctl[2], nr_lcd_set_infmt[2];
	/* vpd: clear-window state (GET_CLEAR_STATE answers it; 0 = 1), lines */
	int clear_state, nr_clear_state, nr_clear_win, draw_lines, nr_draw_line;
	vpd_clr_win_t clear_win;
	/* EDID: the HDMI driver's table (len, bytes) and VICs; the TV encoder's VGA I2C bus */
	unsigned int hdmi_edid_len;
	unsigned char hdmi_edid[256], hdmi_svd[32];
	int no_hdmi, vga_bus, nr_i2c_read;
	unsigned char wb_job[48];		/* the last LCD310 write-back job */
	int nr_wb_queue;
	unsigned char *graph;		/* the last VPD_SET_GRAPH description */
	int graph_len, nr_set_graph, nr_apply, apply_mask, nr_ioctls;
	vpd_multi_din_t din[64];
	int din_nr;
	vpd_mem_init_t mem;
	int mem_init;
	char last_pool[32];
	unsigned long ms_alloc_pa;		/* what USR_MS_ALLOC_BUFFER gives (0: 0x20000000) */
	int nr_ms_alloc, nr_ms_free;
	int fail_set_graph;		/* VPD_SET_GRAPH answers -1 this many times */
	/* user triggers and pulled buffers: the last argument of each, raw */
	usr_trigger_decode_t trig_dec;
	usr_trigger_vpe_t trig_vpe;
	usr_trigger_lcd_t trig_lcd;
	vpd_vg_buffer_t vg_get, vg_rel;
	unsigned char update[1024];
	int nr_trig_dec, nr_trig_vpe, nr_trig_lcd, nr_update, nr_recv, nr_status, nr_vg_get, nr_vg_rel;
	int next_fd;
	usr_recv_dec_t recv_dec;	/* what the RECVs answer (queue/wait kept) */
	usr_recv_vpe_t recv_vpe;
	vpd_vg_buffer_t vg_reply;
	int mmap_fail;			/* hd_sys_mmap answers NULL */
	int vg_errno;			/* VPD_GET_VG_BUFFER fails with it (0: answers vg_reply) */
	unsigned int status_left, status_done;
	int mem_state;			/* VPD_GET_MEM_INIT_STATE */
	/* the encoder */
	usr_trigger_enc_t trig_enc;
	usr_recv_enc_t recv_enc;
	vpd_pull_t pull, pull_in;
	vpd_dout_t release;
	vpd_poll_obj_t poll_objs[4];
	vpd_multi_dout_t *dout;		/* GET_COPY_MULTI_DOUT: entries as the test wants them answered */
	int nr_trig_enc, nr_pull, nr_release, nr_poll, nr_getcp, nr_keyframe, poll_ready;
	h26x_ref_buffer_t ref_bufs[8];	/* H26X_ENC_IOC_SET_BUFFER_INFO */
	int nr_ref;
	vpd_channel_fd_t keyframe;
	/* capture: channels 0..caps-1 in the platform information; the last /dev/vcap0 arguments */
	int caps;
	vcap_ioc_host_t vcap_host;
	vcap_ioc_vi_t vcap_vi;
	vcap_ioc_norm_t vcap_norm;	/* what GET_NORM answers and SET_NORM stores */
	vcap_ioc_param_t vcap_param;
	int nr_vcap, nr_env;
	usr_trigger_cap_t trig_cap;
	usr_recv_cap_t recv_cap;	/* what RECV_DATA_CAPTURE answers */
	int nr_trig_cap;
	/*
	 * Audio: the platform's devices (record entry 0: kflow RX dev 1, 16 TDM
	 * slots, entry 1 its loopback dev 5; playback entry 0: TX dev 1, entry
	 * 1: dev 4, HDMI); /dev/kflow_audioio's last arguments; the triggers.
	 */
	int no_audio;
	int nr_au_open, nr_au_close, nr_au_set_basic, nr_au_volume, nr_au_live;
	unsigned int au_open_fd, au_close_fd;
	kflow_au_basic_t au_basic;	/* the last SET_BASIC */
	kflow_au_volume_t au_volume;
	kflow_au_livesound_t au_live;
	usr_trigger_au_render_t trig_aur;
	usr_trigger_au_grab_t trig_aug;
	usr_recv_au_grab_t recv_aug;	/* what RECV_DATA_AU_GRAB answers */
	int nr_trig_aur, nr_trig_aug;
	/*
	 * /dev/kflow_gfx: the last request's arrays (its first 16 jobs), the
	 * commands in order. HDAL memory from 0x11800000 (FAKE_MEM_SIZE bytes)
	 * is real memory here: mmaps of /dev/nvtmem0 in it share it.
	 */
	int no_gfx, nr_gfx, gfx_jobs;
	unsigned long gfx_cmds[32];
	gfx_ssca_img_t gfx_in[16], gfx_out[16];
	gfx_age_src1_t gfx_s1[16];
	gfx_age_src2_t gfx_s2[16];
	gfx_age_blend_t gfx_bl[16];
	gfx_age_dst_t gfx_d[16];
	/* /dev/kflow_osg: the last window / mask sets (16 entries), the palettes; the OSG trigger */
	int nr_osg_win, nr_osg_mask, nr_osg_pal_set, osg_win_num, osg_mask_num;
	unsigned int osg_win_fd, osg_mask_fd;
	osg_window_info_t osg_win[16];
	osg_mask_win_t osg_mask[16];
	osg_table_t osg_pal[2];		/* graphic, mask */
	usr_trigger_osg_t trig_osg;
	int nr_trig_osg;
	/* the capture's masks: the last MASK_SET_WIN, MASK_CTRLs, the palette */
	vcap_ioc_mask_win_t vcap_mask_win;
	vcap_ioc_mask_ctrl_t vcap_mask_ctrl[8];
	int nr_vcap_mask_ctrl, nr_vcap_mask_win;
	uint32_t vcap_pal[8];
	/* the encoder's OSD and masks (/dev/videoenc); the VPE masks (/dev/kflow_vpe) */
	venc_osg_win_t venc_osd;
	venc_mask_win_t venc_mask;
	venc_mask_pal_t venc_pal;
	venc_mosaic_t venc_mosaic;
	int nr_venc_osd, nr_venc_mask;
	vpe_mask_win_t vpe_win[8];
	vpe_mask_param_t vpe_param[8];
	int nr_vpe_mask;
	/* hd_common: the processes (pids registered, the share flag), a pool's layout, used blocks */
	int pids, share_flag, nr_module_info;
	ms_fixed_pool_layout_t layout;
	ms_layout_attr_t layout_attr[4];
	int nr_layout;
	char usedbuf_pool[32];
	vpd_chk_trigger_buf_t chk_trig[16];
	h26x_info_buffer_t info_bufs[4];
	int nr_info;
	unsigned int dma[6];		/* the last /dev/dma_util request */
	int nr_dma;
	/* /dev/kflow_vpe: pattern images, the last selection, work buffers, UV swaps, limit queries */
	vpe_pat_img_t pat_img[5];
	vpe_pat_sel_t pat_sel;
	vpe_sca_buf_t sca_buf;
	int nr_pat_sel, nr_sca_set, nr_uv_swap, nr_hw_spec, sca_refuse_minor;
	vpe_uv_swap_t uv_swap;
	vpe_hw_info_t hw_spec;		/* the last query */
};

#define FAKE_MEM_BASE	0x11800000u
#define FAKE_MEM_SIZE	0x400000u
extern unsigned char fake_mem[FAKE_MEM_SIZE];

extern struct fake_kernel fk;
int fake_build(void);

static int test_failures __attribute__((unused));
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); test_failures++; } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); \
	if (_a != _b) { printf("FAIL %s:%d: %s = %lld (%#llx), want %lld (%#llx)\n", __FILE__, __LINE__, #a, _a, _a, _b, _b); test_failures++; } } while (0)

#endif
