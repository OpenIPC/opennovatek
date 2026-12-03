// SPDX-License-Identifier: GPL-2.0
/*
 * au68_selftest.ko: the NA51068 audio path as the HDAL's triggers use it,
 * through open_usr_proc, open_em, open_kflow_audio's entities and
 * open_nvt_audio's engine: an au grab job of record channels 0 and 5 on
 * record device rec_dev, then an au render job of 200 ms of a 1 kHz tone
 * on playback device play_dev. The engine must be open (AU_DEV_INIT_DSP,
 * tools/audio68 init). With tone=1 (qemu-bench's nvt-ftssp010, where TDM
 * channel k hears 250 (k + 1) Hz) the grabbed planes are checked for
 * those tones.
 *
 * insmod fails (-EINVAL) if a check does not hold; every check is logged.
 */
#include <linux/completion.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>

static int rec_dev;
module_param(rec_dev, int, 0444);
static int play_dev = 1;
module_param(play_dev, int, 0444);
static int tone;
module_param(tone, int, 0444);

static int failures, checks;

#define AT_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("au68_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)

#define FRAME	320	/* samples a channel: 40 ms at 8 kHz */

static struct completion done;
static usr_au_grab_cb_info grab_ci;
static usr_au_render_cb_info render_ci;

static int grab_cb(void *info, void *user)
{
	grab_ci = *(usr_au_grab_cb_info *)info;
	complete(&done);
	return 0;
}

static int render_cb(void *info, void *user)
{
	render_ci = *(usr_au_render_cb_info *)info;
	complete(&done);
	return 0;
}

/* sign changes in a plane: 2 per period of a sine */
static int crossings(const short *s, int n)
{
	int i, c = 0;

	for (i = 1; i < n; i++)
		if ((s[i - 1] < 0) != (s[i] < 0))
			c++;
	return c;
}

static void test_grab(void)
{
	usr_callback_func_t cb = { .callback = grab_cb };
	usr_au_grab_param_t p = {
		.channel_bmp = 1 << 0 | 1 << 5, .sample_rate = 8000, .bit_width = 16,
		.mode = 1, .frame_samples = FRAME,
	};
	usr_buffer_info_t b = { };
	unsigned int fd = usr_alloc_fd(USR_ENTITY_TYPE_AUDIO_IN, 0, rec_dev, 0);
	short *buf = kmalloc(4 * FRAME, GFP_KERNEL);
	int ret, c0, c5;

	AT_CHECK(EM_FD_TYPE(fd) == TYPE_AU_GRAB);
	if (!buf || !fd)
		goto out;
	memset(buf, 0xa5, 4 * FRAME);
	b.addr_pa = virt_to_phys(buf);
	b.addr_va = (unsigned int)(unsigned long)buf;
	b.size = 4 * FRAME;
	init_completion(&done);
	ret = usr_trigger_au_grab(fd, &b, &p, &cb, NULL);
	AT_CHECK(ret == 0);
	if (!ret)
		AT_CHECK(wait_for_completion_timeout(&done, msecs_to_jiffies(3000)));
	c0 = crossings(buf, FRAME);
	c5 = crossings(buf + FRAME, FRAME);
	pr_info("au68_selftest: grab fd %#x status %d ch0 %u+%u ch5 %u+%u, crossings %d %d\n",
		grab_ci.fd, grab_ci.status, grab_ci.ch[0].offset, grab_ci.ch[0].size,
		grab_ci.ch[5].offset, grab_ci.ch[5].size, c0, c5);
	AT_CHECK(grab_ci.status == JOB_STATUS_FINISH);
	AT_CHECK(grab_ci.ch[0].offset == 0 && grab_ci.ch[0].size == 2 * FRAME);
	AT_CHECK(grab_ci.ch[5].offset == 2 * FRAME && grab_ci.ch[5].size == 2 * FRAME);
	AT_CHECK(buf[0] != (short)0xa5a5 || buf[2 * FRAME - 1] != (short)0xa5a5);
	if (tone) {
		/* 40 ms: 250 Hz is 10 periods, 1500 Hz 60 (+-1 at the edges) */
		AT_CHECK(c0 >= 19 && c0 <= 21);
		AT_CHECK(c5 >= 119 && c5 <= 121);
	}
out:
	if (fd)
		usr_free_fd(fd);
	kfree(buf);
}

static void test_render(void)
{
	usr_callback_func_t cb = { .callback = render_cb };
	usr_au_render_param_t p = {
		.channel_bmp = 1, .sample_rate = 8000, .bit_width = 16, .mode = 1,
	};
	usr_buffer_info_t b = { };
	unsigned int fd = usr_alloc_fd(USR_ENTITY_TYPE_AUDIO_OUT, 0, play_dev, 0);
	short *buf = kmalloc(3200, GFP_KERNEL);	/* 200 ms at 8 kHz */
	static const short sine8[8] = { 0, 5657, 8000, 5657, 0, -5657, -8000, -5657 };
	int ret, i;

	AT_CHECK(EM_FD_TYPE(fd) == TYPE_AU_RENDER);
	if (!buf || !fd)
		goto out;
	for (i = 0; i < 1600; i++)
		buf[i] = sine8[i % 8];		/* 1 kHz */
	b.addr_pa = virt_to_phys(buf);
	b.addr_va = (unsigned int)(unsigned long)buf;
	b.size = 3200;
	init_completion(&done);
	ret = usr_trigger_au_render(fd, &b, &p, &cb, NULL);
	AT_CHECK(ret == 0);
	if (!ret)
		AT_CHECK(wait_for_completion_timeout(&done, msecs_to_jiffies(3000)));
	pr_info("au68_selftest: render fd %#x status %d\n", render_ci.fd, render_ci.status);
	AT_CHECK(render_ci.status == JOB_STATUS_FINISH);
out:
	if (fd)
		usr_free_fd(fd);
	kfree(buf);
}

static int __init au68_selftest_init(void)
{
	test_grab();
	test_render();
	pr_info("au68_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit au68_selftest_exit(void)
{
}

module_init(au68_selftest_init);
module_exit(au68_selftest_exit);
MODULE_DESCRIPTION("open_kflow_audio / open_nvt_audio (NA51068) on-target test");
MODULE_LICENSE("GPL");
