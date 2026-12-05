// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-vout: the display controls of hd_videoout, call by call, with every
 * result printed ("R <call> = <result> <values>"), so that two HDAL
 * libraries can be compared on the same board: set-up of both displays
 * (LCD310 HDMI, LCD210 CVBS), SYSCAPS, MODE, DEV_CONFIG, the FB_* controls
 * of each plane, EDID, CLEAR_WIN with and without a running display, and
 * the parameters NA51103 does not have (write-back, HDMI ability, ...).
 *
 *   hdal-vout [-i] [-m] [-v]
 *
 *   -i   lay the memory pools first (as a board's module_init does)
 *   -m   also change modes: display 1 to PAL and back, display 0 to 720p and back
 *   -v   also the virtual displays (devices 2..5): open, SYSCAPS, MODE, FB_FMT,
 *        FB_DIM, CLEAR_WIN, a push and a pull of a frame on device 2
 *
 * Only the public API is used: the same source builds against any HDAL.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "hdal.h"

#define KB	1024u
#define R(what, r, fmt, ...)	printf("R %-34s = %d" fmt "\n", what, (int)(r), ##__VA_ARGS__)

static const struct {
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 kb;
} pools[] = {
	{ HD_COMMON_MEM_COMMON_POOL, 6120 },
	{ HD_COMMON_MEM_DISP0_IN_POOL, 8160 },
	{ HD_COMMON_MEM_DISP0_FB_POOL, 8160 },
	{ HD_COMMON_MEM_DISP1_IN_POOL, 2440 },
	{ HD_COMMON_MEM_DISP1_FB_POOL, 1700 },
	{ HD_COMMON_MEM_USER_BLK, 8192 },
};

struct nvtmem_hdal_base {
	uintptr_t ddr_id[8];
	uintptr_t base[8];
	unsigned long size[8];
};
#define NVTMEM_GET_DTS_HDAL_BASE	_IOR('M', 8, struct nvtmem_hdal_base)

static int init_pools(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	struct nvtmem_hdal_base hb;
	UINTPTR next;
	unsigned int i;
	HD_RESULT r;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, &hb) < 0) {
		printf("hdal-vout: no HDAL memory base: %s\n", strerror(errno));
		return -1;
	}
	close(fd);
	memset(&cfg, 0, sizeof(cfg));
	next = hb.base[0];
	for (i = 0; i < sizeof(pools) / sizeof(pools[0]); i++) {
		cfg.pool_info[i].type = pools[i].type;
		cfg.pool_info[i].blk_size = ALIGN_CEIL(pools[i].kb * KB, 4096);
		cfg.pool_info[i].blk_cnt = 1;
		cfg.pool_info[i].ddr_id = DDR_ID0;
		cfg.pool_info[i].start_addr = next;
		next += cfg.pool_info[i].blk_size;
	}
	r = hd_common_mem_init(&cfg);
	R("hd_common_mem_init", r, "");
	return r == HD_OK ? 0 : -1;
}

static UINTPTR pool_addr(HD_COMMON_MEM_POOL_TYPE t)
{
	HD_COMMON_MEM_POOL_INFO p;

	memset(&p, 0, sizeof(p));
	p.type = t;
	p.ddr_id = DDR_ID0;
	return hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &p) == HD_OK ? p.start_addr : 0;
}

static void print_mode(const char *what, HD_PATH_ID c)
{
	HD_VIDEOOUT_MODE m;
	HD_RESULT r;

	memset(&m, 0xee, sizeof(m));
	r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_MODE, &m);
	R(what, r, " type %d in_dim %d mode %#x", (int)m.output_type, (int)m.input_dim, (unsigned)m.output_mode.hdmi);
}

static void print_caps(const char *what, HD_PATH_ID c)
{
	HD_VIDEOOUT_SYSCAPS s;
	HD_RESULT r;

	memset(&s, 0, sizeof(s));
	r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_SYSCAPS, &s);
	R(what, r, " dev %#x chip %u in %u out %u caps %#x out_caps %#x output %ux%u input %ux%u fps %u stamp %u/%#x mask %u/%#x",
	  (unsigned)s.dev_id, (unsigned)s.chip_id, (unsigned)s.max_in_count, (unsigned)s.max_out_count,
	  (unsigned)s.dev_caps, (unsigned)s.out_caps[0], (unsigned)s.output_dim.w, (unsigned)s.output_dim.h,
	  (unsigned)s.input_dim.w, (unsigned)s.input_dim.h, (unsigned)s.fps, (unsigned)s.max_out_stamp,
	  (unsigned)s.max_out_stamp_ex, (unsigned)s.max_out_mask, (unsigned)s.max_out_mask_ex);
}

static void print_dev_config(const char *what, HD_PATH_ID c)
{
	HD_VIDEOOUT_DEV_CONFIG d;
	HD_VIDEOOUT_DEVNVR_CONFIG *n = &d.devnvr_cfg;
	HD_RESULT r;

	memset(&d, 0, sizeof(d));
	r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_DEV_CONFIG, &d);
	R(what, r, " type %d in_dim %d mode %#x homology %#x chip_state %d p0 %dx%d/%d @%#lx+%#x p1 %dx%d/%d p2 %dx%d/%d",
	  (int)n->mode.output_type, (int)n->mode.input_dim, (unsigned)n->mode.output_mode.hdmi, n->homology,
	  n->chip_state, n->plane[0].max_w, n->plane[0].max_h, n->plane[0].max_bpp,
	  (unsigned long)n->plane[0].buf_paddr, n->plane[0].buf_len, n->plane[1].max_w, n->plane[1].max_h,
	  n->plane[1].max_bpp, n->plane[2].max_w, n->plane[2].max_h, n->plane[2].max_bpp);
}

static void print_fbs(unsigned int d, HD_PATH_ID c)
{
	char what[48];
	unsigned int fb;

	for (fb = 0; fb < 3; fb++) {
		HD_FB_FMT f = { .fb_id = fb };
		HD_FB_ENABLE e = { .fb_id = fb };
		HD_FB_ATTR a = { .fb_id = fb };
		HD_FB_DIM m = { .fb_id = fb };
		HD_RESULT r;

		r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_FB_FMT, &f);
		snprintf(what, sizeof(what), "get FB_FMT %u.%u", d, fb);
		R(what, r, " fmt %#x", (unsigned)f.fmt);
		e.enable = 0xee;
		r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_FB_ENABLE, &e);
		snprintf(what, sizeof(what), "get FB_ENABLE %u.%u", d, fb);
		R(what, r, " enable %u", (unsigned)e.enable);
		r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_FB_ATTR, &a);
		snprintf(what, sizeof(what), "get FB_ATTR %u.%u", d, fb);
		R(what, r, " blend %u a1555 %u ckey %u %u/%u/%u", a.alpha_blend, a.alpha_1555, (unsigned)a.colorkey_en,
		  a.r_ckey, a.g_ckey, a.b_ckey);
		r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_FB_DIM, &m);
		snprintf(what, sizeof(what), "get FB_DIM %u.%u", d, fb);
		R(what, r, " in %ux%u out %u,%u %ux%u", (unsigned)m.input_dim.w, (unsigned)m.input_dim.h,
		  (unsigned)m.output_rect.x, (unsigned)m.output_rect.y, (unsigned)m.output_rect.w,
		  (unsigned)m.output_rect.h);
	}
}

static HD_RESULT dev_config(unsigned int d, HD_PATH_ID c)
{
	HD_VIDEOOUT_DEV_CONFIG dev;
	HD_VIDEOOUT_DEVNVR_CONFIG *n = &dev.devnvr_cfg;
	UINTPTR in = pool_addr(d ? HD_COMMON_MEM_DISP1_IN_POOL : HD_COMMON_MEM_DISP0_IN_POOL);
	UINTPTR fb = pool_addr(d ? HD_COMMON_MEM_DISP1_FB_POOL : HD_COMMON_MEM_DISP0_FB_POOL);
	unsigned int w = d ? 720 : 1920, h = d ? 480 : 1080, p;
	HD_RESULT r;

	memset(&dev, 0, sizeof(dev));
	if (d) {
		n->mode.output_type = HD_COMMON_VIDEO_OUT_CVBS;
		n->mode.input_dim = HD_VIDEOOUT_IN_720x480;
		n->mode.output_mode.cvbs = HD_VIDEOOUT_CVBS_NTSC;
	} else {
		n->mode.output_type = HD_COMMON_VIDEO_OUT_HDMI;
		n->mode.input_dim = HD_VIDEOOUT_IN_1920x1080;
		n->mode.output_mode.hdmi = HD_VIDEOOUT_HDMI_1920X1080P60;
		n->homology = 1 << HD_COMMON_VIDEO_OUT_VGA;
	}
	n->chip_state = 1;
	for (p = 0; p < 3; p++) {
		unsigned int bpp = p == 0 ? (d ? 16 : 12) : p == 1 ? 16 : 8;
		UINT32 len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16) * bpp / 8, 4096);

		n->plane[p].max_w = p == 2 && !d ? 64 : w;
		n->plane[p].max_h = p == 2 && !d ? 64 : h;
		n->plane[p].max_bpp = bpp;
		n->plane[p].ddr_id = DDR_ID0;
		n->plane[p].buf_paddr = p ? fb : in;
		n->plane[p].buf_len = p == 2 && !d ? 4096 : len;
		if (p)
			fb += n->plane[p].buf_len;
	}
	r = hd_videoout_set(c, HD_VIDEOOUT_PARAM_DEV_CONFIG, &dev);
	R(d ? "set DEV_CONFIG 1 (CVBS NTSC)" : "set DEV_CONFIG 0 (HDMI 1080p60)", r, " homology now %#x", n->homology);
	return r;
}

static void edid(HD_PATH_ID c, unsigned int d, unsigned int type)
{
	UINT32 vic[32];
	UINT8 data[256];
	HD_VIDEOOUT_EDID_DATA e;
	char what[48];
	HD_RESULT r;
	unsigned int i, sum = 0;

	memset(&e, 0, sizeof(e));
	memset(vic, 0, sizeof(vic));
	memset(data, 0, sizeof(data));
	e.p_video_id = vic;
	e.video_id_len = 32;
	e.p_edid_data = data;
	e.edid_data_len = type == HD_COMMON_VIDEO_OUT_VGA ? 128 : sizeof(data);
	e.interface_id = type;
	r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_EDID_DATA, &e);
	for (i = 0; i < sizeof(data); i++)
		sum += data[i] * (i + 1);
	snprintf(what, sizeof(what), "get EDID %u %s", d, type == HD_COMMON_VIDEO_OUT_VGA ? "VGA" : "HDMI");
	R(what, r, " edid %u bytes (%02x%02x%02x%02x.. sum %u) vics %u: %u %u %u %u %u %u", (unsigned)e.edid_data_len,
	  data[0], data[1], data[2], data[3], sum, (unsigned)e.video_id_len, (unsigned)vic[0], (unsigned)vic[1],
	  (unsigned)vic[2], (unsigned)vic[3], (unsigned)vic[4], (unsigned)vic[5]);
}

static void clear_win(HD_PATH_ID c, unsigned int d, void *va, CLEAR_WINDOW_MODE mode);

/* -v: a virtual display (device dev >= 2), call by call */
static void virtual_display(unsigned int dev, void *cva)
{
	HD_PATH_ID c = 0, in = 0;
	HD_FB_FMT ff;
	HD_FB_DIM fd;
	HD_VIDEOOUT_MODE m;
	HD_VIDEO_FRAME f;
	HD_COMMON_MEM_VB_BLK blk;
	char what[48];
	HD_RESULT r;

	r = hd_videoout_open(0, HD_VIDEOOUT_CTRL(dev), &c);
	snprintf(what, sizeof(what), "open ctrl %u", dev);
	R(what, r, " path %#x", (unsigned)c);
	if (r != HD_OK)
		return;
	snprintf(what, sizeof(what), "get SYSCAPS %u", dev);
	print_caps(what, c);
	snprintf(what, sizeof(what), "get MODE %u", dev);
	print_mode(what, c);
	memset(&m, 0, sizeof(m));
	m.output_type = HD_COMMON_VIDEO_OUT_HDMI;
	m.input_dim = HD_VIDEOOUT_IN_1280x720;
	m.output_mode.hdmi = HD_VIDEOOUT_HDMI_1280X720P60;
	r = hd_videoout_set(c, HD_VIDEOOUT_PARAM_MODE, &m);
	snprintf(what, sizeof(what), "set MODE %u 720p", dev);
	R(what, r, "");
	memset(&ff, 0, sizeof(ff));
	ff.fb_id = HD_FB0;
	ff.fmt = HD_VIDEO_PXLFMT_YUV420;
	r = hd_videoout_set(c, HD_VIDEOOUT_PARAM_FB_FMT, &ff);
	snprintf(what, sizeof(what), "set FB_FMT %u.0 YUV420", dev);
	R(what, r, "");
	memset(&ff, 0, sizeof(ff));
	r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_FB_FMT, &ff);
	snprintf(what, sizeof(what), "get FB_FMT %u.0", dev);
	R(what, r, " fmt %#x", (unsigned)ff.fmt);
	memset(&fd, 0, sizeof(fd));
	fd.fb_id = HD_FB0;
	fd.input_dim.w = 640;
	fd.input_dim.h = 352;
	fd.output_rect.w = 640;
	fd.output_rect.h = 352;
	r = hd_videoout_set(c, HD_VIDEOOUT_PARAM_FB_DIM, &fd);
	snprintf(what, sizeof(what), "set FB_DIM %u.0 640x352", dev);
	R(what, r, "");
	memset(&fd, 0, sizeof(fd));
	r = hd_videoout_get(c, HD_VIDEOOUT_PARAM_FB_DIM, &fd);
	snprintf(what, sizeof(what), "get FB_DIM %u.0", dev);
	R(what, r, " in %ux%u out %d,%d %ux%u", (unsigned)fd.input_dim.w, (unsigned)fd.input_dim.h,
	  (int)fd.output_rect.x, (int)fd.output_rect.y, (unsigned)fd.output_rect.w,
	  (unsigned)fd.output_rect.h);
	snprintf(what, sizeof(what), "get MODE %u (after)", dev);
	print_mode(what, c);
	clear_win(c, dev, cva, HD_ACTIVE_BY_APPLY);
	clear_win(c, dev, cva, HD_ACTIVE_IMMEDIATELY);
	r = hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, 0), &in);
	snprintf(what, sizeof(what), "open in %u.0", dev);
	R(what, r, " path %#x", (unsigned)in);
	blk = hd_common_mem_get_block(HD_COMMON_MEM_COMMON_POOL, 640 * 352 * 3 / 2, DDR_ID0);
	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.dim.w = 640;
	f.dim.h = 352;
	f.ddr_id = DDR_ID0;
	f.phy_addr[0] = hd_common_mem_blk2pa(blk);
	f.phy_addr[1] = f.phy_addr[0] + 640 * 352;
	f.loff[0] = f.loff[1] = 640;
	f.blk = blk;
	r = in && blk != HD_COMMON_MEM_VB_INVALID_BLK ? hd_videoout_push_in_buf(in, &f, NULL, 500) : -1;
	snprintf(what, sizeof(what), "push_in_buf %u.0", dev);
	R(what, r, "");
	memset(&f, 0, sizeof(f));
	r = in ? hd_videoout_pull_out_buf(in, &f, 500) : -1;
	snprintf(what, sizeof(what), "pull_out_buf %u.0", dev);
	R(what, r, " pa %s", f.phy_addr[0] ? "set" : "0");
	if (r == HD_OK) {
		r = hd_videoout_release_out_buf(in, &f);
		snprintf(what, sizeof(what), "release_out_buf %u.0", dev);
		R(what, r, "");
	}
	if (blk != HD_COMMON_MEM_VB_INVALID_BLK)
		hd_common_mem_release_block(blk);
	if (in) {
		r = hd_videoout_close(in);
		snprintf(what, sizeof(what), "close in %u.0", dev);
		R(what, r, "");
	}
	r = hd_videoout_close(c);
	snprintf(what, sizeof(what), "close ctrl %u", dev);
	R(what, r, "");
}

static void clear_win(HD_PATH_ID c, unsigned int d, void *va, CLEAR_WINDOW_MODE mode)
{
	HD_VIDEOOUT_CLEAR_WIN cw;
	char what[48];
	HD_RESULT r;

	memset(&cw, 0, sizeof(cw));
	cw.input_dim.w = 320;
	cw.input_dim.h = 180;
	cw.in_fmt = HD_VIDEO_PXLFMT_YUV420;
	cw.buf = va;
	cw.output_rect.x = 32;
	cw.output_rect.y = 32;
	cw.output_rect.w = 320;
	cw.output_rect.h = 180;
	cw.mode = mode;
	r = hd_videoout_set(c, HD_VIDEOOUT_PARAM_CLEAR_WIN, &cw);
	snprintf(what, sizeof(what), "set CLEAR_WIN %u mode %d", d, (int)mode);
	R(what, r, "");
}

int main(int argc, char **argv)
{
	HD_PATH_ID ctrl[2], in1;
	HD_RESULT r;
	int c, init = 0, modes = 0, virt = 0;
	unsigned int d;
	UINTPTR cpa = 0;
	void *cva = NULL;

	while ((c = getopt(argc, argv, "imv")) != -1) {
		if (c == 'i')
			init = 1;
		else if (c == 'm')
			modes = 1;
		else if (c == 'v')
			virt = 1;
		else {
			printf("usage: hdal-vout [-i] [-m] [-v]\n");
			return 2;
		}
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	r = hd_common_init(1);
	R("hd_common_init", r, "");
	if (r != HD_OK)
		return 1;
	if (init && init_pools() < 0)
		return 1;
	r = hd_videoout_init();
	R("hd_videoout_init", r, "");
	for (d = 0; d < 2; d++) {
		r = hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(d), &ctrl[d]);
		R(d ? "open ctrl 1" : "open ctrl 0", r, " path %#x", (unsigned)ctrl[d]);
	}
	{
		HD_DEVCOUNT n = { 0 };

		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_DEVCOUNT, &n);
		R("get DEVCOUNT", r, " %u", (unsigned)n.max_dev_count);
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_DEVCOUNT, &n);
		R("set DEVCOUNT", r, "");
	}
	/* display 1 before its set-up */
	print_mode("get MODE 1 (before set-up)", ctrl[1]);
	{
		HD_FB_FMT f = { .fb_id = HD_FB0 };

		r = hd_videoout_get(ctrl[1], HD_VIDEOOUT_PARAM_FB_FMT, &f);
		R("get FB_FMT 1.0 (before set-up)", r, "");
	}
	for (d = 0; d < 2; d++)
		dev_config(d, ctrl[d]);
	dev_config(1, ctrl[1]);		/* a second time: refused */
	/* reopen: the control paths of displays set up now get their slots */
	for (d = 0; d < 2; d++) {
		hd_videoout_close(ctrl[d]);
		r = hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(d), &ctrl[d]);
		R(d ? "reopen ctrl 1" : "reopen ctrl 0", r, "");
	}
	for (d = 0; d < 2; d++) {
		char what[48];

		snprintf(what, sizeof(what), "get SYSCAPS %u", d);
		print_caps(what, ctrl[d]);
		snprintf(what, sizeof(what), "get MODE %u", d);
		print_mode(what, ctrl[d]);
		snprintf(what, sizeof(what), "get DEV_CONFIG %u", d);
		print_dev_config(what, ctrl[d]);
		print_fbs(d, ctrl[d]);
	}

	/* LCD210 planes: formats, enables, attributes, scaling */
	{
		static const UINT32 fmts[] = {
			HD_VIDEO_PXLFMT_YUV422_ONE, HD_VIDEO_PXLFMT_ARGB1555, HD_VIDEO_PXLFMT_RGB565, HD_VIDEO_PXLFMT_I8,
			HD_VIDEO_PXLFMT_ARGB8888, HD_VIDEO_PXLFMT_YUV420, HD_VIDEO_PXLFMT_I4, HD_VIDEO_PXLFMT_RGB888_RLE,
		};
		static const struct { unsigned int fb; UINT32 fmt; } fin[] = {
			{ 0, HD_VIDEO_PXLFMT_YUV422_ONE }, { 1, HD_VIDEO_PXLFMT_ARGB1555 }, { 2, HD_VIDEO_PXLFMT_I8 },
		};
		unsigned int fb, i;
		char what[48];

		for (fb = 0; fb < 3; fb++)
			for (i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
				HD_FB_FMT f = { .fb_id = fb, .fmt = fmts[i] };

				r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_FMT, &f);
				snprintf(what, sizeof(what), "set FB_FMT 1.%u %#x", fb, (unsigned)fmts[i]);
				R(what, r, "");
			}
		for (i = 0; i < 3; i++) {
			HD_FB_FMT f = { .fb_id = fin[i].fb, .fmt = fin[i].fmt };

			r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_FMT, &f);
			snprintf(what, sizeof(what), "set FB_FMT 1.%u %#x", fin[i].fb, (unsigned)fin[i].fmt);
			R(what, r, "");
		}
		for (fb = 0; fb < 3; fb++) {
			HD_FB_ENABLE e = { .fb_id = fb, .enable = 1 };
			HD_FB_ATTR a = { .fb_id = fb, .alpha_blend = 0x80 + fb, .alpha_1555 = 0x40, .colorkey_en = 1,
					 .r_ckey = 1 + fb, .g_ckey = 2, .b_ckey = 3 };
			HD_FB_DIM m = { .fb_id = fb, .input_dim = { 720, 480 }, .output_rect = { 0, 0, 720, 480 } };

			r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_ENABLE, &e);
			snprintf(what, sizeof(what), "set FB_ENABLE 1.%u 1", fb);
			R(what, r, "");
			e.enable = 2;
			r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_ENABLE, &e);
			snprintf(what, sizeof(what), "set FB_ENABLE 1.%u 2", fb);
			R(what, r, "");
			e.enable = fb == 0;
			r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_ENABLE, &e);
			snprintf(what, sizeof(what), "set FB_ENABLE 1.%u %u", fb, fb == 0);
			R(what, r, "");
			r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_ATTR, &a);
			snprintf(what, sizeof(what), "set FB_ATTR 1.%u", fb);
			R(what, r, "");
			r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_FB_DIM, &m);
			snprintf(what, sizeof(what), "set FB_DIM 1.%u", fb);
			R(what, r, "");
		}
		print_fbs(1, ctrl[1]);
		/* the GUI of display 0: attributes and its colour key read back */
		{
			HD_FB_ATTR a = { .fb_id = HD_FB1, .alpha_blend = 0xc0, .alpha_1555 = 0x20, .colorkey_en = 1,
					 .r_ckey = 9, .g_ckey = 8, .b_ckey = 7 };

			r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_FB_ATTR, &a);
			R("set FB_ATTR 0.1", r, "");
			print_fbs(0, ctrl[0]);
		}
	}

	/* what NA51103 has not */
	{
		HD_VIDEO_FRAME wb;
		HD_VIDEOOUT_HDMI_ABILITY ab;
		HD_FB_LAYER_ORDER lo = { HD_FB1, 1 };
		HD_VIDEOOUT_FUNC_CONFIG fc = { 0, 0 };
		HD_FB_PALETTE_TBL pt;

		memset(&wb, 0, sizeof(wb));
		memset(&ab, 0, sizeof(ab));
		memset(&pt, 0, sizeof(pt));
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &wb);
		R("get WRITEBACK_BUF 0", r, "");
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &wb);
		R("set WRITEBACK_BUF 0", r, "");
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_HDMI_ABILITY, &ab);
		R("get HDMI_ABILITY 0", r, " len %u", (unsigned)ab.len);
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_FB_LAYER_ORDER, &lo);
		R("get FB_LAYER_ORDER 0", r, "");
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_FB_LAYER_ORDER, &lo);
		R("set FB_LAYER_ORDER 0", r, "");
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_FUNC_CONFIG, &fc);
		R("get FUNC_CONFIG 0", r, "");
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_FB_PALETTE_TABLE, &pt);
		R("set FB_PALETTE_TABLE 0", r, "");
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_FB_PALETTE_TABLE, &pt);
		R("get FB_PALETTE_TABLE 0", r, "");
		r = hd_videoout_get(ctrl[1], HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &wb);
		R("get WRITEBACK_BUF 1", r, "");
	}
	/* a display's output bound on (a display is the end of a line) */
	r = hd_videoout_open(HD_VIDEOOUT_IN(1, 0), HD_VIDEOOUT_OUT(1, 0), &in1);
	R("open in 1.0", r, " path %#x", (unsigned)in1);
	r = hd_videoout_bind(HD_VIDEOOUT_OUT(1, 0), HD_VIDEOENC_IN(0, 0));
	R("bind videoout 1 out -> videoenc in", r, "");
	r = hd_videoout_unbind(HD_VIDEOOUT_OUT(1, 0));
	R("unbind videoout 1 out", r, "");
	r = hd_videoout_close(in1);
	R("close in 1.0", r, "");

	/* EDID */
	for (d = 0; d < 2; d++) {
		edid(ctrl[d], d, HD_COMMON_VIDEO_OUT_HDMI);
		edid(ctrl[d], d, HD_COMMON_VIDEO_OUT_VGA);
	}
	{
		HD_VIDEOOUT_EDID_DATA e;

		memset(&e, 0, sizeof(e));
		e.edid_data_len = 16;
		e.interface_id = HD_COMMON_VIDEO_OUT_HDMI;
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_EDID_DATA, &e);
		R("get EDID 0 (no buffer)", r, "");
		e.edid_data_len = 0;
		e.interface_id = HD_COMMON_VIDEO_OUT_CVBS;
		r = hd_videoout_get(ctrl[0], HD_VIDEOOUT_PARAM_EDID_DATA, &e);
		R("get EDID 0 (CVBS)", r, "");
	}

	/* CLEAR_WIN, no line running: each display, both modes; then a mode change waits for it */
	if (hd_common_mem_alloc((CHAR *)"clearwin", &cpa, &cva, 320 * 180 * 3 / 2, DDR_ID0) == HD_OK) {
		memset(cva, 81, 320 * 180);
		memset((char *)cva + 320 * 180, 128, 320 * 180 / 2);
		hd_common_mem_flush_cache(cva, 320 * 180 * 3 / 2);
		for (d = 0; d < 2; d++) {
			clear_win(ctrl[d], d, cva, HD_ACTIVE_IMMEDIATELY);
			clear_win(ctrl[d], d, cva, HD_ACTIVE_BY_APPLY);
		}
	} else {
		R("hd_common_mem_alloc(clearwin)", -1, "");
	}
	if (modes) {
		HD_VIDEOOUT_MODE m;

		memset(&m, 0, sizeof(m));
		m.output_type = HD_COMMON_VIDEO_OUT_CVBS;
		m.input_dim = HD_VIDEOOUT_IN_720x576;
		m.output_mode.cvbs = HD_VIDEOOUT_CVBS_PAL;
		r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 1 PAL", r, "");
		print_mode("get MODE 1", ctrl[1]);
		print_caps("get SYSCAPS 1", ctrl[1]);
		m.input_dim = HD_VIDEOOUT_IN_720x480;
		m.output_mode.cvbs = HD_VIDEOOUT_CVBS_NTSC;
		r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 1 NTSC", r, "");
		r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 1 NTSC (again)", r, "");
		print_mode("get MODE 1", ctrl[1]);
		m.output_type = HD_COMMON_VIDEO_OUT_VGA;
		m.input_dim = HD_VIDEOOUT_IN_1024x768;
		m.output_mode.vga = HD_VIDEOOUT_VGA_1024X768;
		r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 1 VGA 1024x768", r, "");
		print_mode("get MODE 1", ctrl[1]);
		m.output_type = HD_COMMON_VIDEO_OUT_CVBS;
		m.input_dim = HD_VIDEOOUT_IN_720x480;
		m.output_mode.cvbs = HD_VIDEOOUT_CVBS_NTSC;
		r = hd_videoout_set(ctrl[1], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 1 NTSC", r, "");
		m.output_type = HD_COMMON_VIDEO_OUT_HDMI;
		m.input_dim = HD_VIDEOOUT_IN_1280x720;
		m.output_mode.hdmi = HD_VIDEOOUT_HDMI_1280X720P60;
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 0 720p60", r, "");
		print_mode("get MODE 0", ctrl[0]);
		m.input_dim = HD_VIDEOOUT_IN_1920x1080;
		m.output_mode.hdmi = HD_VIDEOOUT_HDMI_1920X1080P60;
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 0 1080p60", r, "");
		print_mode("get MODE 0", ctrl[0]);
		m.output_type = HD_COMMON_VIDEO_OUT_LVDS_;
		r = hd_videoout_set(ctrl[0], HD_VIDEOOUT_PARAM_MODE, &m);
		R("set MODE 0 (LVDS)", r, "");
	}
	if (virt && cva)
		for (d = 2; d < 6; d++)
			virtual_display(d, cva);
	if (cva)
		hd_common_mem_free(cpa, cva);
	for (d = 0; d < 2; d++)
		hd_videoout_close(ctrl[d]);
	r = hd_videoout_uninit();
	R("hd_videoout_uninit", r, "");
	hd_common_uninit();
	return 0;
}
