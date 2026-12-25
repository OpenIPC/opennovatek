// SPDX-License-Identifier: GPL-2.0
/*
 * wb_selftest: LCD310's write-back and the HD -> CVBS mirror, end to end.
 *
 * LCD310 runs 720p (HDMI) with a 1280x720 desktop showing a 4:2:0 picture
 * of four colour stripes (red, green, blue, white, left to right) on
 * plane 0. Then:
 *
 * 1. one buffer (what LCD300_IOC_SET_FHD_WB / SET_WRITEBACK set):
 *    720x480 4:2:2 with an 8 / 4 pixel margin; the picture's samples are
 *    the stripes' Y, Cb, Cr exactly, the margin is left alone;
 *    NA51103: the same as 4:2:0 (NA51068 refuses that format);
 * 2. XM's write-back jobs (LCD300_IOC_WB_52 / 53 / 56): two queued, each
 *    written in a frame and taken back in order with its picture; with
 *    none finished WB_53 gives up after a second (-ENOENT); WB_56's
 *    constant; the write-back off again afterwards;
 * 3. the ring (SET_WBADDR_EX on both sides): three 720x480 4:2:2 buffers
 *    and their shared memory, LCD310 writing, LCD210 (CVBS, set to NTSC
 *    by "flcd200 init 0") showing them on plane 0: LCD310 moves its
 *    write index, LCD210 reads, every buffer holds the picture, LCD210's
 *    plane 0 is one of them. "=== shot cvbswb" while it runs, for a
 *    screendump of the CVBS output (tests/qemu-shots.py: the stripes, below
 *    the GUI bars "flcd200 bars" may have drawn over the top lines).
 *
 * Then everything off and LCD310 stopped. Needs open_flcd300-* and
 * open_flcd200-* loaded, qemu-bench's nvt-lcd300 write-back. Prints
 * "wb_selftest: N failures"; insmod fails with -EINVAL when N > 0.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <videoout/lcd310.h>
#include <videoout/lcd200.h>
#include <videoout/lcd200_hw.h>
#include "lcd310_logic.h"

static int hold_ms = 1500;
module_param(hold_ms, int, 0444);

static int failures;
#define ST_CHECK(c) do { if (!(c)) { failures++; \
	pr_err("wb_selftest: %d: %s\n", __LINE__, #c); } } while (0)

#define PW 320			/* plane 0's picture, scaled 4x to the desktop */
#define PH 180
#define WW 720			/* the write-back (NTSC) */
#define WH 480
#define WSZ (WW * WH * 2)
#define NPIECE 3

/* the stripes, BT.601: red, green, blue, white (Y, Cb, Cr) */
static const u8 quad[4][3] = {
	{ 81, 90, 240 }, { 145, 54, 34 }, { 41, 240, 110 }, { 235, 128, 128 },
};

static struct platform_device *pdev;

struct buf {
	void *va;
	dma_addr_t pa;
	size_t len;
};

static int buf_get(struct buf *b, size_t len)
{
	b->len = len;
	b->va = dma_alloc_coherent(&pdev->dev, len, &b->pa, GFP_KERNEL);
	return b->va ? 0 : -ENOMEM;
}

static void buf_put(struct buf *b)
{
	if (b->va)
		dma_free_coherent(&pdev->dev, b->len, b->va, b->pa);
	b->va = NULL;
}

/* the stripe of column x in a w-wide picture */
static int stripe(unsigned int x, unsigned int w)
{
	return x * 4 / w;
}

/* the 4:2:2 picture at (lx, ty) of a bw-wide buffer: the stripes' samples at four points */
static int check_422(const u8 *b, unsigned int bw, unsigned int lx, unsigned int ty,
		     unsigned int w, unsigned int h)
{
	static const unsigned int pt[4][2] = { { 1, 1 }, { 3, 3 }, { 5, 1 }, { 7, 3 } };
	int bad = 0, i;

	for (i = 0; i < 4; i++) {
		unsigned int x = (lx + pt[i][0] * w / 8) & ~1u, y = ty + pt[i][1] * h / 4;
		const u8 *p = b + (y * bw + x) * 2;	/* U Y0 V Y1 */
		const u8 *q = quad[stripe(x - lx, w)];

		if (p[0] != q[1] || p[1] != q[0] || p[2] != q[2] || p[3] != q[0]) {
			pr_err("wb_selftest: 4:2:2 (%u, %u): %02x %02x %02x %02x, want %02x %02x %02x %02x\n",
			       x, y, p[0], p[1], p[2], p[3], q[1], q[0], q[2], q[0]);
			bad++;
		}
	}
	return bad;
}

static void wait_frames(struct lcd310 *l, unsigned int n)
{
	unsigned int f = lcd310_frame_count(l);
	int t;

	for (t = 0; t < 100 && lcd310_frame_count(l) - f < n; t++)
		msleep(20);
}

static int __init st_init(void)
{
	struct lcd310 *l = lcd310_get(0);
	const struct l3_timing *t = l3_otype_timing(LCD300_OTYPE_HDMI_1280x720x60, NULL);
	struct lcd300_write_back_xm x = { 0 };
	struct lcd300_wbaddr_ex rx = { 0 };
	struct lcd200_wbaddr_ex dx = { 0 };
	struct l3_plane pl = { 0 };
	struct buf pic = { 0 }, one = { 0 }, ring[NPIECE] = { { 0 } }, shm = { 0 };
	unsigned int x0, y0, i;
	u32 *s, addr;
	u8 *y;

	if (!l || !t) {
		pr_err("wb_selftest: no LCD310 #0\n");
		return -ENODEV;
	}
	pdev = platform_device_register_simple("wb_selftest", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (buf_get(&pic, PW * PH * 3 / 2) || buf_get(&one, WSZ) || buf_get(&shm, PAGE_SIZE)) {
		failures++;
		goto out;
	}
	for (i = 0; i < NPIECE; i++)
		if (buf_get(&ring[i], WSZ)) {
			failures++;
			goto out;
		}

	/*
	 * plane 0: the stripes, 4:2:0, on the whole 1280x720 desktop; the
	 * chroma pairs Cr first, HDAL's YUV420 on NA51103 / NA51068 being NV21
	 * (the NT9832x SDK's vendor_common.h)
	 */
	y = pic.va;
	for (y0 = 0; y0 < PH; y0++)
		for (x0 = 0; x0 < PW; x0++)
			y[y0 * PW + x0] = quad[stripe(x0, PW)][0];
	for (y0 = 0; y0 < PH / 2; y0++)
		for (x0 = 0; x0 < PW; x0++)
			y[PW * PH + y0 * PW + x0] = quad[stripe(x0, PW)][2 - (x0 & 1)];
	ST_CHECK(lcd310_set_mode(l, t, 1280, 720) == 0);
	pl.enable = 1;
	pl.fmt = L3_FMT_YUV420;
	pl.bpp = 12;
	pl.pa = pic.pa;
	pl.bg_w = pl.w = PW;
	pl.bg_h = pl.h = PH;
	pl.dst_w = 1280;
	pl.dst_h = 720;
	pl.alpha1 = 255;
	pl.global_alpha = 255;
	ST_CHECK(lcd310_set_plane(l, 0, &pl) == 0);
	for (i = 1; i < LCD300_PLANES; i++) {
		struct l3_plane off = { 0 };

		lcd310_set_plane(l, i, &off);
	}

	/* 1. one 4:2:2 buffer, the picture inside an 8 / 4 pixel margin */
	memset(one.va, 0x55, WSZ);
	x.enable = 1;
	x.wb_lx = 8;
	x.wb_ty = 4;
	x.wb_rx = 8;
	x.wb_by = 4;
	x.wb_width = WW;
	x.wb_height = WH;
	x.wb_paddr = one.pa;
	ST_CHECK(flcd300_set_writeback(0, &x) == 0);
	wait_frames(l, 3);
	ST_CHECK(check_422(one.va, WW, 8, 4, WW - 16, WH - 8) == 0);
	ST_CHECK(((u8 *)one.va)[0] == 0x55 && ((u8 *)one.va)[(3 * WW + 100) * 2] == 0x55);
	ST_CHECK(((u8 *)one.va)[((WH - 1) * WW + WW - 1) * 2] == 0x55);
	/* refused: no memory, past 1920x1080, the compressed format */
	x.wb_paddr = 0;
	ST_CHECK(flcd300_set_writeback(0, &x) == -EINVAL);
	x.wb_paddr = one.pa;
	x.wb_width = 2048;
	ST_CHECK(flcd300_set_writeback(0, &x) == -EINVAL);
	x.wb_width = WW;
	x.fmt = 2;
	ST_CHECK(flcd300_set_writeback(0, &x) == -EINVAL);
	/* 4:2:0: Y, then the pairs (Cr first, as the LCD reads them) at w * h */
	x.fmt = 1;
	x.wb_lx = x.wb_ty = x.wb_rx = x.wb_by = 0;
	memset(one.va, 0x55, WSZ);
#ifdef CHIP_NA51068
	ST_CHECK(flcd300_set_writeback(0, &x) == -EINVAL);	/* 4:2:2 only */
#else
	ST_CHECK(flcd300_set_writeback(0, &x) == 0);
	wait_frames(l, 3);
	y = one.va;
	ST_CHECK(y[120 * WW + 90] == quad[0][0] && y[360 * WW + 630] == quad[3][0]);
	ST_CHECK(y[WW * WH + 60 * WW + 90] == quad[0][2] &&
		 y[WW * WH + 60 * WW + 91] == quad[0][1]);
	ST_CHECK(y[WW * WH + 180 * WW + 630] == quad[3][2] &&
		 y[WW * WH + 180 * WW + 631] == quad[3][1]);
	ST_CHECK(y[WW * WH * 3 / 2] == 0x55);			/* nothing past it */
#endif
	x.enable = 0;
	ST_CHECK(flcd300_set_writeback(0, &x) == 0);

	/* 2. XM's write-back jobs, into the ring's buffers (not used yet) */
	{
		struct lcd300_wb_job j = { 0 }, got;
		int v[4] = { 0 };

		ST_CHECK(flcd300_wb_ioctl(0, LCD300_IOC_WB_56, v) == 0);
		ST_CHECK(v[0] == 80 && v[1] == 80 && v[2] == 80 && v[3] == 0);
		ST_CHECK(flcd300_wb_ioctl(0, LCD300_IOC_WB_53, &got) == -ENOENT);
		j.width = WW;
		j.height = WH;
		ST_CHECK(flcd300_wb_ioctl(0, LCD300_IOC_WB_52, &j) == 0);	/* not valid */
		j.valid = 1;
		ST_CHECK(flcd300_wb_ioctl(0, LCD300_IOC_WB_52, &j) == -EINVAL);	/* no memory */
		for (i = 0; i < 2; i++) {
			memset(ring[i].va, 0x55, WSZ);
			j.paddr = ring[i].pa;
			ST_CHECK(flcd300_wb_ioctl(0, LCD300_IOC_WB_52, &j) == 0);
		}
		for (i = 0; i < 2; i++) {
			memset(&got, 0xEE, sizeof(got));
			ST_CHECK(flcd300_wb_ioctl(0, LCD300_IOC_WB_53, &got) == 0);
			ST_CHECK(got.paddr == ring[i].pa && got.width == WW && got.height == WH &&
				 got.valid == 0 && got.wb_lx == 0);
			ST_CHECK(check_422(ring[i].va, WW, 0, 0, WW, WH) == 0);
		}
		/* after the jobs the write-back is off again: nothing more written */
		wait_frames(l, 2);
		memset(ring[1].va, 0x55, 64);
		wait_frames(l, 3);
		ST_CHECK(((u8 *)ring[1].va)[0] == 0x55 && ((u8 *)ring[1].va)[1] == 0x55);
	}

	/* 3. the ring, mirrored on LCD210 */
	for (i = 0; i < NPIECE; i++) {
		memset(ring[i].va, 0x10, WSZ);
		rx.wb_ba[i] = dx.wb_ba[i] = ring[i].pa;
	}
	memset(shm.va, 0, PAGE_SIZE);
	rx.enable = dx.enable = 1;
	rx.wb_width = dx.wb_width = WW;
	rx.wb_height = dx.wb_height = WH;
	rx.piece_buffer_sz = dx.piece_buffer_sz = WSZ;
	rx.num_of_piece = dx.num_of_piece = NPIECE;
	rx.share_mem_ba = dx.share_mem_ba = shm.pa;
	rx.share_mem_sz = dx.share_mem_sz = 128;
	rx.num_of_piece = 2;
	ST_CHECK(flcd300_set_wbaddr_ex(0, &rx) == -EINVAL);	/* the vendor's 3..5 */
	rx.num_of_piece = NPIECE;
	rx.share_mem_sz = 96;
	ST_CHECK(flcd300_set_wbaddr_ex(0, &rx) == -EINVAL);	/* 128-byte multiples */
	rx.share_mem_sz = 128;
	ST_CHECK(flcd300_set_wbaddr_ex(0, &rx) == 0);
	s = shm.va;
	ST_CHECK(s[0] == L3_WB_MAGIC && s[1] == 0);
	/* the writer waits for the reader's magic */
	wait_frames(l, 3);
	ST_CHECK(flcd300_wb_frames(0) == 0 && s[1] == 0);
	ST_CHECK(flcd200_set_wbaddr_ex(&dx) == 0);
	ST_CHECK(s[16] == L3_WB_MAGIC);	/* the reader's half, at 64 bytes */
	wait_frames(l, 2 * NPIECE + 4);
	msleep(200);			/* LCD210 frames (NTSC: 30 a second) */
	ST_CHECK(flcd300_wb_frames(0) >= NPIECE && s[1] >= NPIECE);
	ST_CHECK(s[17] != 0xFFFFFFFFu);			/* LCD210 has read */
	for (i = 0; i < NPIECE; i++)
		ST_CHECK(check_422(ring[i].va, WW, 0, 0, WW, WH) == 0);
	addr = lcd200_hw_get_plane_addr(0);
	ST_CHECK(addr == ring[0].pa || addr == ring[1].pa || addr == ring[2].pa);
	pr_notice("wb_selftest: ring: LCD310 at %u, LCD210 at %u, plane 0 0x%08x\n",
		  s[1], s[17], addr);
	pr_notice("=== shot cvbswb\n");
	msleep(hold_ms);

	dx.enable = rx.enable = 0;
	ST_CHECK(flcd200_set_wbaddr_ex(&dx) == 0);
	ST_CHECK(flcd300_set_wbaddr_ex(0, &rx) == 0);
	addr = s[1];
	i = s[17];
	wait_frames(l, 3);
	msleep(100);
	ST_CHECK(s[1] == addr && s[17] == i);		/* off: neither side moves */
out:
	{
		struct lcd300_write_back_xm xoff = { 0 };
		struct lcd300_wbaddr_ex roff = { 0 };
		struct lcd200_wbaddr_ex doff = { 0 };
		struct l3_plane off = { 0 };

		flcd200_set_wbaddr_ex(&doff);
		flcd300_set_wbaddr_ex(0, &roff);
		flcd300_set_writeback(0, &xoff);
		lcd310_set_plane(l, 0, &off);
		lcd310_stop(l);
	}
	for (i = 0; i < NPIECE; i++)
		buf_put(&ring[i]);
	buf_put(&shm);
	buf_put(&one);
	buf_put(&pic);
	pr_notice("wb_selftest: %d failures\n", failures);
	if (failures) {
		platform_device_unregister(pdev);
		return -EINVAL;
	}
	return 0;
}

static void __exit st_exit(void)
{
	platform_device_unregister(pdev);
}

module_init(st_init);
module_exit(st_exit);
MODULE_DESCRIPTION("LCD310 write-back / HD to CVBS mirror test (not a vendor module)");
MODULE_LICENSE("GPL");
