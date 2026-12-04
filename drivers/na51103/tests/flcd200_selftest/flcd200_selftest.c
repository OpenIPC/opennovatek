// SPDX-License-Identifier: GPL-2.0
/*
 * flcd200_selftest: puts video frames through open_em to open_flcd200-pip's
 * "lcd200vg" entity (TYPE_DISPLAY2) and checks the display semantics: a
 * frame's job finishes when the next frame replaces it, frames replaced
 * before a vsync finish too, the shown one finishes when the fd stops.
 * Works without an LCD210 interrupt (open_flcd200-drv's timer stands in).
 * The frames are 720x480 YUV422 (UYVY) colour bars, black to white (the
 * reverse of the usual order); while the first is up it prints
 * "=== shot cvbs" and waits hold_ms, for a screendump of the CVBS output
 * (qemu-bench's lcd210 console, tests/qemu-shots.py checks it).
 * Then the IQ calls (lcd200_drv_set_iq / get_iq): values kept, out of
 * range refused, the vendor's defaults back.
 * Prints "flcd200_selftest: N failures"; load after the LCD210 modules,
 * with the display set up as NTSC (flcd200 init 0).
 */
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <kflow_common/em.h>
#include <videoout/lcd200.h>

static int hold_ms = 2000;
module_param(hold_ms, int, 0444);

#define W 720
#define H 480

static int failures;
#define ST_CHECK(c) do { if (!(c)) { failures++; \
	pr_err("flcd200_selftest: %d: %s\n", __LINE__, #c); } } while (0)

struct st_job {
	struct video_entity_job_t job;
	struct video_property_t in[8], out[8], bp[8];
};

static atomic_t done;
static int order[8], n_order;
static DEFINE_SPINLOCK(order_lock);

static int src_cb(void *data)
{
	struct video_entity_job_t *j = data;
	unsigned long f;

	spin_lock_irqsave(&order_lock, f);
	if (n_order < 8)
		order[n_order++] = j->id;
	spin_unlock_irqrestore(&order_lock, f);
	atomic_inc(&done);
	return 0;
}

static struct platform_device *pdev;

/* the BT.601 bars, black .. white: Y, Cb, Cr */
static const unsigned char bars[8][3] = {
	{ 16, 128, 128 }, { 41, 240, 110 }, { 81, 90, 240 }, { 106, 202, 222 },
	{ 145, 54, 34 }, { 170, 166, 16 }, { 210, 16, 146 }, { 235, 128, 128 },
};

static void fill_bars(unsigned char *va)
{
	int x, y;

	for (y = 0; y < H; y++)
		for (x = 0; x < W; x += 2) {
			const unsigned char *b = bars[x * 8 / W];
			unsigned char *p = va + (y * W + x) * 2;

			p[0] = b[1];
			p[1] = b[0];
			p[2] = b[2];
			p[3] = b[0];
		}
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
	s->job.in_prop.max_p_num = 8;
	s->job.in_prop.p = s->in;
	s->job.out_prop.max_p_num = 8;
	s->job.out_prop.p = s->out;
	s->job.in_buf.count = 1;
	s->job.in_buf.buf[0].addr_pa = pa;
	s->job.out_buf.buf[0].buf_prop.max_p_num = 8;
	s->job.out_buf.buf[0].buf_prop.p = s->bp;
	return s;
}

static int __init st_init(void)
{
	struct video_property_t p[3] = {
		{ .id = ID_SRC_FMT, .value = 0x20 },
		{ .id = ID_SRC_DIM, .value = W << 16 | H },
	};
	struct video_properties_t props = { 3, p };
	struct st_job *s[4] = { NULL };
	unsigned char *va;
	dma_addr_t pa;
	unsigned int fd;
	int i, t;

	pdev = platform_device_register_simple("flcd200_selftest", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	va = dma_alloc_coherent(&pdev->dev, W * H * 2, &pa, GFP_KERNEL);
	if (!va) {
		platform_device_unregister(pdev);
		return -ENOMEM;
	}
	fill_bars(va);

	fd = em_alloc_fd(TYPE_DISPLAY2, 0, 0, 0);
	ST_CHECK(fd == EM_FD(TYPE_DISPLAY2, 0, 0, 0));
	ST_CHECK(em_set_property(fd, 1, &props) == 0);
	for (i = 0; i < 4; i++)
		s[i] = new_job(fd, i + 1, pa);
	for (i = 0; i < 4; i++)
		if (!s[i])
			goto out;

	/* one frame: shown, not finished */
	ST_CHECK(em_putjob(&s[0]->job) == 0);
	msleep(200);
	ST_CHECK(atomic_read(&done) == 0);
	pr_notice("=== shot cvbs\n");
	msleep(hold_ms);
	/* two at once: by the next vsyncs 1 and 2 are finished (2 maybe unshown), 3 shown */
	ST_CHECK(em_putjob(&s[1]->job) == 0);
	ST_CHECK(em_putjob(&s[2]->job) == 0);
	for (t = 0; t < 50 && atomic_read(&done) < 2; t++)
		msleep(20);
	ST_CHECK(atomic_read(&done) == 2);
	/* stop: the shown frame finishes */
	em_stopjob(fd);
	for (t = 0; t < 50 && atomic_read(&done) < 3; t++)
		msleep(20);
	ST_CHECK(atomic_read(&done) == 3);
	ST_CHECK(n_order == 3 && order[2] == 3);	/* 1 and 2 in either order */
	for (i = 0; i < 3; i++)
		ST_CHECK(s[i]->job.status == JOB_STATUS_FINISH);
	em_free_fd(fd);
	{
		lcd200_drv_iq_t def, iq, back;

		ST_CHECK(lcd200_drv_get_iq(0, &def) == 0);
		ST_CHECK(def.contrast.contrast == 4 && def.hue.cos_val == 32);
		iq = def;
		iq.brightness = -50;
		iq.contrast.contrast = 8;
		iq.hue.cos_val = -16;
		iq.hue.sin_val = 20;
		iq.sharpness.k1 = 7;
		ST_CHECK(lcd200_drv_set_iq(0, &iq) == 0);
		ST_CHECK(lcd200_drv_get_iq(0, &back) == 0 && !memcmp(&iq, &back, sizeof(iq)));
		iq.contrast.contrast = 0;		/* 1..31 */
		ST_CHECK(lcd200_drv_set_iq(0, &iq) != 0);
		iq.contrast.contrast = 4;
		iq.hue.sin_val = 33;			/* -32..32 */
		ST_CHECK(lcd200_drv_set_iq(0, &iq) != 0);
		ST_CHECK(lcd200_drv_set_iq(0, &def) == 0);
	}
out:
	for (i = 0; i < 4; i++)
		kfree(s[i]);
	dma_free_coherent(&pdev->dev, W * H * 2, va, pa);
	pr_info("flcd200_selftest: %d failures\n", failures);
	return 0;
}

static void __exit st_exit(void)
{
	platform_device_unregister(pdev);
}

module_init(st_init);
module_exit(st_exit);
MODULE_LICENSE("GPL");
