// SPDX-License-Identifier: GPL-2.0
/*
 * au_selftest.ko: on-target test of open_kflow_audio and open_nvt_audio
 * through em and usr_proc, the way the HDAL's trigger path uses them:
 * an au grab (record) job on record device rec_dev and an au render
 * (playback) job on play_dev, each with a callback. The devices must be
 * open (KFLOW_AUDIOIO_IOC_FD_OPEN, tools/kflow_audioio open) and their
 * DAIs enabled. In QEMU the DAI model fills record buffers with silence
 * and completes playback buffers in time.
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

static int rec_dev = 1;
module_param(rec_dev, int, 0444);
static int play_dev = 1;
module_param(play_dev, int, 0444);

static int failures, checks;

#define AT_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("au_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)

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

static void test_grab(void)
{
	usr_callback_func_t cb = { .callback = grab_cb };
	usr_au_grab_param_t p = {
		.channel_bmp = 0x3, .sample_rate = 8000, .bit_width = 16, .mode = 1,
		.frame_samples = 320,
	};
	usr_buffer_info_t b = { };
	unsigned int fd = usr_alloc_fd(USR_ENTITY_TYPE_AUDIO_IN, 0, rec_dev, 0);
	unsigned char *buf = kmalloc(1280, GFP_KERNEL);
	int ret;

	AT_CHECK(EM_FD_TYPE(fd) == TYPE_AU_GRAB);
	if (!buf || !fd)
		goto out;
	memset(buf, 0xa5, 1280);
	b.addr_pa = virt_to_phys(buf);
	b.addr_va = (unsigned int)(unsigned long)buf;
	b.size = 1280;
	init_completion(&done);
	ret = usr_trigger_au_grab(fd, &b, &p, &cb, NULL);
	AT_CHECK(ret == 0);
	if (!ret)
		AT_CHECK(wait_for_completion_timeout(&done, msecs_to_jiffies(3000)));
	pr_info("au_selftest: grab fd %#x status %d ch0 %u+%u ch1 %u+%u, data %02x %02x\n",
		grab_ci.fd, grab_ci.status, grab_ci.ch[0].offset, grab_ci.ch[0].size,
		grab_ci.ch[1].offset, grab_ci.ch[1].size, buf[0], buf[640]);
	AT_CHECK(grab_ci.status == JOB_STATUS_FINISH);
	AT_CHECK(grab_ci.ch[0].offset == 0 && grab_ci.ch[0].size == 640);
	AT_CHECK(grab_ci.ch[1].offset == 640 && grab_ci.ch[1].size == 640);
	AT_CHECK(buf[0] != 0xa5 && buf[1279] != 0xa5);	/* filled (QEMU: silence) */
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
	short *buf = kmalloc(1600, GFP_KERNEL);	/* 100 ms at 8 kHz */
	int ret, i;

	AT_CHECK(EM_FD_TYPE(fd) == TYPE_AU_RENDER);
	if (!buf || !fd)
		goto out;
	for (i = 0; i < 800; i++)
		buf[i] = (i % 20) * 1000;
	b.addr_pa = virt_to_phys(buf);
	b.addr_va = (unsigned int)(unsigned long)buf;
	b.size = 1600;
	init_completion(&done);
	ret = usr_trigger_au_render(fd, &b, &p, &cb, NULL);
	AT_CHECK(ret == 0);
	if (!ret)
		AT_CHECK(wait_for_completion_timeout(&done, msecs_to_jiffies(3000)));
	pr_info("au_selftest: render fd %#x status %d\n", render_ci.fd, render_ci.status);
	AT_CHECK(render_ci.status == JOB_STATUS_FINISH);
out:
	if (fd)
		usr_free_fd(fd);
	kfree(buf);
}

static int __init au_selftest_init(void)
{
	test_grab();
	test_render();
	pr_info("au_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit au_selftest_exit(void)
{
}

module_init(au_selftest_init);
module_exit(au_selftest_exit);
MODULE_DESCRIPTION("open_kflow_audio / open_nvt_audio on-target test");
MODULE_LICENSE("GPL");
