// SPDX-License-Identifier: GPL-2.0
/*
 * hdmi_selftest: open_nvt_hdmi20's hotplug handling with monitors plugged
 * in, swapped and pulled out by the host. Each change is asked for with a
 * line "=== qom /machine/hdmi PROPERTY VALUE" on the console, which
 * qemu-bench's smoke harness (tests/qemu-shots.py) turns into an HMP
 * qom-set on the nvt-hdmi model; the test then waits (up to wait_ms) for
 * the driver to see it through nvt_hdmitx_get_edid_info():
 *
 *   1. an HDMI 1080p monitor plugged in: a 256-byte EDID (CEA block),
 *      1920x1080p60 among the modes;
 *   2. swapped for a DVI 1024x768 one while plugged in (hotplug drops for
 *      a moment): 128 bytes, 1024x768, no 1080p;
 *   3. pulled out: no monitor (-ENODEV), the table empty;
 *   4. an HDMI 720p one plugged in: 1280x720, no 1080p;
 *   5. back as it was at load: QEMU's EDID, plugged in or not.
 *
 * Prints "hdmi_selftest: N failures"; load after open_nvt_hdmi20 (any
 * LCD310 mode or none: the EDID is read on plug-in either way).
 */
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <videoout/hdmi20.h>

static int wait_ms = 15000;
module_param(wait_ms, int, 0444);
MODULE_PARM_DESC(wait_ms, "how long to wait for each change");

static int failures;
#define ST_CHECK(c) do { if (!(c)) { failures++; \
	pr_err("hdmi_selftest: %d: %s\n", __LINE__, #c); } } while (0)

static struct edid_info *info;

static void ask(const char *prop, const char *value)
{
	pr_notice("=== qom /machine/hdmi %s %s\n", prop, value);
}

/* the driver's table: 0 with a monitor (info filled), else -ENODEV */
static int look(void)
{
	memset(info, 0, sizeof(*info));
	return nvt_hdmitx_get_edid_info(info);
}

static bool has_mode(unsigned int w, unsigned int h, unsigned int hz)
{
	int i;

	for (i = 0; i < MAX_EDID_NU && info->is_valid[i]; i++)
		if (info->w[i] == w && info->h[i] == h && info->is_progress[i] &&
		    (!hz || info->refresh_rate[i] == hz))
			return true;
	return false;
}

/* a monitor whose EDID is len bytes with w x h: wait for it */
static bool wait_monitor(unsigned int len, unsigned int w, unsigned int h)
{
	unsigned long end = jiffies + msecs_to_jiffies(wait_ms);

	do {
		if (!look() && info->bEdidValid && info->u32Edidlength == len &&
		    has_mode(w, h, 0))
			return true;
		msleep(50);
	} while (time_before(jiffies, end));
	pr_err("hdmi_selftest: no %ux%u monitor (%u-byte EDID) after %d ms\n", w, h, len,
	       wait_ms);
	return false;
}

static bool wait_unplugged(void)
{
	unsigned long end = jiffies + msecs_to_jiffies(wait_ms);

	do {
		if (look() == -ENODEV)
			return true;
		msleep(50);
	} while (time_before(jiffies, end));
	pr_err("hdmi_selftest: the monitor is still in after %d ms\n", wait_ms);
	return false;
}

static int __init hdmi_selftest_init(void)
{
	int was_in;

	info = kzalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	was_in = !look();
	pr_info("hdmi_selftest: monitor %s at load\n", was_in ? "in" : "out");

	/* 1. HDMI 1080p */
	ask("edid", "hdmi-1080p");
	ask("hotplug", "on");
	if (wait_monitor(256, 1920, 1080)) {
		ST_CHECK(has_mode(1920, 1080, 60));
		ST_CHECK(info->u8Edid[0] == 0 && info->u8Edid[1] == 0xff);
		ST_CHECK(info->u8Edid[128] == 2);		/* CEA-861 block */
	} else {
		failures++;
	}

	/* 2. swapped for DVI 1024x768 while plugged in */
	ask("edid", "dvi-1024x768");
	if (wait_monitor(128, 1024, 768)) {
		ST_CHECK(!has_mode(1920, 1080, 0));
		ST_CHECK(info->u8Edid[126] == 0);		/* no extension */
	} else {
		failures++;
	}

	/* 3. pulled out */
	ask("hotplug", "off");
	if (wait_unplugged()) {
		ST_CHECK(!info->bEdidValid && !info->is_valid[0]);
	} else {
		failures++;
	}

	/* 4. another monitor plugged in: HDMI 720p */
	ask("edid", "hdmi-720p");
	ask("hotplug", "on");
	if (wait_monitor(256, 1280, 720))	/* its established timings go to 1024x768 */
		ST_CHECK(!has_mode(1920, 1080, 0) && has_mode(1280, 720, 60));
	else
		failures++;

	/* 5. as at load */
	ask("edid", "qemu");
	if (!was_in) {
		ask("hotplug", "off");
		if (!wait_unplugged())
			failures++;
	} else if (!wait_monitor(256, 1280, 800)) {
		failures++;
	}

	kfree(info);
	pr_notice("hdmi_selftest: %d failures\n", failures);
	return 0;
}

static void __exit hdmi_selftest_exit(void)
{
}

module_init(hdmi_selftest_init);
module_exit(hdmi_selftest_exit);
MODULE_DESCRIPTION("open_nvt_hdmi20 hotplug and EDID test (qemu-bench)");
MODULE_LICENSE("GPL");
