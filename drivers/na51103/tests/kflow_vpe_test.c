// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_vpe: the ioctl ABI (numbers and sizes the
 * vendor's handlers use), em properties to kdrv jobs, the per-fd and
 * global settings, the hardware information.
 */
#include <errno.h>
#include "host.h"
#include <nvt_abi.h>
#include "../kdrv_vpe/vpe_drv_logic.h"
#include "../kflow_vpe/vpe_flow_ctl.h"

#define FD(minor)	EM_FD(TYPE_VPE, 0, 0, minor)

static void test_abi(void)
{
	/*
	 * numbers seen in the NA51103 kflow_vpe handlers: AArch32 boards'
	 * and NBD80N36RA-KL-V3's AArch64 module (and its App)
	 */
	CHECK_EQ(VPE_IOC_GET_HW_SPEC_INFO, 0xc03076db);
	CHECK_EQ(VPE_IOC_SET_INIT_PARAM, NVT_ABI(0x400476d9, 0x400876d9));
	CHECK_EQ(VPE_IOC_SET_UNINIT, 0x76da);
	CHECK_EQ(VPE_IOC_GET_SHARPEN_INFO, NVT_ABI(0xc0047683, 0xc0087683));
	CHECK_EQ(VPE_IOC_SET_SCA_WK_BUF, NVT_ABI(0x400476b4, 0x400876b4));
	CHECK_EQ(VPE_IOC_GET_SCA_UV_SWAP, NVT_ABI(0xc00476b6, 0xc00876b6));
	CHECK_EQ(VPE_IOC_SET_MRNR_EDGE_MAP, NVT_ABI(0x40047671, 0x40087671));
	CHECK_EQ(VPE_IOC_GET_PATTERN_SEL, NVT_ABI(0xc00476d0, 0xc00876d0));
	CHECK_EQ(VPE_IOC_SET_MASK_REL_FD, NVT_ABI(0x400476e1, 0x400876e1));
	CHECK_EQ(VPE_IOC_SET_PIPE_MODE, NVT_ABI(0x40047664, 0x40087664));
	CHECK_EQ(VPE_IOC_GET_TMNR_MTN_BUF, NVT_ABI(0xc004767e, 0xc008767e));
	/* sizes the handlers copy */
	CHECK_EQ(sizeof(fd_tmnr_param_t), 0x140);
	CHECK_EQ(sizeof(fd_mrnr_param_t), 100);
	CHECK_EQ(sizeof(fd_sharpen_param_t), 0x20);
	CHECK_EQ(sizeof(sca_info_set_t), 0x94);
	CHECK_EQ(sizeof(fd_sca_buf_info_t), NVT_ABI(0x10, 0x18));
	CHECK_EQ(offsetof(fd_sca_buf_info_t, pbuf_size), NVT_ABI(12, 16));
	CHECK_EQ(sizeof(fd_tmnr_buf_info_t), NVT_ABI(0x10, 0x18));
	CHECK_EQ(offsetof(fd_tmnr_buf_info_t, pbuf_addr), 8);
	CHECK_EQ(offsetof(fd_tmnr_buf_info_t, pbuf_size), NVT_ABI(12, 16));
	CHECK_EQ(sizeof(fd_tmnr_map_idx_t), 0xc);
	CHECK_EQ(sizeof(mask_win_t), 0x30);
	CHECK_EQ(sizeof(mask_param_t), 0x14);
	CHECK_EQ(sizeof(mask_mosaic_block_t), 0xc);
	CHECK_EQ(sizeof(pat_img_info_t), NVT_ABI(0x18, 0x20));
	CHECK_EQ(offsetof(pat_img_info_t, buf_addr), NVT_ABI(12, 16));
	CHECK_EQ(offsetof(pat_img_info_t, buf_size), NVT_ABI(16, 24));
	CHECK_EQ(offsetof(pat_img_info_t, width), NVT_ABI(20, 28));
	CHECK_EQ(sizeof(pat_img_sel_info_t), 0x1c);
	CHECK_EQ(sizeof(vpe_hw_info_t), 0x30);
	CHECK_EQ(sizeof(init_info_t), 0x18);
	CHECK_EQ(sizeof(fd_pipe_mode_t), 8);
	CHECK_EQ(sizeof(palette_config_t), 4);
	CHECK_EQ(vpe_ioc_size(124), 0);		/* TMNR_STA_INFO: no handler */
	CHECK_EQ(vpe_ioc_size(141), 0);		/* edge smooth: not on NA51103 */
	CHECK_EQ(vpe_ioc_size(182), 8);
	/* em fd channel index */
	CHECK_EQ(vpe_fd_index(EM_FD(TYPE_VPE, 0, 1, 5), 1, 2, 255), 255 + 5);
	CHECK_EQ(vpe_fd_index(EM_FD(TYPE_VPE, 0, 2, 5), 1, 2, 255), -1);
	CHECK_EQ(vpe_fd_index(EM_FD(TYPE_DI, 0, 0, 5), 1, 2, 255), -1);
}

/* the properties usr_trigger_vpe() sends (usr_proc/usr_build.c) */
static struct video_property_t props[32];

static int add(int n, unsigned int id, unsigned int v)
{
	props[n].pch = 0;
	props[n].id = id;
	props[n].value = v;
	return n + 1;
}

static void test_job(void)
{
	struct vpe_flow_global g;
	struct vpe_fd_state st;
	struct video_buf_t in0, in1, out0;
	struct vpe_drv_job_cfg c;
	struct vpe_flow_job j;
	char msg[128];
	int n = 0;

	vpe_flow_global_init(&g);
	vpe_fd_state_init(&st);
	memset(&in0, 0, sizeof(in0));
	memset(&in1, 0, sizeof(in1));
	memset(&out0, 0, sizeof(out0));
	in0.addr_pa = 0x09600000;
	out0.addr_pa = 0x09a00000;
	in0.size = out0.size = 1920 * 1088 * 2;

	memset(props, 0, sizeof(props));
	n = add(n, VPE_PROP_SRC_FMT, 0x10);
	n = add(n, VPE_PROP_SRC_XY, 0);
	n = add(n, VPE_PROP_SRC_DIM, 1920 << 16 | 1080);
	n = add(n, VPE_PROP_SRC_BG_DIM, 1920 << 16 | 1088);
	n = add(n, VPE_PROP_SRC_TYPE, 2);
	n = add(n, VPE_PROP_DST_XY, 320 << 16 | 180);
	n = add(n, VPE_PROP_DST_DIM, 640 << 16 | 360);
	n = add(n, VPE_PROP_DST_BG_DIM, 1920 << 16 | 1080);
	n = add(n, VPE_PROP_FLIP_ROT, 0);
	n = add(n, VPE_PROP_DST_FMT, 0x10);
	n = add(n, VPE_PROP_VPE_FEAT, 0x2000000);
	n = add(n, 0x703, 0);			/* didn_mode: not read */
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(j.src_w, 1920);
	CHECK_EQ(j.src_h, 1080);
	CHECK_EQ(j.dst_x, 320);
	CHECK_EQ(j.dst_y, 180);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.fmt, VPE_DRV_YUV420_SP);
	CHECK_EQ(c.in.y_addr, 0x09600000);
	CHECK_EQ(c.in.bg.w, 1920);
	CHECK_EQ(c.in.bg.h, 1088);
	CHECK_EQ(c.in.crop.h, 1080);
	CHECK_EQ(c.in.uv_swap, 0);
	CHECK_EQ(c.out[0].en, 1);
	CHECK_EQ(c.out[0].y_addr, 0x09a00000);
	CHECK_EQ(c.out[0].win.x, 320);
	CHECK_EQ(c.out[0].win.w, 640);
	CHECK_EQ(c.out[0].bg.h, 1080);
	CHECK_EQ(c.out[1].en, 0);
	CHECK_EQ(c.palette[0].pal_y, 0x10);
	/* 1920 -> 640 is 3.0x: entry 8 of the low-pass table */
	CHECK_EQ(c.out[0].lpf_h[3], 26);
	CHECK_EQ(c.out[0].lpf_v[3], 26);
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_sca_ratio_idx(100, 200), 0);
	CHECK_EQ(vpe_sca_ratio_idx(1000, 100), 16);
	CHECK_EQ(vpe_sca_ratio_idx(1249, 1000), 0);

	/* uv swap (src_type 0), flip, range, sharpen from the fd */
	props[4].value = 0;
	props[8].value = 2 << 4;		/* horizontal flip */
	n = add(n, VPE_PROP_YUV_RANGE, VPE_RANGE_PC2TV);
	st.shp_en = 1;
	st.mrnr_en = 1;
	st.mrnr.nr_strength_c = 9;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.uv_swap, 1);
	CHECK_EQ(c.in.flip, VPE_DRV_FLIP_H);
	CHECK_EQ(c.in.drt, VPE_DRV_DRT_PC2TV);
	{
		/* a decoder's pictures: plain and compressed swapped, 16x2 not, the fd's swap on top; others as the fd says */
		static const struct { unsigned int fmt; int dec, fd, swap; } t[] = {
			{ VPE_BUF_YUV420_SP, 1, 0, 1 }, { VPE_BUF_YUV420_SCE, 1, 0, 1 },
			{ VPE_BUF_YUV420_16X2, 1, 0, 0 }, { VPE_BUF_YUV420_SP, 0, 0, 0 },
			{ VPE_BUF_YUV420_SCE, 0, 0, 0 }, { VPE_BUF_YUV420_16X2, 0, 1, 1 },
			{ VPE_BUF_YUV420_SP, 1, 1, 0 }, { VPE_BUF_YUV420_SCE, 1, 1, 0 },
			{ VPE_BUF_YUV420_16X2, 1, 1, 1 }, { VPE_BUF_YUV420_SP, 0, 1, 1 },
		};
		unsigned int k;

		for (k = 0; k < sizeof(t) / sizeof(t[0]); k++) {
			struct vpe_flow_job d = j;

			d.src_type = 0xff;
			d.src_fmt = t[k].fmt;
			d.from_dec = t[k].dec;
			st.uv_swap = t[k].fd;
			CHECK_EQ(vpe_flow_build(&d, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
			CHECK_EQ(c.in.uv_swap, t[k].swap);
		}
		st.uv_swap = 0;
	}
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.shp.en, 1);
	CHECK_EQ(c.shp.edge_weight_gain, 175);
	CHECK_EQ(c.mrnr.nr_strength_c, 9);
	st.yuv_range = VPE_RANGE_TV2PC;		/* the fd's setting wins */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.drt, VPE_DRV_DRT_TV2PC);
	vpe_fd_state_init(&st);

	/* flip and rotation together, bad sub ratio */
	props[8].value = 1 << 4 | 1;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), -1);
	props[8].value = 2;			/* rotate right */
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.rot, VPE_DRV_ROT_CW);
	props[8].value = 0;

	/* keep aspect ratio: 1920x1080 into 640x640 -> 640x360 centred */
	props[6].value = 640 << 16 | 640;
	props[10].value = 0x2000000 | 0x100 | 3 << 12;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.out[0].win.w, 640);
	CHECK_EQ(c.out[0].win.h, 360);
	CHECK_EQ(c.out[0].win.y, 180 + 140);
	CHECK_EQ(c.out[0].out_bg_sel, 3);
	props[6].value = 640 << 16 | 360;
	props[10].value = 0x2000000;

	/* the decoder's reduced copy: half size, its format in src_fmt [15:8] */
	props[0].value = 0x11 << 8 | 0x10;
	CHECK_EQ(j.from_dec, 0);
	n = add(n, VPE_PROP_SUB_YUV, 1);
	/* as kflow_videodec (and the vendor's) writes a 1/2 copy: 2 | 1 << 16 */
	n = add(n, VPE_PROP_SUB_YUV_FRAC, 1 << 16 | 2);
	in1.addr_pa = 0x09800000;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(j.sub_ratio, 128);
	CHECK_EQ(j.from_dec, 1);
	CHECK_EQ(vpe_flow_build(&j, &in0, &in1, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.y_addr, 0x09800000);
	CHECK_EQ(c.in.fmt, VPE_DRV_YUV420_SCE);
	CHECK_EQ(c.in.bg.w, 960);
	CHECK_EQ(c.in.bg.h, 544);
	CHECK_EQ(c.in.crop.w, 960);
	CHECK_EQ(c.in.crop.h, 540);
	/*
	 * The NBD80N36RA-KL-V3 1+5 split: a 1280x720 stream, its 640x360
	 * reduced copy (sub_bg_dim given), the whole picture as the window:
	 * the window goes into the copy as 640x360 (the vendor multiplies by
	 * sub_ratio / 256; dividing made it 2560x1440, refused by kdrv_vpe).
	 */
	{
		struct vpe_flow_job k = j;

		k.src_bg_w = 1280;
		k.src_bg_h = 720;
		k.src_x = 0;
		k.src_y = 0;
		k.src_w = 1280;
		k.src_h = 720;
		k.sub_bg_w = 640;
		k.sub_bg_h = 360;
		CHECK_EQ(vpe_flow_build(&k, &in0, &in1, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
		CHECK_EQ(c.in.bg.w, 640);
		CHECK_EQ(c.in.bg.h, 360);
		CHECK_EQ(c.in.crop.w, 640);
		CHECK_EQ(c.in.crop.h, 360);
		k.src_x = 320;			/* a window: (320,180 640x360) -> (160,90 320x180) */
		k.src_y = 180;
		k.src_w = 640;
		k.src_h = 360;
		CHECK_EQ(vpe_flow_build(&k, &in0, &in1, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
		CHECK_EQ(c.in.crop.x, 160);
		CHECK_EQ(c.in.crop.y, 90);
		CHECK_EQ(c.in.crop.w, 320);
		CHECK_EQ(c.in.crop.h, 180);
	}
	props[n - 1].value = 0;			/* den 0 */
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), -1);
	props[n - 1].id = 0;
	props[n - 2].id = 0;
	n -= 2;
	props[0].value = 0x10;

	/* fill: src_fmt 0, or no source buffer */
	props[0].value = 0;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.fmt, VPE_DRV_FMT_NONE);
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	props[0].value = 0x10;
	in0.addr_pa = 0;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.fmt, VPE_DRV_FMT_NONE);
	in0.addr_pa = 0x09600000;

	/* errors */
	props[0].value = 0x35;			/* MD buffer as a source */
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	props[0].value = 0x10;
	props[9].value = 0x13;			/* 16x2 is not an output */
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	props[9].value = 0x10;
	out0.addr_pa = 0;
	CHECK_EQ(vpe_flow_parse(props, 32, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	/* the property list ends at its size */
	CHECK_EQ(vpe_flow_parse(props, 2, &j, msg, sizeof(msg)), 0);
	CHECK_EQ(j.src_w, 0);
	(void)n;
}

static struct vpe_fd_state fds[2 * 4];

static void test_ctl(void)
{
	struct vpe_flow_ctx x;
	union {
		fd_en_info_t en;
		fd_sharpen_param_t shp;
		palette_config_t pal;
		fd_sca_yuv_range_t range;
		fd_sca_uv_swap_t uv;
		mask_param_t mp;
		mask_win_t mw;
		fd_pipe_mode_t pipe;
		sca_info_set_t sca;
		vpe_hw_info_t hw;
		pat_img_info_t pat;
		int32_t fd;
		uint8_t b[512];
	} a;
	int i;

	memset(&x, 0, sizeof(x));
	for (i = 0; i < 8; i++)
		vpe_fd_state_init(&fds[i]);
	x.fd = fds;
	x.chips = 1;
	x.engines = 2;
	x.minors = 4;
	vpe_flow_global_init(&x.g);
	x.stab = vpe_src_align_tab;
	x.sn = VPE_ARRAY_SIZE(vpe_src_align_tab);
	x.dtab = vpe_dst_align_tab;
	x.dn = VPE_ARRAY_SIZE(vpe_dst_align_tab);

	/* sharpen enable on engine 1 minor 3 */
	memset(&a, 0, sizeof(a));
	a.en.fd = EM_FD(TYPE_VPE, 0, 1, 3);
	a.en.enable = 5;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SHARPEN_ENABLE, &a), 0);
	CHECK_EQ(fds[7].shp_en, 1);
	CHECK_EQ(fds[7].used, 1);
	a.en.enable = 0;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_SHARPEN_ENABLE, &a), 0);
	CHECK_EQ(a.en.enable, 1);
	a.en.fd = EM_FD(TYPE_VPE, 0, 2, 0);	/* no engine 2 */
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SHARPEN_ENABLE, &a), -EINVAL);

	/* sharpen parameters: defaults, range check */
	memset(&a, 0, sizeof(a));
	a.shp.fd = FD(1);
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_SHARPEN_INFO, &a), 0);
	CHECK_EQ(a.shp.param.edge_weight_gain, 175);
	CHECK_EQ(a.shp.param.noise_curve[0], 50);
	a.shp.param.blend_inv_gamma = 129;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SHARPEN_INFO, &a), -EINVAL);
	a.shp.param.blend_inv_gamma = 100;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SHARPEN_INFO, &a), 0);
	CHECK_EQ(fds[1].shp.blend_inv_gamma, 100);
	a.fd = FD(1);
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SHARPEN_REL_FD, &a), 0);
	CHECK_EQ(fds[1].shp.blend_inv_gamma, 64);

	/* palette (global) */
	memset(&a, 0, sizeof(a));
	a.pal.idx = 6;
	a.pal.pal_config_y = 0xeb;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PALETTE_INFO, &a), 0);
	a.pal.pal_config_y = 0;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_PALETTE_INFO, &a), 0);
	CHECK_EQ(a.pal.pal_config_y, 0xeb);
	a.pal.idx = 8;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PALETTE_INFO, &a), -EINVAL);

	/* yuv range and uv swap */
	memset(&a, 0, sizeof(a));
	a.range.fd = FD(2);
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_SCA_YUV_RANGE, &a), 0);
	CHECK_EQ(a.range.yuv_range, VPE_RANGE_DISABLE);
	a.range.yuv_range = VPE_RANGE_MAXTYPE;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SCA_YUV_RANGE, &a), -EINVAL);
	a.uv.fd = FD(2);
	a.uv.uv_swap = 1;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SCA_UV_SWAP, &a), 0);
	CHECK_EQ(fds[2].uv_swap, 1);

	/* mask parameters (20 bytes, no bitmap) */
	memset(&a, 0, sizeof(a));
	a.mp.fd = FD(0);
	a.mp.mask_idx = 7;
	a.mp.alpha = 257;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_MASK_PARAM_INFO, &a), -EINVAL);
	a.mp.alpha = 256;
	a.mp.pal_sel = 2;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_MASK_PARAM_INFO, &a), 0);
	a.mp.mask_idx = 8;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_MASK_PARAM_INFO, &a), -EINVAL);
	memset(&a, 0, sizeof(a));
	a.mw.fd = FD(0);
	a.mw.mask_idx = 7;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_MASK_PARAM_INFO, &a), 0);
	CHECK_EQ(a.mp.alpha, 256);
	memset(&a, 0, sizeof(a));
	a.mw.fd = FD(0);
	a.mw.mask_idx = 3;
	a.mw.enable = 1;			/* four times (0, 0): stored disabled */
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_MASK_WIN_INFO, &a), 0);
	CHECK_EQ(fds[0].mask_win[3].enable, 0);
	a.mw.point[1].x = 64;
	a.mw.point[2].x = 64;
	a.mw.point[2].y = 64;
	a.mw.point[3].y = 64;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_MASK_WIN_INFO, &a), 0);
	CHECK_EQ(fds[0].mask_win[3].enable, 1);

	/* pipe mode */
	memset(&a, 0, sizeof(a));
	a.pipe.fd = FD(3);
	a.pipe.mode = 6;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PIPE_MODE, &a), -EINVAL);
	a.pipe.mode = 5;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PIPE_MODE, &a), 0);
	CHECK_EQ(fds[3].pipe_mode, 5);

	/* scaler table (global) */
	memset(&a, 0, sizeof(a));
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_SCA_INFO, &a), 0);
	CHECK_EQ(a.sca.sca_param[16].sca_ceffH[0], 6);
	a.sca.sca_param[0].sca_ceffV[3] = 60;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SCA_INFO, &a), 0);
	CHECK_EQ(x.g.sca.sca_param[0].sca_ceffV[3], 60);

	/* pattern image index */
	memset(&a, 0, sizeof(a));
	a.pat.index = 5;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PATTERN_IMAGE, &a), -EINVAL);

	/* buffers the engine reads must end below 4 GiB (its 32-bit DMA registers) */
	memset(&a, 0, sizeof(a));
	a.pat.index = 1;
	a.pat.buf_addr = 0xfff00000;
	a.pat.buf_size = 0x100000;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PATTERN_IMAGE, &a), 0);
	a.pat.buf_size = 0x100001;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PATTERN_IMAGE, &a), -EINVAL);
	memset(&a, 0, sizeof(a));
	a.pat.index = 1;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_PATTERN_IMAGE, &a), 0);	/* cleared again */
	{
		fd_tmnr_buf_info_t mb = { .fd = FD(2), .pbuf_addr = 0xfffff000, .pbuf_size = 0x2000 };
		fd_sca_buf_info_t wb = { .fd = FD(2), .pbuf_addr = 0xfffff000, .pbuf_size = 0x2000 };

		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_TMNR_MTN_BUF, &mb), -EINVAL);
		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SCA_WK_BUF, &wb), -EINVAL);
		mb.pbuf_size = wb.pbuf_size = 0x1000;
		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_TMNR_MTN_BUF, &mb), 0);
		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SCA_WK_BUF, &wb), 0);
		memset(&mb, 0, sizeof(mb));
		mb.fd = FD(2);
		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_TMNR_MTN_BUF, &mb), 0);
		CHECK_EQ(mb.pbuf_addr, 0xfffff000);
		CHECK_EQ(mb.pbuf_size, 0x1000);
		mb.pbuf_size = 0;
		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_TMNR_MTN_BUF, &mb), 0);	/* clears */
		memset(&wb, 0, sizeof(wb));
		wb.fd = FD(2);
		CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_SET_SCA_WK_BUF, &wb), 0);
	}

	/* hardware information */
	memset(&a, 0, sizeof(a));
	a.hw.src_fmt = 0x10;
	a.hw.dst_fmt = 0x11;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_HW_SPEC_INFO, &a), 0);
	CHECK_EQ(a.hw.src_valid, 1);
	CHECK_EQ(a.hw.dst_valid, 1);
	CHECK_EQ(a.hw.src.min_w, 64);
	CHECK_EQ(a.hw.src.max_h, 8192);
	CHECK_EQ(a.hw.src.bg_w, 16);
	CHECK_EQ(a.hw.src.w, 8);
	CHECK_EQ(a.hw.dst.bg_w, 32);
	CHECK_EQ(a.hw.dst.x, 32);
	CHECK_EQ(a.hw.dst.hole_w, 32);
	CHECK_EQ(a.hw.dst.max_w, 8192);
	a.hw.feature = VPE_FEATURE_ROT;
	a.hw.dst_fmt = 0x13;
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_HW_SPEC_INFO, &a), 0);
	CHECK_EQ(a.hw.src.max_w, 4096);
	CHECK_EQ(a.hw.dst_valid, 0);

	/* no handler: TMNR statistics */
	CHECK_EQ(vpe_flow_ctl(&x, VPE_IOC_GET_TMNR_STA_INFO, &a), -EINVAL);
	CHECK_EQ(vpe_flow_ctl(&x, _IOWR('x', 130, int *), &a), -EINVAL);
}

/* a rectangle's lines: every inside point is on the same side of all four */
static void test_mask_lines(void)
{
	mask_win_t w;
	struct vpe_drv_mask_line l[4];
	int i, px, py, side;

	memset(&w, 0, sizeof(w));
	/* given in any order */
	w.point[0].x = 300; w.point[0].y = 200;
	w.point[1].x = 100; w.point[1].y = 100;
	w.point[2].x = 300; w.point[2].y = 100;
	w.point[3].x = 100; w.point[3].y = 200;
	CHECK_EQ(vpe_mask_lines(&w, 256, l), 0);
	for (py = 50; py < 260; py += 10)
		for (px = 50; px < 360; px += 10) {
			int in = px > 100 && px < 300 && py > 100 && py < 200, all = 1, any = 0;

			for (i = 0; i < 4; i++) {
				long long v = (long long)l[i].a * px + (long long)l[i].b * py + l[i].c;

				side = v > 0 ? 1 : v < 0 ? -1 : 0;
				if (i == 0)
					any = side;
				all &= side == any && side != 0;
			}
			if (in)
				CHECK(all);
			else if (px < 100 || px > 300 || py < 100 || py > 200)
				CHECK(!all);
		}
	/*
	 * the first line runs from the leftmost point (the first of the two at
	 * x 100: (100, 100)) to the one of smallest slope from it, (300, 100)
	 */
	CHECK_EQ(l[0].a, 0);
	CHECK_EQ(l[0].b, 300 - 100);
	CHECK_EQ(l[0].c, 100 * 100 - 100 * 300);
	CHECK_EQ(l[1].a, 100 - 200);		/* (300, 100) -> (300, 200) */
	CHECK_EQ(l[0].outside, 0);
	/* a quadrilateral that crosses itself sorts into a convex one; a bow-tie can't be made */
	w.point[3].x = 200; w.point[3].y = 150;	/* inside the triangle of the others */
	CHECK_EQ(vpe_mask_lines(&w, 256, l), -1);
	w.point[3].x = 300; w.point[3].y = 100;	/* a repeated point */
	CHECK_EQ(vpe_mask_lines(&w, 256, l), -1);
	/* halved for the decoder's reduced copy */
	w.point[3].x = 100; w.point[3].y = 200;
	w.mask_area = VPE_MASK_OUTSIDE;
	CHECK_EQ(vpe_mask_lines(&w, 128, l), 0);	/* sub_ratio 128: a 1/2 copy */
	CHECK_EQ(l[0].b, 150 - 50);
	CHECK_EQ(l[0].outside, 1);
}

static void test_iq_jobs(void)
{
	struct vpe_flow_global g;
	struct vpe_fd_state st;
	struct video_buf_t in0, out0;
	struct vpe_drv_job_cfg c;
	struct vpe_flow_job j;
	char msg[128];

	vpe_flow_global_init(&g);
	vpe_fd_state_init(&st);
	memset(&in0, 0, sizeof(in0));
	memset(&out0, 0, sizeof(out0));
	in0.addr_pa = 0x09600000;
	out0.addr_pa = 0x09a00000;
	in0.size = out0.size = 1920 * 1088 * 2;
	memset(&j, 0, sizeof(j));
	j.src_fmt = 0x10;
	j.src_bg_w = 1920;
	j.src_bg_h = 1088;
	j.src_h = 1080;
	j.dst_fmt = 0x10;
	j.dst_bg_w = 1920;
	j.dst_bg_h = 1080;
	j.dst_w = 960;
	j.dst_h = 540;
	j.src_type = 2;
	j.yuv_range = -1;
	j.sub_ratio = 256;

	/* TMNR: no motion buffer, no TMNR */
	st.tmnr_en = 1;
	st.tmnr.nr_str_y_3d = 12;
	st.tmnr.y_base[2] = 500;
	st.tmnr.err_compensate = 1;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.tmnr.en, 0);
	st.tmnr_buf.pbuf_addr = 0x09f00000;
	st.tmnr_buf.pbuf_size = 0x10000;
	st.tmnr_map.map_en = 1;
	st.tmnr_map.map_idx = 1;
	/* first frame: the source is the reference, no temporal strength */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.tmnr.en, 1);
	CHECK_EQ(c.tmnr.src_as_ref, 1);
	CHECK_EQ(c.tmnr.out_spec_filter, 3);
	CHECK_EQ(c.tmnr.nr_str_y_3d, 0);
	CHECK_EQ(c.tmnr.mtn_addr, 0x09f00000);
	CHECK_EQ(c.tmnr.y_base[2], 500);
	CHECK_EQ(c.tmnr.ycc_comp_mode, 1);
	CHECK_EQ(c.tmnr.map_en, 1);
	CHECK_EQ(c.tmnr.map_ch, 1);
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	/* the module keeps the source as the next reference */
	st.ref_pa = 0x09500000;
	st.ref_bg_w = 1920;
	st.ref_bg_h = 1088;
	st.ref_fmt = VPE_DRV_YUV420_SP;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.tmnr.src_as_ref, 0);
	CHECK_EQ(c.tmnr.refr_addr, 0x09500000);
	CHECK_EQ(c.tmnr.nr_str_y_3d, 12);
	st.ref_bg_h = 720;			/* another geometry: start again */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.tmnr.src_as_ref, 1);

	/* masks from the fd's windows and parameters */
	st.mask_win[1].enable = 1;
	st.mask_win[1].mask_area = VPE_MASK_INSIDE;
	st.mask_win[1].point[0].x = 10; st.mask_win[1].point[0].y = 10;
	st.mask_win[1].point[1].x = 90; st.mask_win[1].point[1].y = 10;
	st.mask_win[1].point[2].x = 90; st.mask_win[1].point[2].y = 90;
	st.mask_win[1].point[3].x = 10; st.mask_win[1].point[3].y = 90;
	st.mask_param[1].alpha = 200;
	st.mask_param[1].pal_sel = 4;
	st.mask_param[1].mosaic_en = 1;
	st.mosaic.mosaic_blkw = 16;
	st.mosaic.mosaic_blkh = 16;
	st.mask_win[2].enable = 1;		/* all points 0: not a quadrilateral */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	/* frames past their buffers (whole planes: 1920x1088 4:2:0 in, 1920x1080 out) */
	in0.size = 1920 * 1088 * 3 / 2 - 1;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	in0.size = 1920 * 1088 * 3 / 2;
	out0.size = 1920 * 1080 * 3 / 2 - 1;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	out0.size = 1920 * 1080 * 3 / 2;
	out0.addr_pa = 0xfff00000u;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	out0.addr_pa = 0x09a00000;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.mask.win[1].en, 1);
	CHECK_EQ(c.mask.win[1].alpha, 200);
	CHECK_EQ(c.mask.win[1].pal_sel, 4);
	CHECK_EQ(c.mask.win[1].mosaic_en, 1);
	CHECK_EQ(c.mask.mosaic_blk_w, 16);
	CHECK_EQ(c.mask.win[2].en, 0);
	CHECK_EQ(c.mask.win[0].en, 0);

	/* a pattern image replaces source and window; no TMNR, no mask */
	g.pat_img[2].type = 0x10;
	g.pat_img[2].buf_addr = 0x09c00000;
	g.pat_img[2].width = 640;
	g.pat_img[2].height = 360;
	st.pat_sel.index = 2;
	st.pat_sel.x = 50;
	st.pat_sel.y = 0;
	st.pat_sel.w = 50;
	st.pat_sel.h = 25;
	st.pat_sel.bg_color_sel = 3;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.y_addr, 0x09c00000);
	CHECK_EQ(c.in.bg.w, 640);
	CHECK_EQ(c.in.crop.h, 360);
	CHECK_EQ(c.out[0].win.x, 960);
	CHECK_EQ(c.out[0].win.w, 960);
	CHECK_EQ(c.out[0].win.h, 270);
	CHECK_EQ(c.out[0].out_bg_sel, 3);
	CHECK_EQ(c.tmnr.en, 0);
	CHECK_EQ(c.mask.win[1].en, 0);
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	st.pat_sel.crop_en = VPE_PATTERN_CROP_ENABLE;
	st.pat_sel.crop_x = 64;
	st.pat_sel.crop_w = 320;
	st.pat_sel.crop_h = 180;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.crop.x, 64);
	CHECK_EQ(c.in.crop.w, 320);
	g.pat_img[2].buf_size = 640 * 360 * 3 / 2 - 1;	/* a size given: checked */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	g.pat_img[2].buf_size = 640 * 360 * 3 / 2;
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	st.pat_sel.h = 3;			/* 32 lines: too small */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), -1);
	g.pat_img[2].buf_addr = 0;		/* no image: the job as it is */
	CHECK_EQ(vpe_flow_build(&j, &in0, NULL, &out0, &st, &g, &c, msg, sizeof(msg)), 0);
	CHECK_EQ(c.in.y_addr, 0x09600000);
}

/* the 4 GiB limit of the engines' 32-bit address registers, without a wrapping sum */
static void test_pa_ok(void)
{
	CHECK(vpe_pa_ok(0, 0x100000000ull));
	CHECK(vpe_pa_ok(0xfffff000ull, 0x1000));
	CHECK(!vpe_pa_ok(0xfffff000ull, 0x1001));
	CHECK(!vpe_pa_ok(0x100000000ull, 1));
	CHECK(vpe_pa_ok(0x100000000ull, 0));
	/* a full-width base whose end wraps to a small number */
	CHECK(!vpe_pa_ok(0xfffffffffffff000ull, 0x2000));
	CHECK(!vpe_pa_ok(0x1000, 0xffffffffffffff00ull));
	CHECK(nvt_pa32_ok(0x20000000, 0x1000) && !nvt_pa32_ok(~0ull, 2));
}

int main(void)
{
	test_pa_ok();
	test_mask_lines();
	test_iq_jobs();
	test_abi();
	test_job();
	test_ctl();
	TEST_DONE();
}
