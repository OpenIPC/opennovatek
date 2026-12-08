// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_audio for NA51068 (vendor hdal/kflow_audioio/kflow_audio.ko
 * 1.00.08): the HDAL's audio device /dev/nvt_audev, the codec registry
 * and /proc/videograph/audio. Not NA51103's open_kflow_audio: the
 * NA51068 module has another ABI (no /dev/kflow_audioio, its own ioctls,
 * VG-style audio jobs with codec types) over open_nvt_audio's
 * kdrv_audioio_* (see docs/audio68.md).
 *
 * This file: /dev/nvt_audev's 18 commands with the vendor's numbers,
 * checks and results (AU_DEV_INIT_DSP configures and opens the engine),
 * read()/write() as transfers of the current record channel / playback
 * device, gm_codec_register()/gm_codec_deregister() (a codec module's
 * init is called as the vendor does), au_audio_vg_init()/exit(). The em
 * entities the HDAL's audio jobs run on are au68_vg.c (16-bit PCM; the
 * codec types are not applied).
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "../nvt_audio/au68_ioctl.h"
#include <audioio/au68_codec.h>
#include "au68_vg.h"

static int au_vg_dal_mode;
module_param(au_vg_dal_mode, int, 0444);
MODULE_PARM_DESC(au_vg_dal_mode, "audio vg dal mode (0: set up at load)");

static struct {
	struct mutex lock;
	struct au68_dev_state st;
	int up;
	unsigned int reads, writes, failed;
	struct proc_dir_entry *proc, *au_proc;
	int dbglevel;
} fl;

/* ---- the codec registry ---- */

static struct au68_codec_funs codecs[AU_TYPE_MAX];
static unsigned int codec_en;
static DEFINE_SPINLOCK(codec_lock);	/* codecs[], codec_en */

void gm_codec_register(int type, struct au68_codec_funs *funs)
{
	unsigned long flags;

	if (type <= AU_TYPE_NONE || type >= AU_TYPE_MAX || !funs)
		return;
	spin_lock_irqsave(&codec_lock, flags);
	codecs[type] = *funs;
	codec_en |= 1u << (type - 1);
	spin_unlock_irqrestore(&codec_lock, flags);
	/* the vendor hands init() the record channels and the SSPs in use */
	if (codecs[type].init)
		codecs[type].init(au68_get(AU68_PARM_MAXREC_CH), au68_get(AU68_PARM_SSP_USED));
}
EXPORT_SYMBOL(gm_codec_register);

void gm_codec_deregister(int type)
{
	unsigned long flags;

	if (type <= AU_TYPE_NONE || type >= AU_TYPE_MAX)
		return;
	spin_lock_irqsave(&codec_lock, flags);
	memset(&codecs[type], 0, sizeof(codecs[type]));
	codec_en &= ~(1u << (type - 1));
	spin_unlock_irqrestore(&codec_lock, flags);
}
EXPORT_SYMBOL(gm_codec_deregister);

/*
 * The workers call a codec's functions outside any lock (they sleep):
 * they get a copy and a reference on the module the functions are in. A
 * module that unloads deregisters in its exit, which only runs once no
 * such reference is held; after that try_module_get() fails.
 */
bool au68_codec_get(int type, struct au68_codec_funs *f, struct module **owner)
{
	struct module *m = NULL;
	unsigned long flags, fn;
	bool ok = false;

	*owner = NULL;
	if (type <= AU_TYPE_NONE || type >= AU_TYPE_MAX)
		return false;
	spin_lock_irqsave(&codec_lock, flags);	/* preemption off: __module_address */
	if (codec_en & 1u << (type - 1)) {
		*f = codecs[type];
		fn = (unsigned long)(f->encode ? (void *)f->encode : f->decode ? (void *)f->decode :
				     f->enc_destory ? (void *)f->enc_destory : (void *)f->dec_destory);
		m = fn ? __module_address(fn) : NULL;
		ok = !m || try_module_get(m);
	}
	spin_unlock_irqrestore(&codec_lock, flags);
	if (ok)
		*owner = m;
	return ok;
}

void au68_codec_put(struct module *owner)
{
	module_put(owner);
}

/* ---- /dev/nvt_audev ---- */

static long nvt_audev_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	long ret;

	mutex_lock(&fl.lock);
	ret = au68_dev_ioctl(&fl.st, AU68_FLOW_MAGIC, cmd, (void __user *)arg);
	mutex_unlock(&fl.lock);
	return ret;
}

/* read(): PCM of the current record channel (AU_DEV_SET_RECORD_CH) */
static ssize_t nvt_audev_read(struct file *f, char __user *buf, size_t len, loff_t *pos)
{
	struct au68_xfer x;
	size_t count[AU68_CHAN_MAX] = { 0 };
	struct au68_trigger t = { &x, count, 500, O_NONBLOCK };
	int ch = fl.st.rec_ch, ret;

	if (!fl.st.inited)
		return 0;
	memset(&x, 0, sizeof(x));
	if (ch < 0 || ch >= AU68_CHAN_MAX)
		return -EINVAL;
	x.bitmap = 1u << ch;
	x.length[ch] = len;
	count[ch] = len;
	x.kbuf_ptr = (unsigned int)(uintptr_t)buf;
	ret = kdrv_audioio_trigger(AU68_TRIGGER_RX, &t);
	fl.reads++;
	if (ret < 0) {
		fl.failed++;
		pr_debug("auflow: read data fail er:%d\n", ret);
	}
	return ret;
}

/* write(): PCM for the current playback device (AU_DEV_SET_PLAYBACK_CH) */
static ssize_t nvt_audev_write(struct file *f, const char __user *buf, size_t len, loff_t *pos)
{
	struct au68_xfer x;
	size_t count = len;
	struct au68_trigger t = { &x, &count, 500, O_NONBLOCK };
	int ret;

	if (!fl.st.inited)
		return 0;
	memset(&x, 0, sizeof(x));
	x.ssp_idx = fl.st.pb_ch;
	x.bitmap = fl.st.pb_ch;
	x.buf_size = len;
	x.kbuf_ptr = (unsigned int)(uintptr_t)buf;
	ret = kdrv_audioio_trigger(AU68_TRIGGER_TX, &t);
	fl.writes++;
	if (ret < 0) {
		fl.failed++;
		pr_debug("auflow: write data fail er:%d\n", ret);
	}
	return ret;
}

static const struct file_operations nvt_audev_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= nvt_audev_ioctl,
	.compat_ioctl	= nvt_audev_ioctl,
	.read		= nvt_audev_read,
	.write		= nvt_audev_write,
};

static struct miscdevice nvt_audev_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "nvt_audev",
	.fops	= &nvt_audev_fops,
};

/* ---- /proc/videograph/audio ---- */

static int info_show(struct seq_file *m, void *v)
{
	struct au68_vg_stats vs;
	int t;

	seq_printf(m, "engine %s, record ch %d, playback dev %d\n",
		   fl.st.inited ? "open" : "closed", fl.st.rec_ch, fl.st.pb_ch);
	au68_vg_stats(&vs);
	seq_printf(m, "reads %u writes %u failed %u\n", fl.reads, fl.writes, fl.failed);
	seq_printf(m, "em jobs: grab %u render %u done %u failed %u (old version %u)\n", vs.grab,
		   vs.render, vs.done, vs.failed, vs.dropped);
	seq_puts(m, "codecs:");
	for (t = AU_TYPE_PCM; t < AU_TYPE_MAX; t++)
		if (codec_en & (1u << (t - 1)))
			seq_printf(m, " %d", t);
	seq_puts(m, "\n");
	return 0;
}

/*
 * /proc/audio/au_info, the vendor's audio_proc_vg_info_show() table that
 * open_vpd builds the platform info's audio part from: a row per record
 * channel (In/Out 0, the device a channel belongs to by the devices'
 * channel counts), then one per playback device (1); chip 1 from an SSP
 * id of 7 up on (sticky), group 0, the rate and channel bitmaps, sample
 * size 2 (16 bit), encoder types the registered codecs' bits and PCM;
 * described as the vendor's: a record SSP 4 "ADDA301", else "Record",
 * playback SSP 5 "ADDA301", 6 "HDMI", else "Front-End DAC".
 */
static unsigned int au_rate_bmp(int rate)
{
	switch (rate) {
	case 8000:	return 0x01;
	case 11025:	return 0x02;
	case 16000:	return 0x04;
	case 22050:	return 0x08;
	case 32000:	return 0x10;
	case 44100:	return 0x20;
	case 48000:	return 0x40;
	}
	return 0;
}

static unsigned int au_chan_bmp(int stereo)
{
	return stereo == 0 ? 1 : stereo == 1 ? 2 : 0;
}

#define AU_INFO_ROW "    %3d  %3d   %3d   %3d   %3d       0x%02x       0x%02x     0x%02x    0x%02x %s\n"

static int au_info_show(struct seq_file *m, void *v)
{
	int ssp[AU68_SSP_PORTS], chan[AU68_SSP_PORTS], pb[AU68_SSP_PORTS];
	int rate[AU68_SSP_PORTS], stereo[AU68_SSP_PORTS];
	int used = au68_get(AU68_PARM_SSP_USED), rec = au68_get(AU68_PARM_MAXREC_CH);
	int i, d = 0, lim, chip = 0, n = 0;
	unsigned int enc = codec_en | 1;

	au68_get_arr(AU68_ARR_SSP_IDX, ssp);
	au68_get_arr(AU68_ARR_SSP_CHAN, chan);
	au68_get_arr(AU68_ARR_PB_EN, pb);
	au68_get_arr(AU68_ARR_SAMPLE_RATE, rate);
	au68_get_arr(AU68_ARR_IS_STEREO, stereo);
	used = clamp(used, 0, AU68_SSP_PORTS);
	seq_puts(m, "|[Description]\n");
	seq_puts(m, "|  sample rate bit[6:0]: 8k/16k/22.05k/32k/44.1k/48k\n");
	seq_puts(m, "|  sample size bit[1:0]: 8bit/16bit\n");
	seq_puts(m, "|  channels bit[1:0]: mono/stereo\n");
	seq_puts(m, "|\n");
	seq_puts(m, "|In/Out vch# chip# ssp# Group SampleRate SampleSize Channels EncType Description\n");
	seq_puts(m, "-----------------------------------------------------------------------\n");
	lim = chan[0];
	for (i = 0; used && i < rec; i++) {
		if (lim <= i && d < AU68_SSP_PORTS - 1) {
			d++;
			lim += chan[d];
		}
		d = min(d, used - 1);
		if (ssp[d] >= 7)
			chip = 1;
		seq_printf(m, AU_INFO_ROW, 0, i, chip, ssp[d], 0, au_rate_bmp(rate[d]), 2,
			   au_chan_bmp(stereo[d]), enc, ssp[d] == 4 ? "ADDA301" : "Record");
	}
	chip = 0;
	for (d = 0; d < used; d++) {
		if (!pb[d])
			continue;
		if (ssp[d] >= 7)
			chip = 1;
		seq_printf(m, AU_INFO_ROW, 1, n++, chip, ssp[d], 0, au_rate_bmp(rate[d]), 2,
			   au_chan_bmp(stereo[d]), enc,
			   ssp[d] == 5 ? "ADDA301" : ssp[d] == 6 ? "HDMI" : "Front-End DAC");
	}
	seq_puts(m, "\n");
	return 0;
}

static int dbglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", fl.dbglevel);
	return 0;
}

static int dbglevel_open(struct inode *inode, struct file *file)
{
	return single_open(file, dbglevel_show, NULL);
}

static ssize_t dbglevel_write(struct file *file, const char __user *ubuf, size_t len, loff_t *pos)
{
	int v;

	if (kstrtoint_from_user(ubuf, len, 0, &v) || v < 1 || v > 2)
		return -EINVAL;	/* the vendor's range */
	fl.dbglevel = v;
	return len;
}

static const struct proc_ops dbglevel_ops = {
	.proc_open	= dbglevel_open,
	.proc_read	= seq_read,
	.proc_write	= dbglevel_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

int au_audio_vg_init(void)
{
	int ret;

	mutex_lock(&fl.lock);
	if (fl.up) {
		mutex_unlock(&fl.lock);
		return 0;
	}
	ret = misc_register(&nvt_audev_misc);
	if (ret) {
		mutex_unlock(&fl.lock);
		pr_err("cannot register nvt_audev miscdev on (err=%d)\n", ret);
		return ret;
	}
	ret = au68_vg_init();
	if (ret) {
		misc_deregister(&nvt_audev_misc);
		mutex_unlock(&fl.lock);
		pr_err("auflow: em entities not registered (%d)\n", ret);
		return ret;
	}
	fl.proc = proc_mkdir("videograph/audio", NULL);
	if (fl.proc) {
		proc_create_single("info", 0444, fl.proc, info_show);
		proc_create("dbglevel", 0644, fl.proc, &dbglevel_ops);
	} else {
		pr_warn("auflow: no /proc/videograph (load open_log first)\n");
	}
	/* /proc/audio/au_info: open_vpd's audio platform info */
	fl.au_proc = proc_mkdir("audio", NULL);
	if (fl.au_proc)
		proc_create_single("au_info", 0444, fl.au_proc, au_info_show);
	fl.dbglevel = 1;
	fl.up = 1;
	mutex_unlock(&fl.lock);
	return 0;
}
EXPORT_SYMBOL(au_audio_vg_init);

void au_audio_vg_exit(void)
{
	mutex_lock(&fl.lock);
	if (fl.up) {
		au68_vg_exit();
		if (fl.st.inited)
			kdrv_audioio_close();
		fl.st.inited = 0;
		proc_remove(fl.proc);
		fl.proc = NULL;
		proc_remove(fl.au_proc);
		fl.au_proc = NULL;
		misc_deregister(&nvt_audev_misc);
		fl.up = 0;
	}
	mutex_unlock(&fl.lock);
}
EXPORT_SYMBOL(au_audio_vg_exit);

static int __init kflow_audio68_init(void)
{
	mutex_init(&fl.lock);
	return au_vg_dal_mode ? 0 : au_audio_vg_init();
}

static void __exit kflow_audio68_exit(void)
{
	au_audio_vg_exit();
}

module_init(kflow_audio68_init);
module_exit(kflow_audio68_exit);
MODULE_DESCRIPTION("NA51068 HDAL audio device (open kflow_audio)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.08");
