// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-play: play an H.264/H.265 file (Annex B) on the display through the
 * HDAL API: videodec -> videoproc -> videoout, 1 or 4 windows.
 *
 * A test program for libhdal: it uses only the public API, so the same
 * source builds against this library or any API-compatible HDAL.
 *
 *   hdal-play -i -f cam.h264 -n 4 -t 60
 *
 *   -i         also do what a board's "module_init" does first: lay the
 *              memory pools and set up the display (planes, GUI off)
 *   -f FILE    the stream; -c h264|h265 (default from the extension)
 *   -W/-H      stream size (default 640x360), -r fps (default 10)
 *   -n N       windows: 1 or 4 (each decodes the same stream)
 *   -o MODE    1080 (HDMI 1920x1080p60, default), 720, 1024 (1024x768);
 *              with -d 1: ntsc (CVBS, default), pal
 *   -d DEV     the display: 0 (LCD310, HDMI; default) or 1 (LCD210, CVBS);
 *              -i sets up display 0 first, then 1 (as a board's App does)
 *   -t SECS    run time (default 30; 0 = until killed)
 *   -u         user-trigger mode: no binding; each picture is decoded,
 *              scaled and shown with push_in_buf calls
 *   -b         bound mode: push bitstreams from pool blocks with
 *              hd_videodec_push_in_buf instead of hd_videodec_send_list
 *   -E N       window N gets no stream (it must stay black)
 *   -K         ... and gets a black still picture with HD_VIDEOOUT_PARAM_CLEAR_WIN
 *   -k         ... a red one (CLEAR_WIN, a colour no window shows otherwise)
 *   -C SECS    bound: SECS seconds into playback, crop every window's input to
 *              its left half while the lines run (HD_VIDEOPROC_PARAM_IN_CROP)
 *   -P SECS    bound: every SECS seconds pull the current picture of window 0
 *              from videodec, videoproc and videoout (pull_out_buf, from a
 *              thread of its own while the stream goes on), report its
 *              colour bars, release it
 *   -x SECS    bound: SECS seconds into playback, CLEAR_WIN of a red picture on
 *              the last window by apply (HD_ACTIVE_BY_APPLY), then that window's
 *              line stopped (its graph applied without it): the window turns red
 *   -z N       bound, with -P: after the stream, N more pulls 1 s apart with
 *              nothing fed (the lines still running: the shown picture)
 *   -w N       bound: N times, 3 s apart, write back what display 0 shows
 *              (HD_VIDEOOUT_PARAM_WRITEBACK_BUF, a 640x352 YUV420 frame),
 *              report its colour bars and encode it (-e jpeg, default, or
 *              h264; videoenc push_in_buf, the "zero channel"), printing
 *              the bitstream base64 between "=== BS begin wb-K" / "end"
 *   -Q N       start batching: max_queue_pathid N, start_wait 200 ms, every
 *              path started on its own (hd_*_start)
 *   -S SECS    bound: SECS seconds into playback, stamps and masks on the
 *              display (window 0's OSG paths): an ARGB1555 stamp (64x32, left
 *              half red, right half green, a transparent 8-pixel stripe in
 *              the middle) at (64, 48), a solid mask in palette colour 1 at
 *              (160, 48)-(239, 111), a hollow one in colour 2 at (256, 48)-
 *              (335, 111), a 16x16 mosaic at (352, 48)-(447, 143); "=== shot
 *              osg"; SECS later all stopped, "=== shot osgoff"
 *   -V SECS    bound: SECS seconds into playback, VPE mask window 0 of window
 *              0's videoproc (HD_VIDEOPROC_PARAM_VPEMASK_ATTR: inside the
 *              rectangle (320, 200)-(480, 300), alpha 256, palette entry 0),
 *              read back; "=== shot vpe"; SECS later off, "=== shot vpeoff"
 *   -G         before playing, every hd_videoproc_set / get id on window 0's
 *              path and the ctrl path (the ids that change the line: get
 *              only), CTRL, SCA_WK_BUF and pattern checks; "R ..." lines
 *   -A SECS    bound: SECS seconds into playback, pattern image 1 (320x180
 *              YUV420, left half red, right half blue) selected on window
 *              0's videoproc into the top right quarter of its window (the
 *              rest palette colour 0), read back; "=== shot pat"; SECS
 *              later off, "=== shot patoff"
 *   -Y         share the HDAL with later processes (hd_common_share_init(1)
 *              before hd_common_init; see tools/hdal-common.c -c)
 *   -F 422     display 0's video plane YUV422 (U Y V Y) instead of YUV420
 *              (NA51068's vendor modules keep their plane format 4:2:2 in
 *              what vpd tells the library)
 *   -q         quiet
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "hdal.h"
#include "hdal-base.h"


#define MAX_WIN		4

static struct {
	const char *file;
	HD_VIDEO_CODEC codec;
	unsigned int w, h, fps, nwin, secs;
	int init, user, blk, quiet, clear, share;
	unsigned int crop_at, pull_every, queue, wb_count, paused_pulls, stop_at, osg_at, vpe_at, pat_at;
	int probe;
	int lmode;		/* -L: 1 poll (videoproc output not bound), 2 send (its input not bound), 3 bpoll (poll a bound line) */
	HD_VIDEO_CODEC wb_codec;
	int empty;
	unsigned int dev, cvbs, p422;
	HD_VIDEOOUT_HDMI_ID hdmi;
	HD_VIDEOOUT_INPUT_DIM in_dim;
	unsigned int disp_w, disp_h;
} opt = {
	.codec = HD_CODEC_TYPE_H264, .w = 640, .h = 360, .fps = 10, .nwin = 1, .secs = 30,
	.hdmi = HD_VIDEOOUT_HDMI_1920X1080P60, .in_dim = HD_VIDEOOUT_IN_1920x1080,
	.disp_w = 1920, .disp_h = 1080, .empty = -1,
};

static volatile int stop_flag;

#define LOG(fmt, ...)	do { if (!opt.quiet) printf("hdal-play: " fmt "\n", ##__VA_ARGS__); } while (0)
#define FAIL(what, r)	do { printf("hdal-play: %s failed: %d\n", what, (int)(r)); return -1; } while (0)

static void on_signal(int sig)
{
	(void)sig;
	stop_flag = 1;
}

/* ---- the stream: split an Annex B file into access units ---- */

struct au {
	size_t off, len;
};

static unsigned char *bs;
static size_t bs_len;
static struct au *aus;
static size_t n_aus;

static int nal_starts_picture(const unsigned char *p, size_t n, HD_VIDEO_CODEC codec)
{
	if (codec == HD_CODEC_TYPE_H264) {
		int t = p[0] & 0x1f;

		/* a slice whose first_mb_in_slice (ue(v)) is 0: first bit 1 */
		return (t == 1 || t == 5) && n > 1 && (p[1] & 0x80);
	} else {
		int t = (p[0] >> 1) & 0x3f;

		/* a VCL NAL with first_slice_segment_in_pic_flag */
		return t <= 31 && n > 2 && (p[2] & 0x80);
	}
}

static int nal_is_vcl(const unsigned char *p, HD_VIDEO_CODEC codec)
{
	if (codec == HD_CODEC_TYPE_H264) {
		int t = p[0] & 0x1f;

		return t >= 1 && t <= 5;
	}
	return ((p[0] >> 1) & 0x3f) <= 31;
}

static int load_stream(const char *path)
{
	FILE *f = fopen(path, "rb");
	struct stat st;
	size_t i, cap = 0, au_start = 0;
	int have_vcl = 0;

	if (!f || fstat(fileno(f), &st) < 0) {
		printf("hdal-play: %s: %s\n", path, strerror(errno));
		return -1;
	}
	bs_len = st.st_size;
	bs = malloc(bs_len + 4);
	if (!bs || fread(bs, 1, bs_len, f) != bs_len) {
		fclose(f);
		return -1;
	}
	fclose(f);
	for (i = 0; i + 3 < bs_len; i++) {
		size_t sc;

		if (bs[i] || bs[i + 1] || !(bs[i + 2] == 1 || (bs[i + 2] == 0 && bs[i + 3] == 1)))
			continue;
		sc = bs[i + 2] == 1 ? 3 : 4;
		if (i + sc >= bs_len)
			break;
		/* a new picture, or a non-VCL NAL after the last picture's slices */
		if (have_vcl && (nal_starts_picture(bs + i + sc, bs_len - i - sc, opt.codec) ||
				 !nal_is_vcl(bs + i + sc, opt.codec))) {
			if (n_aus == cap) {
				cap = cap ? cap * 2 : 256;
				aus = realloc(aus, cap * sizeof(*aus));
			}
			aus[n_aus].off = au_start;
			aus[n_aus].len = i - au_start;
			n_aus++;
			au_start = i;
			have_vcl = 0;
		}
		if (nal_is_vcl(bs + i + sc, opt.codec))
			have_vcl = 1;
		i += sc - 1;
	}
	if (have_vcl) {
		if (n_aus == cap)
			aus = realloc(aus, (cap + 1) * sizeof(*aus));
		aus[n_aus].off = au_start;
		aus[n_aus].len = bs_len - au_start;
		n_aus++;
	}
	LOG("%s: %zu bytes, %zu pictures", path, bs_len, n_aus);
	return n_aus ? 0 : -1;
}

/*
 * A bitstream block: a picture's raw size, or the largest access unit of
 * the file if that is more (every one is copied into it whole)
 */
static size_t bs_block_size(void)
{
	size_t i, n = (size_t)opt.w * opt.h * 3 / 2;

	for (i = 0; i < n_aus; i++)
		if (aus[i].len > n)
			n = aus[i].len;
	return ALIGN_CEIL(n, 4096);
}

/* ---- "module_init": pools and display ---- */

#define KB	1024u
static const struct {
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 kb;
} pools[] = {
	/* one block per pool, the units carve their buffers out of it */
	{ HD_COMMON_MEM_COMMON_POOL, 6120 },
	{ HD_COMMON_MEM_DISP_DEC_IN_POOL, 8164 },
	{ HD_COMMON_MEM_DISP_DEC_OUT_POOL, 51008 },
	{ HD_COMMON_MEM_DISP_DEC_OUT_RATIO_POOL, 12240 },
	{ HD_COMMON_MEM_DEC_TILE_POOL, 3312 },
	{ HD_COMMON_MEM_DISP0_IN_POOL, 40960 },	/* 4 windows x 3 frames of 1080p */
	{ HD_COMMON_MEM_DISP0_FB_POOL, 8160 },
	{ HD_COMMON_MEM_OSG_POOL, 4096 },
	{ HD_COMMON_MEM_ENC_REF_POOL, 3072 },	/* -w -e h264: the encoder's reference frames (640x352) */
	{ HD_COMMON_MEM_DISP1_IN_POOL, 9720 },	/* -d 1: 4 windows x 3 frames of 720x576 YUV422 */
	{ HD_COMMON_MEM_DISP1_FB_POOL, 1700 },
	{ HD_COMMON_MEM_USER_BLK, 32768 },
};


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
	if (fd < 0 || hdal_base_ioctl(fd, &hb) < 0) {
		printf("hdal-play: no HDAL memory base (/dev/nvtmem0): %s\n", strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	LOG("DDR0 HDAL memory %#lx + %#lx", (unsigned long)hb.base[0], (unsigned long)hb.size[0]);
	next = hb.base[0];
	memset(&cfg, 0, sizeof(cfg));
	for (i = j = 0; i < sizeof(pools) / sizeof(pools[0]); i++) {
		UINT32 size = ALIGN_CEIL(pools[i].kb * KB, 4096);

		/* display 1's pools only when it is used */
		if (!opt.dev && (pools[i].type == HD_COMMON_MEM_DISP1_IN_POOL ||
				 pools[i].type == HD_COMMON_MEM_DISP1_FB_POOL))
			continue;
		if (pools[i].type == HD_COMMON_MEM_ENC_REF_POOL && !(opt.wb_count && opt.wb_codec == HD_CODEC_TYPE_H264))
			continue;
		/* the last pool (user blocks) takes what is left of a smaller HDAL memory, 8 MiB at least */
		if (i == sizeof(pools) / sizeof(pools[0]) - 1 && next + size - hb.base[0] > hb.size[0] &&
		    hb.base[0] + hb.size[0] >= next + 8 * KB * KB) {
			size = ALIGN_FLOOR(hb.base[0] + hb.size[0] - next, 4096);
			LOG("user block pool: %u KiB", size / KB);
		}
		cfg.pool_info[j].type = pools[i].type;
		cfg.pool_info[j].blk_size = size;
		cfg.pool_info[j].blk_cnt = 1;
		cfg.pool_info[j].ddr_id = DDR_ID0;
		cfg.pool_info[j].start_addr = next;
		next += size;
		j++;
	}
	if (next - hb.base[0] > hb.size[0]) {
		printf("hdal-play: pools need %#lx bytes, HDAL memory is %#lx\n",
		       (unsigned long)(next - hb.base[0]), (unsigned long)hb.size[0]);
		return -1;
	}
	r = hd_common_mem_init(&cfg);
	if (r != HD_OK)
		FAIL("hd_common_mem_init", r);
	return 0;
}

/*
 * One display's set-up: device 0 HDMI (YUV420 video plane, ARGB1555 GUI),
 * device 1 CVBS (LCD210: a YUV422 video plane of 720x480 / 720x576, ARGB1555
 * GUI, an 8-bit cursor plane).
 */
static int init_display_dev(unsigned int d)
{
	HD_PATH_ID ctrl;
	HD_COMMON_MEM_POOL_INFO in_pool, fb_pool;
	HD_VIDEOOUT_DEV_CONFIG dev;
	HD_VIDEOOUT_DEVNVR_CONFIG *nvr = &dev.devnvr_cfg;
	HD_FB_FMT fb_fmt;
	HD_FB_ENABLE fb_en;
	HD_RESULT r;
	UINTPTR fb_next;
	unsigned int w = d ? 720 : opt.disp_w, h = d ? (opt.cvbs ? 576 : 480) : opt.disp_h;
	int i;

	r = hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(d), &ctrl);
	if (r != HD_OK)
		FAIL("hd_videoout_open(ctrl)", r);
	memset(&in_pool, 0, sizeof(in_pool));
	in_pool.type = d ? HD_COMMON_MEM_DISP1_IN_POOL : HD_COMMON_MEM_DISP0_IN_POOL;
	in_pool.ddr_id = DDR_ID0;
	r = hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &in_pool);
	if (r != HD_OK)
		FAIL("hd_common_mem_get(DISP_IN)", r);
	memset(&fb_pool, 0, sizeof(fb_pool));
	fb_pool.type = d ? HD_COMMON_MEM_DISP1_FB_POOL : HD_COMMON_MEM_DISP0_FB_POOL;
	fb_pool.ddr_id = DDR_ID0;
	r = hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &fb_pool);
	if (r != HD_OK)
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
	/* plane 0: the video plane, in the DISP_IN pool */
	nvr->plane[0].max_w = w;
	nvr->plane[0].max_h = h;
	nvr->plane[0].max_bpp = d || opt.p422 ? 16 : 12;
	nvr->plane[0].ddr_id = DDR_ID0;
	nvr->plane[0].buf_paddr = in_pool.start_addr;
	nvr->plane[0].buf_len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16) * (d || opt.p422 ? 16 : 12) / 8, 4096);
	/* plane 1: the GUI (ARGB1555), in the DISP_FB pool; left disabled */
	fb_next = fb_pool.start_addr;
	nvr->plane[1].max_w = w;
	nvr->plane[1].max_h = h;
	nvr->plane[1].max_bpp = 16;
	nvr->plane[1].ddr_id = DDR_ID0;
	nvr->plane[1].buf_paddr = fb_next;
	nvr->plane[1].buf_len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16) * 2, 4096);
	if (d) {
		/* plane 2 (LCD210): after the GUI */
		nvr->plane[2].max_w = w;
		nvr->plane[2].max_h = h;
		nvr->plane[2].max_bpp = 8;
		nvr->plane[2].ddr_id = DDR_ID0;
		nvr->plane[2].buf_paddr = fb_next + nvr->plane[1].buf_len;
		nvr->plane[2].buf_len = ALIGN_CEIL(ALIGN_CEIL(w, 16) * ALIGN_CEIL(h, 16), 4096);
	}
	/*
	 * The planes' memory can only be given while the display's frame
	 * buffers do not exist yet; when the display driver was loaded with its
	 * own set-up (the open modules make the frame buffers at load), keep it.
	 */
	r = hd_videoout_set(ctrl, HD_VIDEOOUT_PARAM_DEV_CONFIG, &dev);
	if (r != HD_OK)
		LOG("display %u: DEV_CONFIG refused (%d): display already set up, keeping it", d, (int)r);
	for (i = 0; i < 2; i++) {
		fb_fmt.fb_id = i;
		fb_fmt.fmt = i ? HD_VIDEO_PXLFMT_ARGB1555 : d || opt.p422 ? HD_VIDEO_PXLFMT_YUV422_ONE : HD_VIDEO_PXLFMT_YUV420;
		r = hd_videoout_set(ctrl, HD_VIDEOOUT_PARAM_FB_FMT, &fb_fmt);
		if (r != HD_OK)
			FAIL("hd_videoout_set(FB_FMT)", r);
		fb_en.fb_id = i;
		fb_en.enable = i == 0;
		r = hd_videoout_set(ctrl, HD_VIDEOOUT_PARAM_FB_ENABLE, &fb_en);
		if (r != HD_OK)
			FAIL("hd_videoout_set(FB_ENABLE)", r);
	}
	r = hd_videoout_close(ctrl);
	if (r != HD_OK)
		FAIL("hd_videoout_close(ctrl)", r);
	LOG("display %u: %ux%u, video plane at %#lx", d, w, h, (unsigned long)in_pool.start_addr);
	return 0;
}

static int init_display(void)
{
	if (init_display_dev(0) < 0)
		return -1;
	return opt.dev ? init_display_dev(opt.dev) : 0;
}

/* ---- playback ---- */

static HD_PATH_ID dec_path[MAX_WIN], proc_path[MAX_WIN], out_path[MAX_WIN], out_ctrl;
static HD_VIDEOOUT_SYSCAPS out_caps;
static HD_FB_FMT plane_fmt;

static void win_rect(unsigned int i, HD_URECT *r)
{
	unsigned int dw = out_caps.input_dim.w, dh = out_caps.input_dim.h;

	if (opt.nwin == 1) {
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

static int clear_window(unsigned int w, CLEAR_WINDOW_MODE mode);

static int setup_paths(void)
{
	unsigned int i;
	HD_RESULT r;

	r = hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_CTRL(opt.dev), &out_ctrl);
	if (r != HD_OK)
		FAIL("hd_videoout_open(ctrl)", r);
	r = hd_videoout_get(out_ctrl, HD_VIDEOOUT_PARAM_SYSCAPS, &out_caps);
	if (r != HD_OK)
		FAIL("hd_videoout_get(SYSCAPS)", r);
	plane_fmt.fb_id = HD_FB0;
	r = hd_videoout_get(out_ctrl, HD_VIDEOOUT_PARAM_FB_FMT, &plane_fmt);
	if (r != HD_OK)
		FAIL("hd_videoout_get(FB_FMT)", r);
	LOG("videoout: plane %ux%u fmt %#x, output %ux%u", (unsigned)out_caps.input_dim.w,
	    (unsigned)out_caps.input_dim.h, (unsigned)plane_fmt.fmt, (unsigned)out_caps.output_dim.w,
	    (unsigned)out_caps.output_dim.h);

	for (i = 0; i < opt.nwin; i++) {
		HD_VIDEODEC_PATH_CONFIG dcfg;
		HD_VIDEODEC_IN din;
		HD_VIDEOPROC_DEV_CONFIG pcfg;
		HD_VIDEOPROC_OUT pout;
		HD_VIDEOOUT_WIN_ATTR win;

		if ((r = hd_videodec_open(HD_VIDEODEC_IN(0, i), HD_VIDEODEC_OUT(0, i), &dec_path[i])) != HD_OK)
			FAIL("hd_videodec_open", r);
		if ((r = hd_videoproc_open(HD_VIDEOPROC_IN(i, 0), HD_VIDEOPROC_OUT(i, 0), &proc_path[i])) != HD_OK)
			FAIL("hd_videoproc_open", r);
		if ((r = hd_videoout_open(HD_VIDEOOUT_IN(opt.dev, i), HD_VIDEOOUT_OUT(opt.dev, 0), &out_path[i])) != HD_OK)
			FAIL("hd_videoout_open", r);

		memset(&dcfg, 0, sizeof(dcfg));
		dcfg.max_mem.codec_type = opt.codec;
		/* the H.264/H.265 decoder wants its frame size 64-aligned */
		dcfg.max_mem.dim.w = ALIGN_CEIL(opt.w, 64);
		dcfg.max_mem.dim.h = ALIGN_CEIL(opt.h, 64);
		dcfg.max_mem.frame_rate = opt.fps;
		dcfg.max_mem.bs_counts = 8;
		dcfg.max_mem.max_ref_num = 1;
		dcfg.max_mem.max_bitrate = 8 * 1024 * 1024;
		dcfg.data_pool[0].mode = HD_VIDEODEC_POOL_ENABLE;
		dcfg.data_pool[0].counts = HD_VIDEODEC_SET_COUNT(3, 0);
		dcfg.data_pool[0].max_counts = HD_VIDEODEC_SET_COUNT(3, 0);
		dcfg.data_pool[1].mode = HD_VIDEODEC_POOL_ENABLE;
		dcfg.data_pool[1].counts = HD_VIDEODEC_SET_COUNT(3, 0);
		dcfg.data_pool[1].max_counts = HD_VIDEODEC_SET_COUNT(3, 0);
		dcfg.data_pool[2].mode = HD_VIDEODEC_POOL_DISABLE;
		dcfg.data_pool[3].mode = HD_VIDEODEC_POOL_DISABLE;
		if ((r = hd_videodec_set(dec_path[i], HD_VIDEODEC_PARAM_PATH_CONFIG, &dcfg)) != HD_OK)
			FAIL("hd_videodec_set(PATH_CONFIG)", r);
		din.codec_type = opt.codec;
		/* the codec is PATH_CONFIG's too: NA51068's vendor library has no IN (HD_ERR_NG) */
		if ((r = hd_videodec_set(dec_path[i], HD_VIDEODEC_PARAM_IN, &din)) != HD_OK && r != HD_ERR_NG)
			FAIL("hd_videodec_set(IN)", r);

		memset(&pcfg, 0, sizeof(pcfg));
		pcfg.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
		pcfg.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(3, 0);
		pcfg.data_pool[1].mode = HD_VIDEOPROC_POOL_DISABLE;
		pcfg.data_pool[2].mode = HD_VIDEOPROC_POOL_DISABLE;
		pcfg.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
		if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_DEV_CONFIG, &pcfg)) != HD_OK)
			FAIL("hd_videoproc_set(DEV_CONFIG)", r);

		memset(&pout, 0, sizeof(pout));
		win_rect(i, &pout.rect);
		pout.bg.w = out_caps.input_dim.w;
		pout.bg.h = out_caps.input_dim.h;
		pout.pxlfmt = plane_fmt.fmt;
		pout.dir = HD_VIDEO_DIR_NONE;
		if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_OUT, &pout)) != HD_OK)
			FAIL("hd_videoproc_set(OUT)", r);

		memset(&win, 0, sizeof(win));
		win_rect(i, &win.rect);
		win.visible = 1;
		if ((r = hd_videoout_set(out_path[i], HD_VIDEOOUT_PARAM_IN_WIN_ATTR, &win)) != HD_OK)
			FAIL("hd_videoout_set(IN_WIN_ATTR)", r);

		if (opt.crop_at) {
			/* the whole picture; changed while running (same mode: the kernel is told at once) */
			HD_VIDEOPROC_CROP crop;

			memset(&crop, 0, sizeof(crop));
			crop.mode = HD_CROP_ON;
			crop.win.coord.w = crop.win.rect.w = opt.w;
			crop.win.coord.h = crop.win.rect.h = opt.h;
			if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_IN_CROP, &crop)) != HD_OK)
				FAIL("hd_videoproc_set(IN_CROP)", r);
		}
		if (opt.lmode == 2) {
			/* nothing bound to the videoproc's input: it says what send_list brings */
			HD_VIDEOPROC_IN pin;

			memset(&pin, 0, sizeof(pin));
			pin.func = 0;
			pin.dim.w = opt.w;
			pin.dim.h = opt.h;
			pin.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
			pin.dir = HD_VIDEO_DIR_NONE;
			pin.frc = HD_VIDEO_FRC_RATIO(1, 1);
			if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_IN, &pin)) != HD_OK)
				FAIL("hd_videoproc_set(IN)", r);
		}
		if (!opt.user) {
			if (opt.lmode != 2 &&
			    (r = hd_videodec_bind(HD_VIDEODEC_OUT(0, i), HD_VIDEOPROC_IN(i, 0))) != HD_OK)
				FAIL("hd_videodec_bind", r);
			if (opt.lmode != 1 &&
			    (r = hd_videoproc_bind(HD_VIDEOPROC_OUT(i, 0), HD_VIDEOOUT_IN(opt.dev, i))) != HD_OK)
				FAIL("hd_videoproc_bind", r);
		}
	}
	if (opt.queue) {
		/* one start at a time, batched by the library: one graph apply for all */
		if ((r = hd_common_set_max_queue_pathid(opt.queue)) != HD_OK ||
		    (r = hd_common_set_start_wait(200)) != HD_OK)
			FAIL("hd_common_set_max_queue_pathid/start_wait", r);
		for (i = 0; i < opt.nwin; i++) {
			if ((r = hd_videodec_start(dec_path[i])) != HD_OK)
				FAIL("hd_videodec_start", r);
			if ((r = hd_videoproc_start(proc_path[i])) != HD_OK)
				FAIL("hd_videoproc_start", r);
			if (!opt.user && (r = hd_videoout_start(out_path[i])) != HD_OK)
				FAIL("hd_videoout_start", r);
		}
		/* the last batch goes within start_wait */
		usleep(400 * 1000);
		if (opt.clear && opt.empty >= 0 && opt.empty < (int)opt.nwin)
			clear_window(opt.empty, HD_ACTIVE_IMMEDIATELY);
		return 0;
	}
	if (opt.lmode != 2 && (r = hd_videodec_start_list(dec_path, opt.nwin)) != HD_OK)
		FAIL("hd_videodec_start_list", r);
	if ((r = hd_videoproc_start_list(proc_path, opt.nwin)) != HD_OK)
		FAIL("hd_videoproc_start_list", r);
	/* a videoout input starts only with something bound to it */
	if (!opt.user && opt.lmode != 1 && (r = hd_videoout_start_list(out_path, opt.nwin)) != HD_OK)
		FAIL("hd_videoout_start_list", r);
	if (opt.clear && opt.empty >= 0 && opt.empty < (int)opt.nwin)
		clear_window(opt.empty, HD_ACTIVE_IMMEDIATELY);
	return 0;
}

/*
 * a black (or red) 320x180 YUV420 picture shown in window w with CLEAR_WIN;
 * vpd paints from it after the call returns: it is kept until the end
 */
static UINTPTR clear_pa;
static void *clear_va;

static int clear_window(unsigned int w, CLEAR_WINDOW_MODE mode)
{
	HD_VIDEOOUT_CLEAR_WIN cw;
	HD_RESULT r;
	unsigned int i;

	if (!clear_va && hd_common_mem_alloc((CHAR *)"clearwin", &clear_pa, &clear_va, 320 * 180 * 3 / 2, DDR_ID0) != HD_OK)
		FAIL("hd_common_mem_alloc(clear window picture)", -1);
	/* black, or (-k) red: Y 81, Cb 90, Cr 240 (NV21: Cr at the even byte) */
	memset(clear_va, opt.clear == 2 ? 81 : 16, 320 * 180);
	for (i = 0; i < 320 * 180 / 2; i += 2) {
		((unsigned char *)clear_va)[320 * 180 + i] = opt.clear == 2 ? 240 : 128;
		((unsigned char *)clear_va)[320 * 180 + i + 1] = opt.clear == 2 ? 90 : 128;
	}
	hd_common_mem_flush_cache(clear_va, 320 * 180 * 3 / 2);
	memset(&cw, 0, sizeof(cw));
	cw.input_dim.w = 320;
	cw.input_dim.h = 180;
	cw.in_fmt = HD_VIDEO_PXLFMT_YUV420;
	cw.buf = clear_va;
	win_rect(w, &cw.output_rect);
	cw.mode = mode;
	r = hd_videoout_set(out_path[w], HD_VIDEOOUT_PARAM_CLEAR_WIN, &cw);
	LOG("CLEAR_WIN on window %u (%s): %d", w, mode == HD_ACTIVE_BY_APPLY ? "by apply" : "at once", (int)r);
	return r == HD_OK ? 0 : -1;
}

static void teardown_paths(void)
{
	unsigned int i;

	if (opt.lmode != 2)
		hd_videodec_stop_list(dec_path, opt.nwin);
	hd_videoproc_stop_list(proc_path, opt.nwin);
	if (!opt.user && opt.lmode != 1)
		hd_videoout_stop_list(out_path, opt.nwin);
	for (i = 0; i < opt.nwin; i++) {
		if (!opt.user) {
			if (opt.lmode != 2)
				hd_videodec_unbind(HD_VIDEODEC_OUT(0, i));
			if (opt.lmode != 1)
				hd_videoproc_unbind(HD_VIDEOPROC_OUT(i, 0));
		}
		hd_videodec_close(dec_path[i]);
		hd_videoproc_close(proc_path[i]);
		hd_videoout_close(out_path[i]);
	}
	hd_videoout_close(out_ctrl);
	if (clear_va)
		hd_common_mem_free(clear_pa, clear_va);
	hd_videodec_uninit();
	hd_videoproc_uninit();
	hd_videoout_uninit();
}

/* A pool block, mapped. */
struct buf {
	HD_COMMON_MEM_VB_BLK blk;
	UINTPTR pa;
	void *va;
	UINT32 size;
};

static int buf_get(struct buf *b, HD_COMMON_MEM_POOL_TYPE pool, UINT32 size)
{
	b->size = size;
	b->blk = hd_common_mem_get_block(pool, size, DDR_ID0);
	if (b->blk == HD_COMMON_MEM_VB_INVALID_BLK)
		return -1;
	b->pa = hd_common_mem_blk2pa(b->blk);
	b->va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_CACHE, b->pa, size);
	if (!b->pa || !b->va) {
		hd_common_mem_release_block(b->blk);
		return -1;
	}
	return 0;
}

static void buf_put(struct buf *b)
{
	hd_common_mem_munmap(b->va, b->size);
	hd_common_mem_release_block(b->blk);
}

static unsigned long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000ull + ts.tv_nsec / 1000000;
}

/*
 * The fake camera's colour bars in a YUV420 (Y plane, then the chroma
 * pairs; NV21 on NA51068 / NA51103: Cr at the even byte, Cb at the odd
 * one) picture at pa: the bars sampled across rectangle r of a w-wide
 * frame whose luma plane has h lines; how many of the 8 have their colour
 * (left_half: the left half of the picture across r, each bar twice).
 */
static int bars_ok(UINTPTR pa, unsigned int w, unsigned int h, const HD_URECT *r, int left_half)
{
	static const unsigned char want[8][3] = {
		{ 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
		{ 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 },
	};
	UINT32 size = w * h * 3 / 2;
	unsigned char *p = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, pa, size);
	unsigned int k, good = 0;

	if (!p)
		return -1;
	for (k = 0; k < 8; k++) {
		unsigned int x = r->x + r->w * (2 * k + 1) / 16, y = r->y + r->h / 2;
		int Y = p[y * w + x], V = p[w * h + (y / 2) * w + (x & ~1u)] - 128,
		    U = p[w * h + (y / 2) * w + (x & ~1u) + 1] - 128;
		int c[3], i, ok = 1;
		unsigned int b = left_half ? k / 2 : k;

		Y = (Y - 16) * 298;
		c[0] = (Y + 409 * V + 128) >> 8;
		c[1] = (Y - 100 * U - 208 * V + 128) >> 8;
		c[2] = (Y + 516 * U + 128) >> 8;
		for (i = 0; i < 3; i++)
			if (c[i] - want[b][i] > 60 || want[b][i] - c[i] > 60)
				ok = 0;
		good += ok;
	}
	hd_common_mem_munmap(p, size);
	return good;
}

/* -P: window 0's current picture from each unit of its running line */
static void pull_check(void)
{
	static const char *const unit[] = { "videodec", "videoproc", "videoout" };
	unsigned int u;

	for (u = 0; u < 3; u++) {
		HD_VIDEO_FRAME f;
		HD_URECT rc = { 0, 0, opt.w, opt.h };
		HD_RESULT r, rr;
		UINTPTR pa;
		int bars, half;

		memset(&f, 0, sizeof(f));
		r = u == 0 ? hd_videodec_pull_out_buf(dec_path[0], &f, 1000) :
		    u == 1 ? hd_videoproc_pull_out_buf(proc_path[0], &f, 1000) :
			     hd_videoout_pull_out_buf(out_path[0], &f, 1000);
		if (r != HD_OK) {
			printf("hdal-play: pull %s: %d\n", unit[u], (int)r);
			continue;
		}
		if (u)
			win_rect(0, &rc);
		/* a decoded picture's buffer has the decoder's (64-aligned) height */
		pa = f.phy_addr[0];
		bars = (UINT32)f.pxlfmt != HD_VIDEO_PXLFMT_YUV420 ? -2 :
		       bars_ok(pa, f.dim.w, u ? f.dim.h : ALIGN_CEIL(opt.h, 64), &rc, 0);
		half = (UINT32)f.pxlfmt != HD_VIDEO_PXLFMT_YUV420 ? -2 :
		       bars_ok(pa, f.dim.w, u ? f.dim.h : ALIGN_CEIL(opt.h, 64), &rc, 1);
		rr = u == 0 ? hd_videodec_release_out_buf(dec_path[0], &f) :
		     u == 1 ? hd_videoproc_release_out_buf(proc_path[0], &f) :
			      hd_videoout_release_out_buf(out_path[0], &f);
		printf("hdal-play: pull %s: %ux%u fmt %#x at %#lx, bars %d/8 (left half: %d/8), release %d\n",
		       unit[u], (unsigned)f.dim.w, (unsigned)f.dim.h, (unsigned)f.pxlfmt, (unsigned long)pa, bars,
		       half, (int)rr);
	}
}

/* -x: the last window's line stopped, its window cleared (red) at that apply */
static void stop_last_window(void)
{
	unsigned int w = opt.nwin - 1;
	HD_RESULT r;

	if (!opt.clear)
		opt.clear = 2;
	clear_window(w, HD_ACTIVE_BY_APPLY);
	r = hd_videoout_stop(out_path[w]);
	LOG("window %u: videoout stopped: %d", w, (int)r);
	hd_videoproc_stop(proc_path[w]);
	hd_videodec_stop(dec_path[w]);
	opt.empty = (int)w;
}

/* -C: every window's input cropped to its left half while running */
static void crop_left_half(void)
{
	HD_VIDEOPROC_CROP crop;
	unsigned int i;
	HD_RESULT r;

	for (i = 0; i < opt.nwin; i++) {
		memset(&crop, 0, sizeof(crop));
		crop.mode = HD_CROP_ON;
		crop.win.coord.w = opt.w;
		crop.win.coord.h = opt.h;
		crop.win.rect.w = opt.w / 2;
		crop.win.rect.h = opt.h;
		r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_IN_CROP, &crop);
		LOG("window %u: input cropped to the left half while running: %d", i, (int)r);
	}
}

/*
 * -P: the pulls run beside the feeding (an application pulls while its
 * stream goes on; a pull blocking the feeder could wait for a picture that
 * only the next bitstream brings)
 */
static volatile int pull_go;

static void *pull_thread(void *arg)
{
	(void)arg;
	while (!stop_flag) {
		if (pull_go) {
			pull_check();
			pull_go = 0;
		}
		usleep(20000);
	}
	return NULL;
}

/*
 * -L poll: the videoproc's output is not bound; a thread waits for its
 * pictures with poll_list and pulls each one (window 0's rectangle of the
 * frame the videoproc OUT describes)
 */
static unsigned int poll_n, poll_good, poll_bad;

static void *poll_thread(void *arg)
{
	(void)arg;
	while (!stop_flag) {
		HD_VIDEOPROC_POLL_LIST pl[MAX_WIN];
		HD_VIDEO_FRAME f;
		HD_URECT rc;
		HD_RESULT r;
		unsigned int i;
		int bars;

		memset(pl, 0, sizeof(pl));
		for (i = 0; i < opt.nwin; i++)
			pl[i].path_id = proc_path[i];
		r = hd_videoproc_poll_list(pl, opt.nwin, 500);
		if (r != HD_OK) {
			if (!stop_flag)
				printf("hdal-play: poll_list: %d\n", (int)r);
			continue;
		}
		for (i = 0; i < opt.nwin; i++) {
			if (!pl[i].revent.event)
				continue;
			memset(&f, 0, sizeof(f));
			r = hd_videoproc_pull_out_buf(proc_path[i], &f, 0);
			if (r != HD_OK) {
				printf("hdal-play: poll %u: event, pull %d\n", i, (int)r);
				poll_bad++;
				continue;
			}
			win_rect(i, &rc);
			bars = bars_ok(f.phy_addr[0], f.dim.w, f.dim.h, &rc, 0);
			poll_n++;
			if (bars == 8)
				poll_good++;
			if (poll_n <= 3 || poll_n % 20 == 0)
				printf("hdal-play: poll %u: %ux%u fmt %#x at %#lx, bars %d/8, release %d\n", i,
				       (unsigned)f.dim.w, (unsigned)f.dim.h, (unsigned)f.pxlfmt,
				       (unsigned long)f.phy_addr[0], bars,
				       (int)hd_videoproc_release_out_buf(proc_path[i], &f));
			else
				hd_videoproc_release_out_buf(proc_path[i], &f);
		}
	}
	return NULL;
}

/*
 * -L send: the fake camera's eight bars (NV21, opt.w x opt.h) with a
 * white square that steps right every picture, sent to the videoproc
 */
static void bars_frame(unsigned char *p, unsigned long long n)
{
	static const unsigned char yvu[8][3] = {	/* BT.601 limited: Y, Cr, Cb */
		{ 235, 128, 128 }, { 210, 146, 16 }, { 170, 16, 166 }, { 145, 34, 54 },
		{ 106, 222, 202 }, { 81, 240, 90 }, { 41, 110, 240 }, { 16, 128, 128 },
	};
	unsigned int x, y, w = opt.w, h = opt.h, sq = (unsigned int)(n % 16) * (w / 16);
	unsigned char *uv = p + w * h;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			p[y * w + x] = y < h / 8 && x >= sq && x < sq + w / 16 ? 235 : yvu[x * 8 / w][0];
	for (y = 0; y < h / 2; y++)
		for (x = 0; x < w; x += 2) {
			int top = y < h / 16 && x >= sq && x < sq + w / 16;

			uv[y * w + x] = top ? 128 : yvu[x * 8 / w][1];
			uv[y * w + x + 1] = top ? 128 : yvu[x * 8 / w][2];
		}
}

/* ---- -w: the display written back and encoded ---- */

#define WB_W	640
#define WB_H	352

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

static HD_PATH_ID wb_enc;

static int wb_enc_setup(void)
{
	HD_VIDEOENC_PATH_CONFIG cfg;
	HD_VIDEOENC_IN in;
	HD_VIDEOENC_OUT2 out;
	HD_RESULT r;

	if ((r = hd_videoenc_init()) != HD_OK || (r = hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &wb_enc)) != HD_OK)
		FAIL("videoenc init/open", r);
	memset(&cfg, 0, sizeof(cfg));
	cfg.max_mem.codec_type = opt.wb_codec;
	cfg.max_mem.max_dim.w = WB_W;
	cfg.max_mem.max_dim.h = WB_H;
	cfg.max_mem.bitrate = 2 * 1024 * 1024;
	cfg.max_mem.enc_buf_ms = 3000;
	cfg.data_pool[0].mode = HD_VIDEOENC_POOL_ENABLE;
	cfg.data_pool[0].ddr_id = DDR_ID0;
	cfg.data_pool[0].counts = HD_VIDEOENC_SET_COUNT(3, 0);
	cfg.data_pool[0].max_counts = HD_VIDEOENC_SET_COUNT(3, 0);
	cfg.data_pool[1].mode = cfg.data_pool[2].mode = cfg.data_pool[3].mode = HD_VIDEOENC_POOL_DISABLE;
	if ((r = hd_videoenc_set(wb_enc, HD_VIDEOENC_PARAM_PATH_CONFIG, &cfg)) != HD_OK)
		FAIL("videoenc PATH_CONFIG", r);
	memset(&in, 0, sizeof(in));
	in.dim.w = WB_W;
	in.dim.h = WB_H;
	in.pxl_fmt = HD_VIDEO_PXLFMT_YUV420;
	if ((r = hd_videoenc_set(wb_enc, HD_VIDEOENC_PARAM_IN, &in)) != HD_OK)
		FAIL("videoenc IN", r);
	memset(&out, 0, sizeof(out));
	out.codec_type = opt.wb_codec;
	if (opt.wb_codec == HD_CODEC_TYPE_JPEG) {
		out.jpeg.image_quality = 80;
	} else {
		out.h26x.gop_num = 15;
		out.h26x.profile = HD_H264E_HIGH_PROFILE;
		out.h26x.level_idc = HD_H264E_LEVEL_4_1;
		out.h26x.entropy_mode = HD_H264E_CABAC_CODING;
	}
	if ((r = hd_videoenc_set(wb_enc, HD_VIDEOENC_PARAM_OUT_ENC_PARAM, (HD_VIDEOENC_OUT *)&out)) != HD_OK)
		FAIL("videoenc OUT_ENC_PARAM", r);
	if (opt.wb_codec != HD_CODEC_TYPE_JPEG) {
		HD_H26XENC_RATE_CONTROL2 rc;
		HD_H26XENC_DEBLOCK d = { 1, 0, 0 };	/* qemu-bench's x264 path codes with deblocking off */

		memset(&rc, 0, sizeof(rc));
		rc.rc_mode = HD_RC_MODE_FIX_QP;
		rc.fixqp.frame_rate_base = 1;
		rc.fixqp.frame_rate_incr = 1;
		rc.fixqp.fix_i_qp = rc.fixqp.fix_p_qp = 24;
		if ((r = hd_videoenc_set(wb_enc, HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2, &rc)) != HD_OK ||
		    (r = hd_videoenc_set(wb_enc, HD_VIDEOENC_PARAM_OUT_DEBLOCK, &d)) != HD_OK)
			FAIL("videoenc rate control / deblock", r);
	}
	return 0;
}

/* one write-back of display 0, its bars, and its encoding */
static void wb_one(unsigned int k, struct buf *fb, struct buf *bsb)
{
	HD_URECT whole = { 0, 0, WB_W, WB_H };
	HD_VIDEO_FRAME f;
	HD_VIDEOENC_BS b;
	HD_RESULT r;
	char name[16];
	unsigned int i;

	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.ddr_id = DDR_ID0;
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.dim.w = WB_W;
	f.dim.h = WB_H;
	f.phy_addr[0] = fb->pa;
	f.blk = fb->blk;
	r = hd_videoout_get(out_ctrl, HD_VIDEOOUT_PARAM_WRITEBACK_BUF, &f);
	if (r != HD_OK) {
		printf("hdal-play: write-back %u: %d\n", k, (int)r);
		return;
	}
	printf("hdal-play: write-back %u: %ux%u at %#lx, bars %d/8\n", k, (unsigned)f.dim.w, (unsigned)f.dim.h,
	       (unsigned long)f.phy_addr[0], opt.nwin == 1 ? bars_ok(fb->pa, WB_W, WB_H, &whole, 0) : -1);
	memset(&b, 0, sizeof(b));
	b.ddr_id = DDR_ID0;
	b.video_pack[0].phy_addr = bsb->pa;
	b.video_pack[0].size = bsb->size;
	b.blk = bsb->blk;
	f.timestamp = hd_gettime_us();
	r = hd_videoenc_push_in_buf(wb_enc, &f, &b, 1000);
	if (r == HD_OK) {
		memset(&b, 0, sizeof(b));
		r = hd_videoenc_pull_out_buf(wb_enc, &b, 1000);
	}
	if (r != HD_OK) {
		printf("hdal-play: write-back %u: encode %d\n", k, (int)r);
		return;
	}
	snprintf(name, sizeof(name), "wb-%u", k);
	{
		size_t n = 0;
		unsigned char *out = NULL;

		for (i = 0; i < b.pack_num; i++) {
			unsigned char *p = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, b.video_pack[i].phy_addr,
							      b.video_pack[i].size);

			if (!p)
				continue;
			out = realloc(out, n + b.video_pack[i].size);
			memcpy(out + n, p, b.video_pack[i].size);
			n += b.video_pack[i].size;
			hd_common_mem_munmap(p, b.video_pack[i].size);
		}
		if (out)
			b64_dump(name, out, n);
		free(out);
	}
	hd_videoenc_release_out_buf(wb_enc, &b);
}

static volatile int wb_go;

static void *wb_thread(void *arg)
{
	struct buf fb, bsb;
	unsigned int k = 0;

	(void)arg;
	if (buf_get(&fb, HD_COMMON_MEM_USER_BLK, ALIGN_CEIL(WB_W * WB_H * 3 / 2, 4096)) < 0 ||
	    buf_get(&bsb, HD_COMMON_MEM_USER_BLK, 1024 * 1024) < 0) {
		printf("hdal-play: write-back buffers: none\n");
		return NULL;
	}
	while (!stop_flag && k < opt.wb_count) {
		if (wb_go) {
			wb_one(k++, &fb, &bsb);
			wb_go = 0;
		}
		usleep(20000);
	}
	buf_put(&bsb);
	buf_put(&fb);
	return NULL;
}

/* The bound flow: bitstreams in, the rest runs in the kernel. */
/* ---- -S: stamps and masks on the display ---- */

static HD_PATH_ID osg_path[4];
static struct buf osg_img;

#define R1555(r, g, b)	(0x8000 | (r) << 10 | (g) << 5 | (b))

static int osg_open(unsigned int k, HD_OUT_ID out)
{
	HD_RESULT r = hd_videoout_open(HD_VIDEOOUT_IN(opt.dev, 0), out, &osg_path[k]);

	if (r != HD_OK)
		FAIL("hd_videoout_open (osg)", r);
	return 0;
}

static void osg_on(void)
{
	HD_OSG_STAMP_IMG img;
	HD_OSG_STAMP_ATTR at;
	HD_OSG_MASK_ATTR m;
	HD_OSG_MOSAIC_ATTR z;
	HD_PALETTE_TBL pal;
	UINT32 tbl[3] = { 0, 0xa0a03050u, 0x5050c040u };	/* y0 y1 cb cr: 1 orange-ish, 2 blue-ish */
	uint16_t *px;
	unsigned int x, y, k;
	HD_RESULT r;

	if (buf_get(&osg_img, HD_COMMON_MEM_OSG_POOL, 64 * 32 * 2) < 0) {
		printf("hdal-play: no OSG pool block\n");
		return;
	}
	px = osg_img.va;
	for (y = 0; y < 32; y++)
		for (x = 0; x < 64; x++)
			px[y * 64 + x] = x >= 28 && x < 36 ? 0 : x < 32 ? R1555(31, 0, 0) : R1555(0, 31, 0);
	hd_common_mem_flush_cache(osg_img.va, 64 * 32 * 2);
	if (osg_open(0, HD_VIDEOOUT_OUT(opt.dev, HD_STAMP_EX(0))) < 0 || osg_open(1, HD_VIDEOOUT_OUT(opt.dev, HD_MASK_EX(0))) < 0 ||
	    osg_open(2, HD_VIDEOOUT_OUT(opt.dev, HD_MASK_EX(1))) < 0 || osg_open(3, HD_VIDEOOUT_OUT(opt.dev, HD_MASK_EX(2))) < 0)
		return;
	memset(&img, 0, sizeof(img));
	img.fmt = HD_VIDEO_PXLFMT_ARGB1555;
	img.dim.w = 64;
	img.dim.h = 32;
	img.p_addr = osg_img.pa;
	img.ddr_id = DDR_ID0;
	r = hd_videoout_set(osg_path[0], HD_VIDEOOUT_PARAM_OUT_STAMP_IMG, &img);
	LOG("osg: STAMP_IMG %d", (int)r);
	memset(&at, 0, sizeof(at));
	at.alpha = 7;
	at.position.x = 64;
	at.position.y = 48;
	r = hd_videoout_set(osg_path[0], HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR, &at);
	LOG("osg: STAMP_ATTR %d", (int)r);
	memset(&pal, 0, sizeof(pal));
	pal.table_size = 3;
	pal.p_table = tbl;
	r = hd_videoout_set(osg_path[1], HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE, &pal);
	LOG("osg: mask PALETTE_TABLE %d", (int)r);
	for (k = 1; k <= 2; k++) {
		unsigned int x0 = k == 1 ? 160 : 256;

		memset(&m, 0, sizeof(m));
		m.type = k == 1 ? HD_OSG_MASK_TYPE_SOLID : HD_OSG_MASK_TYPE_HOLLOW;
		m.color = k;
		m.alpha = 255;
		m.position[0].x = x0;
		m.position[0].y = 48;
		m.position[1].x = x0 + 80;
		m.position[1].y = 48;
		m.position[2].x = x0 + 80;
		m.position[2].y = 112;
		m.position[3].x = x0;
		m.position[3].y = 112;
		m.thickness = 2;
		r = hd_videoout_set(osg_path[k], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &m);
		LOG("osg: MASK_ATTR %u %d", k, (int)r);
	}
	memset(&z, 0, sizeof(z));
	z.type = HD_OSG_MASK_TYPE_SOLID;
	z.alpha = 255;
	z.mosaic_blk_w = z.mosaic_blk_h = 16;
	z.position[0].x = 352;
	z.position[0].y = 48;
	z.position[1].x = 448;
	z.position[1].y = 48;
	z.position[2].x = 448;
	z.position[2].y = 144;
	z.position[3].x = 352;
	z.position[3].y = 144;
	r = hd_videoout_set(osg_path[3], HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR, &z);
	LOG("osg: MOSAIC_ATTR %d", (int)r);
	r = hd_videoout_start_list(osg_path, 4);
	LOG("osg: start %d", (int)r);
	{
		HD_OSG_STAMP_ATTR g;
		HD_PALETTE_TBL q;
		UINT32 t2[3] = { 0 };

		memset(&g, 0xee, sizeof(g));
		r = hd_videoout_get(osg_path[0], HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR, &g);
		LOG("osg: get STAMP_ATTR %d alpha %u pos %d,%d", (int)r, (unsigned)g.alpha, (int)g.position.x, (int)g.position.y);
		memset(&q, 0, sizeof(q));
		q.table_size = 3;
		q.p_table = t2;
		r = hd_videoout_get(osg_path[1], HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE, &q);
		LOG("osg: get mask PALETTE_TABLE %d %08x %08x", (int)r, (unsigned)t2[1], (unsigned)t2[2]);
	}
	printf("=== shot osg\n");
}

static void osg_off(void)
{
	HD_RESULT r = hd_videoout_stop_list(osg_path, 4);
	unsigned int k;

	LOG("osg: stop %d", (int)r);
	printf("=== shot osgoff\n");
	for (k = 0; k < 4; k++)
		hd_videoout_close(osg_path[k]);
	buf_put(&osg_img);
}

/* ---- -V: a VPE mask on window 0's videoproc ---- */

static void vpemask(int on)
{
	HD_VIDEOPROC_VPEMASK_ONEINFO m, g;
	HD_RESULT r;

	memset(&m, 0, sizeof(m));
	m.index = on ? 1 : 0;
	m.mask_idx = 0;
	m.mask_area = 0;
	m.point[0].x = 320; m.point[0].y = 200;
	m.point[1].x = 480; m.point[1].y = 200;
	m.point[2].x = 480; m.point[2].y = 300;
	m.point[3].x = 320; m.point[3].y = 300;
	m.alpha = 256;
	r = hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_VPEMASK_ATTR, &m);
	LOG("vpemask: set %d: %d", on, (int)r);
	memset(&g, 0, sizeof(g));
	g.mask_idx = 0;
	r = hd_videoproc_get(proc_path[0], HD_VIDEOPROC_PARAM_VPEMASK_ATTR, &g);
	LOG("vpemask: get %d: index %u area %u (%d,%d)-(%d,%d) mosaic %u alpha %u", (int)r, (unsigned)g.index,
	    (unsigned)g.mask_area, (int)g.point[0].x, (int)g.point[0].y, (int)g.point[2].x, (int)g.point[2].y,
	    (unsigned)g.mosaic_en, (unsigned)g.alpha);
	sleep(1);
	printf(on ? "=== shot vpe\n" : "=== shot vpeoff\n");
}

/* ---- -G: every videoproc set / get, its result ---- */

#define VP_IDS	(HD_VIDEOPROC_PARAM_IN_PALETTE_TABLE + 1)

static void vp_probe(void)
{
	/* ids a ctrl path may be given (the vendor's dereferences NULL for the others) */
	static const int ctrl_ok[] = { 0, 1, 2, 6, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 0x17, 0x18, 0x19, 0x1a };
	union {
		unsigned char raw[4096];
		HD_VIDEOPROC_CTRL ctrl;
		HD_VIDEOPROC_PATTERN_IMG img;
		HD_VIDEOPROC_PATTERN_SELECT sel;
		HD_VIDEOPROC_SCA_BUF_INFO sca;
		HD_VIDEOPROC_SYSCAPS caps;
	} u;
	HD_PATH_ID ctrl = HD_VIDEOPROC_CTRL(0);
	struct buf b;
	unsigned int i;

	for (i = 0; i < VP_IDS; i++) {
		HD_RESULT r;

		/* the ids that would change the line: read only */
		memset(&u, 0, sizeof(u));
		r = hd_videoproc_get(proc_path[0], i, &u);
		printf("R vp_get %u %d\n", i, (int)r);
		if (i != HD_VIDEOPROC_PARAM_DEV_CONFIG && i != HD_VIDEOPROC_PARAM_IN &&
		    i != HD_VIDEOPROC_PARAM_OUT && i != HD_VIDEOPROC_PARAM_IN_CROP &&
		    i != HD_VIDEOPROC_PARAM_IN_CROP_PSR && i != HD_VIDEOPROC_PARAM_VPEMASK_ATTR &&
		    i != HD_VIDEOPROC_PARAM_SCA_WK_BUF && i != HD_VIDEOPROC_PARAM_CTRL) {
			memset(&u, 0, sizeof(u));
			printf("R vp_set %u %d\n", i, (int)hd_videoproc_set(proc_path[0], i, &u));
		}
	}
	for (i = 0; i < sizeof(ctrl_ok) / sizeof(ctrl_ok[0]); i++) {
		memset(&u, 0, sizeof(u));
		u.sca.pbuf_addr = (UINTPTR)0xffffffffu;
		printf("R vp_ctrl_set %d %d\n", ctrl_ok[i], (int)hd_videoproc_set(ctrl, ctrl_ok[i], &u));
	}
	for (i = 0; i < VP_IDS; i++) {
		memset(&u, 0, sizeof(u));
		printf("R vp_ctrl_get %u %d\n", i, (int)hd_videoproc_get(ctrl, i, &u));
	}
	memset(&u, 0, sizeof(u));
	hd_videoproc_get(proc_path[0], HD_VIDEOPROC_PARAM_SYSCAPS, &u);
	printf("R vp_syscaps ratios %u %u %u %u\n", u.caps.max_w_scaleup_ratio, u.caps.max_w_scaledown_ratio,
	       u.caps.max_h_scaleup_ratio, u.caps.max_h_scaledown_ratio);
	/* CTRL: DI, 3DNR, SHARP only */
	u.ctrl.func = HD_VIDEOPROC_FUNC_3DNR | HD_VIDEOPROC_FUNC_DI | HD_VIDEOPROC_FUNC_SHARP;
	u.ctrl.ref_path_3dnr = proc_path[0];
	printf("R vp_ctrl_all %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_CTRL, &u.ctrl));
	memset(&u, 0, sizeof(u));
	printf("R vp_ctrl_get %d func %#x ref %#x\n", (int)hd_videoproc_get(proc_path[0], HD_VIDEOPROC_PARAM_CTRL,
	       &u.ctrl), (unsigned)u.ctrl.func, (unsigned)u.ctrl.ref_path_3dnr);
	u.ctrl.func = HD_VIDEOPROC_FUNC_WDR;
	printf("R vp_ctrl_wdr %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_CTRL, &u.ctrl));
	u.ctrl.func = 0;
	printf("R vp_ctrl_off %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_CTRL, &u.ctrl));
	/* the scaling work buffer */
	if (buf_get(&b, HD_COMMON_MEM_USER_BLK, 0x10000) == 0) {
		memset(&u, 0, sizeof(u));
		u.sca.ddr_id = DDR_ID0;
		u.sca.pbuf_addr = b.pa;
		u.sca.pbuf_size = 0x10000;
		printf("R vp_sca_set %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_SCA_WK_BUF, &u.sca));
		memset(&u, 0, sizeof(u));
		printf("R vp_sca_get %d ddr %u off %#lx size %#x\n",
		       (int)hd_videoproc_get(proc_path[0], HD_VIDEOPROC_PARAM_SCA_WK_BUF, &u.sca), (unsigned)u.sca.ddr_id,
		       (unsigned long)(u.sca.pbuf_addr - b.pa), (unsigned)u.sca.pbuf_size);
		u.sca.pbuf_addr = 0x1000;
		printf("R vp_sca_bad %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_SCA_WK_BUF, &u.sca));
		memset(&u, 0, sizeof(u));
		u.sca.pbuf_addr = (UINTPTR)0xffffffffu;
		printf("R vp_sca_none %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_SCA_WK_BUF, &u.sca));
		buf_put(&b);
	}
	/* pattern ids: out of range */
	memset(&u, 0, sizeof(u));
	u.img.index = 6;
	printf("R vp_pat_img_6 %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_IMG, &u.img));
	u.sel.index = 6;
	printf("R vp_pat_sel_6 %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_SELECT, &u.sel));
	memset(&u, 0, sizeof(u));
	u.sel.index = 1;
	u.sel.rect.x = 60;
	u.sel.rect.w = 50;
	u.sel.rect.h = 50;
	printf("R vp_pat_sel_past %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_SELECT, &u.sel));
	u.sel.rect.x = 0;
	u.sel.rect.w = 1;
	u.sel.rect.h = 1;
	printf("R vp_pat_sel_tiny %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_SELECT, &u.sel));
	memset(&u, 0, sizeof(u));
	printf("R vp_pat_sel_off %d\n", (int)hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_SELECT, &u.sel));
}

/* ---- -A: a pattern on window 0 ---- */

static struct buf pat_img;
#define PAT_W	320
#define PAT_H	180

/* a YUV420 (NV21) picture: left half red, right half blue */
static void pat_fill(unsigned char *p)
{
	unsigned int x, y;
	unsigned char *uv = p + PAT_W * PAT_H;

	for (y = 0; y < PAT_H; y++)
		for (x = 0; x < PAT_W; x++)
			p[y * PAT_W + x] = x < PAT_W / 2 ? 81 : 41;
	for (y = 0; y < PAT_H / 2; y++)
		for (x = 0; x < PAT_W; x += 2) {
			uv[y * PAT_W + x] = x < PAT_W / 2 ? 240 : 110;		/* Cr */
			uv[y * PAT_W + x + 1] = x < PAT_W / 2 ? 90 : 240;	/* Cb */
		}
}

static void pattern(int on)
{
	HD_VIDEOPROC_PATTERN_IMG img;
	HD_VIDEOPROC_PATTERN_SELECT sel;
	HD_RESULT r;

	memset(&sel, 0, sizeof(sel));
	if (on) {
		if (buf_get(&pat_img, HD_COMMON_MEM_USER_BLK, PAT_W * PAT_H * 3 / 2) < 0) {
			LOG("pattern: no block");
			return;
		}
		pat_fill(pat_img.va);
		hd_common_mem_flush_cache(pat_img.va, pat_img.size);
		memset(&img, 0, sizeof(img));
		img.index = 1;
		img.image.sign = MAKEFOURCC('V', 'F', 'R', 'M');
		img.image.ddr_id = DDR_ID0;
		img.image.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		img.image.dim.w = PAT_W;
		img.image.dim.h = PAT_H;
		img.image.phy_addr[0] = pat_img.pa;
		r = hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_IMG, &img);
		printf("R pat_img_set %d\n", (int)r);
		memset(&img, 0, sizeof(img));
		img.index = 1;
		r = hd_videoproc_get(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_IMG, &img);
		printf("R pat_img_get %d index %u fmt %#x %ux%u same_pa %d\n", (int)r, (unsigned)img.index,
		       (unsigned)img.image.pxlfmt, (unsigned)img.image.dim.w, (unsigned)img.image.dim.h,
		       img.image.phy_addr[0] == pat_img.pa);
		/* the top right quarter of the window, the rest palette colour 0 */
		sel.index = 1;
		sel.rect.x = 50;
		sel.rect.y = 0;
		sel.rect.w = 50;
		sel.rect.h = 50;
		sel.bg_color_sel = HD_VIDEOPROC_PALETTE_COLOR_BLACK;
	}
	r = hd_videoproc_set(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel);
	printf("R pat_sel_set %d %d\n", on, (int)r);
	memset(&sel, 0, sizeof(sel));
	sel.index = 1;
	r = hd_videoproc_get(proc_path[0], HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel);
	printf("R pat_sel_get %d index %u rect %u %u %u %u bg %u crop_en %#x crop %u %u %u %u\n", (int)r,
	       (unsigned)sel.index, sel.rect.x, sel.rect.y, sel.rect.w, sel.rect.h, (unsigned)sel.bg_color_sel,
	       (unsigned)sel.img_crop_enable, sel.img_crop.x, sel.img_crop.y, sel.img_crop.w, sel.img_crop.h);
	sleep(1);
	printf(on ? "=== shot pat\n" : "=== shot patoff\n");
	if (!on && pat_img.va)
		buf_put(&pat_img);
}

static int play_bound(void)
{
	unsigned long long t0 = now_ms(), next = t0, sent = 0;
	pthread_t pt, wt;
	int pull_thr = 0, wb_thr = 0;
	struct buf bsbuf = { 0 };
	unsigned char *yuv = NULL;
	size_t k = 0;
	unsigned int i;
	HD_RESULT r;

	if (opt.blk && buf_get(&bsbuf, HD_COMMON_MEM_USER_BLK, bs_block_size()) < 0)
		FAIL("bitstream block", -1);
	if (opt.pull_every && pthread_create(&pt, NULL, pull_thread, NULL) == 0)
		pull_thr = 1;
	if ((opt.lmode == 1 || opt.lmode == 3) && pthread_create(&pt, NULL, poll_thread, NULL) == 0)
		pull_thr = 1;
	if (opt.lmode == 2 && !(yuv = malloc(opt.w * opt.h * 3 / 2)))
		FAIL("malloc", -1);
	if (opt.wb_count && wb_enc_setup() == 0 && pthread_create(&wt, NULL, wb_thread, NULL) == 0)
		wb_thr = 1;
	while (!stop_flag && (!opt.secs || now_ms() - t0 < opt.secs * 1000ull)) {
		struct au *a = &aus[k];
		unsigned long long now = now_ms();

		if (now < next) {
			usleep((next - now) * 1000);
			continue;
		}
		next += 1000 / opt.fps;
		if (opt.lmode == 2) {
			HD_VIDEOPROC_SEND_LIST l[MAX_WIN];

			bars_frame(yuv, sent);
			memset(l, 0, sizeof(l));
			for (i = 0; i < opt.nwin; i++) {
				l[i].path_id = proc_path[i];
				l[i].user_bs.sign = MAKEFOURCC('V', 'F', 'R', 'M');
				l[i].user_bs.p_bs_buf = (CHAR *)yuv;
				l[i].user_bs.bs_buf_size = opt.w * opt.h * 3 / 2;
				l[i].user_bs.timestamp = hd_gettime_us();
			}
			r = hd_videoproc_send_list(l, opt.nwin, 500);
			if (r < 0 || (sent < 3 && !opt.quiet))
				printf("hdal-play: videoproc send_list picture %llu: %d (%d)\n", sent, (int)r,
				       (int)l[0].retval);
		} else if (opt.blk) {
			HD_VIDEODEC_BS in;

			memcpy(bsbuf.va, bs + a->off, a->len);
			hd_common_mem_flush_cache(bsbuf.va, a->len);
			for (i = 0; i < opt.nwin; i++) {
				if ((int)i == opt.empty)
					continue;
				memset(&in, 0, sizeof(in));
				in.sign = MAKEFOURCC('V', 'S', 'T', 'M');
				in.vcodec_format = opt.codec;
				in.ddr_id = DDR_ID0;
				in.phy_addr = bsbuf.pa;
				in.size = a->len;
				in.blk = bsbuf.blk;
				in.timestamp = hd_gettime_us();
				r = hd_videodec_push_in_buf(dec_path[i], &in, NULL, 500);
				if (r != HD_OK)
					printf("hdal-play: push_in_buf(%u) picture %zu: %d\n", i, k, (int)r);
			}
		} else {
			HD_VIDEODEC_SEND_LIST l[MAX_WIN];

			memset(l, 0, sizeof(l));
			for (i = 0; i < opt.nwin; i++) {
				if ((int)i == opt.empty)
					continue;
				l[i].path_id = dec_path[i];
				l[i].user_bs.p_bs_buf = (CHAR *)bs + a->off;
				l[i].user_bs.bs_buf_size = a->len;
			}
			r = hd_videodec_send_list(l, opt.nwin, 500);
			if (r < 0)
				printf("hdal-play: send_list picture %zu: %d\n", k, (int)r);
		}
		sent++;
		k = (k + 1) % n_aus;
		if (!opt.quiet && sent % (opt.fps * 10) == 0)
			LOG("%llu pictures sent in %llu s", sent, (now_ms() - t0) / 1000);
		if (opt.crop_at && sent == opt.crop_at * opt.fps)
			crop_left_half();
		if (opt.stop_at && sent == opt.stop_at * opt.fps && opt.nwin > 1)
			stop_last_window();
		if (opt.pull_every && sent % (opt.pull_every * opt.fps) == opt.fps)
			pull_go = 1;
		if (opt.wb_count && sent % (3 * opt.fps) == 2 * opt.fps)
			wb_go = 1;
		if (opt.osg_at && sent == opt.osg_at * opt.fps)
			osg_on();
		if (opt.vpe_at && sent == opt.vpe_at * opt.fps)
			vpemask(1);
		if (opt.pat_at && sent == opt.pat_at * opt.fps)
			pattern(1);
		if (opt.pat_at && sent == 2 * opt.pat_at * opt.fps)
			pattern(0);
		if (opt.vpe_at && sent == 2 * opt.vpe_at * opt.fps)
			vpemask(0);
		if (opt.osg_at && sent == 2 * opt.osg_at * opt.fps)
			osg_off();
	}
	if (wb_thr) {
		stop_flag = 1;
		pthread_join(wt, NULL);
		stop_flag = 0;
		hd_videoenc_close(wb_enc);
		hd_videoenc_uninit();
	}
	if (pull_thr) {
		while (pull_go)
			usleep(20000);
		stop_flag = 1;
		pthread_join(pt, NULL);
		stop_flag = 0;
	}
	if (opt.lmode == 1 || opt.lmode == 3)
		LOG("poll: %u pictures pulled, %u with the 8 bars, %u failed pulls", poll_n, poll_good,
		    poll_bad);
	free(yuv);
	for (i = 0; opt.pull_every && i < opt.paused_pulls && !stop_flag; i++) {
		sleep(1);
		LOG("paused pull %u (nothing fed for %u s)", i + 1, i + 1);
		pull_check();
	}
	if (opt.blk)
		buf_put(&bsbuf);
	LOG("done: %llu pictures", sent);
	return 0;
}

/*
 * User-trigger flow (nothing bound). Per picture: the decoder decodes into a
 * pool block (videodec push_in_buf, then pull_out_buf for the result);
 * every window's videoproc path scales that picture into its rectangle of
 * one full-screen frame (videoproc OUT: rect = the window, bg = the plane;
 * push_in_buf on all paths, then pull_out_buf on each); the frame is shown
 * with videoout push_in_buf. Buffers go back with release_out_buf, which
 * returns them to their pool; a shown frame is released when its slot comes
 * round again (NSCREEN pictures later), long after the display moved on.
 */
#define NSCREEN	3

static UINT32 dec_sign(void)
{
	return opt.codec == HD_CODEC_TYPE_H265 ? MAKEFOURCC('2', '6', '5', 'D') :
	       opt.codec == HD_CODEC_TYPE_JPEG ? MAKEFOURCC('J', 'P', 'G', 'D') : MAKEFOURCC('2', '6', '4', 'D');
}

/* the videoproc input: the decoded picture's buffer size, cropped to the picture */
static int user_proc_in(const HD_VIDEO_FRAME *dec)
{
	unsigned int i, bw = dec->reserved[0], bh = dec->reserved[1];
	HD_VIDEOPROC_IN pin;
	HD_VIDEOPROC_CROP crop;
	HD_RESULT r;

	/* NA51068's vendor library puts a path id there, no size */
	if (!bw || !bh || bw >= 0x10000) {
		bw = dec->dim.w;
		bh = dec->dim.h;
	}
	LOG("decoded: %ux%u (buffer %ux%u) fmt %#x at %#lx", (unsigned)dec->dim.w, (unsigned)dec->dim.h, bw, bh,
	    (unsigned)dec->pxlfmt, (unsigned long)dec->phy_addr[0]);
	for (i = 0; i < opt.nwin; i++) {
		memset(&pin, 0, sizeof(pin));
		pin.dim.w = bw;
		pin.dim.h = bh;
		pin.pxlfmt = dec->pxlfmt;
		pin.dir = HD_VIDEO_DIR_NONE;
		if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_IN, &pin)) != HD_OK)
			FAIL("hd_videoproc_set(IN)", r);
		memset(&crop, 0, sizeof(crop));
		crop.mode = HD_CROP_ON;
		crop.win.coord.w = bw;
		crop.win.coord.h = bh;
		crop.win.rect.w = dec->dim.w;
		crop.win.rect.h = dec->dim.h;
		if ((r = hd_videoproc_set(proc_path[i], HD_VIDEOPROC_PARAM_IN_CROP, &crop)) != HD_OK)
			FAIL("hd_videoproc_set(IN_CROP)", r);
	}
	return 0;
}

static void user_status(void)
{
	HD_VIDEODEC_STATUS st;
	HD_RESULT r;

	memset(&st, 0, sizeof(st));
	r = hd_videodec_get(dec_path[0], HD_VIDEODEC_PARAM_STATUS, &st);
	LOG("videodec status: %d left %u done %u reserved_ref %u", (int)r, (unsigned)st.left_frames,
	    (unsigned)st.done_frames, (unsigned)st.reserved_ref_frame);
}

static int play_user(void)
{
	unsigned long long t0 = now_ms(), next = t0, shown = 0, errors = 0;
	UINT32 sw = out_caps.input_dim.w, sh = out_caps.input_dim.h;
	HD_VIDEO_FRAME scr[NSCREEN], dec, tmp;
	UINT32 dsize, ssize;
	struct buf bsb;
	int have_in = 0;
	size_t k = 0;
	unsigned int i, cur = 0;
	HD_RESULT r;

	memset(scr, 0, sizeof(scr));
	memset(&tmp, 0, sizeof(tmp));
	tmp.sign = dec_sign();
	tmp.dim.w = ALIGN_CEIL(opt.w, 64);
	tmp.dim.h = ALIGN_CEIL(opt.h, 64);
	dsize = hd_common_mem_calc_buf_size(&tmp);
	tmp.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	tmp.pxlfmt = plane_fmt.fmt;
	tmp.dim.w = sw;
	/* room for 16-aligned lines: NA51068's vendor library checks the scaler's frame so */
	tmp.dim.h = ALIGN_CEIL(sh, 16);
	ssize = hd_common_mem_calc_buf_size(&tmp);
	LOG("user triggers: decoded picture %u bytes, screen %ux%u %u bytes", (unsigned)dsize, (unsigned)sw,
	    (unsigned)sh, (unsigned)ssize);
	if (!dsize || !ssize || buf_get(&bsb, HD_COMMON_MEM_USER_BLK, bs_block_size()) < 0)
		FAIL("bitstream block", -1);
	while (!stop_flag && (!opt.secs || now_ms() - t0 < opt.secs * 1000ull)) {
		struct au *a = &aus[k];
		HD_VIDEODEC_BS in;
		HD_VIDEO_FRAME *s = &scr[cur];
		HD_COMMON_MEM_VB_BLK blk;
		unsigned long long now = now_ms();

		if (now < next) {
			usleep((next - now) * 1000);
			continue;
		}
		next += 1000 / opt.fps;
		k = (k + 1) % n_aus;
		memcpy(bsb.va, bs + a->off, a->len);
		hd_common_mem_flush_cache(bsb.va, a->len);
		memset(&in, 0, sizeof(in));
		in.sign = MAKEFOURCC('V', 'S', 'T', 'M');
		in.vcodec_format = opt.codec;
		in.ddr_id = DDR_ID0;
		in.phy_addr = bsb.pa;
		in.size = a->len;
		in.blk = bsb.blk;
		in.timestamp = hd_gettime_us();

		/* decode */
		blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, dsize, DDR_ID0);
		if (blk == HD_COMMON_MEM_VB_INVALID_BLK) {
			printf("hdal-play: no block for picture %zu\n", k);
			errors++;
			continue;
		}
		memset(&dec, 0, sizeof(dec));
		dec.sign = dec_sign();
		dec.ddr_id = DDR_ID0;
		dec.dim.w = ALIGN_CEIL(opt.w, 64);
		dec.dim.h = ALIGN_CEIL(opt.h, 64);
		dec.phy_addr[0] = hd_common_mem_blk2pa(blk);
		dec.blk = blk;
		r = hd_videodec_push_in_buf(dec_path[0], &in, &dec, 1000);
		if (r == HD_OK)
			r = hd_videodec_pull_out_buf(dec_path[0], &dec, 1000);
		if (r != HD_OK) {
			printf("hdal-play: decode picture %zu: %d\n", k, (int)r);
			hd_common_mem_release_block(blk);
			errors++;
			continue;
		}
		if (!have_in) {
			if (user_proc_in(&dec) < 0)
				return -1;
			have_in = 1;
		}

		/* scale into this picture's screen frame */
		if (s->phy_addr[0]) {
			/* NSCREEN pictures ago: the display has long moved on */
			r = hd_videoproc_release_out_buf(proc_path[0], s);
			if (r != HD_OK) {
				if (shown == NSCREEN)
					LOG("videoproc release_out_buf: %d, releasing the block", (int)r);
				hd_common_mem_release_block(s->blk);
			}
		}
		blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, ssize, DDR_ID0);
		memset(s, 0, sizeof(*s));
		if (blk != HD_COMMON_MEM_VB_INVALID_BLK) {
			s->sign = MAKEFOURCC('V', 'F', 'R', 'M');
			s->ddr_id = DDR_ID0;
			s->pxlfmt = plane_fmt.fmt;
			s->dim.w = sw;
			s->dim.h = sh;
			s->phy_addr[0] = hd_common_mem_blk2pa(blk);
			s->blk = blk;
			/* one job at a time: a frame being written is not given to another job */
			for (i = 0; i < opt.nwin; i++) {
				if ((int)i == opt.empty)
					continue;
				tmp = *s;
				r = hd_videoproc_push_in_buf(proc_path[i], &dec, &tmp, 1000);
				if (r != HD_OK) {
					printf("hdal-play: scale %u: %d\n", i, (int)r);
					errors++;
					continue;
				}
				memset(&tmp, 0, sizeof(tmp));
				r = hd_videoproc_pull_out_buf(proc_path[i], &tmp, 1000);
				if (r != HD_OK || tmp.phy_addr[0] != s->phy_addr[0]) {
					printf("hdal-play: scale %u result: %d (%#lx)\n", i, (int)r,
					       (unsigned long)tmp.phy_addr[0]);
					errors++;
				}
			}
		} else {
			printf("hdal-play: no screen block\n");
			errors++;
		}
		/*
		 * release_out_buf gives an unbound decoder's frame back to ms with
		 * the trigger's tag; a get_block block (tag 0x20) is not freed by
		 * it on these kernels (vendor library and modules alike), so the
		 * block is released as such when that fails.
		 */
		r = hd_videodec_release_out_buf(dec_path[0], &dec);
		if (r != HD_OK) {
			if (!shown)
				LOG("videodec release_out_buf: %d, releasing the block", (int)r);
			hd_common_mem_release_block(dec.blk);
		}
		if (!s->phy_addr[0])
			continue;

		/* show */
		tmp = *s;
		r = hd_videoout_push_in_buf(out_path[0], &tmp, NULL, 1000);
		if (r != HD_OK) {
			printf("hdal-play: show: %d\n", (int)r);
			errors++;
		}
		cur = (cur + 1) % NSCREEN;
		shown++;
		if (shown == 1 || (!opt.quiet && shown % (opt.fps * 10) == 0)) {
			LOG("%llu pictures shown in %llu s, %llu errors", shown, (now_ms() - t0) / 1000, errors);
			user_status();
		}
	}
	for (i = 0; i < NSCREEN; i++)
		if (scr[i].phy_addr[0] && hd_videoproc_release_out_buf(proc_path[0], &scr[i]) != HD_OK)
			hd_common_mem_release_block(scr[i].blk);
	buf_put(&bsb);
	LOG("done: %llu pictures, %llu errors", shown, errors);
	return errors ? -1 : 0;
}

static void usage(void)
{
	printf("usage: hdal-play [-i] [-u|-b] -f FILE [-c h264|h265] [-W w -H h] [-r fps]\n"
	       "                 [-n 1|4] [-d 0|1] [-o 1080|720|1024|ntsc|pal] [-t secs] [-q]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	HD_RESULT r;
	int c, ret = 0;

	while ((c = getopt(argc, argv, "if:c:W:H:r:n:o:d:t:ubqE:KkC:P:Q:w:e:z:x:S:V:YGA:F:L:")) != -1) {
		switch (c) {
		case 'i': opt.init = 1; break;
		case 'f': opt.file = optarg; break;
		case 'c': opt.codec = strcmp(optarg, "h265") ? HD_CODEC_TYPE_H264 : HD_CODEC_TYPE_H265; break;
		case 'W': opt.w = atoi(optarg); break;
		case 'H': opt.h = atoi(optarg); break;
		case 'r': opt.fps = atoi(optarg) ? atoi(optarg) : 10; break;
		case 'n': opt.nwin = atoi(optarg) == 4 ? 4 : 1; break;
		case 'o':
			if (!strcmp(optarg, "720")) {
				opt.hdmi = HD_VIDEOOUT_HDMI_1280X720P60;
				opt.in_dim = HD_VIDEOOUT_IN_1280x720;
				opt.disp_w = 1280;
				opt.disp_h = 720;
			} else if (!strcmp(optarg, "pal")) {
				opt.cvbs = 1;
			} else if (!strcmp(optarg, "1024")) {
				opt.hdmi = HD_VIDEOOUT_HDMI_1024X768P60;
				opt.in_dim = HD_VIDEOOUT_IN_1024x768;
				opt.disp_w = 1024;
				opt.disp_h = 768;
			}
			break;
		case 't': opt.secs = atoi(optarg); break;
		case 'u': opt.user = 1; break;
		case 'b': opt.blk = 1; break;
		case 'q': opt.quiet = 1; break;
		case 'F': opt.p422 = atoi(optarg) == 422; break;
		case 'Y': opt.share = 1; break;
		case 'G': opt.probe = 1; break;
		case 'A': opt.pat_at = atoi(optarg); break;
		case 'L': opt.lmode = !strcmp(optarg, "poll") ? 1 : !strcmp(optarg, "send") ? 2 :
				      !strcmp(optarg, "bpoll") ? 3 : 0; break;
		case 'E': opt.empty = atoi(optarg); break;
		case 'K': opt.clear = 1; break;
		case 'k': opt.clear = 2; break;
		case 'd': opt.dev = atoi(optarg) == 1; break;
		case 'C': opt.crop_at = atoi(optarg); break;
		case 'P': opt.pull_every = atoi(optarg); break;
		case 'z': opt.paused_pulls = atoi(optarg); break;
		case 'x': opt.stop_at = atoi(optarg); break;
		case 'S': opt.osg_at = atoi(optarg); break;
		case 'V': opt.vpe_at = atoi(optarg); break;
		case 'Q': opt.queue = atoi(optarg); break;
		case 'w': opt.wb_count = atoi(optarg); break;
		case 'e': opt.wb_codec = !strcmp(optarg, "h264") ? HD_CODEC_TYPE_H264 : HD_CODEC_TYPE_JPEG; break;
		default: usage();
		}
	}
	if (!opt.file)
		usage();
	if (strstr(opt.file, ".265") || strstr(opt.file, ".h265") || strstr(opt.file, ".hevc"))
		opt.codec = HD_CODEC_TYPE_H265;
	if (load_stream(opt.file) < 0)
		return 1;
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	if (opt.share)
		LOG("share_init %d", hd_common_share_init(1));
	r = hd_common_init(1);
	if (r != HD_OK) {
		printf("hdal-play: hd_common_init failed: %d\n", (int)r);
		return 1;
	}
	if ((r = hd_videodec_init()) != HD_OK || (r = hd_videoproc_init()) != HD_OK ||
	    (r = hd_videoout_init()) != HD_OK) {
		printf("hdal-play: unit init failed: %d\n", (int)r);
		ret = 1;
		goto out;
	}
	if (opt.init && (init_pools() < 0 || init_display() < 0)) {
		ret = 1;
		goto out;
	}
	/*
	 * the videoout unit again: a library that reads the display state only
	 * at init (NA51068's vendor library) then knows the plane format set
	 */
	if (opt.init && ((r = hd_videoout_uninit()) != HD_OK || (r = hd_videoout_init()) != HD_OK)) {
		printf("hdal-play: videoout re-init failed: %d\n", (int)r);
		ret = 1;
		goto out;
	}
	if (setup_paths() < 0) {
		ret = 1;
		goto out;
	}
	if (opt.probe)
		vp_probe();
	LOG("playing %s (%s %ux%u @%u) in %u window(s), %s", opt.file,
	    opt.codec == HD_CODEC_TYPE_H265 ? "h265" : "h264", opt.w, opt.h, opt.fps, opt.nwin,
	    opt.user ? "user triggers" : opt.blk ? "bound, push_in_buf" : "bound, send_list");
	ret = (opt.user ? play_user() : play_bound()) < 0;
	teardown_paths();
out:
	if (opt.init)
		hd_common_mem_uninit();
	hd_common_uninit();
	LOG("exit %d", ret);
	return ret;
}
