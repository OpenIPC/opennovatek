// SPDX-License-Identifier: GPL-2.0
/*
 * jpgview_selftest: a decoded JPEG on the HD screen, the way the vendor's
 * user playback shows one (the SDK's samples/media_trigger/user_playback.c).
 *
 * usr_proc's decode trigger (em, open_kflow_videodec, open_kdrv_jpg)
 * decodes a 128x64 baseline JPEG of four stripes, red, green, blue and
 * white (jpgview_data.h, gen_jpgview_data.py); usr_proc's VPE trigger
 * (em, open_kflow_vpe, the VPE) copies the picture into a display frame,
 * asking for the UV swap where the decoder's picture is CbCr -- the
 * vendor's VENDOR_VIDEOPROC_FLAG_UV_SWAP, "uv swap when vproc getting yuv
 * from decoder", which user_playback.c sets: usr_proc turns it into the
 * job's src_type 0 and kflow_vpe into the engine's source swap bit.
 *
 *  - NA51068: the decoder's picture is NV12 (the vendor reports yuv_fmt 8
 *    for the engine's pictures as for its software decoder's, which
 *    writes CbCr): swapped.
 *  - NA51103: the engine writes CrCb (kdrv_jpg's jpeg_dec_uv_swap, 1 as
 *    the vendor's): not swapped.
 *
 * The frame is HDAL's YUV420, NV21 on both chips (the NT9832x SDK's
 * vendor_common.h): its stripes' chroma pairs are checked Cr first, then
 * LCD310's plane 0 shows it 4x, 512x256 in the middle of the 1280x720
 * desktop (HDMI 720p), while "=== shot jpegview" is printed; tests/qemu-shots.py checks the
 * screendump's stripes. Then plane 0 off and LCD310 stopped.
 *
 * Needs open_usr_proc, open_kflow_videodec with a kdrv_jpg, open_kflow_vpe,
 * open_flcd300-* loaded. Prints "jpgview_selftest: N failures"; insmod
 * fails with -EINVAL when N > 0. Test only.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <kwrap/cpu.h>
#include <kflow_common/usr.h>
#include <videoout/lcd310.h>
#include "lcd310_logic.h"
#include "../jpgview_data.h"

#ifdef CHIP_NA51068
#define UV_FROM_DECODER	1	/* the decoder's picture is CbCr */
#else
#define UV_FROM_DECODER	0	/* the engine wrote CrCb (jpeg_dec_uv_swap) */
#endif

#define OUT_SZ	(JV_W * JV_H * 3 / 2 + 4096)

static int hold_ms = 1500;
module_param(hold_ms, int, 0444);

static int failures;
#define ST_CHECK(c) do { if (!(c)) { failures++; \
	pr_err("jpgview_selftest: %d: %s\n", __LINE__, #c); } } while (0)

static void buf(usr_buffer_info_t *b, void *va, int size)
{
	memset(b, 0, sizeof(*b));
	b->addr_va = (unsigned int)(uintptr_t)va;
	b->addr_pa = va ? (unsigned int)virt_to_phys(va) : 0;
	b->size = size;
}

static bool near(int a, int b, int tol)
{
	return a - b <= tol && b - a <= tol;
}

/* the frame's stripes: Y, and the chroma pair Cr first (NV21) */
static int check_frame(const u8 *f)
{
	int bad = 0, i;

	for (i = 0; i < 4; i++) {
		unsigned int x = (i * JV_W / 4 + JV_W / 8) & ~1u, y = JV_H / 2;
		const u8 *c = f + JV_W * JV_H + (y / 2) * JV_W + x;

		if (!near(f[y * JV_W + x], jv_ycc[i][0], 8) || !near(c[0], jv_ycc[i][2], 8) ||
		    !near(c[1], jv_ycc[i][1], 8)) {
			pr_err("jpgview_selftest: stripe %d: Y %u Cr %u Cb %u, want %u %u %u\n", i,
			       f[y * JV_W + x], c[0], c[1], jv_ycc[i][0], jv_ycc[i][2],
			       jv_ycc[i][1]);
			bad++;
		}
	}
	return bad;
}

/* 0 once LCD310 has shown n more frames, -ETIMEDOUT after 2 s without */
static int wait_frames(struct lcd310 *l, unsigned int n)
{
	unsigned int f = lcd310_frame_count(l);
	int t;

	for (t = 0; t < 100 && lcd310_frame_count(l) - f < n; t++)
		msleep(20);
	return lcd310_frame_count(l) - f < n ? -ETIMEDOUT : 0;
}

static void show(const u8 *frame)
{
	struct lcd310 *l = lcd310_get(0);
	const struct l3_timing *t = l3_otype_timing(LCD300_OTYPE_HDMI_1280x720x60, NULL);
	struct l3_plane pl = { 0 }, off = { 0 };
	int i;

	ST_CHECK(l && t);
	if (!l || !t)
		return;
	ST_CHECK(lcd310_set_mode(l, t, 1280, 720) == 0);
	pl.enable = 1;
	pl.fmt = L3_FMT_YUV420;
	pl.bpp = 12;
	pl.pa = virt_to_phys(frame);
	pl.bg_w = pl.w = JV_W;
	pl.bg_h = pl.h = JV_H;
	pl.dst_w = 4 * JV_W;			/* LCD310 scales up to 4x */
	pl.dst_h = 4 * JV_H;
	pl.dst_x = (1280 - pl.dst_w) / 2;
	pl.dst_y = (720 - pl.dst_h) / 2;
	pl.alpha1 = 255;
	pl.global_alpha = 255;
	ST_CHECK(lcd310_set_plane(l, 0, &pl) == 0);
	for (i = 1; i < LCD300_PLANES; i++)
		lcd310_set_plane(l, i, &off);
	if (wait_frames(l, 3)) {
		pr_err("jpgview_selftest: LCD310 shows no frames\n");
		failures++;
	} else {
		pr_notice("=== shot jpegview\n");
		msleep(hold_ms);
	}
	lcd310_set_plane(l, 0, &off);
	lcd310_stop(l);
}

static int __init st_init(void)
{
	u8 *bs = kmalloc(sizeof(jv_jpeg), GFP_KERNEL), *dec = kzalloc(OUT_SZ, GFP_KERNEL);
	u8 *frame = kzalloc(OUT_SZ, GFP_KERNEL);
	usr_buffer_info_t in, o, none, ib, ob;
	bool in_flight = false;
	usr_video_frame_info_t info, ii, oi;
	usr_param_vpe_t p;
	unsigned int fd;
	int r;

	if (!bs || !dec || !frame) {
		failures++;
		goto out;
	}
	/* decode: usr_proc -> em -> kflow_videodec -> kdrv_jpg */
	fd = usr_alloc_fd(USR_ENTITY_TYPE_DECODER, 0, 0, 5);
	ST_CHECK(fd);
	if (!fd)
		goto out;
	memcpy(bs, jv_jpeg, sizeof(jv_jpeg));
	vos_cpu_dcache_sync((VOS_ADDR)bs, ALIGN(sizeof(jv_jpeg), 64), VOS_DMA_TO_DEVICE);
	vos_cpu_dcache_sync((VOS_ADDR)dec, OUT_SZ, VOS_DMA_BIDIRECTIONAL);
	buf(&none, NULL, 0);
	buf(&in, bs, sizeof(jv_jpeg));
	buf(&o, dec, OUT_SZ);
	memset(&info, 0, sizeof(info));
	info.dim.w = JV_W;
	info.dim.h = JV_H;
	info.src_fmt = 0x91;			/* JPEG */
	r = usr_trigger_video_decode(fd, &in, &o, &none, &none, &none, &none, &info, NULL, NULL);
	pr_info("jpgview_selftest: decode %d: %ux%u type %#x\n", r, info.dim.w, info.dim.h,
		info.type);
	ST_CHECK(r == 0 && info.dim.w == JV_W && info.dim.h == JV_H);
	usr_stop_fd(fd);
	usr_free_fd(fd);
	if (r) {
		in_flight = true;
		goto out;
	}
	vos_cpu_dcache_sync((VOS_ADDR)dec, OUT_SZ, VOS_DMA_FROM_DEVICE);

	/* into the display frame: usr_proc -> em -> kflow_vpe -> the VPE */
	fd = usr_alloc_fd(USR_ENTITY_TYPE_VPE, 0, 0, 5);
	ST_CHECK(fd);
	if (!fd)
		goto out;
	vos_cpu_dcache_sync((VOS_ADDR)frame, OUT_SZ, VOS_DMA_BIDIRECTIONAL);
	buf(&ib, dec, JV_W * JV_H * 3 / 2);
	buf(&ob, frame, JV_W * JV_H * 3 / 2);
	memset(&ii, 0, sizeof(ii));
	memset(&oi, 0, sizeof(oi));
	ii.type = VPD_BUFTYPE_YUV420_SP;
	ii.dim.w = JV_W;
	ii.dim.h = JV_H;
	oi.type = VPD_BUFTYPE_YUV420_SP;
	oi.dim.w = JV_W;
	oi.dim.h = JV_H;
	memset(&p, 0, sizeof(p));
	p.src_rect.w = p.dst_rect.w = JV_W;
	p.src_rect.h = p.dst_rect.h = JV_H;
	p.p_in_frame_buffer = &ib;
	p.p_out_frame_buffer = &ob;
	p.p_in_frame_info = &ii;
	p.p_out_frame_info = &oi;
	p.uv_swap = UV_FROM_DECODER;
	r = usr_trigger_vpe(fd, &p);
	ST_CHECK(r == 0);
	usr_stop_fd(fd);
	usr_free_fd(fd);
	if (r) {
		in_flight = true;
		goto out;
	}
	vos_cpu_dcache_sync((VOS_ADDR)frame, OUT_SZ, VOS_DMA_FROM_DEVICE);
	ST_CHECK(check_frame(frame) == 0);
	show(frame);
out:
	/*
	 * A failed trigger may be a job em gave up waiting for (timeout) and
	 * stop does not take back: the engine may still read or write these
	 * buffers, so they are left allocated (test only).
	 */
	if (in_flight) {
		pr_err("jpgview_selftest: a job failed: its buffers are kept\n");
	} else {
		kfree(frame);
		kfree(dec);
		kfree(bs);
	}
	pr_notice("jpgview_selftest: %d failures\n", failures);
	return failures ? -EINVAL : 0;
}

static void __exit st_exit(void)
{
}

module_init(st_init);
module_exit(st_exit);
MODULE_DESCRIPTION("a decoded JPEG on the HD screen (test only)");
MODULE_LICENSE("GPL");
