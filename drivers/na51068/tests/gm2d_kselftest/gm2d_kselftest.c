// SPDX-License-Identifier: GPL-2.0
/*
 * gm2d_submit (open_gm2d's lists from the kernel), as open_gs's keep-frame
 * copy builds them (gm2d68_copy_list): the windows of a 1920x1080 NV12
 * frame and a frame copied whole land byte for byte, and nothing else is
 * written; bad lists are refused; a list can follow a list at once.
 *
 *   insmod gm2d_kselftest.ko pa=<12 MiB of HDAL memory, not kernel RAM>
 *
 * Prints "gm2d_kselftest: N checks, F failed"; loads (to be unloaded) only
 * when none failed, so insmod itself says whether it passed.
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <kdrv_gfx2d/gm2d68.h>

static unsigned long pa;
module_param(pa, ulong, 0444);
MODULE_PARM_DESC(pa, "physical base of 12 MiB of test memory (HDAL, not kernel RAM)");

#define FW	1920
#define FH	1080
#define FSZ	(FW * FH * 3 / 2)
#define SRC_OFF	0
#define DST_OFF	(4u << 20)
#define AREA	(12u << 20)

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; pr_err("gm2d_kselftest: %s:%d: %s\n", \
	__func__, __LINE__, #c); } } while (0)

static void __iomem *m;
static u8 *ref;
static unsigned int list[GM2D_CWORDS];
static struct completion done;
static int done_ok, done_calls;

static void on_done(void *ctx, int ok)
{
	done_ok = ok;
	done_calls++;
	complete(&done);
}

static void fill(void)
{
	unsigned int i, x = 0x1234567;

	for (i = 0; i < AREA; i += 4) {
		x = x * 1103515245u + 12345u;
		writel(x, m + i);
	}
	memcpy_fromio(ref, m, AREA);
}

static void ref_copy(const struct gm2d68_block *b, int n)
{
	unsigned int y;
	int i;

	for (i = 0; i < n; i++) {
		unsigned int d = b[i].dst - pa, s = b[i].src - pa;

		if (!b[i].height) {
			memmove(ref + d, ref + s, b[i].width);
			continue;
		}
		for (y = 0; y < b[i].height; y++)
			memmove(ref + d + y * b[i].lineoffset, ref + s + y * b[i].lineoffset,
				b[i].width);
	}
}

/* the copy runs and leaves memory as ref says */
static void run_copy(const struct gm2d68_block *b, int n)
{
	int words = gm2d68_copy_list(b, n, list, GM2D_CWORDS);
	unsigned int i, bad = 0, first = 0;

	CHECK(words > 0);
	if (words <= 0)
		return;
	reinit_completion(&done);
	done_ok = -1;
	CHECK(gm2d_submit(list, words, on_done, NULL) == 0);
	CHECK(wait_for_completion_timeout(&done, msecs_to_jiffies(2000)) > 0);
	CHECK(done_ok == 1);
	ref_copy(b, n);
	for (i = 0; i < AREA; i += 4)
		if (readl(m + i) != *(u32 *)(ref + i)) {
			if (!bad++)
				first = i;
		}
	if (bad)
		pr_err("gm2d_kselftest: %u words differ, first at 0x%x\n", bad, first);
	CHECK(bad == 0);
}

static void test_rects(void)
{
	static const unsigned int box[][4] = {	/* x, y, w, h: 8-byte places, as gs makes them */
		{ 0, 0, 480, 270 }, { 960, 270, 480, 270 }, { 1440, 810, 480, 270 }, { 8, 2, 64, 2 },
	};
	struct gm2d68_block b[8];
	u32 s = pa + SRC_OFF, d = pa + DST_OFF;
	int i, n = 0;

	fill();
	for (i = 0; i < 4; i++) {
		unsigned int x = box[i][0], y = box[i][1], w = box[i][2], h = box[i][3];

		b[n++] = (struct gm2d68_block){ d + y * FW + x, s + y * FW + x, w, h, FW };
		b[n++] = (struct gm2d68_block){ d + FW * FH + y / 2 * FW + x,
						s + FW * FH + y / 2 * FW + x, w, h / 2, FW };
	}
	run_copy(b, n);
}

static void test_whole(void)
{
	struct gm2d68_block b[2];

	fill();
	b[0] = (struct gm2d68_block){ pa + DST_OFF, pa + SRC_OFF, FSZ, 0, 0 };
	run_copy(b, 1);
	fill();		/* rows, an ARGB8888 remainder, an RGB565 one */
	b[0] = (struct gm2d68_block){ pa + DST_OFF, pa + SRC_OFF, 4096 * 5 + 56, 0, 0 };
	b[1] = (struct gm2d68_block){ pa + DST_OFF + 0x100000, pa + SRC_OFF + 0x100000, 4096 + 12,
				      0, 0 };
	run_copy(b, 2);
}

/* lists back to back: each one is taken as soon as the last one ended */
static void test_back_to_back(void)
{
	struct gm2d68_block b = { pa + DST_OFF, pa + SRC_OFF, 4096 * 16, 0, 0 };
	int i, words, started = 0;

	fill();
	words = gm2d68_copy_list(&b, 1, list, GM2D_CWORDS);
	CHECK(words > 0);
	done_calls = 0;
	for (i = 0; i < 50; i++) {
		reinit_completion(&done);
		if (gm2d_submit(list, words, on_done, NULL) == 0) {
			started++;
			CHECK(wait_for_completion_timeout(&done, msecs_to_jiffies(2000)) > 0);
		}
	}
	CHECK(started == 50);
	CHECK(done_calls == 50);
}

static void test_refused(void)
{
	CHECK(gm2d_submit(list, 0, on_done, NULL) == -EINVAL);
	CHECK(gm2d_submit(list, 3, on_done, NULL) == -EINVAL);
	CHECK(gm2d_submit(list, GM2D_CWORDS + 2, on_done, NULL) == -EINVAL);
	CHECK(gm2d_submit(NULL, 2, on_done, NULL) == -EINVAL);
	CHECK(gm2d_submit(list, 2, NULL, NULL) == -EINVAL);
}

static int __init st_init(void)
{
	if (!pa)
		return -EINVAL;
	init_completion(&done);
	ref = vmalloc(AREA);
	m = ioremap(pa, AREA);
	if (!ref || !m) {
		vfree(ref);
		if (m)
			iounmap(m);
		return -ENOMEM;
	}
	test_refused();
	test_rects();
	test_whole();
	test_back_to_back();
	iounmap(m);
	vfree(ref);
	pr_info("gm2d_kselftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EIO : 0;	/* insmod says so, not only the log */
}

static void __exit st_exit(void)
{
}

module_init(st_init);
module_exit(st_exit);
MODULE_LICENSE("GPL");
