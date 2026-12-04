// SPDX-License-Identifier: GPL-2.0
/*
 * jpg_selftest.ko: on-target test of open_kdrv_jpg through the kdrv API
 * kflow_videoenc uses: encode a 320x240 NV12 gradient with a callback,
 * check the JPEG's structure (SOI, DQT for the quality, SOF0 320x240
 * 4:2:0, DHT, SOS, EOI where bs_len says) and that the scan carries the
 * picture; then a synchronous encode, rotation, rate control (quality
 * must fall when the bit rate is too high for it), error paths, and the
 * decoder: the engine decodes a q90 JPEG of the gradient (pixels against
 * the source and against the IJG decoder of open_kdrv_jpgdec), a picture
 * the engine fails on goes to the software decoder, and the channel API
 * with a stand-in software decoder. Every check is logged; insmod fails (-EINVAL)
 * if one does not hold. dump=1 prints the first JPEG as hex lines
 * ("jpg_selftest: hex ...") for checking with a real decoder on the host.
 */
#include <linux/completion.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kwrap/cpu.h>
#include <kdrv_videojpeg/kdrv_videoenc_jpeg.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>

static int dump;
module_param(dump, int, 0444);
MODULE_PARM_DESC(dump, "print the first JPEG as hex");

#define W	320
#define H	240
#define BS_SIZE	(128 * 1024)

static int failures, checks;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("jpg_selftest: line %d: %s FAIL\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("jpg_selftest: line %d: %s = %lld (%#llx), expected %lld FAIL\n", \
		       __LINE__, #a, _a, _a, _b); \
	} \
} while (0)

static u8 *ybuf, *cbuf, *bsbuf;
static DECLARE_COMPLETION(cb_done);
static KDRV_VDOJPGE_RESULT cb_res;
static void *cb_user;
static int cb_count;

static INT32 enc_cb(VOID *info, VOID *user_data)
{
	cb_res = *(KDRV_VDOJPGE_RESULT *)info;
	cb_user = user_data;
	cb_count++;
	complete(&cb_done);
	return 0;
}

static KDRV_CALLBACK_FUNC cb_func = { .callback = enc_cb };

static void fill_gradient(void)
{
	int x, y;

	for (y = 0; y < H; y++)
		for (x = 0; x < W; x++)
			ybuf[y * W + x] = (u8)((x * 255) / (W - 1));
	for (y = 0; y < H / 2; y++)
		for (x = 0; x < W / 2; x++) {
			cbuf[y * W + 2 * x] = (u8)(64 + y);		/* Cb */
			cbuf[y * W + 2 * x + 1] = (u8)(192 - x / 2);	/* Cr */
		}
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)ybuf, W * H, VOS_DMA_TO_DEVICE);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)cbuf, W * H / 2, VOS_DMA_TO_DEVICE);
}

static void set_param(UINT32 id, UINT32 job, UINT32 quality, UINT32 rot)
{
	KDRV_VDOJPGE_PARAM p;

	memset(&p, 0, sizeof(p));
	p.job_id = job;
	p.y_addr = virt_to_phys(ybuf);
	p.c_addr = virt_to_phys(cbuf);
	p.y_line_offset = W;
	p.c_line_offset = W;
	p.bs_addr_pa = virt_to_phys(bsbuf);
	p.bs_addr_va = (UINT32)(uintptr_t)bsbuf;
	p.bs_size = BS_SIZE;
	p.quality = quality;
	p.encode_width = W;
	p.encode_height = H;
	p.in_fmt = KDRV_JPEGYUV_FORMAT_420;
	p.rotation_type = rot;
	ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_PARAM, &p), 0);
}

struct jpg_info {
	u32 w, h, sampling, dqt0_first, segments, sos_off;
	bool soi, sof0, dht, sos, eoi;
};

/* walk the markers up to SOS, then check the scan ends in EOI at len */
static void check_jpeg(const u8 *b, u32 len, struct jpg_info *ji)
{
	u32 pos = 2, seg, slen, i;

	memset(ji, 0, sizeof(*ji));
	if (len < 4)
		return;
	ji->soi = b[0] == 0xff && b[1] == 0xd8;
	while (pos + 4 <= len && b[pos] == 0xff) {
		seg = b[pos + 1];
		slen = (b[pos + 2] << 8) | b[pos + 3];
		ji->segments++;
		if (seg == 0xdb)
			ji->dqt0_first = b[pos + 5];
		if (seg == 0xc0) {
			ji->sof0 = true;
			ji->h = (b[pos + 5] << 8) | b[pos + 6];
			ji->w = (b[pos + 7] << 8) | b[pos + 8];
			ji->sampling = b[pos + 11];
		}
		if (seg == 0xc4)
			ji->dht = true;
		if (seg == 0xda) {
			ji->sos = true;
			ji->sos_off = pos + 2 + slen;
			break;
		}
		pos += 2 + slen;
	}
	if (!ji->sos)
		return;
	ji->eoi = b[len - 2] == 0xff && b[len - 1] == 0xd9;
	/* no marker other than RSTn / stuffing inside the scan */
	for (i = ji->sos_off; i + 2 < len; i++) {
		if (b[i] == 0xff && b[i + 1] != 0x00 && (b[i + 1] < 0xd0 || b[i + 1] > 0xd7)) {
			ji->eoi = false;
			break;
		}
	}
}

static int encode_cb(UINT32 id, struct jpg_info *ji, u32 *len)
{
	int r;

	memset(ji, 0, sizeof(*ji));
	reinit_completion(&cb_done);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bsbuf, BS_SIZE, VOS_DMA_BIDIRECTIONAL);
	r = kdrv_videoenc_jpeg_trigger(id, &cb_func);
	if (r)
		return r;
	if (!wait_for_completion_timeout(&cb_done, 5 * HZ))
		return -ETIMEDOUT;
	*len = cb_res.bs_len;
	if (!cb_res.status && *len <= BS_SIZE)
		check_jpeg(bsbuf, *len, ji);
	return cb_res.status;
}

static void hexdump_jpeg(u32 len)
{
	char line[2 * 32 + 1];
	u32 i, k;

	pr_info("jpg_selftest: hex begin %u\n", len);
	for (i = 0; i < len; i += 32) {
		for (k = 0; k < 32 && i + k < len; k++)
			snprintf(line + 2 * k, 3, "%02x", bsbuf[i + k]);
		pr_info("jpg_selftest: hex %s\n", line);
	}
	pr_info("jpg_selftest: hex end\n");
}

static void test_encode(UINT32 id)
{
	struct jpg_info ji;
	u32 len = 0, len50, len90, flat;

	/* quality 50 with a callback */
	set_param(id, 101, 50, 0);
	ST_EQ(encode_cb(id, &ji, &len), 0);
	ST_EQ(cb_res.job_id, 101);
	ST_CHECK(cb_user == &cb_func);
	ST_EQ(cb_res.bs_offset, 0);
	ST_CHECK(ji.soi);
	ST_CHECK(ji.sof0);
	ST_CHECK(ji.dht);
	ST_CHECK(ji.sos);
	ST_CHECK(ji.eoi);
	ST_EQ(ji.w, W);
	ST_EQ(ji.h, H);
	ST_EQ(ji.sampling, 0x22);
	ST_EQ(ji.dqt0_first, 16);		/* Annex K luma DC at quality 50 */
	ST_EQ(ji.sos_off & 3, (4 - (virt_to_phys(bsbuf) & 3)) & 3);
	/* a flat picture is 4 bytes an MCU; the gradient needs more */
	flat = (W / 16) * (H / 16) * 4 + 2;
	ST_CHECK(len - ji.sos_off > flat);
	len50 = len;
	pr_info("jpg_selftest: q50 320x240 4:2:0 -> %u bytes (header %u) %s\n", len, ji.sos_off,
		ji.soi && ji.sof0 && ji.dht && ji.sos && ji.eoi ? "PASS" : "FAIL");
	pr_info("jpg_selftest: first bytes %*ph\n", 24, bsbuf);
	if (dump)
		hexdump_jpeg(len);

	/* higher quality: smaller Q, longer stream */
	set_param(id, 102, 90, 0);
	ST_EQ(encode_cb(id, &ji, &len), 0);
	ST_CHECK(ji.eoi);
	ST_EQ(ji.dqt0_first, 3);		/* (16 * 20 + 50) / 100 */
	len90 = len;
	ST_CHECK(len90 > len50);
	pr_info("jpg_selftest: q90 -> %u bytes %s\n", len, len90 > len50 && ji.eoi ? "PASS" : "FAIL");

	/* 90 degree rotation: the stream is 240x320 */
	set_param(id, 103, 50, 1);
	ST_EQ(encode_cb(id, &ji, &len), 0);
	ST_EQ(ji.w, H);
	ST_EQ(ji.h, W);
	pr_info("jpg_selftest: rotate 90 -> %ux%u %u bytes %s\n", ji.w, ji.h, len,
		ji.w == H && ji.h == W && ji.eoi ? "PASS" : "FAIL");
}

static void test_sync(UINT32 id)
{
	struct jpg_info ji;
	int r;

	/* no callback: trigger waits */
	ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, NULL), 0);
	set_param(id, 201, 70, 0);
	memset(bsbuf, 0, 64);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bsbuf, BS_SIZE, VOS_DMA_BIDIRECTIONAL);
	r = kdrv_videoenc_jpeg_trigger(id, NULL);
	ST_EQ(r, 0);
	check_jpeg(bsbuf, 4, &ji);
	ST_CHECK(ji.soi);
	pr_info("jpg_selftest: synchronous trigger %s\n", !r && ji.soi ? "PASS" : "FAIL");
	ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, &cb_func), 0);
}

static void test_rc(UINT32 id)
{
	KDRV_VDOJPGE_RC rc = {
		.enable = 1, .base_qp = 90, .vbr_mode = 0, .min_quality = 10,
		.max_quality = 95, .bitrate = 30 * 8 * 3000, .frame_rate_base = 30,
		.frame_rate_incr = 1,
	}, back;
	struct jpg_info ji;
	u32 len = 0, first_q = 0, i;
	int r;

	ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_RC, &rc), 0);
	memset(&back, 0, sizeof(back));
	ST_EQ(kdrv_videoenc_jpeg_get(id, VDOJPGE_GET_JPEG_RC, &back), 0);
	ST_EQ(back.bitrate, rc.bitrate);
	ST_EQ(back.base_qp, 90);
	/* 3000 bytes a frame is far below what quality 90 takes: it must fall */
	for (i = 0; i < 12; i++) {
		set_param(id, 300 + i, 50, 0);
		r = encode_cb(id, &ji, &len);
		ST_EQ(r, 0);
		if (!i)
			first_q = ji.dqt0_first;
	}
	ST_CHECK(ji.dqt0_first > first_q);
	pr_info("jpg_selftest: cbr 3000 B/frame: luma DC q %u -> %u, last %u bytes %s\n",
		first_q, ji.dqt0_first, len, ji.dqt0_first > first_q ? "PASS" : "FAIL");
	rc.enable = 0;
	ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_RC, &rc), 0);
}

static void test_errors(UINT32 id)
{
	KDRV_VDOJPGE_PARAM p;
	struct jpg_info ji;
	u32 len = 0;

	ST_EQ(kdrv_videoenc_jpeg_trigger(0x12345678, &cb_func), -1);
	ST_EQ(kdrv_videoenc_jpeg_close(0x33000001), -1);
	/* a buffer too small for the header fails through the callback */
	set_param(id, 401, 50, 0);
	memset(&p, 0, sizeof(p));
	p.job_id = 402;
	ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_PARAM, &p), 0);
	ST_EQ(encode_cb(id, &ji, &len), KDRV_VDOJPGE_FAIL);
	ST_EQ(cb_res.job_id, 402);
	/* the engine still works afterwards */
	set_param(id, 403, 50, 0);
	ST_EQ(encode_cb(id, &ji, &len), 0);
	ST_CHECK(ji.eoi);
	pr_info("jpg_selftest: error paths %s\n", ji.eoi ? "PASS" : "FAIL");
}

/* a stand-in for kdrv_jpgdec.ko: checks what it is given, writes a pattern */
static JpgSWDec sw_seen;
static int sw_calls;
static const u8 *sw_expect;	/* the bitstream the decoder must be given */
static int sw_match;

static int fake_sw_dec(JpgSWDec *d)
{
	sw_seen = *d;
	sw_calls++;
	if (sw_expect)
		sw_match = d->jpeg_hdr_addr && !memcmp(d->jpeg_hdr_addr, sw_expect, d->bs_size);
	if (!d->jpeg_hdr_addr || d->jpeg_hdr_addr[0] != 0xff || !d->yuv_addr_va) {
		d->error_type = -1;
		return -1;
	}
	memset(d->yuv_addr_va, 0x80, 64);
	d->img_width = W;
	d->img_height = H;
	d->bg_width = 320;
	d->bg_height = 240;
	d->error_type = 0;
	return 0;
}

static JPEG_SW_DEC_FUNC fake_func = { .jpg_sw_dec = fake_sw_dec };
static DECLARE_COMPLETION(dec_done);
static KDRV_VDOJPGD_RESULT dec_res;
static void *dec_user;

static INT32 dec_cb(VOID *info, VOID *user_data)
{
	dec_res = *(KDRV_VDOJPGD_RESULT *)info;
	dec_user = user_data;
	complete(&dec_done);
	return 0;
}

static KDRV_CALLBACK_FUNC dec_cb_func = { .callback = dec_cb };

/* the software decoder (open_kdrv_jpgdec, the IJG library), if loaded */
int jpeg_sw_decode(JpgSWDec *dec_param);

#define OUT_SIZE	(W * H * 3 / 2)		/* ALIGN64(320) x ALIGN16(240), NV12 */

static u8 *obuf, *sbuf, *jbuf;

static void dec_param(KDRV_VDOJPGD_PARAM *dp, u32 job, const u8 *jpeg, u32 len)
{
	memset(dp, 0, sizeof(*dp));
	dp->job_id = job;
	dp->bs_addr_va = (UINT32)(uintptr_t)jpeg;
	dp->bs_addr[0] = virt_to_phys(jpeg);
	dp->bs_size[0] = len;
	dp->y_addr = virt_to_phys(obuf);
	dp->y_addr_va = (UINT32)(uintptr_t)obuf;
	dp->raw_size = OUT_SIZE;
}

/* mean (x 100) and worst |a - b| over n bytes at stride step */
static void diff(const u8 *a, const u8 *b, u32 n, u32 step, u32 *mean100, u32 *worst)
{
	u32 i, d, sum = 0;

	*worst = 0;
	for (i = 0; i < n; i += step) {
		d = a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
		sum += d;
		if (d > *worst)
			*worst = d;
	}
	*mean100 = sum * 100 / (n / step);
}

/*
 * The engine decodes the 320x240 q90 JPEG of the gradient (bsbuf, len):
 * synchronously with no software decoder registered (so no fallback can
 * hide a failure), against the source and against the IJG decoder.
 */
static void test_hw_decode(INT32 id, u32 len)
{
	int (*sw)(JpgSWDec *) = symbol_get(jpeg_sw_decode);
	KDRV_VDOJPGD_PARAM dp;
	u32 my, wy, mc, wc, mc2, wc2;
	JpgSWDec sd;
	bool ok;

	jpeg_deregister_func();
	memset(obuf, 0xee, OUT_SIZE);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)obuf, OUT_SIZE, VOS_DMA_TO_DEVICE);
	dec_param(&dp, 601, bsbuf, len);
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, NULL), 0);
	ST_EQ(dp.width, W);
	ST_EQ(dp.height, H);
	ST_EQ(dp.c_addr, dp.y_addr + W * H);
	/* against the source: q90, a smooth gradient */
	diff(obuf, ybuf, W * H, 1, &my, &wy);
	diff(obuf + W * H, cbuf, W * H / 2, 1, &mc, &wc);
	ST_CHECK(my < 150 && wy <= 12);
	ST_CHECK(mc < 150 && wc <= 12);	/* uv swap on both sides: the source's order */
	ok = my < 150 && wy <= 12 && mc < 150 && wc <= 12;
	pr_info("jpg_selftest: engine decode 320x240 vs source: Y mean %u.%02u worst %u, CbCr mean %u.%02u worst %u %s\n",
		my / 100, my % 100, wy, mc / 100, mc % 100, wc, ok ? "PASS" : "FAIL");
	/* against the IJG library on the same JPEG (its CbCr order is its own) */
	if (sw) {
		memset(&sd, 0, sizeof(sd));
		sd.jpeg_hdr_addr = bsbuf;
		sd.bs_size = len;
		sd.yuv_addr_va = sbuf;
		sd.raw_size = OUT_SIZE;
		ST_EQ(sw(&sd), 0);
		ST_EQ(sd.error_type, 0);
		symbol_put(jpeg_sw_decode);
		diff(obuf, sbuf, W * H, 1, &my, &wy);
		diff(obuf + W * H, sbuf + W * H, W * H / 2, 1, &mc, &wc);
		diff(obuf + W * H, sbuf + W * H + 1, W * H / 2 - 1, 2, &mc2, &wc2);
		if (wc2 < wc) {			/* swapped: compare Cr with Cr */
			u32 m3, w3;

			diff(obuf + W * H + 1, sbuf + W * H, W * H / 2 - 1, 2, &m3, &w3);
			mc = (mc2 + m3) / 2;
			wc = max(wc2, w3);
		}
		ST_CHECK(my < 50 && wy <= 2);
		ST_CHECK(wc <= 2);
		pr_info("jpg_selftest: engine vs IJG decode: Y mean %u.%02u worst %u, CbCr worst %u %s\n",
			my / 100, my % 100, wy, wc, my < 50 && wy <= 2 && wc <= 2 ? "PASS" : "FAIL");
	} else {
		pr_info("jpg_selftest: open_kdrv_jpgdec not loaded, engine vs IJG skipped\n");
	}
	/* with a callback */
	ST_EQ(kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, &dec_cb_func), 0);
	reinit_completion(&dec_done);
	dec_param(&dp, 602, bsbuf, len);
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, &dp), 0);
	ST_CHECK(wait_for_completion_timeout(&dec_done, 5 * HZ) > 0);
	ST_EQ(dec_res.status, 0);
	ST_EQ(dec_res.job_id, 602);
	ST_EQ(dec_res.width, W);
	ST_EQ(dec_res.height, H);
	ST_EQ(dec_res.bg_width, 320);
	ST_EQ(dec_res.bg_height, 240);
	ST_EQ(dec_res.dst_fmt, 4);
	ST_CHECK(dec_user == &dp);
	ST_EQ(kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, NULL), 0);
	/* a buffer too small for the picture is refused */
	dec_param(&dp, 603, bsbuf, len);
	dp.raw_size = W * H;
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, NULL), -1);
	pr_info("jpg_selftest: engine decode, callback, small buffer %s\n",
		dec_res.status == 0 && dec_res.job_id == 602 ? "PASS" : "FAIL");
}

static void test_decoder(INT32 eid)
{
	KDRV_VDOJPGE_CHIP_INFO ci;
	KDRV_VDOJPGD_PARAM dp;
	KDRV_VDOJPGD_SHIFT sh;
	struct jpg_info ji;
	u32 len = 0, cut;
	u8 *sw_jpeg;
	INT32 id;
	bool ok;

	/* a q90 JPEG of the gradient in bsbuf */
	set_param(eid, 600, 90, 0);
	ST_EQ(encode_cb(eid, &ji, &len), 0);
	ST_CHECK(ji.eoi);
	id = kdrv_videodec_jpeg_open(0, KDRV_VIDEODEC_ENGINE_JPEG);
	ST_CHECK(id >= 0);
	ST_EQ(KDRV_DEV_ID_ENGINE(id), KDRV_VIDEODEC_ENGINE_JPEG);
	memset(&ci, 0, sizeof(ci));
	ST_EQ(kdrv_videodec_jpeg_get(id, VDODEC_GET_JPEG_CHIP_INFO, &ci), 0);
	ST_EQ(ci.engine, 1);
	/* bsbuf holds the last JPEG encoded: its scan starts word aligned */
	memset(&sh, 0, sizeof(sh));
	sh.bs_addr_va = (UINT32)(uintptr_t)bsbuf;
	sh.bs_addr_pa = virt_to_phys(bsbuf);
	sh.bs_size = BS_SIZE;
	sh.offset = 99;
	ST_EQ(kdrv_videodec_jpeg_get(id, VDODEC_GET_JPEG_SHIFT_OFFSET, &sh), 0);
	ST_EQ(sh.offset, 0);
	test_hw_decode(id, len);

	/*
	 * The software decoder's pictures: the same JPEG one byte further on,
	 * its scan no longer word aligned (the engine's DMA needs that).
	 */
	sw_jpeg = jbuf + 1;
	memcpy(sw_jpeg, bsbuf, len);
	/* no software decoder registered: refused, not hung */
	dec_param(&dp, 501, sw_jpeg, len);
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, NULL), -1);
	ST_EQ(dp.width, W);			/* the header was parsed */
	ST_EQ(dp.height, H);
	ST_EQ(dp.yuv_fmt, 4);
	ST_EQ(dp.c_addr, dp.y_addr + 320 * 240);

	/* with a registered decoder: synchronous, then with a callback */
	ST_EQ(jpeg_register_func(&fake_func), 0);
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, NULL), 0);
	ST_EQ(sw_calls, 1);
	ST_CHECK(sw_seen.jpeg_hdr_addr == sw_jpeg);
	ST_EQ(sw_seen.bs_size, len);
	ST_EQ(sw_seen.raw_size, OUT_SIZE);
	ST_EQ(sw_seen.uv_swap, 1);		/* jpeg_dec_uv_swap default */
	ST_EQ(obuf[0], 0x80);
	ST_EQ(kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, &dec_cb_func), 0);
	reinit_completion(&dec_done);
	dp.job_id = 502;
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, &dp), 0);
	ST_CHECK(wait_for_completion_timeout(&dec_done, 5 * HZ) > 0);
	ST_EQ(dec_res.status, 0);
	ST_EQ(dec_res.job_id, 502);
	ST_EQ(dec_res.width, W);
	ST_EQ(dec_res.bg_height, 240);
	ST_CHECK(dec_user == &dp);
	/*
	 * the engine fails on a picture (its scan cut short by an EOI): the
	 * software decoder gets it, and the job completes as its
	 */
	cut = ji.sos_off + 200;
	memcpy(jbuf, bsbuf, cut);
	jbuf[cut] = 0xff;
	jbuf[cut + 1] = 0xd9;
	reinit_completion(&dec_done);
	dec_param(&dp, 505, jbuf, cut + 2);
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, &dp), 0);
	ST_CHECK(wait_for_completion_timeout(&dec_done, 5 * HZ) > 0);
	ST_EQ(dec_res.status, 0);
	ST_EQ(dec_res.job_id, 505);
	ST_EQ(sw_calls, 3);
	ST_CHECK(sw_seen.jpeg_hdr_addr == jbuf);
	pr_info("jpg_selftest: engine failure falls back to software %s\n",
		sw_calls == 3 && dec_res.job_id == 505 ? "PASS" : "FAIL");
	/*
	 * a JPEG that wraps a ring buffer (bs_addr[1]): its first 100 bytes at
	 * the ring's end, the rest at its start; the decoder gets it joined
	 */
	{
		u32 ring_sz = BS_SIZE + PAGE_SIZE;
		u8 *ring = kmalloc(ring_sz, GFP_KERNEL);
		KDRV_VDOJPGD_PARAM wp;

		cut = 100;
		ST_CHECK(ring != NULL);
		if (ring) {
			memcpy(ring + ring_sz - cut, bsbuf, cut);
			memcpy(ring, bsbuf + cut, len - cut);
			dec_param(&wp, 504, ring + ring_sz - cut, cut);
			wp.bs_addr[1] = virt_to_phys(ring);
			wp.bs_size[1] = len - cut;
			sw_expect = bsbuf;
			sw_match = 0;
			ST_EQ(kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, NULL), 0);
			ST_EQ(kdrv_videodec_jpeg_trigger(id, &wp, NULL), 0);
			ST_EQ(wp.width, W);		/* the header across the wrap */
			ST_EQ(sw_seen.bs_size, len);
			ST_EQ(sw_match, 1);
			sw_expect = NULL;
			/* a second segment outside the first's mapping: refused */
			wp.bs_addr[1] = wp.bs_addr[0] - 0x10000000;
			ST_EQ(kdrv_videodec_jpeg_trigger(id, &wp, NULL), -1);
			pr_info("jpg_selftest: wrapped bitstream (2 segments) %s\n",
				sw_match && wp.width == W ? "PASS" : "FAIL");
			kfree(ring);
			ST_EQ(kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, &dec_cb_func), 0);
		}
	}
	/* no output va: refused */
	dec_param(&dp, 503, bsbuf, len);
	dp.y_addr_va = 0;
	ST_EQ(kdrv_videodec_jpeg_trigger(id, &dp, &dp), -1);
	ST_EQ(kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, NULL), 0);
	jpeg_deregister_func();
	ST_EQ(kdrv_videodec_jpeg_close(id), 0);
	ST_EQ(kdrv_videodec_jpeg_close(id + 0x100000), -1);
	ok = dp.width == W && sw_calls == 4;
	pr_info("jpg_selftest: decoder channels, header parse, software decoder hook %s\n",
		ok ? "PASS" : "FAIL");
	ST_EQ(sw_calls, 4);
}

static int __init jpg_selftest_init(void)
{
	KDRV_VDOJPGE_CHIP_INFO ci;
	INT32 id, id2;

	ybuf = kmalloc(W * H, GFP_KERNEL);
	cbuf = kmalloc(W * H / 2, GFP_KERNEL);
	bsbuf = kmalloc(BS_SIZE, GFP_KERNEL);
	jbuf = kmalloc(BS_SIZE + 4, GFP_KERNEL);
	obuf = kmalloc(OUT_SIZE, GFP_KERNEL);
	sbuf = kmalloc(OUT_SIZE, GFP_KERNEL);
	if (!ybuf || !cbuf || !bsbuf || !jbuf || !obuf || !sbuf) {
		kfree(ybuf);
		kfree(cbuf);
		kfree(bsbuf);
		kfree(jbuf);
		kfree(obuf);
		kfree(sbuf);
		return -ENOMEM;
	}
	fill_gradient();

	memset(&ci, 0, sizeof(ci));
	ST_EQ(kdrv_videoenc_jpeg_get(0, VDOJPGE_GET_CHIP_INFO, &ci), 0);
	ST_EQ(ci.chip, 1);
	id = kdrv_videoenc_jpeg_open(0, KDRV_VIDEOENC_ENGINE_JPEG);
	id2 = kdrv_videoenc_jpeg_open(0, KDRV_VIDEOENC_ENGINE_JPEG);
	ST_CHECK(id >= 0);
	ST_CHECK(id2 >= 0 && id2 != id);
	ST_EQ(KDRV_DEV_ID_ENGINE(id), KDRV_VIDEOENC_ENGINE_JPEG);
	ST_EQ(kdrv_videoenc_jpeg_close(id2), 0);
	if (id >= 0) {
		ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, &cb_func), 0);
		test_encode(id);
		test_sync(id);
		test_rc(id);
		test_errors(id);
		test_decoder(id);
		ST_EQ(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, NULL), 0);
		ST_EQ(kdrv_videoenc_jpeg_close(id), 0);
	}
	kfree(ybuf);
	kfree(cbuf);
	kfree(bsbuf);
	kfree(jbuf);
	kfree(obuf);
	kfree(sbuf);
	pr_info("jpg_selftest: %d checks, %d failures, %d callbacks: %s\n", checks, failures,
		cb_count, failures ? "FAIL" : "PASS");
	return failures ? -EINVAL : 0;
}

static void __exit jpg_selftest_exit(void)
{
}

module_init(jpg_selftest_init);
module_exit(jpg_selftest_exit);
MODULE_DESCRIPTION("open_kdrv_jpg self test");
MODULE_LICENSE("GPL");
