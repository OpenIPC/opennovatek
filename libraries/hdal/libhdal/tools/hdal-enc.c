// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-enc: transcode an H.264/H.265 file (Annex B) through the HDAL API and
 * print the encoded result (H.264, H.265 or JPEG) on stdout, base64, so a
 * host can decode it and compare it with the source.
 *
 * A test program for libhdal: it uses only the public API, so the same
 * source builds against this library or any API-compatible HDAL.
 *
 * Bound (default): videodec -> videoproc -> videoenc, bitstreams in with
 * hd_videodec_send_list, encoded pictures out with hd_videoenc_poll_list /
 * hd_videoenc_recv_list (or, -p, hd_videoenc_pull_out_buf + mmap +
 * hd_videoenc_release_out_buf), as the SDK sample transcode.c does.
 * User (-u): nothing bound; per picture videodec push/pull, videoproc
 * push/pull into a frame of the encode size, hd_videoenc_push_in_buf of that
 * frame and hd_videoenc_pull_out_buf of the result.
 *
 *   hdal-enc -i -f cam640.h264 -e h264 -w 320 -h 176 -n 30 -o enc
 *
 *   -i         lay the memory pools first (a board's module_init)
 *   -f FILE    the source stream; -c h264|h265, -W/-H its size (640x360),
 *              -r its frame rate (10)
 *   -e CODEC   h264 (default), h265, jpeg
 *   -w/-h      encode size (default: the source size)
 *   -n N       encoded pictures to collect (default 30)
 *   -u         user push mode; -p bound, pull_out_buf instead of recv_list
 *   -U         user push into a bitstream buffer of the tool's (default: none
 *              given, the library takes one)
 *   -R MODE    cbr (default), vbr, fixqp, evbr; -b KBPS (1000); -g GOP (15)
 *   -q QP      fixqp: I and P qp; jpeg: image quality (default 70)
 *   -s ROWS    slice split, ROWS macroblock rows a slice
 *   -L N       SVC layers (1: 2x, 2: 4x)
 *   -O         a ROI window (the middle quarter, qp delta -6)
 *   -A         AQ on; -X row rate control on; -V VUI; -D N deblock dis_ilf_idc N
 *              (0 on, slice edges not; 1 off; 2 on across slices);
 *   -G         GDR (period 15, 2 rows)
 *   -k N       request an I frame before picture N
 *   -B         H.264 baseline profile, CAVLC (default: high, CABAC)
 *   -S         the encoder's own stamps and masks on the channel (started
 *              after it, stopped before it): an ARGB1555 stamp 64x32 at
 *              (16, 16) (stamp 0), a solid mask in palette colour 1 (mask 0)
 *              and a 16x16 mosaic (mask 1); every result printed "R ..."
 *   -P         also run the param read-back checks (get after set)
 *   -o NAME    print the stream as base64 between "=== BS begin NAME" and
 *              "=== BS end NAME"; JPEG: one stream per picture, NAME-<k>
 *   -t SECS    give up after SECS (default 60)
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "hdal.h"
#include "hdal-base.h"

#define KB			1024u
#define BS_MAX			(1024 * 1024)

static struct {
	const char *file, *name;
	HD_VIDEO_CODEC codec, enc;
	unsigned int w, h, fps, ew, eh, count, secs;
	int init, user, pull, readback, user_bs;
	int rc, kbps, gop, qp, slice_rows, svc, roi, aq, rowrc, vui, deblock, gdr, key_at, baseline, osd;
} opt = {
	.codec = HD_CODEC_TYPE_H264, .enc = HD_CODEC_TYPE_H264, .w = 640, .h = 360, .fps = 10,
	.count = 30, .secs = 60, .rc = HD_RC_MODE_CBR, .kbps = 1000, .gop = 15, .qp = -1, .key_at = -1,
};

static volatile int stop_flag;

#define LOG(fmt, ...)	printf("hdal-enc: " fmt "\n", ##__VA_ARGS__)
#define FAIL(what, r)	do { printf("hdal-enc: %s failed: %d\n", what, (int)(r)); return -1; } while (0)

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

/* ---- the source stream: Annex B access units ---- */

struct au {
	size_t off, len;
};

static unsigned char *src;
static size_t src_len;
static struct au *aus;
static size_t n_aus;

static int nal_starts_picture(const unsigned char *p, size_t n)
{
	if (opt.codec == HD_CODEC_TYPE_H264) {
		int t = p[0] & 0x1f;

		return (t == 1 || t == 5) && n > 1 && (p[1] & 0x80);
	}
	return ((p[0] >> 1) & 0x3f) <= 31 && n > 2 && (p[2] & 0x80);
}

static int nal_is_vcl(const unsigned char *p)
{
	if (opt.codec == HD_CODEC_TYPE_H264)
		return (p[0] & 0x1f) >= 1 && (p[0] & 0x1f) <= 5;
	return ((p[0] >> 1) & 0x3f) <= 31;
}

static int load_stream(const char *path)
{
	FILE *f = fopen(path, "rb");
	struct stat st;
	size_t i, cap = 0, au_start = 0;
	int have_vcl = 0;

	if (!f || fstat(fileno(f), &st) < 0) {
		printf("hdal-enc: %s: %s\n", path, strerror(errno));
		return -1;
	}
	src_len = st.st_size;
	src = malloc(src_len + 4);
	if (!src || fread(src, 1, src_len, f) != src_len) {
		fclose(f);
		return -1;
	}
	fclose(f);
	for (i = 0; i + 3 < src_len; i++) {
		size_t sc;

		if (src[i] || src[i + 1] || !(src[i + 2] == 1 || (src[i + 2] == 0 && src[i + 3] == 1)))
			continue;
		sc = src[i + 2] == 1 ? 3 : 4;
		if (i + sc >= src_len)
			break;
		if (have_vcl && (nal_starts_picture(src + i + sc, src_len - i - sc) || !nal_is_vcl(src + i + sc))) {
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
		if (nal_is_vcl(src + i + sc))
			have_vcl = 1;
		i += sc - 1;
	}
	if (have_vcl) {
		if (n_aus == cap)
			aus = realloc(aus, (cap + 1) * sizeof(*aus));
		aus[n_aus].off = au_start;
		aus[n_aus].len = src_len - au_start;
		n_aus++;
	}
	LOG("%s: %zu bytes, %zu pictures", path, src_len, n_aus);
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

/* ---- the output: base64 on stdout ---- */

static unsigned char *out_buf;
static size_t out_len;
static unsigned int jpeg_no;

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

static void out_add(const void *p, size_t n)
{
	if (out_len + n > 16u * 1024 * 1024)
		return;
	out_buf = realloc(out_buf, out_len + n);
	memcpy(out_buf + out_len, p, n);
	out_len += n;
}

/* one encoded picture is complete */
static void out_picture(void)
{
	char name[96];

	if (opt.enc == HD_CODEC_TYPE_JPEG && opt.name) {
		snprintf(name, sizeof(name), "%s-%u", opt.name, jpeg_no++);
		b64_dump(name, out_buf, out_len);
		out_len = 0;
	}
}

static const char *frame_type(HD_FRAME_TYPE t)
{
	switch (t) {
	case HD_FRAME_TYPE_IDR: return "IDR";
	case HD_FRAME_TYPE_I: return "I";
	case HD_FRAME_TYPE_P: return "P";
	case HD_FRAME_TYPE_KP: return "KP";
	default: return "?";
	}
}

/* ---- pools ("module_init") ---- */

static const struct {
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 kb, cnt;
} pools[] = {
	{ HD_COMMON_MEM_COMMON_POOL, 6120, 1 },
	{ HD_COMMON_MEM_DISP_DEC_IN_POOL, 8164, 1 },
	{ HD_COMMON_MEM_DISP_DEC_OUT_POOL, 51008, 1 },
	{ HD_COMMON_MEM_DISP_DEC_OUT_RATIO_POOL, 12240, 1 },
	{ HD_COMMON_MEM_DEC_TILE_POOL, 3312, 1 },
	{ HD_COMMON_MEM_ENC_SCL_OUT_POOL, 16384, 1 },	/* the scaler's frames for the encoder */
	{ HD_COMMON_MEM_ENC_OUT_POOL, 16384, 1 },	/* bitstreams */
	{ HD_COMMON_MEM_ENC_CAP_OUT_POOL, 8192, 1 },	/* user push: bitstream buffers */
	{ HD_COMMON_MEM_ENC_REF_POOL, 4096, 2 },	/* the H.26x encoder's reference frames */
	{ HD_COMMON_MEM_OSG_POOL, 4096, 1 },
	{ HD_COMMON_MEM_USER_BLK, 32768, 1 },
};


static int init_pools(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	struct nvtmem_hdal_base hb;
	UINTPTR next;
	HD_RESULT r;
	unsigned int i;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || hdal_base_ioctl(fd, &hb) < 0) {
		printf("hdal-enc: no HDAL memory base (/dev/nvtmem0): %s\n", strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	next = hb.base[0];
	memset(&cfg, 0, sizeof(cfg));
	for (i = 0; i < sizeof(pools) / sizeof(pools[0]); i++) {
		UINT32 size = ALIGN_CEIL(pools[i].kb * KB, 4096);

		/* the last pool (user blocks) takes what is left of a smaller HDAL memory, 8 MiB at least */
		if (i == sizeof(pools) / sizeof(pools[0]) - 1 && next + size - hb.base[0] > hb.size[0] &&
		    hb.base[0] + hb.size[0] >= next + 8 * KB * KB) {
			size = ALIGN_FLOOR(hb.base[0] + hb.size[0] - next, 4096);
			LOG("user block pool: %u KiB", size / KB);
		}
		cfg.pool_info[i].type = pools[i].type;
		cfg.pool_info[i].blk_size = size;
		cfg.pool_info[i].blk_cnt = pools[i].cnt;
		cfg.pool_info[i].ddr_id = DDR_ID0;
		cfg.pool_info[i].start_addr = next;
		next += cfg.pool_info[i].blk_size * pools[i].cnt;
	}
	if (next - hb.base[0] > hb.size[0]) {
		printf("hdal-enc: pools need %#lx bytes, HDAL memory is %#lx\n",
		       (unsigned long)(next - hb.base[0]), (unsigned long)hb.size[0]);
		return -1;
	}
	r = hd_common_mem_init(&cfg);
	if (r != HD_OK)
		FAIL("hd_common_mem_init", r);
	return 0;
}

/* ---- paths ---- */

static HD_PATH_ID dec_path, proc_path, enc_path, osd_path[3];
static HD_COMMON_MEM_VB_BLK osd_blk;
static void osd_on(void);
static void osd_off(void);

static int set_dec(void)
{
	HD_VIDEODEC_PATH_CONFIG dcfg;
	HD_VIDEODEC_IN din;
	HD_RESULT r;

	memset(&dcfg, 0, sizeof(dcfg));
	dcfg.max_mem.codec_type = opt.codec;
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
	if ((r = hd_videodec_set(dec_path, HD_VIDEODEC_PARAM_PATH_CONFIG, &dcfg)) != HD_OK)
		FAIL("hd_videodec_set(PATH_CONFIG)", r);
	din.codec_type = opt.codec;
	/* the codec is PATH_CONFIG's too: NA51068's vendor library has no IN (HD_ERR_NG) */
	if ((r = hd_videodec_set(dec_path, HD_VIDEODEC_PARAM_IN, &din)) != HD_OK && r != HD_ERR_NG)
		FAIL("hd_videodec_set(IN)", r);
	return 0;
}

/*
 * the encoder's input format: YUV420, but MB-tiled 4:2:0 for JPEG on
 * NA51068 (its FTMCP100 takes no other; the vendor library refuses YUV420)
 */
static HD_VIDEO_PXLFMT enc_fmt(void)
{
#ifdef HDAL_TOOL_CHIP_NA51068
	if (opt.enc == HD_CODEC_TYPE_JPEG)
		return HD_VIDEO_PXLFMT_YUV420_MB;
#endif
	return HD_VIDEO_PXLFMT_YUV420;
}

static int set_proc(void)
{
	HD_VIDEOPROC_DEV_CONFIG pcfg;
	HD_VIDEOPROC_OUT pout;
	HD_RESULT r;

	memset(&pcfg, 0, sizeof(pcfg));
	pcfg.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
	pcfg.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(3, 0);
	pcfg.data_pool[1].mode = HD_VIDEOPROC_POOL_DISABLE;
	pcfg.data_pool[2].mode = HD_VIDEOPROC_POOL_DISABLE;
	pcfg.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
	if ((r = hd_videoproc_set(proc_path, HD_VIDEOPROC_PARAM_DEV_CONFIG, &pcfg)) != HD_OK)
		FAIL("hd_videoproc_set(DEV_CONFIG)", r);
	memset(&pout, 0, sizeof(pout));
	pout.rect.w = pout.bg.w = opt.ew;
	pout.rect.h = pout.bg.h = opt.eh;
	pout.pxlfmt = enc_fmt();
	pout.dir = HD_VIDEO_DIR_NONE;
	if ((r = hd_videoproc_set(proc_path, HD_VIDEOPROC_PARAM_OUT, &pout)) != HD_OK)
		FAIL("hd_videoproc_set(OUT)", r);
	return 0;
}

#define SET(id, p) do { \
	HD_RESULT r_ = hd_videoenc_set(enc_path, id, p); \
	if (r_ != HD_OK) \
		FAIL("hd_videoenc_set(" #id ")", r_); \
} while (0)

/* get after set: the same bytes come back */
#define READBACK(id, p) do { \
	if (opt.readback) { \
		__typeof__(*(p)) g_; \
		HD_RESULT r_; \
		memset(&g_, 0, sizeof(g_)); \
		r_ = hd_videoenc_get(enc_path, id, &g_); \
		LOG("get " #id ": %d, %s", (int)r_, r_ == HD_OK && !memcmp(&g_, p, sizeof(g_)) ? "same" : "DIFFERS"); \
	} \
} while (0)

static int set_enc(void)
{
	HD_VIDEOENC_PATH_CONFIG cfg;
	HD_VIDEOENC_IN in;
	HD_VIDEOENC_OUT2 out;
	HD_H26XENC_RATE_CONTROL2 rc;
	int jpeg = opt.enc == HD_CODEC_TYPE_JPEG;

	memset(&cfg, 0, sizeof(cfg));
	cfg.max_mem.codec_type = opt.enc;
	cfg.max_mem.max_dim.w = opt.ew;
	cfg.max_mem.max_dim.h = opt.eh;
	cfg.max_mem.bitrate = opt.kbps * 1000 * 2;
	cfg.max_mem.enc_buf_ms = 3000;
	cfg.max_mem.svc_layer = opt.svc;
	cfg.max_mem.ltr = FALSE;
	cfg.max_mem.rotate = FALSE;
	cfg.max_mem.source_output = FALSE;
	cfg.data_pool[0].mode = HD_VIDEOENC_POOL_ENABLE;
	cfg.data_pool[0].ddr_id = DDR_ID0;
	cfg.data_pool[0].counts = HD_VIDEOENC_SET_COUNT(3, 0);
	cfg.data_pool[0].max_counts = HD_VIDEOENC_SET_COUNT(3, 0);
	cfg.data_pool[1].mode = HD_VIDEOENC_POOL_DISABLE;
	cfg.data_pool[2].mode = HD_VIDEOENC_POOL_DISABLE;
	cfg.data_pool[3].mode = HD_VIDEOENC_POOL_DISABLE;
	SET(HD_VIDEOENC_PARAM_PATH_CONFIG, &cfg);
	READBACK(HD_VIDEOENC_PARAM_PATH_CONFIG, &cfg);

	memset(&in, 0, sizeof(in));
	in.dim.w = opt.ew;
	in.dim.h = opt.eh;
	in.pxl_fmt = enc_fmt();
	in.dir = HD_VIDEO_DIR_NONE;
	SET(HD_VIDEOENC_PARAM_IN, &in);
	READBACK(HD_VIDEOENC_PARAM_IN, &in);

	memset(&out, 0, sizeof(out));
	out.codec_type = opt.enc;
	if (jpeg) {
		out.jpeg.retstart_interval = 0;
		out.jpeg.image_quality = opt.qp > 0 ? opt.qp : 70;
	} else {
		out.h26x.gop_num = opt.gop;
		out.h26x.source_output = FALSE;
		out.h26x.profile = opt.enc == HD_CODEC_TYPE_H265 ? HD_H265E_MAIN_PROFILE :
				   opt.baseline ? HD_H264E_BASELINE_PROFILE : HD_H264E_HIGH_PROFILE;
		out.h26x.level_idc = opt.enc == HD_CODEC_TYPE_H265 ? HD_H265E_LEVEL_5 : HD_H264E_LEVEL_4_1;
		out.h26x.svc_layer = opt.svc;
		out.h26x.entropy_mode = opt.enc == HD_CODEC_TYPE_H265 ? HD_H265E_CABAC_CODING :
				       opt.baseline ? HD_H264E_CAVLC_CODING : HD_H264E_CABAC_CODING;
	}
	SET(HD_VIDEOENC_PARAM_OUT_ENC_PARAM, (HD_VIDEOENC_OUT *)&out);
	READBACK(HD_VIDEOENC_PARAM_OUT_ENC_PARAM, (HD_VIDEOENC_OUT *)&out);
#ifdef HDAL_TOOL_CHIP_NA51068
	if (jpeg) {
		/* NA51068's vendor library takes a JPEG line's frame rate from the rate control */
		HD_H26XENC_RATE_CONTROL jrc;

		memset(&jrc, 0, sizeof(jrc));
		jrc.rc_mode = HD_RC_MODE_CBR;
		jrc.cbr.bitrate = opt.kbps * 1000;
		jrc.cbr.frame_rate_base = opt.fps;
		jrc.cbr.frame_rate_incr = 1;
		SET(HD_VIDEOENC_PARAM_OUT_RATE_CONTROL, &jrc);
		return 0;
	}
#endif
	if (jpeg)
		return 0;

	memset(&rc, 0, sizeof(rc));
	rc.rc_mode = opt.rc;
	switch (opt.rc) {
	case HD_RC_MODE_FIX_QP:
		rc.fixqp.frame_rate_base = opt.fps;
		rc.fixqp.frame_rate_incr = 1;
		rc.fixqp.fix_i_qp = rc.fixqp.fix_p_qp = opt.qp > 0 ? opt.qp : 26;
		break;
	case HD_RC_MODE_VBR:
		rc.vbr.bitrate = opt.kbps * 1000;
		rc.vbr.frame_rate_base = opt.fps;
		rc.vbr.frame_rate_incr = 1;
		rc.vbr.init_i_qp = rc.vbr.init_p_qp = 26;
		rc.vbr.min_i_qp = rc.vbr.min_p_qp = 10;
		rc.vbr.max_i_qp = rc.vbr.max_p_qp = 45;
		rc.vbr.static_time = 4;
		rc.vbr.change_pos = 85;
		break;
	case HD_RC_MODE_EVBR:
		rc.evbr.bitrate = opt.kbps * 1000;
		rc.evbr.frame_rate_base = opt.fps;
		rc.evbr.frame_rate_incr = 1;
		rc.evbr.init_i_qp = rc.evbr.init_p_qp = 26;
		rc.evbr.min_i_qp = rc.evbr.min_p_qp = 10;
		rc.evbr.max_i_qp = rc.evbr.max_p_qp = 45;
		rc.evbr.static_time = 4;
		rc.evbr.key_p_period = opt.gop;
		rc.evbr.still_frame_cnd = 100;
		rc.evbr.motion_ratio_thd = 30;
		rc.evbr.still_i_qp = 28;
		rc.evbr.still_p_qp = 30;
		rc.evbr.still_kp_qp = 36;
		break;
	default:
		rc.cbr.bitrate = opt.kbps * 1000;
		rc.cbr.frame_rate_base = opt.fps;
		rc.cbr.frame_rate_incr = 1;
		rc.cbr.init_i_qp = rc.cbr.init_p_qp = 26;
		rc.cbr.min_i_qp = rc.cbr.min_p_qp = 10;
		rc.cbr.max_i_qp = rc.cbr.max_p_qp = 45;
		rc.cbr.static_time = 4;
		break;
	}
#ifdef HDAL_TOOL_CHIP_NA51068
	/* NA51068's vendor library has no RATE_CONTROL2: the first part of it, as RATE_CONTROL */
	SET(HD_VIDEOENC_PARAM_OUT_RATE_CONTROL, (HD_H26XENC_RATE_CONTROL *)&rc);
#else
	SET(HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2, &rc);
	READBACK(HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2, &rc);
#endif

	if (opt.slice_rows) {
		HD_H26XENC_SLICE_SPLIT s = { TRUE, (UINT32)opt.slice_rows };

		SET(HD_VIDEOENC_PARAM_OUT_SLICE_SPLIT, &s);
		READBACK(HD_VIDEOENC_PARAM_OUT_SLICE_SPLIT, &s);
	}
	if (opt.roi) {
		HD_H26XENC_ROI roi;

		memset(&roi, 0, sizeof(roi));
		roi.roi_qp_mode = HD_VIDEOENC_QPMODE_DELTA;
		roi.st_roi[0].enable = TRUE;
		roi.st_roi[0].rect.x = ALIGN_CEIL(opt.ew / 4, 16);
		roi.st_roi[0].rect.y = ALIGN_CEIL(opt.eh / 4, 16);
		roi.st_roi[0].rect.w = ALIGN_CEIL(opt.ew / 2, 16);
		roi.st_roi[0].rect.h = ALIGN_CEIL(opt.eh / 2, 16);
		roi.st_roi[0].mode = HD_VIDEOENC_QPMODE_DELTA;
		roi.st_roi[0].qp = -6;
		SET(HD_VIDEOENC_PARAM_OUT_ROI, &roi);
		READBACK(HD_VIDEOENC_PARAM_OUT_ROI, &roi);
	}
	if (opt.aq) {
		HD_H26XENC_AQ aq;

		memset(&aq, 0, sizeof(aq));
		aq.enable = TRUE;
		aq.i_str = 3;
		aq.p_str = 1;
		aq.max_delta_qp = 6;
		aq.min_delta_qp = -6;
		aq.depth = 2;
		SET(HD_VIDEOENC_PARAM_OUT_AQ, &aq);
		READBACK(HD_VIDEOENC_PARAM_OUT_AQ, &aq);
	}
	if (opt.rowrc) {
		HD_H26XENC_ROW_RC rr = { TRUE, 2, 1, 4, 1, 10, 45, 10, 45 };

		SET(HD_VIDEOENC_PARAM_OUT_ROW_RC, &rr);
		READBACK(HD_VIDEOENC_PARAM_OUT_ROW_RC, &rr);
	}
	if (opt.vui) {
		HD_H26XENC_VUI v;

		memset(&v, 0, sizeof(v));
		v.vui_en = TRUE;
		v.sar_width = 1;
		v.sar_height = 1;
		v.matrix_coef = 1;
		v.transfer_characteristics = 1;
		v.colour_primaries = 1;
		v.video_format = 5;
		v.color_range = 0;
		v.timing_present_flag = TRUE;
		SET(HD_VIDEOENC_PARAM_OUT_VUI, &v);
		READBACK(HD_VIDEOENC_PARAM_OUT_VUI, &v);
	}
	if (opt.deblock) {
		HD_H26XENC_DEBLOCK d = { (UINT8)(opt.deblock - 1), 0, 0 };

		SET(HD_VIDEOENC_PARAM_OUT_DEBLOCK, &d);
		READBACK(HD_VIDEOENC_PARAM_OUT_DEBLOCK, &d);
	}
	if (opt.gdr) {
		HD_H26XENC_GDR g = { TRUE, 15, 2 };

		SET(HD_VIDEOENC_PARAM_OUT_ENC_GDR, &g);
		READBACK(HD_VIDEOENC_PARAM_OUT_ENC_GDR, &g);
	}
	return 0;
}

static int setup(void)
{
	HD_RESULT r;

	if ((r = hd_videodec_open(HD_VIDEODEC_IN(0, 0), HD_VIDEODEC_OUT(0, 0), &dec_path)) != HD_OK)
		FAIL("hd_videodec_open", r);
	if ((r = hd_videoproc_open(HD_VIDEOPROC_IN(0, 0), HD_VIDEOPROC_OUT(0, 0), &proc_path)) != HD_OK)
		FAIL("hd_videoproc_open", r);
	if ((r = hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &enc_path)) != HD_OK)
		FAIL("hd_videoenc_open", r);
	if (set_dec() < 0 || set_proc() < 0 || set_enc() < 0)
		return -1;
	if (opt.user) {
		if (opt.osd)
			osd_on();
		return 0;
	}
	if ((r = hd_videodec_bind(HD_VIDEODEC_OUT(0, 0), HD_VIDEOPROC_IN(0, 0))) != HD_OK)
		FAIL("hd_videodec_bind", r);
	if ((r = hd_videoproc_bind(HD_VIDEOPROC_OUT(0, 0), HD_VIDEOENC_IN(0, 0))) != HD_OK)
		FAIL("hd_videoproc_bind", r);
	if ((r = hd_videodec_start(dec_path)) != HD_OK)
		FAIL("hd_videodec_start", r);
	if ((r = hd_videoproc_start(proc_path)) != HD_OK)
		FAIL("hd_videoproc_start", r);
	if ((r = hd_videoenc_start(enc_path)) != HD_OK)
		FAIL("hd_videoenc_start", r);
	if (opt.osd)
		osd_on();
	return 0;
}

static void teardown(void)
{
	if (opt.osd)
		osd_off();
	if (!opt.user) {
		hd_videodec_stop(dec_path);
		hd_videoproc_stop(proc_path);
		hd_videoenc_stop(enc_path);
		hd_videodec_unbind(HD_VIDEODEC_OUT(0, 0));
		hd_videoproc_unbind(HD_VIDEOPROC_OUT(0, 0));
	}
	hd_videodec_close(dec_path);
	hd_videoproc_close(proc_path);
	hd_videoenc_close(enc_path);
}

static void status(void)
{
	HD_VIDEOENC_STATUS st;
	HD_RESULT r;

	memset(&st, 0, sizeof(st));
	r = hd_videoenc_get(enc_path, HD_VIDEOENC_PARAM_STATUS, &st);
	LOG("videoenc status: %d left %u done %u", (int)r, (unsigned)st.left_frames, (unsigned)st.done_frames);
}

static void request_iframe(void)
{
	HD_H26XENC_REQUEST_IFRAME rq = { TRUE };
	HD_RESULT r = hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_OUT_REQUEST_IFRAME, &rq);

	LOG("request I frame: %d", (int)r);
}

/* an encoded picture from pull_out_buf: its packs are physical; mapped, copied, released */
static int take_pulled(HD_VIDEOENC_BS *b, unsigned int k)
{
	unsigned int i, total = 0;
	HD_RESULT r;

	for (i = 0; i < b->pack_num && i < VENC_BS_PACK_MAX; i++) {
		void *va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_CACHE, b->video_pack[i].phy_addr,
					      b->video_pack[i].size);

		if (!va) {
			printf("hdal-enc: mmap pack %u at %#lx failed\n", i, (unsigned long)b->video_pack[i].phy_addr);
			continue;
		}
		hd_common_mem_flush_cache(va, b->video_pack[i].size);
		out_add(va, b->video_pack[i].size);
		total += b->video_pack[i].size;
		hd_common_mem_munmap(va, b->video_pack[i].size);
	}
	LOG("picture %u: %s %u bytes in %u packs, qp %u, svc %u, ts %llu", k, frame_type(b->frame_type), total,
	    (unsigned)b->pack_num, (unsigned)b->qp, (unsigned)b->svc_layer_type, (unsigned long long)b->timestamp);
	out_picture();
	r = hd_videoenc_release_out_buf(enc_path, b);
	if (r != HD_OK)
		printf("hdal-enc: release_out_buf: %d\n", (int)r);
	return 0;
}

/* ---- bound ---- */

static void *feeder(void *arg)
{
	unsigned long long next = now_ms();
	size_t k = 0;

	while (!stop_flag) {
		HD_VIDEODEC_SEND_LIST l;
		unsigned long long now = now_ms();
		HD_RESULT r;

		if (now < next) {
			usleep((next - now) * 1000);
			continue;
		}
		next += 1000 / opt.fps;
		memset(&l, 0, sizeof(l));
		l.path_id = dec_path;
		l.user_bs.p_bs_buf = (CHAR *)src + aus[k].off;
		l.user_bs.bs_buf_size = aus[k].len;
		r = hd_videodec_send_list(&l, 1, 500);
		if (r < 0)
			printf("hdal-enc: send_list picture %zu: %d\n", k, (int)r);
		k = (k + 1) % n_aus;
	}
	return arg;
}

static int run_bound(void)
{
	unsigned long long t0 = now_ms();
	unsigned int got = 0, errors = 0;
	char *ubuf = malloc(BS_MAX);
	pthread_t th;

	if (!ubuf || pthread_create(&th, NULL, feeder, NULL))
		FAIL("feeder", -1);
	while (!stop_flag && got < opt.count && now_ms() - t0 < opt.secs * 1000ull) {
		HD_RESULT r;

		if ((int)got == opt.key_at && opt.key_at >= 0)
			request_iframe();
		if (opt.pull) {
			HD_VIDEOENC_BS b;

			memset(&b, 0, sizeof(b));
			r = hd_videoenc_pull_out_buf(enc_path, &b, 500);
			if (r == HD_ERR_TIMEDOUT)
				continue;
			if (r != HD_OK) {
				printf("hdal-enc: pull_out_buf: %d\n", (int)r);
				if (++errors > 20)
					break;
				usleep(100000);
				continue;
			}
			take_pulled(&b, got++);
		} else {
			HD_VIDEOENC_POLL_LIST pl;
			HD_VIDEOENC_RECV_LIST rl;
			unsigned int i, total = 0;

			memset(&pl, 0, sizeof(pl));
			pl.path_id = enc_path;
			r = hd_videoenc_poll_list(&pl, 1, 500);
			if (r == HD_ERR_TIMEDOUT)
				continue;
			if (r != HD_OK || !pl.revent.event) {
				if (r != HD_OK) {
					printf("hdal-enc: poll_list: %d\n", (int)r);
					if (++errors > 20)
						break;
					usleep(100000);
				}
				continue;
			}
			memset(&rl, 0, sizeof(rl));
			rl.path_id = enc_path;
			rl.user_bs.p_user_buf = ubuf;
			rl.user_bs.user_buf_size = BS_MAX;
			r = hd_videoenc_recv_list(&rl, 1);
			if (r < 0 || rl.retval < 0) {
				printf("hdal-enc: recv_list: %d retval %d (poll said %u bytes)\n", (int)r, (int)rl.retval,
				       (unsigned)pl.revent.bs_size);
				errors++;
				continue;
			}
			for (i = 0; i < rl.user_bs.pack_num && i < VENC_USER_BS_PACK_MAX; i++) {
				out_add((void *)rl.user_bs.video_pack[i].user_buf_addr, rl.user_bs.video_pack[i].size);
				total += rl.user_bs.video_pack[i].size;
			}
			LOG("picture %u: %s %u bytes (poll %u, %s) in %u packs, qp %u, svc %u, newbs %#x, ts %llu", got,
			    frame_type(rl.user_bs.frame_type), total, (unsigned)pl.revent.bs_size,
			    frame_type(pl.revent.frame_type), (unsigned)rl.user_bs.pack_num, (unsigned)rl.user_bs.qp,
			    (unsigned)rl.user_bs.svc_layer_type, (unsigned)rl.user_bs.newbs_flag,
			    (unsigned long long)rl.user_bs.timestamp);
			out_picture();
			got++;
		}
		if (got == 1 || got == opt.count)
			status();
	}
	stop_flag = 1;
	pthread_join(th, NULL);
	free(ubuf);
	LOG("bound: %u pictures, %u errors", got, errors);
	return got == opt.count ? 0 : -1;
}

/* ---- user push ---- */

struct buf {
	HD_COMMON_MEM_VB_BLK blk;
	UINTPTR pa;
	void *va;
	UINT32 size;
};

static int buf_get(struct buf *b, UINT32 size)
{
	b->size = size;
	b->blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, size, DDR_ID0);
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

/* ---- -S: the encoder's stamps and masks ---- */

#define OSD_R(what, r)	printf("R %-28s = %d\n", what, (int)(r))

static void osd_on(void)
{
	HD_OSG_STAMP_IMG img;
	HD_OSG_STAMP_ATTR at;
	HD_OSG_MASK_ATTR m;
	HD_OSG_MOSAIC_ATTR z;
	HD_OSG_PALETTE_TBL pal;
	uint16_t *px;
	UINTPTR pa;
	unsigned int x, y, k;

	osd_blk = hd_common_mem_get_block(HD_COMMON_MEM_OSG_POOL, 64 * 32 * 2, DDR_ID0);
	pa = hd_common_mem_blk2pa(osd_blk);
	px = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, pa, 64 * 32 * 2);
	if (!px) {
		printf("hdal-enc: no OSG block\n");
		return;
	}
	for (y = 0; y < 32; y++)
		for (x = 0; x < 64; x++)
			px[y * 64 + x] = x < 32 ? 0xfc00 : 0x83e0;
	hd_common_mem_munmap(px, 64 * 32 * 2);
	OSD_R("open stamp 0", hd_videoenc_open(HD_VIDEOENC_IN(0, HD_STAMP(0)), HD_VIDEOENC_OUT(0, 0), &osd_path[0]));
	OSD_R("open mask 0", hd_videoenc_open(HD_VIDEOENC_IN(0, HD_MASK(0)), HD_VIDEOENC_OUT(0, 0), &osd_path[1]));
	OSD_R("open mask 1", hd_videoenc_open(HD_VIDEOENC_IN(0, HD_MASK(1)), HD_VIDEOENC_OUT(0, 0), &osd_path[2]));
	memset(&img, 0, sizeof(img));
	img.fmt = HD_VIDEO_PXLFMT_ARGB1555;
	img.dim.w = 64;
	img.dim.h = 32;
	img.p_addr = pa;
	img.ddr_id = DDR_ID0;
	OSD_R("set IN_STAMP_IMG", hd_videoenc_set(osd_path[0], HD_VIDEOENC_PARAM_IN_STAMP_IMG, &img));
	memset(&at, 0, sizeof(at));
	at.alpha = 7;
	at.position.x = 16;
	at.position.y = 16;
	OSD_R("set IN_STAMP_ATTR", hd_videoenc_set(osd_path[0], HD_VIDEOENC_PARAM_IN_STAMP_ATTR, &at));
	at.alpha = 9;
	OSD_R("set IN_STAMP_ATTR alpha 9", hd_videoenc_set(osd_path[0], HD_VIDEOENC_PARAM_IN_STAMP_ATTR, &at));
	memset(&pal, 0, sizeof(pal));
	pal.pal_y[1] = 0xa0;
	pal.pal_cb[1] = 0x30;
	pal.pal_cr[1] = 0x50;
	OSD_R("set IN_PALETTE_TABLE", hd_videoenc_set(enc_path, HD_VIDEOENC_PARAM_IN_PALETTE_TABLE, &pal));
	memset(&m, 0, sizeof(m));
	m.type = HD_OSG_MASK_TYPE_SOLID;
	m.color = 1;
	m.alpha = 255;
	m.position[0].x = 96; m.position[0].y = 16;
	m.position[1].x = 160; m.position[1].y = 16;
	m.position[2].x = 160; m.position[2].y = 64;
	m.position[3].x = 96; m.position[3].y = 64;
	OSD_R("set IN_MASK_ATTR", hd_videoenc_set(osd_path[1], HD_VIDEOENC_PARAM_IN_MASK_ATTR, &m));
	memset(&z, 0, sizeof(z));
	z.type = HD_OSG_MASK_TYPE_SOLID;
	z.alpha = 0;
	z.mosaic_blk_w = z.mosaic_blk_h = 16;
	z.position[0].x = 176; z.position[0].y = 16;
	z.position[1].x = 272; z.position[1].y = 16;
	z.position[2].x = 272; z.position[2].y = 112;
	z.position[3].x = 176; z.position[3].y = 112;
	OSD_R("set IN_MOSAIC_ATTR", hd_videoenc_set(osd_path[2], HD_VIDEOENC_PARAM_IN_MOSAIC_ATTR, &z));
	OSD_R("set IN_STAMP_BUF", hd_videoenc_set(osd_path[0], HD_VIDEOENC_PARAM_IN_STAMP_BUF, &img));
	for (k = 0; k < 3; k++)
		OSD_R("start osd", hd_videoenc_start(osd_path[k]));
	memset(&pal, 0, sizeof(pal));
	OSD_R("get IN_PALETTE_TABLE", hd_videoenc_get(enc_path, HD_VIDEOENC_PARAM_IN_PALETTE_TABLE, &pal));
	printf("hdal-enc: mask palette 1: %02x %02x %02x\n", pal.pal_y[1], pal.pal_cb[1], pal.pal_cr[1]);
}

static void osd_off(void)
{
	unsigned int k;

	OSD_R("stop osd", hd_videoenc_stop_list(osd_path, 3));
	for (k = 0; k < 3; k++)
		OSD_R("close osd", hd_videoenc_close(osd_path[k]));
	hd_common_mem_release_block(osd_blk);
}

static UINT32 dec_sign(void)
{
	return opt.codec == HD_CODEC_TYPE_H265 ? MAKEFOURCC('2', '6', '5', 'D') : MAKEFOURCC('2', '6', '4', 'D');
}

static int run_user(void)
{
	unsigned long long t0 = now_ms();
	unsigned int got = 0, errors = 0;
	HD_VIDEO_FRAME dec, frm, tmp;
	UINT32 dsize, fsize;
	struct buf bsb, fb, obs = { 0 };
	int have_in = 0;
	size_t k = 0;
	HD_RESULT r;

	memset(&tmp, 0, sizeof(tmp));
	tmp.sign = dec_sign();
	tmp.dim.w = ALIGN_CEIL(opt.w, 64);
	tmp.dim.h = ALIGN_CEIL(opt.h, 64);
	dsize = hd_common_mem_calc_buf_size(&tmp);
	tmp.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	tmp.pxlfmt = enc_fmt();
	tmp.dim.w = opt.ew;
	tmp.dim.h = opt.eh;
	fsize = hd_common_mem_calc_buf_size(&tmp);
	if (!dsize || !fsize || buf_get(&bsb, bs_block_size()) < 0 ||
	    buf_get(&fb, ALIGN_CEIL(fsize, 4096)) < 0 || (opt.user_bs && buf_get(&obs, ALIGN_CEIL(fsize, 4096)) < 0))
		FAIL("user blocks", -1);
	LOG("user push: decoded picture %u bytes, encoder input %ux%u %u bytes", (unsigned)dsize, opt.ew, opt.eh,
	    (unsigned)fsize);
	while (!stop_flag && got < opt.count && now_ms() - t0 < opt.secs * 1000ull) {
		HD_VIDEODEC_BS in;
		HD_VIDEOENC_BS b;
		HD_COMMON_MEM_VB_BLK blk;

		memcpy(bsb.va, src + aus[k].off, aus[k].len);
		hd_common_mem_flush_cache(bsb.va, aus[k].len);
		memset(&in, 0, sizeof(in));
		in.sign = MAKEFOURCC('V', 'S', 'T', 'M');
		in.vcodec_format = opt.codec;
		in.ddr_id = DDR_ID0;
		in.phy_addr = bsb.pa;
		in.size = aus[k].len;
		in.blk = bsb.blk;
		in.timestamp = hd_gettime_us();
		k = (k + 1) % n_aus;

		/* decode */
		blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, dsize, DDR_ID0);
		if (blk == HD_COMMON_MEM_VB_INVALID_BLK)
			FAIL("decode block", -1);
		memset(&dec, 0, sizeof(dec));
		dec.sign = dec_sign();
		dec.ddr_id = DDR_ID0;
		dec.dim.w = ALIGN_CEIL(opt.w, 64);
		dec.dim.h = ALIGN_CEIL(opt.h, 64);
		dec.phy_addr[0] = hd_common_mem_blk2pa(blk);
		dec.blk = blk;
		r = hd_videodec_push_in_buf(dec_path, &in, &dec, 1000);
		if (r == HD_OK)
			r = hd_videodec_pull_out_buf(dec_path, &dec, 1000);
		if (r != HD_OK) {
			printf("hdal-enc: decode: %d\n", (int)r);
			hd_common_mem_release_block(blk);
			if (++errors > 10)
				break;
			continue;
		}
		if (!have_in) {
			HD_VIDEOPROC_IN pin;
			HD_VIDEOPROC_CROP crop;
			/* the decoded buffer's size where the library says it (this one: reserved[0..1]; NA51068's vendor library puts a path id there) */
			int sized = dec.reserved[0] && dec.reserved[0] < 0x10000;
			unsigned int bw = sized ? dec.reserved[0] : dec.dim.w;
			unsigned int bh = sized ? dec.reserved[1] : dec.dim.h;

			memset(&pin, 0, sizeof(pin));
			pin.dim.w = bw;
			pin.dim.h = bh;
			pin.pxlfmt = dec.pxlfmt;
			if ((r = hd_videoproc_set(proc_path, HD_VIDEOPROC_PARAM_IN, &pin)) != HD_OK)
				FAIL("hd_videoproc_set(IN)", r);
			memset(&crop, 0, sizeof(crop));
			crop.mode = HD_CROP_ON;
			crop.win.coord.w = bw;
			crop.win.coord.h = bh;
			crop.win.rect.w = dec.dim.w;
			crop.win.rect.h = dec.dim.h;
			if ((r = hd_videoproc_set(proc_path, HD_VIDEOPROC_PARAM_IN_CROP, &crop)) != HD_OK)
				FAIL("hd_videoproc_set(IN_CROP)", r);
			have_in = 1;
		}

		/* scale into the encoder's input frame */
		memset(&frm, 0, sizeof(frm));
		frm.sign = MAKEFOURCC('V', 'F', 'R', 'M');
		frm.ddr_id = DDR_ID0;
		frm.pxlfmt = enc_fmt();
		frm.dim.w = opt.ew;
		frm.dim.h = opt.eh;
		frm.phy_addr[0] = fb.pa;
		frm.blk = fb.blk;
		tmp = frm;
		r = hd_videoproc_push_in_buf(proc_path, &dec, &tmp, 1000);
		if (r == HD_OK) {
			memset(&tmp, 0, sizeof(tmp));
			r = hd_videoproc_pull_out_buf(proc_path, &tmp, 1000);
		}
		if (hd_videodec_release_out_buf(dec_path, &dec) != HD_OK)
			hd_common_mem_release_block(dec.blk);
		if (r != HD_OK) {
			printf("hdal-enc: scale: %d\n", (int)r);
			if (++errors > 10)
				break;
			continue;
		}

		/* encode */
		if ((int)got == opt.key_at && opt.key_at >= 0)
			request_iframe();
		frm.timestamp = hd_gettime_us();
		memset(&b, 0, sizeof(b));
		if (opt.user_bs) {
			b.ddr_id = DDR_ID0;
			b.video_pack[0].phy_addr = obs.pa;
			b.video_pack[0].size = obs.size;
			b.blk = obs.blk;
		}
		r = hd_videoenc_push_in_buf(enc_path, &frm, opt.user_bs ? &b : NULL, 1000);
		if (r == HD_OK) {
			memset(&b, 0, sizeof(b));
			r = hd_videoenc_pull_out_buf(enc_path, &b, 1000);
		}
		if (r != HD_OK) {
			printf("hdal-enc: encode picture %u: %d\n", got, (int)r);
			if (++errors > 10)
				break;
			continue;
		}
		take_pulled(&b, got++);
		if (got == 1 || got == opt.count)
			status();
	}
	buf_put(&fb);
	buf_put(&bsb);
	if (opt.user_bs)
		buf_put(&obs);
	LOG("user: %u pictures, %u errors", got, errors);
	return got == opt.count ? 0 : -1;
}

static void usage(void)
{
	printf("usage: hdal-enc [-i] -f FILE [-c h264|h265] [-W w -H h -r fps] [-e h264|h265|jpeg] [-w w -h h]\n"
	       "                [-n N] [-u|-U|-p] [-R cbr|vbr|fixqp|evbr] [-b kbps] [-g gop] [-q qp] [-s rows]\n"
	       "                [-L svc] [-O] [-A] [-X] [-V] [-D idc] [-G] [-k N] [-B] [-P] [-o NAME] [-t secs]\n");
	exit(2);
}

static HD_VIDEO_CODEC codec_of(const char *s)
{
	return !strcmp(s, "h265") ? HD_CODEC_TYPE_H265 : !strcmp(s, "jpeg") ? HD_CODEC_TYPE_JPEG : HD_CODEC_TYPE_H264;
}

int main(int argc, char **argv)
{
	HD_RESULT r;
	int c, ret = 0;

	while ((c = getopt(argc, argv, "if:c:W:H:r:e:w:h:n:uUpR:b:g:q:s:L:OAXVD:Gk:Po:t:BS")) != -1) {
		switch (c) {
		case 'i': opt.init = 1; break;
		case 'f': opt.file = optarg; break;
		case 'c': opt.codec = codec_of(optarg); break;
		case 'W': opt.w = atoi(optarg); break;
		case 'H': opt.h = atoi(optarg); break;
		case 'r': opt.fps = atoi(optarg) ? atoi(optarg) : 10; break;
		case 'e': opt.enc = codec_of(optarg); break;
		case 'w': opt.ew = atoi(optarg); break;
		case 'h': opt.eh = atoi(optarg); break;
		case 'n': opt.count = atoi(optarg); break;
		case 'u': opt.user = 1; break;
		case 'U': opt.user = opt.user_bs = 1; break;
		case 'p': opt.pull = 1; break;
		case 'R':
			opt.rc = !strcmp(optarg, "vbr") ? HD_RC_MODE_VBR : !strcmp(optarg, "fixqp") ? HD_RC_MODE_FIX_QP :
				 !strcmp(optarg, "evbr") ? HD_RC_MODE_EVBR : HD_RC_MODE_CBR;
			break;
		case 'b': opt.kbps = atoi(optarg); break;
		case 'g': opt.gop = atoi(optarg); break;
		case 'q': opt.qp = atoi(optarg); break;
		case 's': opt.slice_rows = atoi(optarg); break;
		case 'L': opt.svc = atoi(optarg); break;
		case 'O': opt.roi = 1; break;
		case 'A': opt.aq = 1; break;
		case 'X': opt.rowrc = 1; break;
		case 'V': opt.vui = 1; break;
		case 'D': opt.deblock = atoi(optarg) + 1; break;
		case 'G': opt.gdr = 1; break;
		case 'k': opt.key_at = atoi(optarg); break;
		case 'P': opt.readback = 1; break;
		case 'o': opt.name = optarg; break;
		case 't': opt.secs = atoi(optarg); break;
		case 'B': opt.baseline = 1; break;
		case 'S': opt.osd = 1; break;
		default: usage();
		}
	}
	if (!opt.file)
		usage();
	if (strstr(opt.file, ".265") || strstr(opt.file, ".h265") || strstr(opt.file, ".hevc"))
		opt.codec = HD_CODEC_TYPE_H265;
	if (!opt.ew || !opt.eh) {
		opt.ew = opt.w;
		opt.eh = opt.h;
	}
	if (load_stream(opt.file) < 0)
		return 1;
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	setvbuf(stdout, NULL, _IOLBF, 0);

	r = hd_common_init(1);
	if (r != HD_OK) {
		printf("hdal-enc: hd_common_init failed: %d\n", (int)r);
		return 1;
	}
	if (opt.init && init_pools() < 0) {
		ret = 1;
		goto out;
	}
	if ((r = hd_videodec_init()) != HD_OK || (r = hd_videoproc_init()) != HD_OK ||
	    (r = hd_videoenc_init()) != HD_OK) {
		printf("hdal-enc: unit init failed: %d\n", (int)r);
		ret = 1;
		goto out;
	}
	LOG("%s %ux%u -> %s %ux%u, %s, %u pictures", opt.codec == HD_CODEC_TYPE_H265 ? "h265" : "h264", opt.w, opt.h,
	    opt.enc == HD_CODEC_TYPE_JPEG ? "jpeg" : opt.enc == HD_CODEC_TYPE_H265 ? "h265" : "h264", opt.ew, opt.eh,
	    opt.user ? "user push" : opt.pull ? "bound, pull_out_buf" : "bound, poll/recv_list", opt.count);
	if (setup() < 0) {
		ret = 1;
	} else {
		ret = (opt.user ? run_user() : run_bound()) < 0;
		if (opt.name && opt.enc != HD_CODEC_TYPE_JPEG)
			b64_dump(opt.name, out_buf, out_len);
	}
	teardown();
	hd_videodec_uninit();
	hd_videoproc_uninit();
	hd_videoenc_uninit();
out:
	if (opt.init)
		hd_common_mem_uninit();
	hd_common_uninit();
	LOG("exit %d", ret);
	return ret;
}
