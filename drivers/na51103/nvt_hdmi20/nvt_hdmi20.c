// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_hdmi20: the NA51103 HDMI transmitter (hdmi@0 "nvt,hdmi_top",
 * 0xF0880000, SPI 52) behind LCD310.
 *
 * It registers with lcd_codec as the HDMI codec; when LCD310's driver
 * starts a mode it hands over the timing (videoout_dev_info_t), and the
 * transmitter is started for it as soon as a monitor is plugged in. A
 * work item looks at the hotplug state every 100 ms (the vendor's thread
 * did so every 50 ms) and on the hotplug interrupt: on plug-in it reads
 * the EDID over the DDC bus (an I2C adapter, bus 3 as the vendor's) and
 * starts the transmitter, on unplug it stops it. A hotplug interrupt with
 * the monitor in at both looks (out and in again in between: another
 * monitor, maybe) reads the EDID again and restarts for a new one.
 *
 * An HDMI monitor that takes two-channel LPCM gets the sound of the SoC's
 * HDMI audio port (NA51068 SSP 6, NA51103 DAI 5: 48 kHz, 16-bit stereo,
 * played by the audio driver) as audio sample packets; a DVI one none.
 *
 * /dev/hdmi20: the monitor's modes (struct edid_info), its CEA video
 * codes, the transmitter's source. No CEC, no HDCP, no scrambling (LCD310
 * tops out at 297 MHz, below HDMI 2.0's 340).
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <nvt_compat.h>
#include <nvt_efuse.h>
#include <videoout/hdmi20.h>
#include <videoout/lcd_codec.h>
#include "hdmi_edid.h"
#include "hdmi_tx.h"

static int hdmi_i2c_bus = 3;
module_param(hdmi_i2c_bus, int, 0444);
MODULE_PARM_DESC(hdmi_i2c_bus, "I2C adapter of the DDC lines (the vendor's: 3)");
static int skip_edid;
module_param(skip_edid, int, 0644);
MODULE_PARM_DESC(skip_edid, "Skip read EDID information from hdmi sink. default is 0");
static int print_edid;
module_param(print_edid, int, 0644);
MODULE_PARM_DESC(print_edid, "Print EDID information during hdmi plug. default is 0");
static int edid_print;
module_param(edid_print, int, 0644);
MODULE_PARM_DESC(edid_print, "1 for print edid resolution");
static int Termination_enhance;
module_param(Termination_enhance, int, 0444);
MODULE_PARM_DESC(Termination_enhance, "1 for Termination enhance (220-330 MHz)");
static int hdmi_dbg_en;
module_param(hdmi_dbg_en, int, 0644);
MODULE_PARM_DESC(hdmi_dbg_en, "1 for hdmi debug msg enable");
/* the vendor's other switches, accepted */
static int hdmi20_fmt, hdmi_cts_test, hdmi_hotfix_en, hdmi_mpll_rg_test_en, hdmi_vid144_support;
static int hdmi_ddc_init_delay, hdmitx_debug_level;
module_param(hdmi20_fmt, int, 0444);
MODULE_PARM_DESC(hdmi20_fmt, "accepted: no SCDC/scrambling (LCD310 stays below 340 MHz)");
module_param(hdmi_cts_test, int, 0444);
MODULE_PARM_DESC(hdmi_cts_test, "accepted");
module_param(hdmi_hotfix_en, int, 0444);
MODULE_PARM_DESC(hdmi_hotfix_en, "accepted: no per-monitor PHY fixes");
module_param(hdmi_mpll_rg_test_en, int, 0444);
MODULE_PARM_DESC(hdmi_mpll_rg_test_en, "accepted");
module_param(hdmi_vid144_support, int, 0444);
MODULE_PARM_DESC(hdmi_vid144_support, "accepted");
module_param(hdmi_ddc_init_delay, int, 0644);
MODULE_PARM_DESC(hdmi_ddc_init_delay, "ms to wait before reading the EDID");
module_param(hdmitx_debug_level, int, 0644);
MODULE_PARM_DESC(hdmitx_debug_level, "Debug message level");

#define EDID_MAX	512
/* the rate the SoC's HDMI audio port plays (both families: 48 kHz only) */
#define HDMI_AUDIO_HZ	48000

extern int efuse_readParamOps(int param, u16 *data);
#define EFUSE_HDMI_TRIM_DATA	0x109

struct hdmi {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	int irq;
	struct ht_io io;
	struct mutex lock;
	struct delayed_work work;
	int stopping;

	int have_mode;			/* a display handed a timing over */
	struct ht_mode mode;
	unsigned int w, h, fps;
	int plugged, running;
	int edid_read;
	int hpd_event;			/* a hotplug interrupt since the last look */
	int edid_retry;			/* replug EDID reads left to try after a failed one */
	unsigned int edid_len;		/* bytes read */
	unsigned char raw[EDID_MAX];
	struct edid_info info;		/* 5 KiB */
	struct hdmi_edid_caps caps;
	u16 trim[2];
	int have_trim;
	unsigned int plugs, unplugs, starts, clk_timeouts, edid_changes, edid_fails;
	unsigned int acr_overruns;	/* audio clock regeneration overrun interrupts */
	struct proc_dir_entry *proc;
};

static struct hdmi *hdmi;

static void ht_mmio_w(void *ctx, unsigned int off, unsigned int val)
{
	struct hdmi *h = ctx;

	if (hdmi_dbg_en)
		pr_info("hdmi20: 0x%03x <- 0x%08x\n", off, val);
	writel(val, h->base + off);
}

static unsigned int ht_mmio_r(void *ctx, unsigned int off)
{
	struct hdmi *h = ctx;

	return readl(h->base + off);
}

static void ht_sleep(void *ctx, unsigned int ms)
{
	usleep_range(ms * 1000, ms * 1000 + 200);
}

/* ---- EDID over DDC ---- */

static int ddc_read(struct i2c_adapter *a, int block, unsigned char *buf)
{
	unsigned char seg = block >> 1, off = (block & 1) * 128;
	struct i2c_msg msg[3] = {
		{ .addr = 0x30, .flags = 0, .len = 1, .buf = &seg },
		{ .addr = 0x50, .flags = 0, .len = 1, .buf = &off },
		{ .addr = 0x50, .flags = I2C_M_RD, .len = 128, .buf = buf },
	};
	int first = block < 2 ? 1 : 0;	/* segment 0 needs no pointer */

	return i2c_transfer(a, msg + first, 3 - first) == 3 - first ? 0 : -EIO;
}

/*
 * Read and parse the monitor's EDID into h. 0 when it was read whole (or
 * is not to be read), else an error, with what could be read in h.
 */
static int hdmi_read_edid(struct hdmi *h)
{
	struct i2c_adapter *a;
	int b, n = 1, modes, ret = 0;

	memset(&h->info, 0, sizeof(h->info));
	memset(&h->caps, 0, sizeof(h->caps));
	h->edid_read = 1;
	h->edid_len = 0;
	if (skip_edid)
		return 0;
	a = i2c_get_adapter(hdmi_i2c_bus);
	if (!a) {
		dev_warn(h->dev, "no I2C adapter %d for DDC\n", hdmi_i2c_bus);
		return -ENODEV;
	}
	if (hdmi_ddc_init_delay)
		msleep(hdmi_ddc_init_delay);
	for (b = 0; b < n && b < EDID_MAX / 128; b++) {
		if (ddc_read(a, b, h->raw + 128 * b)) {
			dev_warn(h->dev, "EDID block %d: no answer on DDC\n", b);
			ret = -EIO;
			break;
		}
		if (!b)
			n = 1 + h->raw[126];
	}
	i2c_put_adapter(a);
	h->edid_len = b * 128;
	if (!b)
		return ret;
	modes = hdmi_edid_parse(h->raw, b * 128, &h->info, &h->caps);
	if (modes < 0) {
		dev_warn(h->dev, "no EDID header\n");
		return -EINVAL;
	}
	if (print_edid || edid_print) {
		int i;

		for (i = 0; i < modes; i++)
			dev_info(h->dev, "  %ux%u%c%u\n", h->info.w[i], h->info.h[i],
				 h->info.is_progress[i] ? 'p' : 'i', h->info.refresh_rate[i]);
	}
	dev_info(h->dev, "EDID: %d modes, %s%s\n", modes, h->caps.hdmi ? "HDMI" : "DVI",
		 h->info.bEdidValid ? "" : ", bad checksum");
	return ret;
}

/* ---- the transmitter ---- */

static void hdmi_start_locked(struct hdmi *h)
{
	int ret;

	if (!h->have_mode || !h->plugged)
		return;
	if (!h->edid_read)
		hdmi_read_edid(h);
	/* a monitor without an HDMI block (or without EDID) gets DVI */
	h->mode.dvi = h->info.u32Edidlength && !h->caps.hdmi;
	/* sound to an HDMI monitor that takes it (no EDID: HDMI with sound, as the vendor) */
	h->mode.audio_hz = !h->mode.dvi && (!h->info.u32Edidlength ||
					    hdmi_edid_audio(&h->caps, HDMI_AUDIO_HZ)) ?
			   HDMI_AUDIO_HZ : 0;
	ret = ht_start(&h->io, &h->mode, h->have_trim ? h->trim : NULL, Termination_enhance);
	h->running = 1;
	h->starts++;
	if (ret) {
		h->clk_timeouts++;
		dev_warn(h->dev, "no pixel clock from the LCD (is it running?)\n");
	}
	dev_info(h->dev, "%ux%u@%u %u kHz VIC %u %s%s\n", h->w, h->h, h->fps, h->mode.pclk_khz,
		 h->mode.vic, h->mode.dvi ? "DVI" : "HDMI",
		 h->mode.audio_hz ? ", 48 kHz audio" : h->mode.dvi ? "" : ", no audio");
}

static void hdmi_stop_locked(struct hdmi *h)
{
	if (h->running)
		ht_stop(&h->io);
	h->running = 0;
}

/* the EDID a running transmitter was set up for, kept across a re-read */
struct hdmi_edid_saved {
	unsigned char raw[EDID_MAX];
	struct edid_info info;
	struct hdmi_edid_caps caps;
	unsigned int len;
};

#define HDMI_EDID_RETRIES	5	/* replug re-reads, one per look (100 ms) */

/*
 * The monitor was out and in again between two looks: read its EDID again
 * and, if it is another one, start for it. A read that fails (DDC not
 * answering yet, a broken block) says nothing about the monitor: the EDID
 * and the running set-up stay, and the next looks read again.
 */
static void hdmi_replug_locked(struct hdmi *h)
{
	struct hdmi_edid_saved *old = kmalloc(sizeof(*old), GFP_KERNEL);
	int same;

	if (!old)
		return;
	memcpy(old->raw, h->raw, sizeof(old->raw));
	old->info = h->info;
	old->caps = h->caps;
	old->len = h->edid_len;
	if (hdmi_read_edid(h)) {
		memcpy(h->raw, old->raw, sizeof(h->raw));
		h->info = old->info;
		h->caps = old->caps;
		h->edid_len = old->len;
		kfree(old);
		h->edid_fails++;
		if (h->edid_retry > 0)
			h->edid_retry--;
		dev_warn(h->dev, "hotplug: EDID not read, the monitor's kept%s\n",
			 h->edid_retry ? ", reading again" : "");
		return;
	}
	h->edid_retry = 0;
	same = old->len == h->edid_len && !memcmp(old->raw, h->raw, h->edid_len);
	kfree(old);
	if (same)
		return;
	h->edid_changes++;
	dev_info(h->dev, "hotplug: another monitor\n");
	if (h->running) {
		hdmi_stop_locked(h);
		hdmi_start_locked(h);
	}
}

static void hdmi_work(struct work_struct *w)
{
	struct hdmi *h = container_of(to_delayed_work(w), struct hdmi, work);
	int plugged, event = xchg(&h->hpd_event, 0);

	mutex_lock(&h->lock);
	plugged = !!(readl(h->base + HT_SYS) & HT_SYS_HPD);
	if (event && plugged && plugged == h->plugged && h->edid_read)
		h->edid_retry = HDMI_EDID_RETRIES;
	if (plugged != h->plugged) {
		h->plugged = plugged;
		h->edid_read = 0;
		h->edid_retry = 0;
		if (plugged) {
			h->plugs++;
			dev_info(h->dev, "hotplug: monitor in\n");
			hdmi_start_locked(h);
		} else {
			h->unplugs++;
			dev_info(h->dev, "hotplug: monitor out\n");
			hdmi_stop_locked(h);
			memset(&h->info, 0, sizeof(h->info));
			h->edid_len = 0;
		}
	} else if (plugged && h->edid_read && h->edid_retry) {
		hdmi_replug_locked(h);
	}
	mutex_unlock(&h->lock);
	if (!READ_ONCE(h->stopping))
		schedule_delayed_work(&h->work, msecs_to_jiffies(100));
}

static irqreturn_t hdmi_irq(int irq, void *data)
{
	struct hdmi *h = data;
	u32 sts = readl(h->base + HT_INT_STS) & readl(h->base + HT_INT_EN);

	if (!sts)
		return IRQ_NONE;
	writel(sts, h->base + HT_INT_STS);
	if (sts & HT_INT_HPD)
		WRITE_ONCE(h->hpd_event, 1);
	if (sts & HT_INT_ACR)
		h->acr_overruns++;
	if (sts & (HT_INT_HPD | HT_INT_RSEN))
		mod_delayed_work(system_wq, &h->work, 0);
	return IRQ_HANDLED;
}

/* ---- lcd_codec: the display's timing ---- */

static void hdmi_codec_setting(void *tunnel)
{
	const videoout_dev_info_t *d = tunnel;
	struct hdmi *h = hdmi;

	if (!h || !d)
		return;
	mutex_lock(&h->lock);
	h->mode.pclk_khz = d->pixclock / 1000;
	h->mode.vic = d->vic;
	h->mode.aspect = d->aspect;
	h->mode.src = d->video_out_source == VOUT_SOURCE_LCD310_1 ? 2 : 1;
	h->w = d->width;
	h->h = d->height;
	h->fps = d->fps;
	h->have_mode = 1;
	hdmi_stop_locked(h);
	hdmi_start_locked(h);
	mutex_unlock(&h->lock);
}

static void hdmi_codec_proc_remove(void)
{
	struct hdmi *h = hdmi;

	/* the display went away: the transmitter stops with it */
	if (!h)
		return;
	mutex_lock(&h->lock);
	h->have_mode = 0;
	hdmi_stop_locked(h);
	mutex_unlock(&h->lock);
}

/*
 * The output types the vendor's driver registers (output_type_t numbers,
 * its names): one codec each, all doing the same, since the timing comes
 * with the tunnel data.
 */
static const struct { unsigned char id; const char *name; } hdmi_codec_ids[] = {
	{ 40, "nvthdmi-1440x900_RGB" },	{ 41, "nvthdmi-1920x1200_RGB" },
	{ 49, "nvthdmi-1680x1050_RGB" },	{ 42, "nvthdmi-480P_RGB" },
	{ 43, "nvthdmi-576P_RGB" },		{ 46, "nvthdmi1-1024x768_RGB" },
	{ 50, "nvthdmi-1280x1024_RGB" },	{ 57, "nvthdmi-1600x1200_RGB" },
	{ 51, "nvthdmi-1920x1080_RGB" },	{ 52, "nvthdmi-2560x1440x60_RGB" },
	{ 53, "nvthdmi-1280x720_RGB" },	{ 54, "nvthdmi-3840x2160_RGB" },
	{ 56, "nvthdmi-2560x1440x30_RGB" },	{ 81, "nvthdmi-720Px50_RGB" },
	{ 82, "nvthdmi-1920x1080x30_RGB" },	{ 83, "nvthdmi-1920x1080x25_RGB" },
	{ 92, "nvthdmi-1920x1080x50_RGB" },	{ 93, "nvthdmi-3840x2160x25_RGB" },
	{ 94, "nvthdmi-1920x1080x24_RGB" },	{ 99, "nvthdmi-3840x2160x50_RGB" },
	{ 98, "nvthdmi-3840x2160x60_RGB" },	{ 97, "nvthdmi-800x600x60_RGB" },
};
static codec_driver_t hdmi_codec[ARRAY_SIZE(hdmi_codec_ids)];
static int hdmi_ncodec;

static void hdmi_codecs_unregister(void)
{
	while (hdmi_ncodec)
		codec_driver_deregister(&hdmi_codec[--hdmi_ncodec]);
}

static int hdmi_codecs_register(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(hdmi_codec_ids); i++) {
		codec_driver_t *c = &hdmi_codec[i];

		memset(c, 0, sizeof(*c));
		c->codec_id = hdmi_codec_ids[i].id;
		strscpy(c->name, hdmi_codec_ids[i].name, sizeof(c->name));
		c->setting = hdmi_codec_setting;
		c->enc_proc_remove = hdmi_codec_proc_remove;
		if (codec_driver_register(c)) {
			hdmi_codecs_unregister();
			return -EBUSY;
		}
		hdmi_ncodec++;
	}
	return 0;
}

/* ---- exports ---- */

int nvt_hdmitx_get_edid_info(struct edid_info *info)
{
	struct hdmi *h = hdmi;

	if (!h)
		return -ENODEV;
	mutex_lock(&h->lock);
	if (h->plugged && !h->edid_read)
		hdmi_read_edid(h);
	memcpy(info, &h->info, sizeof(*info));
	mutex_unlock(&h->lock);
	return h->plugged ? 0 : -ENODEV;
}
EXPORT_SYMBOL(nvt_hdmitx_get_edid_info);

int platform_hdmi_config(int item, int value)
{
	struct hdmi *h = hdmi;

	if (!h)
		return -ENODEV;
	if (item == 0) {
		mutex_lock(&h->lock);
		ht_set(&h->io, HT_SRC, 3, value & 3);
		mutex_unlock(&h->lock);
		return 0;
	}
	if (item == 1)
		return readl(h->base + HT_SRC) & 3;
	return 0;
}
EXPORT_SYMBOL(platform_hdmi_config);

/* ---- /dev/hdmi20 ---- */

static long hdmi_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *up = (void __user *)arg;
	struct edid_info *info;
	int v, ret;

	if (_IOC_TYPE(cmd) != HDMI_IOC_MAGIC)
		return -ENOIOCTLCMD;	/* the vendor's answer */
	switch (cmd) {
	case HDMI_IOC_GET_EDID:
		info = kmalloc(sizeof(*info), GFP_KERNEL);
		if (!info)
			return -ENOMEM;
		/* no monitor: all zero, as the vendor */
		if (nvt_hdmitx_get_edid_info(info))
			memset(info, 0, sizeof(*info));
		ret = copy_to_user(up, info, sizeof(*info)) ? -EFAULT : 0;
		kfree(info);
		return ret;
	case HDMI_IOC_GET_SVD:
		mutex_lock(&hdmi->lock);
		ret = copy_to_user(up, hdmi->caps.svd, 32) ? -EFAULT : 0;
		mutex_unlock(&hdmi->lock);
		return ret;
	case HDMI_IOC_SET_SRC:
		if (get_user(v, (int __user *)up))
			return -EFAULT;
		return platform_hdmi_config(0, v);
	default:
		return 0;		/* the vendor ignores the rest of 'i' */
	}
}

static const struct file_operations hdmi_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= hdmi_ioctl,
	/* laid out alike in both widths */
	NVT_COMPAT_PTR_IOCTL
};

static struct miscdevice hdmi_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "hdmi20",
	.fops	= &hdmi_fops,
};

/* ---- /proc/flcd_codec/hdmi20 ---- */

static int hdmi_proc_show(struct seq_file *m, void *v)
{
	struct hdmi *h = m->private;
	int i;

	mutex_lock(&h->lock);
	seq_printf(m, "monitor %s, transmitter %s, plugs %u starts %u clock timeouts %u\n",
		   h->plugged ? "in" : "out", h->running ? "on" : "off", h->plugs, h->starts,
		   h->clk_timeouts);
	seq_printf(m, "unplugs %u, EDID %u bytes%s%s, monitor changes %u, failed re-reads %u\n",
		   h->unplugs, h->edid_len, h->edid_len ? (h->caps.hdmi ? ", HDMI" : ", DVI") : "",
		   h->edid_len && !h->info.bEdidValid ? ", bad checksum" : "", h->edid_changes,
		   h->edid_fails);
	if (h->have_mode)
		seq_printf(m, "mode %ux%u@%u %u kHz VIC %u source LCD310 #%u %s\n", h->w, h->h,
			   h->fps, h->mode.pclk_khz, h->mode.vic, h->mode.src - 1,
			   h->mode.dvi ? "DVI" : "HDMI");
	seq_printf(m, "trim %s 0x%04x 0x%04x\n", h->have_trim ? "eFuse" : "default",
		   h->trim[0], h->trim[1]);
	if (h->edid_len)
		seq_printf(m, "monitor audio: %s, LPCM rates 0x%02x\n",
			   h->caps.basic_audio ? "basic" : "none", h->caps.lpcm_rates);
	if (h->running && h->mode.audio_hz) {
		u32 ctl = readl(h->base + HT_AUD_CTRL);
		const struct ht_audio_rate *r = ht_audio_rate(h->mode.audio_hz);

		seq_printf(m,
			   "audio %u Hz %s, N %u, CTS %u (expected %u), FIFO %u, ACR overruns %u\n",
			   h->mode.audio_hz, ctl & HT_AUD_EN ? "on" : "off",
			   (ctl & HT_AUD_N_MASK) >> HT_AUD_N_SHIFT,
			   readl(h->base + HT_CTS_HW) & 0xFFFFF,
			   r ? ht_audio_cts(h->mode.pclk_khz, r) : 0,
			   HT_AUD_FIFO(readl(h->base + HT_HDMI_CTRL)), h->acr_overruns);
	} else if (h->running) {
		seq_puts(m, "audio off\n");
	}
	for (i = 0; i < MAX_EDID_NU && h->info.is_valid[i]; i++)
		seq_printf(m, "  %ux%u%c%u\n", h->info.w[i], h->info.h[i],
			   h->info.is_progress[i] ? 'p' : 'i', h->info.refresh_rate[i]);
	mutex_unlock(&h->lock);
	return 0;
}

static int hdmi_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, hdmi_proc_show, PDE_DATA(inode));
}

static const struct proc_ops hdmi_proc_ops = {
	.proc_open	= hdmi_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

/* ---- platform device ---- */

static int hdmi_probe(struct platform_device *pdev)
{
	struct hdmi *h;
	struct resource *res;
	int ret;

	h = devm_kzalloc(&pdev->dev, sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;
	h->dev = &pdev->dev;
	mutex_init(&h->lock);
	INIT_DELAYED_WORK(&h->work, hdmi_work);
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	h->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(h->base))
		return PTR_ERR(h->base);
	h->io.ctx = h;
	h->io.w = ht_mmio_w;
	h->io.r = ht_mmio_r;
	h->io.msleep = ht_sleep;

	h->clk = clk_get(NULL, dev_name(&pdev->dev));
	if (IS_ERR(h->clk)) {
		h->clk = NULL;
		dev_warn(&pdev->dev, "no clock, running on what the loader left\n");
	} else if (clk_prepare_enable(h->clk)) {
		clk_put(h->clk);
		h->clk = NULL;
	}
	h->have_trim = !nvt_efuse_read_param(EFUSE_HDMI_TRIM_DATA, h->trim);

	h->irq = platform_get_irq(pdev, 0);
	if (h->irq > 0 && devm_request_irq(&pdev->dev, h->irq, hdmi_irq, 0,
					   dev_name(&pdev->dev), h))
		h->irq = 0;
	if (h->irq > 0)
		writel(readl(h->base + HT_INT_EN) | HT_INT_HPD, h->base + HT_INT_EN);

	platform_set_drvdata(pdev, h);
	hdmi = h;
	ret = misc_register(&hdmi_misc);
	if (ret)
		goto err;
	ret = hdmi_codecs_register();
	if (ret) {
		dev_err(&pdev->dev, "lcd_codec refused the HDMI codecs\n");
		misc_deregister(&hdmi_misc);
		goto err;
	}
	if (codec_get_rootproc())
		h->proc = proc_create_data("hdmi20", 0444, codec_get_rootproc(),
					   &hdmi_proc_ops, h);
	schedule_delayed_work(&h->work, 0);
	dev_info(&pdev->dev, "HDMI transmitter, IRQ %d, DDC on i2c-%d, trim %s\n", h->irq,
		 hdmi_i2c_bus, h->have_trim ? "from eFuse" : "default");
	return 0;
err:
	hdmi = NULL;
	if (h->clk) {
		clk_disable_unprepare(h->clk);
		clk_put(h->clk);
	}
	return ret;
}

static int hdmi_remove(struct platform_device *pdev)
{
	struct hdmi *h = platform_get_drvdata(pdev);

	WRITE_ONCE(h->stopping, 1);
	if (h->irq > 0) {
		writel(0, h->base + HT_INT_EN);
		devm_free_irq(&pdev->dev, h->irq, h);
	}
	cancel_delayed_work_sync(&h->work);
	proc_remove(h->proc);
	hdmi_codecs_unregister();
	misc_deregister(&hdmi_misc);
	/* the picture stays on the screen: the transmitter is left running */
	hdmi = NULL;
	if (h->clk) {
		if (!h->running)
			clk_disable_unprepare(h->clk);
		clk_put(h->clk);
	}
	return 0;
}

static const struct of_device_id hdmi_of_match[] = {
	{ .compatible = "nvt,hdmi_top" },
	{ }
};
MODULE_DEVICE_TABLE(of, hdmi_of_match);

static struct platform_driver hdmi_driver = {
	.probe	= hdmi_probe,
	.remove	= hdmi_remove,
	.driver	= {
		.name = "nvt_hdmi20",
		.of_match_table = hdmi_of_match,
	},
};
module_platform_driver(hdmi_driver);

MODULE_DESCRIPTION("NA51103 HDMI transmitter (open nvt_hdmi20)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.04.00");
