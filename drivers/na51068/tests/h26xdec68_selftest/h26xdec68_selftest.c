// SPDX-License-Identifier: GPL-2.0
/*
 * Test only (qemu-smoke.sh): NA51068's reduced copy. Decodes the 176x144
 * H.264 IDR and the x265 IDR (../../../na51103/tests/h26xdec_data.h)
 * through open_h26xdec with each of NA51068's four sub ratios (2, 4, 8 = half the width and a
 * quarter of the height, 16 = a quarter of the width and half the height)
 * and checks the callback's sub size and the copy in the sub buffer: Y at
 * the line offset open_h26xdec programs (0x18a0), UV at 0x189c. The
 * picture itself must still match ffmpeg's. H.265 runs without the CABAC
 * buffer, which NA51068 needs only for pictures with tiles; its picture
 * is in 16x2 tiles, its copy raster. qemu-bench's nvt-h26xdec
 * (na51068=on) samples the copy nearest-neighbour from the picture, so
 * every copied pixel is compared with the picture's pixel it came from:
 * that proves the copy's register words (on, ratio bits, addresses, line
 * offset), not a hardware scaler's filter.
 */
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/completion.h>
#include <kdrv_videodec/kdrv_videodec.h>
#include <kwrap/cpu.h>
#include "h26xdec_data.h"

#define W	176
#define H	144
#define BG_W	192
#define BG_H	192
#define OUT_SIZE	(BG_W * BG_H * 3 / 2)
#define MB_SIZE		(BG_W * BG_H * 5 / 16)
#define SUB_SIZE	(BG_W * BG_H)

static DECLARE_COMPLETION(done);
static KDRV_VDODEC_H26X_CB_DATA last;

static int cb(KDRV_VDODEC_H26X_CB_DATA *r)
{
	last = *r;
	complete(&done);
	return 0;
}

static int reserve(unsigned int pa, unsigned int priv, unsigned int frame_id)
{
	return 0;
}

static KDRV_VDODEC_H26X_CB_OPS ops = { cb, reserve, reserve };

static u32 fnv(const u8 *p, int rows, int w, int stride)
{
	u32 h = 0x811c9dc5;
	int r, x;

	for (r = 0; r < rows; r++)
		for (x = 0; x < w; x++)
			h = (h ^ p[r * stride + x]) * 0x01000193;
	return h;
}

/* FNV-1a over a 16x2-tiled plane (H.265): two rows per line of 32-byte tiles */
static u32 fnv_tiled(const u8 *p, int rows, int w, int line)
{
	u32 h = 0x811c9dc5;
	int r, x;

	for (r = 0; r < rows; r++)
		for (x = 0; x < w; x++)
			h = (h ^ p[(r / 2) * line + (x / 16) * 32 + (r & 1) * 16 + x % 16]) * 0x01000193;
	return h;
}

/* a byte of the picture, raster or 16x2 tiles (line offset 2 x BG_W) */
static u8 pel(const u8 *plane, int r, int x, int tiled)
{
	if (!tiled)
		return plane[r * BG_W + x];
	return plane[(r / 2) * 2 * BG_W + (x / 16) * 32 + (r & 1) * 16 + x % 16];
}

/* the copy against the picture: 0 when every sample is the one it came from */
static int check_copy(const u8 *pic, const u8 *sub, int sw, int sh, int stride, int lines,
		      int tiled)
{
	const u8 *puv = pic + BG_W * BG_H, *suv = sub + stride * lines;
	int r, x, bad = 0;

	for (r = 0; r < sh; r++)
		for (x = 0; x < sw; x++)
			bad += sub[r * stride + x] != pel(pic, r * H / sh, x * W / sw, tiled);
	for (r = 0; r < sh / 2; r++)
		for (x = 0; x < sw / 2; x++) {
			int sr = r * (H / 2) / (sh / 2), sx = x * (W / 2) / (sw / 2);

			bad += suv[r * stride + 2 * x] != pel(puv, sr, 2 * sx, tiled);
			bad += suv[r * stride + 2 * x + 1] != pel(puv, sr, 2 * sx + 1, tiled);
		}
	return bad;
}

static int __init st_init(void)
{
	static const struct {
		u8 ratio, hs, vs;
	} t[] = { { 2, 1, 1 }, { 4, 2, 2 }, { 8, 1, 2 }, { 16, 2, 1 } };
	KDRV_VDODEC_H26X_DATA *d = kzalloc(sizeof(*d), GFP_KERNEL);
	u8 *out = kzalloc(OUT_SIZE, GFP_KERNEL), *bs = kmalloc(65536, GFP_KERNEL);
	u8 *mb = kzalloc(MB_SIZE, GFP_KERNEL), *sub = kzalloc(SUB_SIZE, GFP_KERNEL);
	int i, fails = 0, ok = 0, hevc;

	if (!d || !out || !bs || !mb || !sub) {
		fails++;
		goto out;
	}
	kdrv_videodec_h26x_set(0, H26XD_SET_CB_FUNC, &ops);
	for (i = 0; i < 2 * ARRAY_SIZE(t); i++) {
		int k = i % ARRAY_SIZE(t), sw = W >> t[k].hs, sh = H >> t[k].vs, stride, lines;
		u32 y = 0, uv = 0, want_y, want_uv, len;
		int h, bad = -1;

		/* H.264: a 16-aligned copy of the MBs; H.265: of the 64-aligned picture */
		hevc = i >= ARRAY_SIZE(t);
		stride = ALIGN((hevc ? 192 : 176) >> t[k].hs, 16);
		lines = ALIGN((hevc ? 192 : 144) >> t[k].vs, 16);
		len = hevc ? hevc_lens[0] : bp_lens[0];
		memcpy(bs, hevc ? hevc_aus[0] : bp_aus[0], len);
		want_y = hevc ? hevc_y_fnv[0] : bp_y_fnv[0];
		want_uv = hevc ? hevc_uv_fnv[0] : bp_uv_fnv[0];
		h = kdrv_videodec_h26x_open(0, hevc ? KDRV_VDODEC_ENGINE_H265 : KDRV_VDODEC_ENGINE_H264);

		if (h < 0) {
			fails++;
			continue;
		}
		memset(out, 0, OUT_SIZE);
		memset(sub, 0, SUB_SIZE);
		vos_cpu_dcache_sync((VOS_ADDR)out, OUT_SIZE, VOS_DMA_BIDIRECTIONAL);
		vos_cpu_dcache_sync((VOS_ADDR)sub, SUB_SIZE, VOS_DMA_BIDIRECTIONAL);
		memset(d, 0, sizeof(*d));
		d->param.frame_id = 500 + i;
		d->param.codec_type = hevc ? KDRV_VDODEC_CODEC_H265 : KDRV_VDODEC_CODEC_H264;
		d->param.bs_size = len;
		d->param.hdal_max_ref_num = 3;
		d->param.hdal_rec_bg_dim = BG_W << 16 | BG_H;
		d->param.in_bs_buffer.addr_pa = virt_to_phys(bs);
		d->param.in_bs_buffer.addr_va = (int)(uintptr_t)bs;
		d->param.in_bs_buffer.size = len;
		d->param.out_frame_buffer.addr_pa = virt_to_phys(out);
		d->param.out_frame_buffer.addr_va = (int)(uintptr_t)out;
		d->param.out_frame_buffer.size = OUT_SIZE;
		d->param.mbinfo_buffer.addr_pa = virt_to_phys(mb);
		d->param.mbinfo_buffer.size = MB_SIZE;
		d->param.sub_out_frame_buffer.addr_pa = virt_to_phys(sub);
		d->param.sub_out_frame_buffer.size = SUB_SIZE;
		d->param.yuv_width_thrd = 64;
		d->param.sub_yuv_ratio = t[k].ratio;
		reinit_completion(&done);
		if (kdrv_videodec_h26x_set(h, H26XD_SET_INIT, d) || kdrv_videodec_h26x_trigger(h, d) ||
		    !wait_for_completion_timeout(&done, 3 * HZ)) {
			kdrv_videodec_h26x_close(h);
			fails++;
			continue;
		}
		vos_cpu_dcache_sync((VOS_ADDR)out, OUT_SIZE, VOS_DMA_FROM_DEVICE);
		vos_cpu_dcache_sync((VOS_ADDR)sub, SUB_SIZE, VOS_DMA_FROM_DEVICE);
		y = hevc ? fnv_tiled(out, H, W, 2 * BG_W) : fnv(out, H, W, BG_W);
		uv = hevc ? fnv_tiled(out + BG_W * BG_H, H / 2, W, 2 * BG_W) :
			    fnv(out + BG_W * BG_H, H / 2, W, BG_W);
		if (!last.status && last.sub_yuv_ratio == t[k].ratio)
			bad = check_copy(out, sub, sw, sh, stride, lines, hevc);
		pr_info("h26xdec68_selftest: %s ratio %u: status %d sub %ux%u (want %dx%d) fmt 0x%x y %08x/%08x uv %08x/%08x copy %d bad\n",
			hevc ? "H.265" : "H.264", t[k].ratio, last.status, last.sub_bg_dim.w,
			last.sub_bg_dim.h, stride, lines, last.dst_fmt, y, want_y, uv, want_uv, bad);
		if (last.status || last.sub_bg_dim.w != stride || last.sub_bg_dim.h != lines ||
		    (last.dst_fmt >> 8 & 0xff) != 4 || y != want_y || uv != want_uv || bad)
			fails++;
		else
			ok++;
		kdrv_videodec_h26x_close(h);
	}
	/* NA51103's 3/4 copy (64) is not NA51068's: decoded without a copy */
	{
		int h = kdrv_videodec_h26x_open(0, KDRV_VDODEC_ENGINE_H264);

		if (h >= 0) {
			memcpy(bs, bp_aus[0], bp_lens[0]);
			d->param.codec_type = KDRV_VDODEC_CODEC_H264;
			d->param.bs_size = bp_lens[0];
			d->param.in_bs_buffer.size = bp_lens[0];
			d->param.sub_yuv_ratio = 64;
			d->param.frame_id = 510;
			reinit_completion(&done);
			if (kdrv_videodec_h26x_set(h, H26XD_SET_INIT, d) || kdrv_videodec_h26x_trigger(h, d) ||
			    !wait_for_completion_timeout(&done, 3 * HZ) || last.status || last.sub_yuv_ratio)
				fails++;
			kdrv_videodec_h26x_close(h);
		} else {
			fails++;
		}
	}
	pr_info("h26xdec68_selftest: %s (%d/%d reduced copies right, %d failures)\n",
		fails ? "FAIL" : "PASS", ok, 2 * (int)ARRAY_SIZE(t), fails);
out:
	kfree(sub);
	kfree(mb);
	kfree(bs);
	kfree(out);
	kfree(d);
	return 0;
}

static void __exit st_exit(void)
{
}

module_init(st_init);
module_exit(st_exit);
MODULE_LICENSE("GPL");
