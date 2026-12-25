// SPDX-License-Identifier: GPL-2.0
/*
 * jpg68_selftest.ko: on-target test of NA51068's open_kdrv_jpg through the
 * kdrv API, as kflow_videoenc / kflow_videodec use it.  Encodes a 320x240
 * gradient in YUV420 MB (4:2:0 in 16x16 tiles, its chroma pairs Cr first:
 * HDAL's YUV420 is NV21 on NA51068, the NT9832x SDK's vendor_common.h; what
 * NA51068's engine reads and its kflow_videoenc takes: the vendor encodes
 * in MB scan) (synchronously, with no callback set, then with the
 * callback; rotated 90 both ways; with a restart interval; into a buffer
 * too small), checks each JPEG's markers and size, then decodes them back
 * through the decode API (synchronously and with a callback) and compares
 * the pictures with the source, luma and chroma (the decoder writes CbCr,
 * as the vendor's software decoder does).  Run it before open_kflow_videoenc is
 * loaded: the callbacks are global, as the vendor's.  One
 * "jpg68_selftest: <check> PASS/FAIL" line each; insmod fails (-EINVAL)
 * if one does not hold.
 */
#include <linux/completion.h>
#include <linux/gfp.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kwrap/cpu.h>
#include <kdrv_videojpeg/kdrv_videoenc_jpeg.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>

#define W		320
#define H		240
#define BS_SIZE		0x20000

static int failures, checks;

static void check(bool ok, const char *what, int a, int b)
{
	checks++;
	if (!ok)
		failures++;
	pr_info("jpg68_selftest: %s (%d, %d) %s\n", what, a, b, ok ? "PASS" : "FAIL");
}

struct st_buf {
	void *va;
	size_t size;
	u32 pa;
};

static int buf_alloc(struct st_buf *b, size_t size)
{
	b->size = PAGE_ALIGN(size);
	b->va = alloc_pages_exact(b->size, GFP_KERNEL | __GFP_ZERO);
	if (!b->va)
		return -ENOMEM;
	b->pa = virt_to_phys(b->va);
	return 0;
}

static void buf_free(struct st_buf *b)
{
	if (b->va)
		free_pages_exact(b->va, b->size);
	b->va = NULL;
}

static struct st_buf src, bs[4], out;
static u32 bs_len[4];

static struct completion enc_done, dec_done;
static KDRV_VDOJPGE_RESULT enc_res;
static void *enc_user;

static INT32 enc_cb(VOID *info, VOID *user)
{
	enc_res = *(KDRV_VDOJPGE_RESULT *)info;
	enc_user = user;
	complete(&enc_done);
	return 0;
}

static KDRV_VDODEC_PARAM *dec_res;

static INT32 dec_cb(VOID *info, VOID *user)
{
	dec_res = info;
	complete(&dec_done);
	return 0;
}

static KDRV_CALLBACK_FUNC enc_cbf = { .callback = enc_cb };
static KDRV_CALLBACK_FUNC dec_cbf = { .callback = dec_cb };

/* a gradient with a bright square: something a decoder has to get right */
static u8 src_y(u32 x, u32 y)
{
	return (x >= 96 && x < 160 && y >= 64 && y < 128) ? 235 :
	       (u8)(16 + (x + y) * 200 / (W + H));
}

/* the chroma of pixel (x, y): Cb across, Cr down */
static u8 src_cb(u32 x, u32 y)
{
	return (u8)(64 + (x & ~1u) * 128 / W);
}

static u8 src_cr(u32 x, u32 y)
{
	return (u8)(192 - (y / 2) * 128 / (H / 2));
}

/*
 * The source in YUV420 MB: luma in 16x16 tiles of 256 bytes, chroma
 * (the pairs Cr first, NV21; a line for two) in 16x8 tiles of 128 bytes,
 * both in raster order, a tile row W * 16 / W * 8 bytes; chroma after W * H.
 */
static void fill_source(u8 *p)
{
	u32 x, y;

	for (y = 0; y < H; y++)
		for (x = 0; x < W; x++)
			p[(y / 16) * W * 16 + (x / 16) * 256 + (y % 16) * 16 + x % 16] =
				src_y(x, y);
	for (y = 0; y < H / 2; y++)
		for (x = 0; x < W; x += 2) {
			u8 *c = p + W * H + (y / 8) * W * 8 + (x / 16) * 128 + (y % 8) * 16 + x % 16;

			c[0] = src_cr(x, 2 * y);
			c[1] = src_cb(x, 2 * y);
		}
}

/* markers of a baseline JPEG; returns its SOF size, or 0 */
static bool jpeg_ok(const u8 *p, u32 len, u32 *w, u32 *h, u32 *dri)
{
	u32 pos = 2;

	*w = *h = *dri = 0;
	if (len < 4 || p[0] != 0xff || p[1] != 0xd8 || p[len - 2] != 0xff || p[len - 1] != 0xd9)
		return false;
	while (pos + 4 < len && p[pos] == 0xff) {
		u32 m = p[pos + 1], l = (p[pos + 2] << 8) | p[pos + 3];

		if (m == 0xc0) {
			*h = (p[pos + 5] << 8) | p[pos + 6];
			*w = (p[pos + 7] << 8) | p[pos + 8];
		}
		if (m == 0xdd)
			*dri = (p[pos + 4] << 8) | p[pos + 5];
		if (m == 0xda)
			return *w && *h;
		pos += 2 + l;
	}
	return false;
}

static void param(KDRV_VDOJPGE_PARAM *p, struct st_buf *b, u32 size, u32 rot, u32 rst, u32 job)
{
	memset(p, 0, sizeof(*p));
	p->job_id = job;
	p->y_addr = src.pa;
	p->c_addr = src.pa + W * H;
	p->y_line_offset = W;
	p->c_line_offset = W;
	p->bs_addr_pa = b->pa;
	p->bs_addr_va = (UINT32)(uintptr_t)b->va;
	p->bs_size = size;
	p->quality = 90;
	p->retstart_interval = rst;
	p->encode_width = W;
	p->encode_height = H;
	p->in_fmt = KDRV_JPEGYUV_FORMAT_420MB;
	p->rotation_type = rot;
}

static void run_encode(int id)
{
	static const struct { u32 rot, rst; const char *what; } cases[] = {
		{ 0, 0, "callback" }, { 1, 0, "90 counter-clockwise" },
		{ 2, 0, "90 clockwise" }, { 0, 4, "restart interval 4" },
	};
	KDRV_VDOJPGE_PARAM p;
	KDRV_CALLBACK_FUNC *none;
	u32 i, w, h, dri;
	int r;

	/* no callback yet: the trigger waits, the length comes back in bs_size */
	param(&p, &bs[0], BS_SIZE, 0, 0, 1);
	r = kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_PARAM, &p);
	r |= kdrv_videoenc_jpeg_trigger(id, NULL);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs[0].va, BS_SIZE, VOS_DMA_FROM_DEVICE);
	check(!r, "synchronous encode", r, 0);
	/*
	 * kdrv_jpg keeps the callback pointer and refuses NULL: the one left
	 * at the end (below) is allocated before ours is set, so that this
	 * module's never stays set after it
	 */
	none = kzalloc(sizeof(*none), GFP_KERNEL);
	if (!none) {
		check(false, "allocate", 0, 0);
		return;
	}
	r = kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, &enc_cbf);
	check(!r, "set the callback", r, 0);
	check(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, NULL) < 0,
	      "a NULL callback refused", 0, 0);
	check(kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_FREQ, NULL) < 0,
	      "SET_JPEG_FREQ refused, as the vendor", 0, 0);

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		param(&p, &bs[i], BS_SIZE, cases[i].rot, cases[i].rst, 10 + i);
		reinit_completion(&enc_done);
		r = kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_PARAM, &p);
		r |= kdrv_videoenc_jpeg_trigger(id, &bs[i]);
		if (r || !wait_for_completion_timeout(&enc_done, 3 * HZ)) {
			check(false, cases[i].what, r, -1);
			continue;
		}
		vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs[i].va, BS_SIZE, VOS_DMA_FROM_DEVICE);
		bs_len[i] = enc_res.bs_len;
		check(enc_res.status == KDRV_VDOJPGE_OK && enc_res.job_id == 10 + i &&
		      enc_user == &bs[i] && enc_res.bs_len > 600 && enc_res.bs_len < BS_SIZE,
		      cases[i].what, enc_res.status, enc_res.bs_len);
		check(jpeg_ok(bs[i].va, bs_len[i], &w, &h, &dri) &&
		      w == (cases[i].rot ? H : W) && h == (cases[i].rot ? W : H) &&
		      dri == cases[i].rst, "  its markers, size, DRI", w, h);
	}

	/* a buffer the frame does not fit: the callback says it failed */
	param(&p, &bs[3], 1024, 0, 0, 20);
	reinit_completion(&enc_done);
	r = kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_PARAM, &p);
	r |= kdrv_videoenc_jpeg_trigger(id, NULL);
	check(!r && wait_for_completion_timeout(&enc_done, 3 * HZ) &&
	      enc_res.status == KDRV_VDOJPGE_FAIL, "a 1 KiB buffer fails", r, enc_res.status);
	/* the restart-interval JPEG is in bs[3]: encode it again for decoding */
	param(&p, &bs[3], BS_SIZE, 0, 4, 21);
	reinit_completion(&enc_done);
	kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_PARAM, &p);
	r = kdrv_videoenc_jpeg_trigger(id, NULL);
	if (!r && wait_for_completion_timeout(&enc_done, 3 * HZ))
		bs_len[3] = enc_res.bs_len;
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)bs[3].va, BS_SIZE, VOS_DMA_FROM_DEVICE);
	check(kdrv_videoenc_jpeg_trigger(0x330001, NULL) < 0, "a decode id refused by encode", 0, 0);
	/*
	 * kdrv_jpg keeps the pointer and refuses NULL: leave it one with no
	 * function, synchronous again, that outlives this module (busybox's
	 * insmod runs a failed init again; kflow_videoenc sets its own)
	 */
	check(!kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, none),
	      "callback left with no function", 0, 0);
}

/* mean absolute difference of the luma, the source rotated as asked */
static u32 luma_diff(const u8 *d, u32 stride, int rot)
{
	u32 x, y, ow = rot ? H : W, oh = rot ? W : H;
	u64 sum = 0;

	for (y = 0; y < oh; y++)
		for (x = 0; x < ow; x++) {
			/* 1: 90 ccw -- output (x, y) is source (W - 1 - y, x); 2: cw */
			u32 sx = rot == 1 ? W - 1 - y : rot == 2 ? y : x;
			u32 sy = rot == 1 ? x : rot == 2 ? H - 1 - x : y;
			int a = d[y * stride + x], b = src_y(sx, sy);

			sum += a > b ? a - b : b - a;
		}
	return (u32)div_u64(sum, ow * oh);
}

/*
 * mean |dCb| + |dCr| of the decoded chroma (CbCr, a line for two, after
 * ALIGN16(height) luma rows) against the source's, rotated as asked: a
 * picture coded with its chroma swapped is ~100 off
 */
static u32 chroma_diff(const u8 *d, u32 stride, u32 rows, int rot)
{
	u32 x, y, ow = rot ? H : W, oh = rot ? W : H, n = 0;
	const u8 *uv = d + stride * rows;
	u64 sum = 0;

	for (y = 0; y < oh; y += 2)
		for (x = 0; x < ow; x += 2) {
			u32 sx = rot == 1 ? W - 1 - y : rot == 2 ? y : x;
			u32 sy = rot == 1 ? x : rot == 2 ? H - 1 - x : y;
			int cb = uv[(y / 2) * stride + x], cr = uv[(y / 2) * stride + x + 1];

			sum += abs(cb - src_cb(sx, sy)) + abs(cr - src_cr(sx, sy));
			n++;
		}
	return (u32)div_u64(sum, n);
}

static void run_decode(void)
{
	KDRV_VDODEC_PARAM p;
	int id, r, i;
	bool ok;
	u32 diff;

	id = kdrv_videodec_jpeg_open(0, 0);
	check(id < 0, "decode: a wrong engine refused", id, 0);
	id = kdrv_videodec_jpeg_open(0, KDRV_VDODEC_JPEG_ENGINE);
	check(id == 0x330001, "decode: open", id, 0);
	if (id < 0)
		return;
	/* synchronous: no callback set */
	memset(&p, 0, sizeof(p));
	p.jpeg_hdr_addr = (UINT32)(uintptr_t)bs[0].va;
	p.bs_size = bs_len[0];
	p.y_addr = (UINT32)(uintptr_t)out.va;
	p.raw_size = out.size;
	r = kdrv_videodec_jpeg_trigger(id, &p);
	ok = !r && !p.errorcode && p.uiWidth == W && p.uiHeight == H && p.yuv_fmt == 8;
	check(ok && p.bs_addr > p.jpeg_hdr_addr, "decode: synchronous, size", p.uiWidth,
	      p.uiHeight);
	/* the pixels only of a picture of the expected layout (it fits out) */
	if (ok) {
		diff = luma_diff(out.va, ALIGN(p.uiWidth, 16), 0);
		check(diff < 6, "decode: the picture (mean luma difference)", diff, 0);
		diff = chroma_diff(out.va, ALIGN(p.uiWidth, 16), ALIGN(p.uiHeight, 16), 0);
		check(diff < 8, "decode: the picture's colours (mean |dCb| + |dCr|)", diff, 0);
	}
	r = kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, &dec_cbf);
	check(!r, "decode: set the callback", r, 0);
	for (i = 1; i < 4; i++) {
		int rot = i == 1 ? 1 : i == 2 ? 2 : 0;

		memset(&p, 0, sizeof(p));
		memset(out.va, 0, out.size);
		p.jpeg_hdr_addr = (UINT32)(uintptr_t)bs[i].va;
		p.bs_size = bs_len[i];
		p.y_addr = (UINT32)(uintptr_t)out.va;
		p.raw_size = out.size;
		reinit_completion(&dec_done);
		r = kdrv_videodec_jpeg_trigger(id, &p);
		if (r || !wait_for_completion_timeout(&dec_done, 3 * HZ) || dec_res != &p) {
			check(false, "decode: with the callback", r, i);
			continue;
		}
		if (p.errorcode || p.uiWidth != (rot ? H : W) || p.uiHeight != (rot ? W : H)) {
			check(false, i == 3 ? "decode: restart interval" : "decode: rotated picture",
			      p.uiWidth, p.uiHeight);
			continue;
		}
		diff = luma_diff(out.va, ALIGN(p.uiWidth, 16), rot);
		check(diff < 6, i == 3 ? "decode: restart interval" : "decode: rotated picture",
		      p.uiWidth, diff);
		diff = chroma_diff(out.va, ALIGN(p.uiWidth, 16), ALIGN(p.uiHeight, 16), rot);
		check(diff < 8, "  its colours (mean |dCb| + |dCr|)", diff, i);
	}
	/* garbage fails through the callback */
	memset(&p, 0, sizeof(p));
	memset(out.va, 0x5a, 64);
	p.jpeg_hdr_addr = (UINT32)(uintptr_t)out.va;
	p.bs_size = 64;
	p.y_addr = (UINT32)(uintptr_t)out.va + 4096;
	p.raw_size = out.size - 4096;
	reinit_completion(&dec_done);
	r = kdrv_videodec_jpeg_trigger(id, &p);
	check(!r && wait_for_completion_timeout(&dec_done, 3 * HZ) && p.errorcode == 0xffff,
	      "decode: not a JPEG fails", r, p.errorcode);
	/* clearing the callback (a kflow unloading): the next trigger decodes synchronously */
	r = kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, NULL);
	memset(&p, 0, sizeof(p));
	p.jpeg_hdr_addr = (UINT32)(uintptr_t)bs[0].va;
	p.bs_size = bs_len[0];
	p.y_addr = (UINT32)(uintptr_t)out.va;
	p.raw_size = out.size;
	dec_res = NULL;
	r |= kdrv_videodec_jpeg_trigger(id, &p);
	check(!r && !p.errorcode && p.uiWidth == W && !dec_res,
	      "decode: callback cleared (NULL), synchronous again", r, p.uiWidth);
	check(kdrv_videodec_jpeg_set(id, VDODEC_SET_INIT, &dec_cbf) < 0,
	      "decode: other set ids refused", 0, 0);
	check(kdrv_videodec_jpeg_close(id) == 0, "decode: close", 0, 0);
}

static int __init jpg68_selftest_init(void)
{
	int id, i;

	if (buf_alloc(&src, W * H * 3 / 2) || buf_alloc(&out, W * W * 2)) {
		check(false, "allocate", 0, 0);
		goto out;
	}
	for (i = 0; i < 4; i++)
		if (buf_alloc(&bs[i], BS_SIZE)) {
			check(false, "allocate", 0, 0);
			goto out;
		}
	init_completion(&enc_done);
	init_completion(&dec_done);
	fill_source(src.va);
	vos_cpu_dcache_sync((VOS_ADDR)(uintptr_t)src.va, src.size, VOS_DMA_TO_DEVICE);

	check(kdrv_videoenc_jpeg_open(0, 1) < 0, "encode: engine 1 refused", 0, 0);
	id = kdrv_videoenc_jpeg_open(0, 0);
	check(id == 0x420001, "encode: open", id, 0);
	if (id > 0) {
		run_encode(id);
		check(kdrv_videoenc_jpeg_close(id) == 0, "encode: close", 0, 0);
	}
	run_decode();
out:
	for (i = 0; i < 4; i++)
		buf_free(&bs[i]);
	buf_free(&out);
	buf_free(&src);
	pr_info("jpg68_selftest: %d checks, %d failed: %s\n", checks, failures,
		failures ? "FAIL" : "PASS");
	return failures ? -EINVAL : 0;
}

static void __exit jpg68_selftest_exit(void)
{
}

module_init(jpg68_selftest_init);
module_exit(jpg68_selftest_exit);
MODULE_DESCRIPTION("open_kdrv_jpg (NA51068) self test");
MODULE_LICENSE("GPL");
