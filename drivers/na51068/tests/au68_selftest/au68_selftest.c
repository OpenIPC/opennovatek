// SPDX-License-Identifier: GPL-2.0
/*
 * au68_selftest.ko: the NA51068 audio path as the HDAL's triggers use it,
 * through open_usr_proc, open_em, open_kflow_audio's entities and
 * open_nvt_audio's engine: an au grab job of record channels 0 and 5 on
 * record device rec_dev, then an au render job of 200 ms of a 1 kHz tone
 * on playback device play_dev. The engine must be open (AU_DEV_INIT_DSP,
 * tools/audio68 init). With tone=1 (qemu-bench's nvt-ftssp010, where TDM
 * channel k hears 250 (k + 1) Hz) the grabbed planes are checked for
 * those tones. Between the two, live sound (open_nvt_audio's engine
 * copying record channel 5 into playback device 0) through
 * kdrv_audioio_set/get: the parameters, and the grab again while it runs
 * (record readers are not affected). What live sound plays is checked on
 * the host, in the model's output (tests/au68_live_check.py).
 *
 * insmod fails (-EINVAL) if a check does not hold; every check is logged.
 */
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>
#include <audioio/audio68.h>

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

static int aget(int param)
{
	struct au68_cfg c = { .param = param };

	return kdrv_audioio_get(AU68_CFG_NORMAL, &c);
}

static void aset(int param, int v)
{
	struct au68_cfg c = { .param = param, .value = v };

	kdrv_audioio_set(AU68_CFG_NORMAL, &c);
}

static void test_live(void)
{
	struct au68_cfg arr = { .param_array = AU68_ARR_LV_SND_CH };
	int src, under, i;

	aset(AU68_PARM_PLAY_SSP, 0);
	/* a writer before us (tools/audio68 tone) may still be playing: its underrun first */
	for (i = 0; i < 300 && aget(AU68_PARM_PB_OWNER); i++)
		msleep(10);
	AT_CHECK(aget(AU68_PARM_PB_OWNER) == 0);
	src = aget(AU68_PARM_PLAYOUT_CH);
	/* the source: a record channel; 99 is refused */
	aset(AU68_PARM_PLAYOUT_CH, 99);
	AT_CHECK(aget(AU68_PARM_PLAYOUT_CH) == src);
	aset(AU68_PARM_PLAYOUT_CH, 5);
	AT_CHECK(aget(AU68_PARM_PLAYOUT_CH) == 5);
	/* mirrored into the slot's live_sound_ch (device 0 is slot 0 on the boards) */
	kdrv_audioio_get(AU68_CFG_ARRAY, &arr);
	AT_CHECK(arr.p_array && arr.p_array[0] == 5);
	AT_CHECK(aget(AU68_PARM_PLAY_MODE) == 1);
	under = aget(AU68_PARM_PB_UNDERCNT);
	aset(AU68_PARM_PLAY_MODE, 0);
	AT_CHECK(aget(AU68_PARM_PLAY_MODE) == 0);
	msleep(300);
	/* the record side as before, while live sound copies channel 5 */
	test_grab();
	AT_CHECK(aget(AU68_PARM_PB_OWNER) == 0);
	AT_CHECK(aget(AU68_PARM_PB_UNDERCNT) == under);
	pr_info("au68_selftest: live sound device 0 from channel %d, mode %d\n",
		aget(AU68_PARM_PLAYOUT_CH), aget(AU68_PARM_PLAY_MODE));
	aset(AU68_PARM_PLAY_MODE, 1);
	AT_CHECK(aget(AU68_PARM_PLAY_MODE) == 1);
	aset(AU68_PARM_PLAYOUT_CH, src);
}

static void test_render(void)
{
	usr_callback_func_t cb = { .callback = render_cb };
	usr_au_render_param_t p = {
		.channel_bmp = 1, .sample_rate = 8000, .bit_width = 16, .mode = 1,
	};
	usr_buffer_info_t b = { };
	/* engine 1, minor = the device: as the SDK's library opens one */
	unsigned int fd = usr_alloc_fd(USR_ENTITY_TYPE_AUDIO_OUT, 0, 1, play_dev);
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
	test_live();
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
