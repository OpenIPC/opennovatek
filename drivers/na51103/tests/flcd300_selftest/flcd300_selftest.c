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
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <kflow_common/em.h>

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
	for (y = 0; y < H / 2; y++)
		for (x = 0; x < W; x += 2) {
			va[W * H + y * W + x] = (x * 4 / W) & 1 ? 64 : 192;	/* Cb */
			va[W * H + y * W + x + 1] = (x * 4 / W) & 2 ? 64 : 192;	/* Cr */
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
