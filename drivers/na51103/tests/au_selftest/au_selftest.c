// SPDX-License-Identifier: GPL-2.0
/*
 * au_selftest.ko: on-target test of open_kflow_audio and open_nvt_audio
 * through em and usr_proc, the way the HDAL's trigger path uses them:
 * an au grab (record) job on record device rec_dev and an au render
 * (playback) job on play_dev, each with a callback. With lb_dev (a TX
 * loopback record device, 4 + DAI) an au grab job there records what a
 * render job on play_dev plays, and, with tx2_dev (5 + DAI), what one on
 * that TX2 device plays: the played samples must come back in order (the
 * DAI model loops its output back; where they start depends on the
 * timing). The devices must be open (KFLOW_AUDIOIO_IOC_FD_OPEN,
 * tools/kflow_audioio open) and their DAIs enabled. In QEMU the DAI model
 * fills record buffers with silence or its tone-hz tone and completes
 * playback buffers in time.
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
static int lb_dev = -1;
module_param(lb_dev, int, 0444);
static int tx2_dev = -1;
module_param(tx2_dev, int, 0444);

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
	{
		int i, left = 0;

		for (i = 0; i < 1280; i++)
			left += buf[i] == 0xa5;
		AT_CHECK(left < 64);	/* filled (QEMU: silence or a tone) */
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

/*
 * The loopback: a grab job of 300 ms on lb_dev, then a render job of
 * 100 ms on dev; the render's samples, as played (the volume applies in
 * place), must be in the grab, in one piece.
 */
static struct completion lb_grab_done, lb_render_done;
static usr_au_grab_cb_info lb_grab_ci;
static usr_au_render_cb_info lb_render_ci;

static int lb_grab_cb(void *info, void *user)
{
	lb_grab_ci = *(usr_au_grab_cb_info *)info;
	complete(&lb_grab_done);
	return 0;
}

static int lb_render_cb(void *info, void *user)
{
	lb_render_ci = *(usr_au_render_cb_info *)info;
	complete(&lb_render_done);
	return 0;
}

#define LB_GRAB		2400	/* samples */
#define LB_PLAY		800

static void test_loopback(int dev, const char *what)
{
	usr_callback_func_t gcb = { .callback = lb_grab_cb }, rcb = { .callback = lb_render_cb };
	usr_au_grab_param_t gp = {
		.channel_bmp = 1, .sample_rate = 8000, .bit_width = 16, .mode = 1,
		.frame_samples = LB_GRAB,
	};
	usr_au_render_param_t rp = {
		.channel_bmp = 1, .sample_rate = 8000, .bit_width = 16, .mode = 1,
	};
	usr_buffer_info_t gb = { }, rb = { };
	unsigned int gfd = usr_alloc_fd(USR_ENTITY_TYPE_AUDIO_IN, 0, lb_dev, 0);
	unsigned int rfd = usr_alloc_fd(USR_ENTITY_TYPE_AUDIO_OUT, 0, dev, 0);
	short *grab = kmalloc(LB_GRAB * 2, GFP_KERNEL), *play = kmalloc(LB_PLAY * 2, GFP_KERNEL);
	int i, at = -1, nz = 0;

	AT_CHECK(gfd && rfd);
	if (!grab || !play || !gfd || !rfd)
		goto out;
	memset(grab, 0xa5, LB_GRAB * 2);
	for (i = 0; i < LB_PLAY; i++)
		play[i] = (i * 37) % 2000 - 999 + (dev << 8);
	gb.addr_pa = virt_to_phys(grab);
	gb.addr_va = (unsigned int)(unsigned long)grab;
	gb.size = LB_GRAB * 2;
	rb.addr_pa = virt_to_phys(play);
	rb.addr_va = (unsigned int)(unsigned long)play;
	rb.size = LB_PLAY * 2;
	init_completion(&lb_grab_done);
	init_completion(&lb_render_done);
	AT_CHECK(usr_trigger_au_grab(gfd, &gb, &gp, &gcb, NULL) == 0);
	AT_CHECK(usr_trigger_au_render(rfd, &rb, &rp, &rcb, NULL) == 0);
	AT_CHECK(wait_for_completion_timeout(&lb_render_done, msecs_to_jiffies(3000)));
	AT_CHECK(wait_for_completion_timeout(&lb_grab_done, msecs_to_jiffies(3000)));
	AT_CHECK(lb_render_ci.status == JOB_STATUS_FINISH);
	AT_CHECK(lb_grab_ci.status == JOB_STATUS_FINISH);
	AT_CHECK(lb_grab_ci.ch[0].offset == 0 && lb_grab_ci.ch[0].size == LB_GRAB * 2);
	for (i = 0; i + LB_PLAY <= LB_GRAB; i++)
		if (!memcmp(grab + i, play, LB_PLAY * 2)) {
			at = i;
			break;
		}
	for (i = 0; i < LB_GRAB; i++)
		nz += grab[i] != 0;
	pr_info("au_selftest: loopback dev %d of %s dev %d: played samples at %d of %d, %d not zero\n",
		lb_dev, what, dev, at, LB_GRAB, nz);
	AT_CHECK(at >= 0);
out:
	if (gfd)
		usr_free_fd(gfd);
	if (rfd)
		usr_free_fd(rfd);
	kfree(grab);
	kfree(play);
}

static int __init au_selftest_init(void)
{
	test_grab();
	test_render();
	if (lb_dev >= 0) {
		test_loopback(play_dev, "tx");
		if (tx2_dev >= 0)
			test_loopback(tx2_dev, "tx2");
	}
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
