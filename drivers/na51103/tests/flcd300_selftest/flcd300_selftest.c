// SPDX-License-Identifier: GPL-2.0
/*
 * flcd300_selftest: video frames through open_em to open_flcd300-pip's
 * display entity "lcd0vg" (TYPE_DISPLAY0). A 4:2:0 frame (a grey ramp
 * with colour bars in the chroma) is shown in a window of the desktop;
 * checks that a frame's job finishes once the next one replaces it on the
 * screen, that frames replaced before a frame end finish too, that a
 * format plane 0 cannot show fails, and that stopping finishes the shown
 * one. Needs LCD310's frame interrupt (qemu-bench models it) and a mode
 * set (suspend_state=0). Prints "=== shot video" while the frame is up
 * (for qemu-smoke screendumps) and "flcd300_selftest: N failures".
 *
 * The frame's pixels on the HD output are read back through LCD310's
 * write-back (flcd300_set_writeback(): the desktop at half size, 4:2:2):
 * the window's samples are the frame's, 2x up then 1/2 down, and the
 * desktop around it is the background. Then plane 0's colour blocks
 * (lcd310_set_iq(): brightness +40, saturation 0 in every sector) and
 * the same samples again: Y + 40, Cb = Cr = 128; back to the vendor's
 * defaults, the samples as before.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <kflow_common/em.h>
#include <videoout/lcd310.h>
#include "../../flcd300-common/lcd310_logic.h"

static int hold_ms = 2000;
module_param(hold_ms, int, 0444);

static int failures;
#define ST_CHECK(c) do { if (!(c)) { failures++; \
	pr_err("flcd300_selftest: %d: %s\n", __LINE__, #c); } } while (0)

#define W 320
#define H 180

struct st_job {
	struct video_entity_job_t job;
	struct video_property_t in[16], out[16], bp[8];
};

static atomic_t done;
static struct platform_device *pdev;

static int src_cb(void *data)
{
	atomic_inc(&done);
	return 0;
}

static struct st_job *new_job(unsigned int fd, int id, dma_addr_t pa)
{
	struct st_job *s = kzalloc(sizeof(*s), GFP_KERNEL);

	if (!s)
		return NULL;
	s->job.fd = fd;
	s->job.ver = 1;
	s->job.id = id;
	s->job.src_callback = src_cb;
	s->job.in_prop.max_p_num = 16;
	s->job.in_prop.p = s->in;
	s->job.out_prop.max_p_num = 16;
	s->job.out_prop.p = s->out;
	s->job.in_buf.count = 1;
	s->job.in_buf.buf[0].addr_pa = pa;
	s->job.out_buf.buf[0].buf_prop.max_p_num = 8;
	s->job.out_buf.buf[0].buf_prop.p = s->bp;
	return s;
}

static int wait_done(int n)
{
	int t;

	for (t = 0; t < 100 && atomic_read(&done) < n; t++)
		msleep(20);
	return atomic_read(&done);
}

/*
 * The HD picture through the write-back: the desktop at half size, so a
 * window pixel (64 + 2x, 48 + 2y) is the buffer's (32 + x, 24 + y)
 */
/* the window's samples in the write-back, with brightness and no chroma when iq */
static void check_samples(const unsigned char *b, unsigned int bw, const unsigned char *frame,
			  int iq)
{
	unsigned int i;

	for (i = 0; i < 8; i++) {
		unsigned int x = (i * W / 8) & ~1u, y = (i * 37) % H;
		const unsigned char *p = b + ((24 + y) * bw + 32 + x) * 2;	/* U Y0 V Y1 */
		const unsigned char *c = frame + W * H + (y / 2) * W + x;
		unsigned int y0 = frame[y * W + x], y1 = frame[y * W + x + 1];
		unsigned int u = c[1], v = c[0];	/* the frame is NV21 */

		if (iq) {
			y0 = min(y0 + 40, 255u);
			y1 = min(y1 + 40, 255u);
			u = v = 128;
		}
		if (p[0] != u || p[1] != y0 || p[2] != v || p[3] != y1) {
			failures++;
			pr_err("flcd300_selftest: write-back%s (%u, %u): %02x %02x %02x %02x, want %02x %02x %02x %02x\n",
			       iq ? " with IQ" : "", x, y, p[0], p[1], p[2], p[3], u, y0, v, y1);
		}
	}
}

static void wait_frames(struct lcd310 *l, unsigned int n)
{
	unsigned int f = lcd310_frame_count(l);
	int t;

	for (t = 0; t < 100 && lcd310_frame_count(l) - f < n; t++)
		msleep(20);
}

static void check_writeback(const unsigned char *frame)
{
	static const int top[LCD300_PLANES] = { 1, 2, 0 }, order[LCD300_PLANES] = { 0, 1, 2 };
	struct lcd300_write_back_xm wb = { 0 };
	struct lcd300_sysinfo info;
	unsigned int bw, bh, i;
	struct lcd310 *l = lcd310_get(0);
	struct l3_iq iq, def;
	unsigned char *b;
	dma_addr_t pa;

	lcd310_get_info(l, &info);
	bw = info.idim_xres / 2;
	bh = info.idim_yres / 2;
	ST_CHECK(l && bw >= 32 + W && bh >= 24 + H);
	if (!l || bw < 32 + W || bh < 24 + H)
		return;
	b = dma_alloc_coherent(&pdev->dev, bw * bh * 2, &pa, GFP_KERNEL);
	if (!b) {
		pr_warn("flcd300_selftest: no %u bytes for the write-back, not checked\n",
			bw * bh * 2);
		return;
	}
	memset(b, 0x55, bw * bh * 2);
	/* the video on top: the GUI plane (bars, when drawn) below it */
	ST_CHECK(lcd310_set_mixer(l, top) == 0);
	wb.enable = 1;
	wb.wb_width = bw;
	wb.wb_height = bh;
	wb.wb_paddr = pa;
	ST_CHECK(flcd300_set_writeback(0, &wb) == 0);
	wait_frames(l, 3);
	check_samples(b, bw, frame, 0);
	/* left of the window: the desktop (background or GUI), written */
	ST_CHECK(b[(24 * bw + 16) * 2 + 1] != 0x55);
	/* plane 0's colour blocks: brightness +40, no saturation */
	ST_CHECK(lcd310_get_iq(l, 0, &def) == 0);
	iq = def;
	ST_CHECK(iq.gamma_enable == 1 && iq.contrast == 128);	/* the vendor's defaults */
	iq.brightness = 40;
	iq.hue_sat_enable = 1;
	for (i = 0; i < 6; i++)
		iq.sat[i] = 0;
	ST_CHECK(lcd310_set_iq(l, 0, &iq) == 0);
	iq.hue[0] = 90;
	ST_CHECK(lcd310_set_iq(l, 0, &iq) == -EINVAL);
	wait_frames(l, 3);
	check_samples(b, bw, frame, 1);
	ST_CHECK(lcd310_set_iq(l, 0, &def) == 0);
	wait_frames(l, 3);
	check_samples(b, bw, frame, 0);
	wb.enable = 0;
	ST_CHECK(flcd300_set_writeback(0, &wb) == 0);
	lcd310_set_mixer(l, order);		/* open_flcd300-pip's layers */
	msleep(50);
	dma_free_coherent(&pdev->dev, bw * bh * 2, b, pa);
}

static int __init st_init(void)
{
	struct video_property_t p[6] = {
		{ .id = ID_SRC_FMT, .value = 0x10 },		/* YUV 4:2:0 */
		{ .id = ID_SRC_BG_DIM, .value = W << 16 | H },
		{ .id = ID_SRC_DIM, .value = W << 16 | H },
		{ .id = 0x600, .value = 64 << 16 | 48 },	/* window on the desktop */
		{ .id = 0x601, .value = 2 * W << 16 | 2 * H },
	};
	struct video_property_t bad[2] = { { .id = ID_SRC_FMT, .value = 0x11 } };
	struct video_properties_t props = { 6, p }, bad_props = { 2, bad };
	struct st_job *s[5] = { NULL };
	unsigned char *va;
	dma_addr_t pa;
	unsigned int fd;
	int i, x, y;

	pdev = platform_device_register_simple("flcd300_selftest", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	va = dma_alloc_coherent(&pdev->dev, W * H * 3 / 2, &pa, GFP_KERNEL);
	if (!va) {
		platform_device_unregister(pdev);
		return -ENOMEM;
	}
	for (y = 0; y < H; y++)
		for (x = 0; x < W; x++)
			va[y * W + x] = 16 + x * 219 / W;
	/*
	 * the chroma pairs Cr first: HDAL's YUV420 is NV21 on NA51103 and
	 * NA51068 (the NT9832x SDK's vendor_common.h), as the LCD reads it
	 */
	for (y = 0; y < H / 2; y++)
		for (x = 0; x < W; x += 2) {
			va[W * H + y * W + x] = (x * 4 / W) & 2 ? 64 : 192;	/* Cr */
			va[W * H + y * W + x + 1] = (x * 4 / W) & 1 ? 64 : 192;	/* Cb */
		}

	fd = em_alloc_fd(TYPE_DISPLAY0, 0, 0, 0);
	ST_CHECK(fd == EM_FD(TYPE_DISPLAY0, 0, 0, 0));
	ST_CHECK(em_set_property(fd, 1, &props) == 0);
	ST_CHECK(em_set_property(fd, 2, &bad_props) == 0);
	for (i = 0; i < 5; i++) {
		s[i] = new_job(fd, i + 1, pa);
		if (!s[i])
			goto out;
	}
	s[4]->job.ver = 2;

	/* one frame: shown, its job held */
	ST_CHECK(em_putjob(&s[0]->job) == 0);
	msleep(100);
	ST_CHECK(atomic_read(&done) == 0);
	pr_notice("=== shot video\n");
	msleep(hold_ms);
	check_writeback(va);
	/* two at once: the first finishes, then one of them is dropped or replaced */
	ST_CHECK(em_putjob(&s[1]->job) == 0);
	ST_CHECK(em_putjob(&s[2]->job) == 0);
	ST_CHECK(wait_done(2) == 2);
	/* a compressed frame: fails, and the shown one stays */
	ST_CHECK(em_putjob(&s[4]->job) == 0);
	ST_CHECK(wait_done(3) == 3);
	ST_CHECK(s[4]->job.status == JOB_STATUS_FAIL);
	/* stop: the shown frame finishes too */
	em_stopjob(fd);
	ST_CHECK(wait_done(4) == 4);
	for (i = 0; i < 3; i++)
		ST_CHECK(s[i]->job.status == JOB_STATUS_FINISH);
	em_free_fd(fd);
out:
	for (i = 0; i < 5; i++)
		kfree(s[i]);
	dma_free_coherent(&pdev->dev, W * H * 3 / 2, va, pa);
	pr_notice("flcd300_selftest: %d failures\n", failures);
	return 0;
}

static void __exit st_exit(void)
{
	platform_device_unregister(pdev);
}

module_init(st_init);
module_exit(st_exit);
MODULE_DESCRIPTION("open_flcd300-pip display entity test (not a vendor module)");
MODULE_LICENSE("GPL");
