// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-cap: video capture through the HDAL API: live view (videocap ->
 * videoproc -> videoout), recording (videocap -> videoproc -> videoenc, or
 * videocap -> videoenc), both at once, and single pictures pulled from the
 * capture (bound: the picture a running path captured; unbound: a user
 * trigger into a buffer of the tool's).
 *
 * A test program for libhdal: it uses only the public API, so the same
 * source builds against this library or any API-compatible HDAL.
 *
 * The pictures are checked here where the program can see them: every
 * pulled capture picture against the capture's known content. qemu-bench's
 * VCAP316 model, the input this was written for, fills each picture of
 * hardware channel c, path p, frame n with Y = (x + y) & 0xff, Cb = 0x40 +
 * 8c + 2p, Cr = n & 0xff (x, y: the camera's coordinates; a scaled capture
 * output is that picture through a filter, since novatek-yuv420-nv21;
 * YUV420 is NV21 on NA51068 / NA51103, the Cr of a pair first).
 * Recorded streams are printed base64 for the host to decode and check;
 * live view is checked from screen dumps on the host.
 *
 *   hdal-cap -i -m lv -n 4 -t 60
 *
 *   -i         first do what a board's "module_init" does: lay the memory
 *              pools, set up the display, and set up the capture host (one
 *              VI a channel, BT656 1CH bypass, the channels' norm and VCH
 *              id) through hd_videocap_drv_set
 *   -m MODE    lv (live view, default), rec (videocap -> videoproc ->
 *              videoenc), recd (videocap -> videoenc), lvrec (live view of
 *              every channel and recording of channel 0 from a second
 *              capture path), pull (unbound: capture pictures by user
 *              trigger into the tool's buffers and check them: push_in_buf
 *              of the buffer, then pull_out_buf with the same buffer), none
 *   -n N       channels (videocap devices 0..N-1), 1..4 (default 4)
 *   -p PATH    the capture output path of each channel (default 0; on the
 *              NA51103 vendor driver only path 2 scales, lvrec records
 *              from path 1 or, with -p 1, from path 0)
 *   -S WxH     the channels' input size (default 1280x720), -r FPS (25)
 *   -W WxH     the capture output size (default: the window's size for
 *              live view, the input size for recording)
 *   -E WxH     recording through a videoproc: its output (the encode) size
 *              (default: the capture output size; the same size and format
 *              need no scaler)
 *   -F FMT     capture output: 420 (YUV420, default) or 422 (YUV422)
 *   -o MODE    display 1080 (HDMI 1920x1080, default), 1024 (1024x768);
 *              with -d 1: ntsc (CVBS, default), pal
 *   -d DEV     live view on display DEV: 0 (LCD310, default) or 1 (LCD210,
 *              CVBS); -i sets up display 0 first, then 1
 *   -P SECS    bound: every SECS seconds print "=== shot pT" (T: seconds
 *              since the start; for a harness's screendump), pull the
 *              capture picture of every channel (hd_videocap_pull_out_buf),
 *              check it, release it
 *   -C         crop the capture input of channel 0 (IN_CROP: its left half)
 *   -Z SECS    live view: SECS seconds in, halve channel 0's capture output
 *              and start its path again (how an application applies it)
 *   -e CODEC   recording: h264 (default), h265, jpeg; -N pictures (30);
 *              -b KBPS (1000); -B NAME print the stream between "=== BS
 *              begin NAME" and "=== BS end NAME" (base64)
 *   -k N       user pull mode: pictures per channel (default 5)
 *   -t SECS    run time (default 30)
 *   -R         read back the parameters set (get after set) and print them
 *   -D         deinterlace: HD_VIDEOPROC_PARAM_CTRL HD_VIDEOPROC_FUNC_DI on every
 *              videoproc (a di after the capture; needs -F 422)
 *   -M SECS    live view: SECS seconds in, two privacy masks on channel 0
 *              (HD_VIDEOCAP_OUT(0, HD_MASK(0 / 1)), in the input's
 *              coordinates): (64, 64)-(320, 256) in palette colour 1 (Y 0xa0,
 *              Cb 0x30, Cr 0x50) at alpha 255, (384, 64)-(640, 256) in colour
 *              2 (Y 0x50, Cb 0xc0, Cr 0x40) at alpha 128; "=== shot mask";
 *              SECS later both stopped, "=== shot maskoff"
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "hdal.h"

#define MAX_CH		4
#define KB		1024u
#define BS_MAX		(1024 * 1024)

enum { M_NONE, M_LV, M_REC, M_RECD, M_LVREC, M_PULL };

static struct {
	int init, mode, readback, crop, di;
	unsigned int path, resize_at, mask_at;
	unsigned int nch, in_w, in_h, fps, cap_w, cap_h, enc_w, enc_h, secs, pull_every, count, kbps, user_pics;
	HD_VIDEO_PXLFMT fmt;
	HD_VIDEO_CODEC enc;
	const char *bs_name;
	HD_VIDEOOUT_HDMI_ID hdmi;
	HD_VIDEOOUT_INPUT_DIM in_dim;
	unsigned int disp_w, disp_h;
	unsigned int dev, cvbs;
} opt = {
	.mode = M_LV, .nch = 4, .in_w = 1280, .in_h = 720, .fps = 25, .secs = 30, .count = 30,
	.kbps = 1000, .user_pics = 5, .fmt = HD_VIDEO_PXLFMT_YUV420, .enc = HD_CODEC_TYPE_H264,
	.hdmi = HD_VIDEOOUT_HDMI_1920X1080P60, .in_dim = HD_VIDEOOUT_IN_1920x1080,
	.disp_w = 1920, .disp_h = 1080,
};

/* lvrec: the recording's capture path, beside the live view's */
#define REC2		(opt.path == 1 ? 0 : 1)

static volatile int stop_flag;
static unsigned int failures;

#define LOG(fmt, ...)	printf("hdal-cap: " fmt "\n", ##__VA_ARGS__)
#define FAIL(what, r)	do { printf("hdal-cap: %s failed: %d\n", what, (int)(r)); return -1; } while (0)

static void on_signal(int sig)
{
	(void)sig;
	stop_flag = 1;
}

static unsigned long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000ull + ts.tv_nsec / 1000000;
}

/* ---- "module_init": pools, display, capture host ---- */

static const struct {
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 kb, cnt;
} pools[] = {
	{ HD_COMMON_MEM_COMMON_POOL, 6120, 1 },
	{ HD_COMMON_MEM_DISP0_IN_POOL, 16384, 1 },	/* the scalers' display frames */
	{ HD_COMMON_MEM_DISP0_FB_POOL, 4096, 1 },
	{ HD_COMMON_MEM_DISP0_CAP_OUT_POOL, 16384, 1 },	/* capture pictures for the display */
	{ HD_COMMON_MEM_ENC_CAP_OUT_POOL, 16384, 1 },	/* capture pictures for the encoder */
	{ HD_COMMON_MEM_ENC_SCL_OUT_POOL, 8192, 1 },	/* the scaler's frames for the encoder */
	{ HD_COMMON_MEM_ENC_OUT_POOL, 8192, 1 },	/* bitstreams */
	{ HD_COMMON_MEM_ENC_REF_POOL, 6144, 2 },	/* the H.26x encoder's reference frames */
	{ HD_COMMON_MEM_OSG_POOL, 4096, 1 },
	{ HD_COMMON_MEM_DISP1_IN_POOL, 3648, 1 },	/* -d 1: 3 frames of 720x576 YUV422 */
	{ HD_COMMON_MEM_DISP1_FB_POOL, 1700, 1 },
	{ HD_COMMON_MEM_DISP1_CAP_OUT_POOL, 4096, 1 },
	{ HD_COMMON_MEM_USER_BLK, 16384, 1 },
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
	HD_RESULT r;
	unsigned int i, j;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, &hb) < 0) {
		printf("hdal-cap: no HDAL memory base (/dev/nvtmem0): %s\n", strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	LOG("DDR0 HDAL memory %#lx + %#lx", (unsigned long)hb.base[0], (unsigned long)hb.size[0]);
	next = hb.base[0];
	memset(&cfg, 0, sizeof(cfg));
	for (i = j = 0; i < sizeof(pools) / sizeof(pools[0]); i++) {
		/* display 1's pools only when it is used */
		if (!opt.dev && (pools[i].type == HD_COMMON_MEM_DISP1_IN_POOL ||
				 pools[i].type == HD_COMMON_MEM_DISP1_FB_POOL ||
				 pools[i].type == HD_COMMON_MEM_DISP1_CAP_OUT_POOL))
			continue;
		cfg.pool_info[j].type = pools[i].type;
		cfg.pool_info[j].blk_size = ALIGN_CEIL(pools[i].kb * KB, 4096);
		cfg.pool_info[j].blk_cnt = pools[i].cnt;
		cfg.pool_info[j].ddr_id = DDR_ID0;
		cfg.pool_info[j].start_addr = next;
		next += cfg.pool_info[j].blk_size * pools[i].cnt;
		j++;
	}
	if (next - hb.base[0] > hb.size[0]) {
		printf("hdal-cap: pools need %#lx bytes, HDAL memory is %#lx\n",
		       (unsigned long)(next - hb.base[0]), (unsigned long)hb.size[0]);
		return -1;
	}
	r = hd_common_mem_init(&cfg);
	if (r != HD_OK)
		FAIL("hd_common_mem_init", r);
	return 0;
}

/* one display: 0 HDMI (YUV420 video plane), 1 CVBS (LCD210: YUV422 720x480 / 720x576) */
static int init_display_dev(unsigned int d)
{
	HD_PATH_ID ctrl;
	HD_COMMON_MEM_POOL_INFO in_pool, fb_pool;
	HD_VIDEOOUT_DEV_CONFIG dev;
	HD_VIDEOOUT_DEVNVR_CONFIG *nvr = &dev.devnvr_cfg;
	HD_FB_FMT fb_fmt;
	HD_FB_ENABLE fb_en;
	HD_RESULT r;
	unsigned int w = d ? 720 : opt.disp_w, h = d ? (opt.cvbs ? 576 : 480) : opt.disp_h, bpp = d ? 16 : 12;
	int i;

	r = hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(d), &ctrl);
	if (r != HD_OK)
		FAIL("hd_videoout_open(ctrl)", r);
	memset(&in_pool, 0, sizeof(in_pool));
	in_pool.type = d ? HD_COMMON_MEM_DISP1_IN_POOL : HD_COMMON_MEM_DISP0_IN_POOL;
	in_pool.ddr_id = DDR_ID0;
	if ((r = hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &in_pool)) != HD_OK)
		FAIL("hd_common_mem_get(DISP_IN)", r);
	memset(&fb_pool, 0, sizeof(fb_pool));
	fb_pool.type = d ? HD_COMMON_MEM_DISP1_FB_POOL : HD_COMMON_MEM_DISP0_FB_POOL;
	fb_pool.ddr_id = DDR_ID0;
	if ((r = hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &fb_pool)) != HD_OK)
		FAIL("hd_common_mem_get(DISP_FB)", r);
	memset(&dev, 0, sizeof(dev));
	if (d) {
		nvr->mode.output_type = HD_COMMON_VIDEO_OUT_CVBS;
		nvr->mode.input_dim = opt.cvbs ? HD_VIDEOOUT_IN_720x576 : HD_VIDEOOUT_IN_720x480;
		nvr->mode.output_mode.cvbs = opt.cvbs ? HD_VIDEOOUT_CVBS_PAL : HD_VIDEOOUT_CVBS_NTSC;
	} else {
		nvr->mode.output_type = HD_COMMON_VIDEO_OUT_HDMI;
		nvr->mode.input_dim = opt.in_dim;
		nvr->mode.output_mode.hdmi = opt.hdmi;
		nvr->homology = HD_COMMON_VIDEO_OUT_VGA;
	}
	nvr->chip_state = 1;
	nvr->plane[0].max_w = w;
	nvr->plane[0].max_h = h;
	nvr->plane[0].max_bpp = bpp;
	nvr->plane[0].ddr_id = DDR_ID0;
	nvr->plane[0].buf_paddr = in_pool.start_addr;
	nvr->plane[0].buf_len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16) * bpp / 8, 4096);
	nvr->plane[1].max_w = w;
	nvr->plane[1].max_h = h;
	nvr->plane[1].max_bpp = 16;
	nvr->plane[1].ddr_id = DDR_ID0;
	nvr->plane[1].buf_paddr = fb_pool.start_addr;
	nvr->plane[1].buf_len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16) * 2, 4096);
	if (d) {
		nvr->plane[2].max_w = w;
		nvr->plane[2].max_h = h;
		nvr->plane[2].max_bpp = 8;
		nvr->plane[2].ddr_id = DDR_ID0;
		nvr->plane[2].buf_paddr = fb_pool.start_addr + nvr->plane[1].buf_len;
		nvr->plane[2].buf_len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16), 4096);
	}
	r = hd_videoout_set(ctrl, HD_VIDEOOUT_PARAM_DEV_CONFIG, &dev);
	if (r != HD_OK)
		LOG("display %u: DEV_CONFIG refused (%d): display already set up, keeping it", d, (int)r);
	for (i = 0; i < 2; i++) {
		fb_fmt.fb_id = i;
		fb_fmt.fmt = i ? HD_VIDEO_PXLFMT_ARGB1555 : d ? HD_VIDEO_PXLFMT_YUV422_ONE : HD_VIDEO_PXLFMT_YUV420;
		if ((r = hd_videoout_set(ctrl, HD_VIDEOOUT_PARAM_FB_FMT, &fb_fmt)) != HD_OK)
			FAIL("hd_videoout_set(FB_FMT)", r);
		fb_en.fb_id = i;
		fb_en.enable = i == 0;
		if ((r = hd_videoout_set(ctrl, HD_VIDEOOUT_PARAM_FB_ENABLE, &fb_en)) != HD_OK)
			FAIL("hd_videoout_set(FB_ENABLE)", r);
	}
	if ((r = hd_videoout_close(ctrl)) != HD_OK)
		FAIL("hd_videoout_close(ctrl)", r);
	LOG("display %u: %ux%u", d, w, h);
	return 0;
}

static int init_display(void)
{
	if (init_display_dev(0) < 0)
		return -1;
	return opt.dev ? init_display_dev(opt.dev) : 0;
}

/*
 * The capture host, as a DVR's module_init does: one VI a channel (VI i,
 * channel 0, BT656 single channel), the channel's norm (the size and rate
 * the AD chip reports) and its VCH id = i, which makes it videocap device i.
 */
static int init_capture(void)
{
	HD_VIDEOCAP_HOST host;
	HD_RESULT r;
	unsigned int i;

	memset(&host, 0, sizeof(host));
	host.host = 0;
	host.nr_of_vi = opt.nch;
	for (i = 0; i < opt.nch; i++) {
		host.vi[i].chip = 0;
		host.vi[i].vcap = 0;
		host.vi[i].vi = i;
		host.vi[i].mode = HD_VIDEOCAP_VI_MODE_1CH;
	}
	if ((r = hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_INIT_HOST, &host)) != HD_OK)
		FAIL("hd_videocap_drv_set(INIT_HOST)", r);
	for (i = 0; i < opt.nch; i++) {
		HD_VIDEOCAP_VI vi;
		HD_VIDEOCAP_VI_VPORT vp;
		HD_VIDEOCAP_VI_CH_PARAM cp;
		HD_VIDEOCAP_VI_CH_NORM norm;

		memset(&vi, 0, sizeof(vi));
		vi.vi = i;
		vi.global.src = (HD_VIDEOCAP_VI_SRC)(HD_VIDEOCAP_VI_SRC_XCAP0 + i);
		vi.global.format = HD_VIDEOCAP_VI_FMT_BT656;
		vi.global.tdm = HD_VIDEOCAP_VI_TDM_1CH_BYPASS;
		vi.global.id_extract = HD_VIDEOCAP_VI_CHID_NONE;
		vi.global.latch_edge = HD_VIDEOCAP_VI_LATCH_EDGE_SINGLE;
		vi.vport[0].clk_pin = i;
		if ((r = hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_REGISTER_VI, &vi)) != HD_OK)
			FAIL("hd_videocap_drv_set(REGISTER_VI)", r);
		memset(&vp, 0, sizeof(vp));
		vp.vi = i;
		vp.vport = 0;
		vp.pid = HD_VIDEOCAP_VI_VPORT_PARAM_CLK_INV;
		vp.value = 0;
		if ((r = hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_VI_VPORT, &vp)) != HD_OK)
			FAIL("hd_videocap_drv_set(VI_VPORT)", r);
		memset(&cp, 0, sizeof(cp));
		cp.vi = i;
		cp.ch = 0;
		cp.pid = HD_VIDEOCAP_VI_CH_PARAM_VCH_ID;
		cp.value = i;
		if ((r = hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM, &cp)) != HD_OK)
			FAIL("hd_videocap_drv_set(VI_CH_PARAM VCH_ID)", r);
		memset(&norm, 0, sizeof(norm));
		norm.vi = i;
		norm.ch = 0;
		norm.cap_width = norm.org_width = opt.in_w;
		norm.cap_height = norm.org_height = opt.in_h;
		norm.fps = opt.fps;
		norm.format = HD_VIDEOCAP_VI_CH_FMT_BT656;
		norm.prog = HD_VIDEOCAP_VI_CH_PROG_PROGRESSIVE;
		norm.data_rate = HD_VIDEOCAP_VI_CH_DATA_RATE_SINGLE;
		norm.data_latch = HD_VIDEOCAP_VI_CH_DATA_LATCH_SINGLE;
		norm.horiz_dup = HD_VIDEOCAP_VI_CH_HORIZ_DUP_OFF;
		if ((r = hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM, &norm)) != HD_OK)
			FAIL("hd_videocap_drv_set(VI_CH_NORM)", r);
		if (opt.readback) {
			HD_VIDEOCAP_VI gvi;

			memset(&norm, 0, sizeof(norm));
			norm.vi = i;
			r = hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM, &norm);
			LOG("VI %u ch 0 norm: %d: cap %ux%u org %ux%u fps %u format %u prog %u", i, (int)r,
			    (unsigned)norm.cap_width, (unsigned)norm.cap_height, (unsigned)norm.org_width,
			    (unsigned)norm.org_height, (unsigned)norm.fps, (unsigned)norm.format, (unsigned)norm.prog);
			memset(&cp, 0, sizeof(cp));
			cp.vi = i;
			cp.pid = HD_VIDEOCAP_VI_CH_PARAM_VCH_ID;
			r = hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM, &cp);
			LOG("VI %u ch 0 VCH_ID: %d: %u", i, (int)r, (unsigned)cp.value);
			memset(&vp, 0, sizeof(vp));
			vp.vi = i;
			vp.pid = HD_VIDEOCAP_VI_VPORT_PARAM_CLK_DELAY;
			r = hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_VI_VPORT, &vp);
			LOG("VI %u vport 0 CLK_DELAY: %d: %u", i, (int)r, (unsigned)vp.value);
			memset(&gvi, 0, sizeof(gvi));
			gvi.vi = i;
			r = hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_GET_VI, &gvi);
			LOG("VI %u: %d: src %u format %u tdm %u latch %u clk_pin %u", i, (int)r,
			    (unsigned)gvi.global.src, (unsigned)gvi.global.format, (unsigned)gvi.global.tdm,
			    (unsigned)gvi.global.latch_edge, (unsigned)gvi.vport[0].clk_pin);
		}
	}
	LOG("capture: %u VIs, %ux%u@%u", opt.nch, opt.in_w, opt.in_h, opt.fps);
	return 0;
}

/* ---- the capture's picture ---- */

struct frame_chk {
	unsigned int cb, cr;		/* what the picture says */
	unsigned int bad_y, bad_c;	/* samples off the pattern */
};

/*
 * Whether luma v at (x, y) of a w x h picture is the camera's ramp
 * (x + y) & 0xff of a src_w x src_h camera picture: exact when not scaled;
 * scaled, the ramp at the pixel's centre within 12 (a filter's phase),
 * samples near a wrap (255 -> 0, blurred by the filter) not counted.
 */
static int luma_ok(unsigned int v, unsigned int x, unsigned int y, unsigned int w, unsigned int h,
		   unsigned int src_w, unsigned int src_h)
{
	double sx = (double)src_w / w, sy = (double)src_h / h, e, d, marg;

	if (src_w == w && src_h == h)
		return v == ((x + y) & 0xff);
	e = (x + 0.5) * sx - 0.5 + (y + 0.5) * sy - 0.5;
	e -= 256.0 * (int)(e / 256.0);
	marg = 3 + 2 * (sx > sy ? sx : sy);
	if (e < marg || e > 256 - marg)
		return 1;
	d = v > e ? v - e : e - v;
	return d <= 12;
}

/*
 * Check a picture against the capture pattern: Y the camera's ramp (scaled
 * from src_w x src_h, see luma_ok()) over a grid of samples, Cb and Cr each
 * one value over the picture. Returns 0 if it is the pattern. HDAL's
 * YUV420 on NA51068 / NA51103 is NV21: the chroma pairs after the luma
 * plane hold Cr at the even byte, Cb at the odd one.
 */
static int check_picture(const unsigned char *p, unsigned int w, unsigned int h, unsigned int stride,
			 HD_VIDEO_PXLFMT fmt, unsigned int src_w, unsigned int src_h, struct frame_chk *c)
{
	unsigned int x, y, cb0, cr0;

	memset(c, 0, sizeof(*c));
	if (fmt == HD_VIDEO_PXLFMT_YUV420) {
		const unsigned char *uv = p + stride * h;

		cr0 = uv[0];
		cb0 = uv[1];
		for (y = 0; y < h; y += 7)
			for (x = 0; x < w; x += 5)
				if (!luma_ok(p[y * stride + x], x, y, w, h, src_w, src_h))
					c->bad_y++;
		for (y = 0; y < h / 2; y += 5)
			for (x = 0; x + 1 < w; x += 6)
				if (uv[y * stride + x] != cr0 || uv[y * stride + x + 1] != cb0)
					c->bad_c++;
	} else {	/* YUV422 UYVY */
		cb0 = p[0];
		cr0 = p[2];
		for (y = 0; y < h; y += 7)
			for (x = 0; x + 1 < w; x += 6) {
				const unsigned char *q = p + y * stride + x * 2;

				if (!luma_ok(q[1], x, y, w, h, src_w, src_h) ||
				    !luma_ok(q[3], x + 1, y, w, h, src_w, src_h))
					c->bad_y++;
				if (q[0] != cb0 || q[2] != cr0)
					c->bad_c++;
			}
	}
	c->cb = cb0;
	c->cr = cr0;
	return c->bad_y || c->bad_c || (cb0 & 1) || cb0 < 0x40;
}

/* check a pulled frame; maps it, prints the verdict */
static int check_frame(unsigned int ch, const char *what, const HD_VIDEO_FRAME *f)
{
	UINT32 size = hd_common_mem_calc_buf_size((HD_VIDEO_FRAME *)f);
	unsigned int w = f->dim.w, h = f->dim.h, stride = f->loff[0] ? f->loff[0] : w;
	struct frame_chk c;
	unsigned char *va;
	int bad;

	if (!f->phy_addr[0] || !size) {
		LOG("%s ch %u: no picture (pa %#lx size %u)", what, ch, (unsigned long)f->phy_addr[0], (unsigned)size);
		failures++;
		return -1;
	}
	va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, f->phy_addr[0], size);
	if (!va) {
		LOG("%s ch %u: mmap of %#lx failed", what, ch, (unsigned long)f->phy_addr[0]);
		failures++;
		return -1;
	}
	if (f->pxlfmt == HD_VIDEO_PXLFMT_YUV422_ONE)
		stride = f->loff[0] ? f->loff[0] : w * 2;
	/* the camera picture the capture took it from: channel 0's left half with -C */
	bad = check_picture(va, w, h, stride, f->pxlfmt,
			    opt.crop && !ch ? ALIGN_FLOOR(opt.in_w / 2, 4) : opt.in_w, opt.in_h, &c);
	hd_common_mem_munmap(va, size);
	printf("=== CAPCHK %s ch %u %s: %ux%u fmt %#x pa %#lx ts %llu cb %#x (hw ch %u path %u) cr %#x bad y %u c %u\n",
	       what, ch, bad ? "BAD" : "ok", w, h, (unsigned)f->pxlfmt, (unsigned long)f->phy_addr[0],
	       (unsigned long long)f->timestamp, c.cb, (c.cb - 0x40) / 8, ((c.cb - 0x40) % 8) / 2, c.cr,
	       c.bad_y, c.bad_c);
	if (bad)
		failures++;
	return bad ? -1 : 0;
}


/* -D: the videoproc deinterlaces (read back) */
static int set_di(HD_PATH_ID p)
{
	HD_VIDEOPROC_CTRL c;
	HD_RESULT r;

	memset(&c, 0, sizeof(c));
	c.func = HD_VIDEOPROC_FUNC_DI;
	if ((r = hd_videoproc_set(p, HD_VIDEOPROC_PARAM_CTRL, &c)) != HD_OK)
		FAIL("hd_videoproc_set(CTRL)", r);
	memset(&c, 0, sizeof(c));
	r = hd_videoproc_get(p, HD_VIDEOPROC_PARAM_CTRL, &c);
	LOG("videoproc %#x: CTRL func %#x (%d)", (unsigned)p, (unsigned)c.func, (int)r);
	return 0;
}

/* ---- paths ---- */

static HD_PATH_ID cap_path[MAX_CH], cap2_path, proc_path[MAX_CH], out_path[MAX_CH], out_ctrl, enc_path;
static HD_VIDEOOUT_SYSCAPS out_caps;
static HD_FB_FMT plane_fmt;

static void win_rect(unsigned int i, HD_URECT *r)
{
	unsigned int dw = out_caps.input_dim.w, dh = out_caps.input_dim.h;

	if (opt.nch == 1) {
		r->x = 0;
		r->y = 0;
		r->w = dw;
		r->h = dh;
		return;
	}
	r->w = ALIGN_FLOOR(dw / 2, 16);
	r->h = ALIGN_FLOOR(dh / 2, 2);
	r->x = (i % 2) * r->w;
	r->y = (i / 2) * r->h;
}

static int set_cap(HD_PATH_ID path, unsigned int w, unsigned int h, unsigned int counts)
{
	HD_VIDEOCAP_PATH_CONFIG cfg;
	HD_VIDEOCAP_OUT out;
	HD_RESULT r;

	memset(&cfg, 0, sizeof(cfg));
	cfg.data_pool[0].mode = HD_VIDEOCAP_POOL_ENABLE;
	cfg.data_pool[0].ddr_id = DDR_ID0;
	cfg.data_pool[0].counts = HD_VIDEOCAP_SET_COUNT(counts, 0);
	cfg.data_pool[1].mode = HD_VIDEOCAP_POOL_DISABLE;
	cfg.data_pool[2].mode = HD_VIDEOCAP_POOL_DISABLE;
	cfg.data_pool[3].mode = HD_VIDEOCAP_POOL_DISABLE;
	if ((r = hd_videocap_set(path, HD_VIDEOCAP_PARAM_PATH_CONFIG, &cfg)) != HD_OK)
		FAIL("hd_videocap_set(PATH_CONFIG)", r);
	memset(&out, 0, sizeof(out));
	out.dim.w = w;
	out.dim.h = h;
	out.pxlfmt = opt.fmt;
	out.dir = HD_VIDEO_DIR_NONE;
	out.frc = HD_VIDEO_FRC_RATIO(1, 1);
	out.depth = 0;
	if ((r = hd_videocap_set(path, HD_VIDEOCAP_PARAM_OUT, &out)) != HD_OK)
		FAIL("hd_videocap_set(OUT)", r);
	if (opt.readback) {
		memset(&out, 0, sizeof(out));
		r = hd_videocap_get(path, HD_VIDEOCAP_PARAM_OUT, &out);
		LOG("videocap %#x OUT: %d: %ux%u fmt %#x dir %#x frc %#x depth %u", (unsigned)path, (int)r,
		    (unsigned)out.dim.w, (unsigned)out.dim.h, (unsigned)out.pxlfmt, (unsigned)out.dir,
		    (unsigned)out.frc, (unsigned)out.depth);
		memset(&cfg, 0, sizeof(cfg));
		r = hd_videocap_get(path, HD_VIDEOCAP_PARAM_PATH_CONFIG, &cfg);
		LOG("videocap %#x PATH_CONFIG: %d: pool 0 mode %d ddr %d counts %u", (unsigned)path, (int)r,
		    (int)cfg.data_pool[0].mode, (int)cfg.data_pool[0].ddr_id, (unsigned)cfg.data_pool[0].counts);
	}
	return 0;
}

static int set_crop(HD_PATH_ID path)
{
	HD_VIDEOCAP_CROP crop;
	HD_RESULT r;

	memset(&crop, 0, sizeof(crop));
	crop.mode = HD_CROP_ON;
	crop.win.coord.w = opt.in_w;
	crop.win.coord.h = opt.in_h;
	crop.win.rect.x = 0;
	crop.win.rect.y = 0;
	crop.win.rect.w = ALIGN_FLOOR(opt.in_w / 2, 4);
	crop.win.rect.h = opt.in_h;
	if ((r = hd_videocap_set(path, HD_VIDEOCAP_PARAM_IN_CROP, &crop)) != HD_OK)
		FAIL("hd_videocap_set(IN_CROP)", r);
	if (opt.readback) {
		memset(&crop, 0, sizeof(crop));
		r = hd_videocap_get(path, HD_VIDEOCAP_PARAM_IN_CROP, &crop);
		LOG("videocap %#x IN_CROP: %d: mode %d coord %ux%u rect %u,%u %ux%u", (unsigned)path, (int)r,
		    (int)crop.mode, (unsigned)crop.win.coord.w, (unsigned)crop.win.coord.h,
		    (unsigned)crop.win.rect.x, (unsigned)crop.win.rect.y, (unsigned)crop.win.rect.w,
		    (unsigned)crop.win.rect.h);
	}
	return 0;
}

static void show_caps(HD_PATH_ID path)
{
	HD_VIDEOCAP_SYSCAPS caps;
	HD_VIDEOCAP_SYSINFO info;
	UINT32 devcount = 0;
	HD_RESULT r;

	memset(&caps, 0, sizeof(caps));
	r = hd_videocap_get(path, HD_VIDEOCAP_PARAM_SYSCAPS, &caps);
	LOG("videocap %#x SYSCAPS: %d: dev %#x chip %u in %u out %u out_caps[0] %#x max %ux%u@%u scale %u fmt %#x",
	    (unsigned)path, (int)r, (unsigned)caps.dev_id, (unsigned)caps.chip_id, (unsigned)caps.max_in_count,
	    (unsigned)caps.max_out_count, (unsigned)caps.out_caps[0], (unsigned)caps.max_dim.w,
	    (unsigned)caps.max_dim.h, (unsigned)caps.max_frame_rate, (unsigned)caps.max_w_scaleup,
	    (unsigned)caps.pxlfmt);
	memset(&info, 0, sizeof(info));
	r = hd_videocap_get(path, HD_VIDEOCAP_PARAM_SYSINFO, &info);
	LOG("videocap %#x SYSINFO: %d: dev %#x fps %u %u", (unsigned)path, (int)r, (unsigned)info.dev_id,
	    (unsigned)info.cur_fps[0], (unsigned)info.cur_fps[1]);
	r = hd_videocap_get(path, HD_VIDEOCAP_PARAM_DEVCOUNT, &devcount);
	LOG("videocap DEVCOUNT: %d: %u", (int)r, (unsigned)devcount);
}

static int open_lv(void)
{
	unsigned int i;
	HD_RESULT r;

	if ((r = hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(opt.dev), &out_ctrl)) != HD_OK)
		FAIL("hd_videoout_open(ctrl)", r);
	if ((r = hd_videoout_get(out_ctrl, HD_VIDEOOUT_PARAM_SYSCAPS, &out_caps)) != HD_OK)
		FAIL("hd_videoout_get(SYSCAPS)", r);
	plane_fmt.fb_id = HD_FB0;
	if ((r = hd_videoout_get(out_ctrl, HD_VIDEOOUT_PARAM_FB_FMT, &plane_fmt)) != HD_OK)
		FAIL("hd_videoout_get(FB_FMT)", r);
	LOG("videoout: plane %ux%u fmt %#x", (unsigned)out_caps.input_dim.w, (unsigned)out_caps.input_dim.h,
	    (unsigned)plane_fmt.fmt);
	for (i = 0; i < opt.nch; i++) {
		HD_VIDEOPROC_DEV_CONFIG pcfg;
		HD_VIDEOPROC_OUT pout;
		HD_VIDEOOUT_WIN_ATTR win;
		HD_URECT rect;

		win_rect(i, &rect);
		if ((r = hd_videoproc_open(HD_VIDEOPROC_IN(i, 0), HD_VIDEOPROC_OUT(i, 0), &proc_path[i])) != HD_OK)
			FAIL("hd_videoproc_open", r);
		if ((r = hd_videoout_open(HD_VIDEOOUT_IN(opt.dev, i), HD_VIDEOOUT_OUT(opt.dev, 0), &out_path[i])) != HD_OK)
			FAIL("hd_videoout_open", r);
		if (set_cap(cap_path[i], opt.cap_w ? opt.cap_w : rect.w, opt.cap_h ? opt.cap_h : rect.h, 4) < 0)
			return -1;
		memset(&pcfg, 0, sizeof(pcfg));
		pcfg.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
		pcfg.data_pool[0].ddr_id = DDR_ID0;
		pcfg.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(3, 0);
		pcfg.data_pool[1].mode = HD_VIDEOPROC_POOL_DISABLE;
		pcfg.data_pool[2].mode = HD_VIDEOPROC_POOL_DISABLE;
		pcfg.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
		if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_DEV_CONFIG, &pcfg)) != HD_OK)
			FAIL("hd_videoproc_set(DEV_CONFIG)", r);
		if (opt.di && set_di(proc_path[i]) < 0)
			return -1;
		memset(&pout, 0, sizeof(pout));
		pout.rect = rect;
		pout.bg.w = out_caps.input_dim.w;
		pout.bg.h = out_caps.input_dim.h;
		pout.pxlfmt = plane_fmt.fmt;
		pout.dir = HD_VIDEO_DIR_NONE;
		if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_OUT, &pout)) != HD_OK)
			FAIL("hd_videoproc_set(OUT)", r);
		memset(&win, 0, sizeof(win));
		win.rect = rect;
		win.visible = 1;
		if ((r = hd_videoout_set(out_path[i], HD_VIDEOOUT_PARAM_IN_WIN_ATTR, &win)) != HD_OK)
			FAIL("hd_videoout_set(IN_WIN_ATTR)", r);
		if ((r = hd_videocap_bind(HD_VIDEOCAP_OUT(i, opt.path), HD_VIDEOPROC_IN(i, 0))) != HD_OK)
			FAIL("hd_videocap_bind", r);
		if ((r = hd_videoproc_bind(HD_VIDEOPROC_OUT(i, 0), HD_VIDEOOUT_IN(opt.dev, i))) != HD_OK)
			FAIL("hd_videoproc_bind", r);
	}
	return 0;
}

/* ---- recording ---- */

static unsigned char *bs_buf;
static size_t bs_len;

static void b64_dump(const char *name, const unsigned char *p, size_t n)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char line[80];
	size_t i, k = 0;

	printf("=== BS begin %s %zu\n", name, n);
	for (i = 0; i < n; i += 3) {
		unsigned int v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);

		line[k++] = t[(v >> 18) & 63];
		line[k++] = t[(v >> 12) & 63];
		line[k++] = i + 1 < n ? t[(v >> 6) & 63] : '=';
		line[k++] = i + 2 < n ? t[v & 63] : '=';
		if (k >= 76) {
			line[k] = 0;
			puts(line);
			k = 0;
		}
	}
	if (k) {
		line[k] = 0;
		puts(line);
	}
	printf("=== BS end %s\n", name);
	fflush(stdout);
}

static void bs_add(const void *p, size_t n)
{
	if (bs_len + n > 16u * 1024 * 1024)
		return;
	bs_buf = realloc(bs_buf, bs_len + n);
	memcpy(bs_buf + bs_len, p, n);
	bs_len += n;
}

static int set_enc(unsigned int w, unsigned int h)
{
	HD_VIDEOENC_PATH_CONFIG cfg;
	HD_VIDEOENC_IN in;
	HD_VIDEOENC_OUT2 out;
	HD_H26XENC_RATE_CONTROL2 rc;
	HD_RESULT r;
	int jpeg = opt.enc == HD_CODEC_TYPE_JPEG;

	memset(&cfg, 0, sizeof(cfg));
	cfg.max_mem.codec_type = opt.enc;
	cfg.max_mem.max_dim.w = w;
	cfg.max_mem.max_dim.h = h;
	cfg.max_mem.bitrate = opt.kbps * 1000 * 2;
	cfg.max_mem.enc_buf_ms = 3000;
	cfg.data_pool[0].mode = HD_VIDEOENC_POOL_ENABLE;
	cfg.data_pool[0].ddr_id = DDR_ID0;
	cfg.data_pool[0].counts = HD_VIDEOENC_SET_COUNT(3, 0);
	cfg.data_pool[0].max_counts = HD_VIDEOENC_SET_COUNT(3, 0);
	cfg.data_pool[1].mode = HD_VIDEOENC_POOL_DISABLE;
	cfg.data_pool[2].mode = HD_VIDEOENC_POOL_DISABLE;
	cfg.data_pool[3].mode = HD_VIDEOENC_POOL_DISABLE;
	if ((r = hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_PATH_CONFIG, &cfg)) != HD_OK)
		FAIL("hd_videoenc_set(PATH_CONFIG)", r);
	memset(&in, 0, sizeof(in));
	in.dim.w = w;
	in.dim.h = h;
	in.pxl_fmt = HD_VIDEO_PXLFMT_YUV420;
	in.dir = HD_VIDEO_DIR_NONE;
	if ((r = hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_IN, &in)) != HD_OK)
		FAIL("hd_videoenc_set(IN)", r);
	memset(&out, 0, sizeof(out));
	out.codec_type = opt.enc;
	if (jpeg) {
		out.jpeg.image_quality = 70;
	} else {
		out.h26x.gop_num = 15;
		out.h26x.profile = opt.enc == HD_CODEC_TYPE_H265 ? HD_H265E_MAIN_PROFILE : HD_H264E_HIGH_PROFILE;
		out.h26x.level_idc = opt.enc == HD_CODEC_TYPE_H265 ? HD_H265E_LEVEL_5 : HD_H264E_LEVEL_4_1;
		out.h26x.entropy_mode = HD_H264E_CABAC_CODING;
	}
	if ((r = hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_OUT_ENC_PARAM, (HD_VIDEOENC_OUT *)&out)) != HD_OK)
		FAIL("hd_videoenc_set(OUT_ENC_PARAM)", r);
	if (jpeg)
		return 0;
	memset(&rc, 0, sizeof(rc));
	rc.rc_mode = HD_RC_MODE_CBR;
	rc.cbr.bitrate = opt.kbps * 1000;
	rc.cbr.frame_rate_base = opt.fps;
	rc.cbr.frame_rate_incr = 1;
	rc.cbr.init_i_qp = rc.cbr.init_p_qp = 26;
	rc.cbr.min_i_qp = rc.cbr.min_p_qp = 10;
	rc.cbr.max_i_qp = rc.cbr.max_p_qp = 45;
	rc.cbr.static_time = 4;
	if ((r = hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2, &rc)) != HD_OK)
		FAIL("hd_videoenc_set(OUT_RATE_CONTROL2)", r);
	/* the qemu model codes H.264 only with deblocking off */
	if (opt.enc == HD_CODEC_TYPE_H264) {
		HD_H26XENC_DEBLOCK db;

		memset(&db, 0, sizeof(db));
		db.dis_ilf_idc = 1;
		if ((r = hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_OUT_DEBLOCK, &db)) != HD_OK)
			FAIL("hd_videoenc_set(OUT_DEBLOCK)", r);
	}
	return 0;
}

/* the recording line of capture path cp (device 0): through a videoproc unless direct */
static HD_PATH_ID rec_proc;

static int open_rec(HD_PATH_ID cp, HD_OUT_ID cap_out, int direct)
{
	unsigned int w = opt.cap_w && opt.mode != M_LVREC ? opt.cap_w : opt.in_w;
	unsigned int h = opt.cap_h && opt.mode != M_LVREC ? opt.cap_h : opt.in_h;
	HD_RESULT r;

	if ((r = hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &enc_path)) != HD_OK)
		FAIL("hd_videoenc_open", r);
	if (set_cap(cp, w, h, 3) < 0)
		return -1;
	if (!direct && opt.enc_w) {
		w = opt.enc_w;
		h = opt.enc_h;
	}
	if (set_enc(w, h) < 0)
		return -1;
	if (direct) {
		if ((r = hd_videocap_bind(cap_out, HD_VIDEOENC_IN(0, 0))) != HD_OK)
			FAIL("hd_videocap_bind(videoenc)", r);
		return 0;
	}
	/* videoproc device 8: past the live view's */
	{
		HD_VIDEOPROC_DEV_CONFIG pcfg;
		HD_VIDEOPROC_OUT pout;

		if ((r = hd_videoproc_open(HD_VIDEOPROC_IN(8, 0), HD_VIDEOPROC_OUT(8, 0), &rec_proc)) != HD_OK)
			FAIL("hd_videoproc_open(rec)", r);
		memset(&pcfg, 0, sizeof(pcfg));
		pcfg.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
		pcfg.data_pool[0].ddr_id = DDR_ID0;
		pcfg.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(2, 0);
		pcfg.data_pool[1].mode = HD_VIDEOPROC_POOL_DISABLE;
		pcfg.data_pool[2].mode = HD_VIDEOPROC_POOL_DISABLE;
		pcfg.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
		if ((r = hd_videoproc_set(rec_proc, HD_VIDEOPROC_PARAM_DEV_CONFIG, &pcfg)) != HD_OK)
			FAIL("hd_videoproc_set(rec DEV_CONFIG)", r);
		if (opt.di && set_di(rec_proc) < 0)
			return -1;
		memset(&pout, 0, sizeof(pout));
		pout.rect.w = pout.bg.w = w;
		pout.rect.h = pout.bg.h = h;
		pout.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		pout.dir = HD_VIDEO_DIR_NONE;
		if ((r = hd_videoproc_set(rec_proc, HD_VIDEOPROC_PARAM_OUT, &pout)) != HD_OK)
			FAIL("hd_videoproc_set(rec OUT)", r);
		if ((r = hd_videocap_bind(cap_out, HD_VIDEOPROC_IN(8, 0))) != HD_OK)
			FAIL("hd_videocap_bind(rec)", r);
		if ((r = hd_videoproc_bind(HD_VIDEOPROC_OUT(8, 0), HD_VIDEOENC_IN(0, 0))) != HD_OK)
			FAIL("hd_videoproc_bind(rec)", r);
	}
	return 0;
}

/* collect opt.count encoded pictures with poll_list / recv_list */
static int run_rec(unsigned long long until)
{
	char *ubuf = malloc(BS_MAX);
	unsigned int got = 0, errors = 0;

	if (!ubuf)
		return -1;
	while (!stop_flag && got < opt.count && now_ms() < until) {
		HD_VIDEOENC_POLL_LIST pl;
		HD_VIDEOENC_RECV_LIST rl;
		HD_RESULT r;
		unsigned int i, total = 0;

		memset(&pl, 0, sizeof(pl));
		pl.path_id = enc_path;
		r = hd_videoenc_poll_list(&pl, 1, 500);
		if (r == HD_ERR_TIMEDOUT)
			continue;
		if (r != HD_OK || !pl.revent.event) {
			if (r != HD_OK && ++errors > 20)
				break;
			if (r != HD_OK)
				usleep(100000);
			continue;
		}
		memset(&rl, 0, sizeof(rl));
		rl.path_id = enc_path;
		rl.user_bs.p_user_buf = ubuf;
		rl.user_bs.user_buf_size = BS_MAX;
		r = hd_videoenc_recv_list(&rl, 1);
		if (r < 0 || rl.retval < 0) {
			LOG("recv_list: %d retval %d", (int)r, (int)rl.retval);
			errors++;
			continue;
		}
		for (i = 0; i < rl.user_bs.pack_num && i < VENC_USER_BS_PACK_MAX; i++) {
			char *pa = (char *)rl.user_bs.video_pack[i].user_buf_addr;

			if (pa < ubuf || pa + rl.user_bs.video_pack[i].size > ubuf + BS_MAX) {
				LOG("pack %u at %p + %u: not in the receive buffer %p", i, pa,
				    (unsigned)rl.user_bs.video_pack[i].size, ubuf);
				errors++;
				break;
			}
			bs_add(pa, rl.user_bs.video_pack[i].size);
			total += rl.user_bs.video_pack[i].size;
		}
		LOG("picture %u: %u bytes in %u packs, ts %llu", got, total, (unsigned)rl.user_bs.pack_num,
		    (unsigned long long)rl.user_bs.timestamp);
		if (opt.enc == HD_CODEC_TYPE_JPEG && opt.bs_name) {
			char name[96];

			snprintf(name, sizeof(name), "%s-%u", opt.bs_name, got);
			b64_dump(name, bs_buf, bs_len);
			bs_len = 0;
		}
		got++;
	}
	free(ubuf);
	LOG("recording: %u pictures, %u errors", got, errors);
	if (opt.enc != HD_CODEC_TYPE_JPEG && opt.bs_name)
		b64_dump(opt.bs_name, bs_buf, bs_len);
	if (got < opt.count)
		failures++;
	return got == opt.count ? 0 : -1;
}

/* ---- pulls ---- */

/* bound: the picture a running capture path made */
static void pull_bound(void)
{
	unsigned int i;

	for (i = 0; i < opt.nch; i++) {
		HD_VIDEO_FRAME f;
		HD_RESULT r;

		memset(&f, 0, sizeof(f));
		r = hd_videocap_pull_out_buf(cap_path[i], &f, 500);
		if (r != HD_OK) {
			LOG("videocap %u pull_out_buf: %d", i, (int)r);
			failures++;
			continue;
		}
		check_frame(i, "bound", &f);
		r = hd_videocap_release_out_buf(cap_path[i], &f);
		if (r != HD_OK) {
			LOG("videocap %u release_out_buf: %d", i, (int)r);
			failures++;
		}
	}
}

/* unbound: user triggers into a block of the tool's, per channel opt.user_pics pictures */
static int run_pull(void)
{
	unsigned int i, k, w = opt.cap_w ? opt.cap_w : opt.in_w, h = opt.cap_h ? opt.cap_h : opt.in_h;
	HD_VIDEO_FRAME f;
	UINT32 size;
	HD_RESULT r;

	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.dim.w = w;
	f.dim.h = h;
	f.pxlfmt = opt.fmt;
	size = hd_common_mem_calc_buf_size(&f);
	for (i = 0; i < opt.nch; i++) {
		HD_COMMON_MEM_VB_BLK blk;
		UINTPTR pa;

		if (set_cap(cap_path[i], w, h, 2) < 0)
			return -1;
		if (i == 0 && opt.crop && set_crop(cap_path[0]) < 0)
			return -1;
		blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, size, DDR_ID0);
		if (blk == HD_COMMON_MEM_VB_INVALID_BLK)
			FAIL("hd_common_mem_get_block", -1);
		pa = hd_common_mem_blk2pa(blk);
		for (k = 0; k < opt.user_pics && !stop_flag; k++) {
			HD_VIDEO_FRAME in, out;

			memset(&in, 0, sizeof(in));
			in.sign = MAKEFOURCC('V', 'F', 'R', 'M');
			in.ddr_id = DDR_ID0;
			in.dim.w = w;
			in.dim.h = h;
			in.pxlfmt = opt.fmt;
			in.phy_addr[0] = pa;
			r = hd_videocap_push_in_buf(cap_path[i], &in, 500);
			if (r != HD_OK) {
				LOG("videocap %u push_in_buf: %d", i, (int)r);
				failures++;
				break;
			}
			memset(&out, 0, sizeof(out));
			out.sign = MAKEFOURCC('V', 'F', 'R', 'M');
			out.ddr_id = DDR_ID0;
			out.dim.w = w;
			out.dim.h = h;
			out.pxlfmt = opt.fmt;
			/* the buffer to capture into: the pull's frame names it too */
			out.phy_addr[0] = pa;
			r = hd_videocap_pull_out_buf(cap_path[i], &out, 1000);
			if (r != HD_OK) {
				LOG("videocap %u pull_out_buf: %d", i, (int)r);
				failures++;
				continue;
			}
			if (!out.dim.w)
				out.dim = in.dim;
			if (!out.pxlfmt)
				out.pxlfmt = opt.fmt;
			if (i == 0 && opt.crop)
				LOG("cropped: %ux%u", (unsigned)out.dim.w, (unsigned)out.dim.h);
			check_frame(i, "user", &out);
		}
		hd_common_mem_release_block(blk);
	}
	return 0;
}

/* ---- main ---- */

/* -M: privacy masks on channel 0 */
static HD_PATH_ID mask_path[2];

static void masks_on(void)
{
	HD_OSG_PALETTE_TBL pal;
	HD_OSG_MASK_ATTR m;
	unsigned int k;
	HD_RESULT r;

	memset(&pal, 0, sizeof(pal));
	pal.pal_y[1] = 0xa0; pal.pal_cb[1] = 0x30; pal.pal_cr[1] = 0x50;
	pal.pal_y[2] = 0x50; pal.pal_cb[2] = 0xc0; pal.pal_cr[2] = 0x40;
	r = hd_videocap_set(cap_path[0], HD_VIDEOCAP_PARAM_IN_PALETTE_TABLE, &pal);
	LOG("masks: IN_PALETTE_TABLE %d", (int)r);
	memset(&pal, 0, sizeof(pal));
	r = hd_videocap_get(cap_path[0], HD_VIDEOCAP_PARAM_IN_PALETTE_TABLE, &pal);
	LOG("masks: get IN_PALETTE_TABLE %d: 1 = %02x %02x %02x, 2 = %02x %02x %02x", (int)r, pal.pal_y[1], pal.pal_cb[1],
	    pal.pal_cr[1], pal.pal_y[2], pal.pal_cb[2], pal.pal_cr[2]);
	for (k = 0; k < 2; k++) {
		UINT32 x0 = k ? 384 : 64;

		r = hd_videocap_open(HD_VIDEOCAP_IN(0, 0), HD_VIDEOCAP_OUT(0, HD_MASK(k)), &mask_path[k]);
		LOG("masks: open mask %u: %d %#x", k, (int)r, (unsigned)mask_path[k]);
		memset(&m, 0, sizeof(m));
		m.type = HD_OSG_MASK_TYPE_SOLID;
		m.color = k ? 2 : 1;
		m.alpha = k ? 128 : 255;
		m.position[0].x = x0; m.position[0].y = 64;
		m.position[1].x = x0 + 256; m.position[1].y = 64;
		m.position[2].x = x0 + 256; m.position[2].y = 256;
		m.position[3].x = x0; m.position[3].y = 256;
		r = hd_videocap_set(mask_path[k], HD_VIDEOCAP_PARAM_OUT_MASK_ATTR, &m);
		LOG("masks: OUT_MASK_ATTR %u: %d", k, (int)r);
		r = hd_videocap_start(mask_path[k]);
		LOG("masks: start %u: %d", k, (int)r);
	}
	sleep(2);	/* a few captured, scaled and shown pictures later */
	printf("=== shot mask\n");
}

static void masks_off(void)
{
	HD_RESULT r = hd_videocap_stop_list(mask_path, 2);
	unsigned int k;

	LOG("masks: stop %d", (int)r);
	sleep(2);
	printf("=== shot maskoff\n");
	for (k = 0; k < 2; k++)
		hd_videocap_close(mask_path[k]);
}

static int parse_dim(const char *s, unsigned int *w, unsigned int *h)
{
	return sscanf(s, "%ux%u", w, h) == 2 ? 0 : -1;
}

static void usage(void)
{
	printf("usage: hdal-cap [-i] [-m lv|rec|recd|lvrec|pull|none] [-n N] [-p PATH] [-S WxH] [-r FPS] [-W WxH] [-E WxH]\n"
	       "                [-F 420|422] [-o 1080|1024] [-P SECS] [-C] [-Z SECS] [-e h264|h265|jpeg] [-N N]\n"
	       "                [-b KBPS] [-B NAME] [-k N] [-t SECS] [-R]\n");
}

int main(int argc, char **argv)
{
	unsigned long long t0, next_pull;
	unsigned int i;
	HD_RESULT r;
	int c, rec, lv;

	while ((c = getopt(argc, argv, "Z:im:n:p:S:r:W:E:F:o:d:P:Ce:N:b:B:k:t:RM:D")) != -1) {
		switch (c) {
		case 'i': opt.init = 1; break;
		case 'm':
			opt.mode = !strcmp(optarg, "rec") ? M_REC : !strcmp(optarg, "recd") ? M_RECD :
				   !strcmp(optarg, "lvrec") ? M_LVREC : !strcmp(optarg, "pull") ? M_PULL :
				   !strcmp(optarg, "none") ? M_NONE : M_LV;
			break;
		case 'n': opt.nch = atoi(optarg); break;
		case 'p': opt.path = atoi(optarg); break;
		case 'S': if (parse_dim(optarg, &opt.in_w, &opt.in_h) < 0) { usage(); return 2; } break;
		case 'r': opt.fps = atoi(optarg); break;
		case 'W': if (parse_dim(optarg, &opt.cap_w, &opt.cap_h) < 0) { usage(); return 2; } break;
		case 'E': if (parse_dim(optarg, &opt.enc_w, &opt.enc_h) < 0) { usage(); return 2; } break;
		case 'F': opt.fmt = atoi(optarg) == 422 ? HD_VIDEO_PXLFMT_YUV422_ONE : HD_VIDEO_PXLFMT_YUV420; break;
		case 'd': opt.dev = atoi(optarg) == 1; break;
		case 'o':
			if (!strcmp(optarg, "pal"))
				opt.cvbs = 1;
			if (atoi(optarg) == 1024) {
				opt.hdmi = HD_VIDEOOUT_HDMI_1024X768P60;
				opt.in_dim = HD_VIDEOOUT_IN_1024x768;
				opt.disp_w = 1024;
				opt.disp_h = 768;
			}
			break;
		case 'P': opt.pull_every = atoi(optarg); break;
		case 'C': opt.crop = 1; break;
		case 'Z': opt.resize_at = atoi(optarg); break;
		case 'M': opt.mask_at = atoi(optarg); break;
		case 'e':
			opt.enc = !strcmp(optarg, "h265") ? HD_CODEC_TYPE_H265 :
				  !strcmp(optarg, "jpeg") ? HD_CODEC_TYPE_JPEG : HD_CODEC_TYPE_H264;
			break;
		case 'N': opt.count = atoi(optarg); break;
		case 'b': opt.kbps = atoi(optarg); break;
		case 'B': opt.bs_name = optarg; break;
		case 'k': opt.user_pics = atoi(optarg); break;
		case 't': opt.secs = atoi(optarg); break;
		case 'R': opt.readback = 1; break;
		case 'D': opt.di = 1; break;
		default: usage(); return 2;
		}
	}
	if (opt.nch < 1 || opt.nch > MAX_CH) {
		usage();
		return 2;
	}
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	setvbuf(stdout, NULL, _IOLBF, 0);
	lv = opt.mode == M_LV || opt.mode == M_LVREC;
	rec = opt.mode == M_REC || opt.mode == M_RECD || opt.mode == M_LVREC;

	if ((r = hd_common_init(0)) != HD_OK)
		FAIL("hd_common_init", r);
	if (opt.init && init_pools() < 0)
		return 1;
	if ((r = hd_videocap_init()) != HD_OK)
		FAIL("hd_videocap_init", r);
	if (opt.init && init_capture() < 0)
		return 1;
	if ((r = hd_videoproc_init()) != HD_OK)
		FAIL("hd_videoproc_init", r);
	if ((r = hd_videoout_init()) != HD_OK)
		FAIL("hd_videoout_init", r);
	if (rec && (r = hd_videoenc_init()) != HD_OK)
		FAIL("hd_videoenc_init", r);
	if (opt.init && lv && init_display() < 0)
		return 1;

	for (i = 0; i < opt.nch; i++) {
		if ((r = hd_videocap_open(HD_VIDEOCAP_IN(i, 0), HD_VIDEOCAP_OUT(i, opt.path), &cap_path[i])) != HD_OK)
			FAIL("hd_videocap_open", r);
		if (i == 0)
			show_caps(cap_path[0]);
	}
	if (lv && open_lv() < 0)
		return 1;
	if (lv && opt.crop && set_crop(cap_path[0]) < 0)
		return 1;
	if (opt.mode == M_LVREC) {
		if ((r = hd_videocap_open(HD_VIDEOCAP_IN(0, 0), HD_VIDEOCAP_OUT(0, REC2), &cap2_path)) != HD_OK)
			FAIL("hd_videocap_open(out 1)", r);
		if (open_rec(cap2_path, HD_VIDEOCAP_OUT(0, REC2), 0) < 0)
			return 1;
	} else if (rec && open_rec(cap_path[0], HD_VIDEOCAP_OUT(0, opt.path), opt.mode == M_RECD) < 0) {
		return 1;
	}

	/* start: capture first, then the units downstream (the SDK samples' order) */
	if (lv) {
		if ((r = hd_videocap_start_list(cap_path, opt.nch)) != HD_OK)
			FAIL("hd_videocap_start_list", r);
		if ((r = hd_videoproc_start_list(proc_path, opt.nch)) != HD_OK)
			FAIL("hd_videoproc_start_list", r);
		if ((r = hd_videoout_start_list(out_path, opt.nch)) != HD_OK)
			FAIL("hd_videoout_start_list", r);
	}
	if (rec) {
		HD_PATH_ID cp = opt.mode == M_LVREC ? cap2_path : cap_path[0];

		if ((r = hd_videocap_start(cp)) != HD_OK)
			FAIL("hd_videocap_start(rec)", r);
		if (opt.mode != M_RECD && (r = hd_videoproc_start(rec_proc)) != HD_OK)
			FAIL("hd_videoproc_start(rec)", r);
		if ((r = hd_videoenc_start(enc_path)) != HD_OK)
			FAIL("hd_videoenc_start", r);
	}
	LOG("running (mode %d, %u channels)", opt.mode, opt.nch);
	printf("=== hdal-cap started\n");

	t0 = now_ms();
	if (opt.mode == M_PULL) {
		run_pull();
	} else if (rec) {
		run_rec(t0 + opt.secs * 1000ull);
	}
	next_pull = t0 + opt.pull_every * 1000ull;
	while (lv && !stop_flag && (!opt.secs || now_ms() - t0 < opt.secs * 1000ull)) {
		if (opt.resize_at && now_ms() - t0 >= opt.resize_at * 1000ull) {
			HD_VIDEOCAP_OUT o;

			opt.resize_at = 0;
			memset(&o, 0, sizeof(o));
			hd_videocap_get(cap_path[0], HD_VIDEOCAP_PARAM_OUT, &o);
			o.dim.w = ALIGN_FLOOR(o.dim.w / 2, 16);
			o.dim.h = ALIGN_FLOOR(o.dim.h / 2, 2);
			r = hd_videocap_set(cap_path[0], HD_VIDEOCAP_PARAM_OUT, &o);
			LOG("channel 0: capture output %ux%u: %d, start again: %d", (unsigned)o.dim.w, (unsigned)o.dim.h,
			    (int)r, (int)hd_videocap_start(cap_path[0]));
		}
		if (opt.mask_at && now_ms() - t0 >= opt.mask_at * 1000ull && !mask_path[0]) {
			masks_on();
		} else if (opt.mask_at && mask_path[0] && now_ms() - t0 >= 2 * opt.mask_at * 1000ull) {
			masks_off();
			opt.mask_at = 0;
		}
		if (opt.pull_every && now_ms() >= next_pull) {
			/* a harness takes a screendump when it sees this */
			printf("=== shot p%llu\n", (next_pull - t0) / 1000);
			pull_bound();
			next_pull += opt.pull_every * 1000ull;
		}
		usleep(100000);
	}
	if (rec && !lv && opt.pull_every)
		pull_bound();

	/* stop and close */
	if (rec) {
		hd_videoenc_stop(enc_path);
		if (opt.mode != M_RECD)
			hd_videoproc_stop(rec_proc);
		hd_videocap_stop(opt.mode == M_LVREC ? cap2_path : cap_path[0]);
	}
	if (lv) {
		hd_videocap_stop_list(cap_path, opt.nch);
		hd_videoproc_stop_list(proc_path, opt.nch);
		hd_videoout_stop_list(out_path, opt.nch);
		for (i = 0; i < opt.nch; i++) {
			hd_videocap_unbind(HD_VIDEOCAP_OUT(i, opt.path));
			hd_videoproc_unbind(HD_VIDEOPROC_OUT(i, 0));
			hd_videoproc_close(proc_path[i]);
			hd_videoout_close(out_path[i]);
		}
		hd_videoout_close(out_ctrl);
	}
	if (rec) {
		hd_videocap_unbind(opt.mode == M_LVREC ? HD_VIDEOCAP_OUT(0, REC2) : HD_VIDEOCAP_OUT(0, opt.path));
		if (opt.mode != M_RECD) {
			hd_videoproc_unbind(HD_VIDEOPROC_OUT(8, 0));
			hd_videoproc_close(rec_proc);
		}
		hd_videoenc_close(enc_path);
		if (opt.mode == M_LVREC)
			hd_videocap_close(cap2_path);
		hd_videoenc_uninit();
	}
	for (i = 0; i < opt.nch; i++)
		hd_videocap_close(cap_path[i]);
	hd_videoout_uninit();
	hd_videoproc_uninit();
	hd_videocap_uninit();
	hd_common_uninit();
	LOG("done, %u failures", failures);
	return failures ? 1 : 0;
}
