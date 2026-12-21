// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_audio for NA51068 (vendor hdal/kdrv_audioio/nvt_audio.ko
 * 1.00.14): the audio interfaces' configuration and the engine API that
 * open_kflow_audio and /dev/gm_audev use. Nothing is shared with NA51103's
 * DAI driver: NA51068 records and plays through Faraday FTSSP010 I2S/TDM
 * controllers fed by DMA, run by a ring-buffer engine the vendor carried
 * over from GM8220's audio DSP firmware and now runs on the ARM (see
 * docs/audio68.md: no firmware is loaded, and the DSP at 0xF8800000 is
 * the AI DSP, not used for audio).
 *
 * This file: the vendor's parameters and device-tree rows
 * (audio_in_part / audio_out_part), the configuration arrays and scalar
 * parameters behind kdrv_audioio_set/get with the vendor's numbering and
 * semantics, the channel layout (record channels, playback devices),
 * opening and closing (the SSPs' clocks, the engine), the transfers,
 * /dev/gm_audev and /proc/dsp. The PCM engine (SSP, DMA rings, the poll,
 * live sound) is au68_engine.c.
 */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/rwsem.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "au68_logic.h"
#include "au68_ioctl.h"
#include "au68_engine.h"

/* the vendor's parameters; the device tree's rows replace the arrays */
static int au_dal_mode = 1;
module_param(au_dal_mode, int, 0444);
MODULE_PARM_DESC(au_dal_mode, "audio dal mode (1: open on the HDAL's AU_DEV_INIT_DSP, 0: at load)");
static int dsp_logsz = 0x40000;
module_param(dsp_logsz, int, 0444);
MODULE_PARM_DESC(dsp_logsz, "dsp log sz (accepted)");
static int dbg_en;
module_param(dbg_en, int, 0644);
MODULE_PARM_DESC(dbg_en, "debug messag on");
static int dma_route_sel;
module_param(dma_route_sel, int, 0644);
MODULE_PARM_DESC(dma_route_sel, "dmac route select: 0:16ch  use SSP0, 1:16ch use SSP1");

static int audio_ssp_num[AU68_SSP_PORTS] = { -1, -1, -1, -1 };
static int audio_in_enable[AU68_SSP_PORTS];
static int audio_out_enable[AU68_SSP_PORTS];
static int audio_ssp_chan[AU68_SSP_PORTS];
static int sample_size[AU68_SSP_PORTS];
static int sample_rate[AU68_SSP_PORTS];
static int ssp_clock[AU68_SSP_PORTS];
static int bit_clock[AU68_SSP_PORTS];
static int audio_ssp_master[AU68_SSP_PORTS];
static int audio_nr_enable[AU68_SSP_PORTS];
static int audio_is_stereo[AU68_SSP_PORTS];
static int resample_ratio[AU68_SSP_PORTS] = { 1, 1, 1, 1 };
static uint nr_bitmap[AU68_SSP_PORTS];
module_param_array(audio_ssp_num, int, NULL, 0444);
MODULE_PARM_DESC(audio_ssp_num, "SSP id of each interface (-1: unused)");
module_param_array(audio_in_enable, int, NULL, 0444);
MODULE_PARM_DESC(audio_in_enable, "record on each interface");
module_param_array(audio_out_enable, int, NULL, 0444);
MODULE_PARM_DESC(audio_out_enable, "playback on each interface");
module_param_array(audio_ssp_chan, int, NULL, 0444);
MODULE_PARM_DESC(audio_ssp_chan, "channels (TDM slots) of each interface");
module_param_array(sample_size, int, NULL, 0444);
MODULE_PARM_DESC(sample_size, "sample size of each interface: 8, 16, 32");
module_param_array(sample_rate, int, NULL, 0444);
MODULE_PARM_DESC(sample_rate, "sample rate of each interface");
module_param_array(ssp_clock, int, NULL, 0444);
MODULE_PARM_DESC(ssp_clock, "SSP clock of each interface (Hz)");
module_param_array(bit_clock, int, NULL, 0444);
MODULE_PARM_DESC(bit_clock, "bit clock of each interface (Hz)");
module_param_array(audio_ssp_master, int, NULL, 0444);
MODULE_PARM_DESC(audio_ssp_master, "SSP is master on each interface");
module_param_array(audio_nr_enable, int, NULL, 0444);
MODULE_PARM_DESC(audio_nr_enable, "is noise reduction enable for each ssp interface (accepted)");
module_param_array(audio_is_stereo, int, NULL, 0444);
MODULE_PARM_DESC(audio_is_stereo, "stereo data on each interface");
module_param_array(resample_ratio, int, NULL, 0444);
MODULE_PARM_DESC(resample_ratio, "playback rate / record rate of each interface");
module_param_array(nr_bitmap, uint, NULL, 0444);
MODULE_PARM_DESC(nr_bitmap, "record channel bitmap for each ssp interface with NR (accepted)");

/* the arrays without parameters, with the vendor's defaults */
static int lv_snd_ch[AU68_SSP_PORTS] = { -1, -1, -1, -1 };
static int pb_chmap[AU68_SSP_PORTS] = { -1, -1, -1, -1 };
static int pb_mode[AU68_SSP_PORTS] = { 1, 1, 1, 1 };	/* 1 playback, 0 live sound */
static int gm_log_base[AU68_SSP_PORTS];
static int pb_volume[AU68_SSP_PORTS] = { 50, 50, 50, 50 };

static int *const arr[AU68_ARR_MAX] = {
	[AU68_ARR_SSP_IDX] = audio_ssp_num,
	[AU68_ARR_REC_EN] = audio_in_enable,
	[AU68_ARR_PB_EN] = audio_out_enable,
	[AU68_ARR_SSP_CHAN] = audio_ssp_chan,
	[AU68_ARR_SAMPLE_SZ] = sample_size,
	[AU68_ARR_SAMPLE_RATE] = sample_rate,
	[AU68_ARR_SSP_CLK] = ssp_clock,
	[AU68_ARR_BIT_CLK] = bit_clock,
	[AU68_ARR_IS_MASTER] = audio_ssp_master,
	[AU68_ARR_NR_EN] = audio_nr_enable,
	[AU68_ARR_IS_STEREO] = audio_is_stereo,
	[AU68_ARR_RESAMPLE_RATIO] = resample_ratio,
	[AU68_ARR_LV_SND_CH] = lv_snd_ch,
	[AU68_ARR_PB_CHMAP] = pb_chmap,
	[AU68_ARR_PB_MODE] = pb_mode,
	[AU68_ARR_GM_LOG_BASE] = gm_log_base,
	[AU68_ARR_PB_VOLUME] = pb_volume,
};

/* transfers (read) against kdrv_audioio_close() freeing the rings (write) */
static DECLARE_RWSEM(au_xfer);

static struct {
	struct mutex lock;
	int open;
	struct au68_layout lay;
	struct clk *clk[AU68_SSP_PORTS];
	unsigned int rec_owner;		/* bit per record channel */
	int rec_ch, pb_dev;		/* the "current" ones (REC_CH, PLAY_SSP) */
	int playout_ch[AU68_SSP_PORTS];	/* live sound source per playback device (lv_src_chan) */
	int vol_active;
	unsigned int rec_over, pb_under, refused;
	struct proc_dir_entry *proc;
	struct au68_dev_state gm;	/* /dev/gm_audev */
	struct device *dev;		/* the tree's audio node, for DMA memory */
	struct platform_device *own_pdev;
} au = {
	.vol_active = 1,
	.playout_ch = { -1, -1, -1, -1 },
};

static void au68_conf_get(struct au68_conf *c)
{
	int i;

	for (i = 0; i < AU68_ARR_MAX; i++)
		memcpy(c->a[i], arr[i], sizeof(c->a[i]));
}

/* audio_in_part / audio_out_part, as the vendor reads them at load */
static void au68_parse_dt(void)
{
	struct au68_conf c;
	struct device_node *np;
	u32 in[AU68_SSP_PORTS * AU68_DT_IN_COLS], out[AU68_SSP_PORTS * AU68_DT_OUT_COLS];
	int s, i;

	au68_conf_get(&c);
	np = of_find_node_by_name(NULL, "audio_in_part");
	if (np && !of_property_read_u32_array(np, "ssp", in, ARRAY_SIZE(in)))
		for (s = 0; s < AU68_SSP_PORTS; s++)
			au68_dt_in_row(&c, s, &in[s * AU68_DT_IN_COLS]);
	else
		pr_info("nvt_audio: no audio_in_part ssp rows, the parameters stay\n");
	of_node_put(np);
	np = of_find_node_by_name(NULL, "audio_out_part");
	if (np && !of_property_read_u32_array(np, "ssp", out, ARRAY_SIZE(out)))
		for (s = 0; s < AU68_SSP_PORTS; s++)
			au68_dt_out_row(&c, s, &out[s * AU68_DT_OUT_COLS]);
	of_node_put(np);
	for (i = 0; i < AU68_ARR_MAX; i++)
		memcpy(arr[i], c.a[i], sizeof(c.a[i]));
}

/* ---- the engine API (open_kflow_audio's) ---- */

int kdrv_audioio_open(void)
{
	struct au68_conf c;
	int s, ret;

	mutex_lock(&au.lock);
	if (au.open) {
		mutex_unlock(&au.lock);
		return 0;
	}
	au68_conf_get(&c);
	ret = au68_layout(&c, dma_route_sel, &au.lay);
	if (ret) {
		pr_err("nvt_audio: configuration refused (%d)\n", ret);
		mutex_unlock(&au.lock);
		return -EINVAL;
	}
	dma_route_sel = au.lay.dma_route;
	/*
	 * The vendor's live sound source of each playback device: record
	 * channel 0 when anything records, else the slot's live_sound_ch,
	 * written back to live_sound_ch (the 9th audio_in_part column).
	 */
	for (s = 0; s < AU68_SSP_PORTS; s++)
		au.playout_ch[s] = -1;
	for (s = 0; s < au.lay.pb_dev; s++) {
		int slot = au.lay.pb_slot[s];

		au.playout_ch[s] = au.lay.rec_ch ? 0 : lv_snd_ch[slot];
		lv_snd_ch[slot] = au.playout_ch[s];
	}
	au68e.pb_mode = pb_mode;
	au68e.lv_src = au.playout_ch;
	for (s = 0; s < AU68_SSP_PORTS; s++) {
		const char *name;

		ssp_clock[s] = au68_ssp_clock(audio_ssp_num[s], ssp_clock[s]);
		au.clk[s] = NULL;
		if (!au68_slot_used(&c, s))
			continue;
		name = au68_ssp_clk(audio_ssp_num[s]);
		if (name) {
			struct clk *k = clk_get(NULL, name);

			if (!IS_ERR(k) && !clk_prepare_enable(k))
				au.clk[s] = k;
			else if (!IS_ERR(k))
				clk_put(k);
		}
		pr_info("nvt_audio: slot %d: SSP%d @%#x %s%s, %d ch, %d bit, %d Hz, bclk %d, %s\n",
			s, audio_ssp_num[s], au68_ssp_base(audio_ssp_num[s]),
			audio_in_enable[s] == 1 ? "record " : "",
			audio_out_enable[s] == 1 ? "playback" : "", audio_ssp_chan[s],
			sample_size[s], sample_rate[s], bit_clock[s],
			audio_ssp_master[s] ? "master" : "slave");
	}
	au68_conf_get(&c);	/* with the SSP clocks as used */
	ret = au.dev ? au68_engine_start(au.dev, &c, &au.lay) : -ENODEV;
	if (ret) {
		pr_err("nvt_audio: the engine does not start (%d)\n", ret);
		au68_engine_stop();
		for (s = 0; s < AU68_SSP_PORTS; s++)
			if (au.clk[s]) {
				clk_disable_unprepare(au.clk[s]);
				clk_put(au.clk[s]);
				au.clk[s] = NULL;
			}
		mutex_unlock(&au.lock);
		return ret;
	}
	au.rec_owner = 0;
	au.rec_ch = au.pb_dev = 0;
	au.open = 1;
	pr_info("nvt_audio: %d SSPs, %d record channels, %d playback devices, route %d\n",
		au.lay.ssp_used, au.lay.rec_ch, au.lay.pb_dev, dma_route_sel);
	mutex_unlock(&au.lock);
	return 0;
}
EXPORT_SYMBOL(kdrv_audioio_open);

void kdrv_audioio_close(void)
{
	int s;

	mutex_lock(&au.lock);
	if (au.open) {
		/* no new transfer; those under way return, then the rings go */
		au.open = 0;
		au68_engine_halt();
		down_write(&au_xfer);
		au68_engine_stop();
		up_write(&au_xfer);
	}
	for (s = 0; s < AU68_SSP_PORTS; s++)
		if (au.clk[s]) {
			clk_disable_unprepare(au.clk[s]);
			clk_put(au.clk[s]);
			au.clk[s] = NULL;
		}
	au.open = 0;
	mutex_unlock(&au.lock);
}
EXPORT_SYMBOL(kdrv_audioio_close);

static int pb_slot_of(int dev)
{
	return dev >= 0 && dev < au.lay.pb_dev ? au.lay.pb_slot[dev] : -1;
}

static void au68_set_param(int param, int v)
{
	switch (param) {
	case AU68_PARM_REC_OWNER:	/* the current record channel's owner */
		if (au.rec_ch >= 0 && au.rec_ch < 32)
			au.rec_owner = (au.rec_owner & ~(1u << au.rec_ch)) | (!!v << au.rec_ch);
		break;
	case AU68_PARM_PB_OWNER:	/* bit 0: 1 an application writes, live sound stops */
		au68_engine_own(au.pb_dev, v & 1);
		break;
	case AU68_PARM_PLAY_MODE:	/* playing slots only, as the vendor */
		if (pb_slot_of(au.pb_dev) >= 0)
			pb_mode[au.pb_dev] = v;
		break;
	case AU68_PARM_REC_CH:
		au.rec_ch = v;
		break;
	case AU68_PARM_PLAY_SSP:
		au.pb_dev = v;
		break;
	case AU68_PARM_PLAYOUT_CH:
		/*
		 * The vendor's lv_src_chan and the slot's live_sound_ch; it
		 * checks no range (its engine would index past its tables):
		 * here a channel that is not recorded is refused.
		 */
		if (pb_slot_of(au.pb_dev) < 0)
			break;
		if (!au.open || v < 0 || v >= au.lay.rec_ch) {
			pr_info("nvt_audio: set: live sound source %d is not a record channel\n", v);
			break;
		}
		WRITE_ONCE(au.playout_ch[au.pb_dev], v);
		lv_snd_ch[pb_slot_of(au.pb_dev)] = v;
		break;
	case AU68_PARM_DRV_DBG:
		dbg_en = v;
		break;
	case AU68_PARM_PB_VOLUME_ACTIVE:
		au.vol_active = v;
		break;
	default:
		pr_info("nvt_audio: set: parameter %d not settable\n", param);
	}
}

static void au68_dump(void)
{
	int s;

	for (s = 0; s < AU68_SSP_PORTS; s++)
		pr_info("nvt_audio: slot %d SSP %d rec %d pb %d ch %d ss %d sr %d sspclk %d bclk %d mst %d\n",
			s, audio_ssp_num[s], audio_in_enable[s], audio_out_enable[s],
			audio_ssp_chan[s], sample_size[s], sample_rate[s], ssp_clock[s],
			bit_clock[s], audio_ssp_master[s]);
}

static int au68_get_param(int param)
{
	switch (param) {
	case AU68_PARM_BUF_NUM:
		return AU68_PERIODS;
	case AU68_PARM_BUF_SZ: {
		int s = au.lay.rec_ch ? au.lay.rec_slot[0] : 0;

		return au68_period_bytes(au.open ? sample_rate[s] : 0);
	}
	case AU68_PARM_DMA_ROUTE_SEL:
		return dma_route_sel;
	case AU68_PARM_SSP_USED:
		return au.open ? au.lay.ssp_used : 0;
	case AU68_PARM_MAXREC_CH:
		return au.open ? au.lay.rec_ch : 0;
	case AU68_PARM_REC_OWNER:
		return au.rec_ch >= 0 && au.rec_ch < 32 ? !!(au.rec_owner & (1u << au.rec_ch)) : 0;
	case AU68_PARM_MAXPB_CH:
		return au.open ? au.lay.pb_dev : 0;
	case AU68_PARM_PB_OWNER:
		return au.open ? au68_engine_owner(au.pb_dev) : 0;
	case AU68_PARM_PLAY_MODE:
		return au.pb_dev >= 0 && au.pb_dev < AU68_SSP_PORTS ? pb_mode[au.pb_dev] : 0;
	case AU68_PARM_PLAYOUT_CH:
		return pb_slot_of(au.pb_dev) >= 0 ? au.playout_ch[au.pb_dev] : 0;
	case AU68_PARM_ADC_CH:
		return au.lay.adc_ch;
	case AU68_PARM_DAC_CH:
		return au.lay.dac_ch;
	case AU68_PARM_REC_OVERCNT:
		return au.rec_ch >= 0 && au.rec_ch < au68e.nrx ? au68e.rx[au.rec_ch].overrun : 0;
	case AU68_PARM_PB_UNDERCNT:
		return au.pb_dev >= 0 && au.pb_dev < au68e.ntx ? au68e.tx[au.pb_dev].pb.underrun : 0;
	case AU68_PARM_DRV_DBG:
		return dbg_en;
	case AU68_PARM_SSP_DUMP:
		au68_dump();
		return 0;
	case AU68_PARM_PB_VOLUME_ACTIVE:
		return au.vol_active;
	}
	return 0;
}

int kdrv_audioio_set(int type, struct au68_cfg *cfg)
{
	if (!cfg)
		return -EINVAL;
	mutex_lock(&au.lock);
	if (type == AU68_CFG_NORMAL) {
		au68_set_param(cfg->param, cfg->value);
	} else if (type == AU68_CFG_ARRAY && cfg->p_array && cfg->param_array >= 0 &&
		   cfg->param_array < AU68_ARR_MAX) {
		size_t n = min_t(size_t, cfg->len > 0 ? cfg->len : 0, sizeof(int) * AU68_SSP_PORTS);

		memcpy(arr[cfg->param_array], cfg->p_array, n);
	}
	mutex_unlock(&au.lock);
	return 0;
}
EXPORT_SYMBOL(kdrv_audioio_set);

int kdrv_audioio_get(int type, struct au68_cfg *cfg)
{
	int ret = 0;

	if (!cfg)
		return -EINVAL;
	mutex_lock(&au.lock);
	if (type == AU68_CFG_NORMAL)
		ret = au68_get_param(cfg->param);
	else if (type == AU68_CFG_ARRAY)
		/* the vendor hands out its own array */
		cfg->p_array = cfg->param_array >= 0 && cfg->param_array < AU68_ARR_MAX ?
			       arr[cfg->param_array] : NULL;
	mutex_unlock(&au.lock);
	return ret;
}
EXPORT_SYMBOL(kdrv_audioio_get);

static int au68_trigger(int type, struct au68_trigger *t)
{
	struct au68_xfer *x;
	int nonblock, ret;

	x = t->ctrl;
	nonblock = !!(t->f_flags & O_NONBLOCK);
	if (type == AU68_TRIGGER_RX)
		return au68_engine_read(x, t->timeout_ms, nonblock);
	if (type == AU68_TRIGGER_TX) {
		/* the device is in bitmap; *count bytes from buf_pos[device] */
		int dev = x->bitmap, vol = 50;
		unsigned long src;
		size_t len = t->count ? *t->count : x->buf_size;

		if (dev < 0 || dev >= au68e.ntx || dev >= AU68_CHAN_MAX)
			return -EINVAL;
		if (au.vol_active)
			vol = pb_volume[dev];
		src = x->kbuf_ptr + x->buf_pos[dev];
		ret = au68_engine_write(dev, (const void *)src, src, src < PAGE_OFFSET, len,
					t->timeout_ms, nonblock, vol);
		if (ret > 0)
			x->buf_pos[dev] += ret;
		return ret;
	}
	au.refused++;
	return -EINVAL;
}

/* a transfer holds au_xfer (read) throughout: close waits for it */
int kdrv_audioio_trigger(int type, struct au68_trigger *t)
{
	int ret = -ENODEV;

	if (!t || !t->ctrl)
		return -EINVAL;
	down_read(&au_xfer);
	if (au.open)
		ret = au68_trigger(type, t);
	up_read(&au_xfer);
	return ret;
}
EXPORT_SYMBOL(kdrv_audioio_trigger);

/*
 * For open_kflow_audio's em entities: record device dev (the dev-th
 * recording slot) is record channels first .. first + count - 1.
 * Returns count, or -ENODEV.
 */
int nvt_audio68_rec_dev(int dev, int *first)
{
	int i, n = 0, d = -1, prev = -1;

	if (!au.open)
		return -ENODEV;
	for (i = 0; i < au.lay.rec_ch; i++) {
		if (au.lay.rec_slot[i] != prev) {
			prev = au.lay.rec_slot[i];
			d++;
			if (d == dev)
				*first = i;
		}
		if (d == dev)
			n++;
	}
	return n ? n : -ENODEV;
}
EXPORT_SYMBOL(nvt_audio68_rec_dev);

/*
 * AU68_PARM_SSP_USED without au.lock: open_kflow_audio's putjob runs
 * under em's spinlock and must not sleep on the mutex
 */
int nvt_audio68_ssp_used(void)
{
	return READ_ONCE(au.open) ? READ_ONCE(au.lay.ssp_used) : 0;
}
EXPORT_SYMBOL(nvt_audio68_ssp_used);

/* ---- /dev/gm_audev ---- */

static long gm_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	return au68_dev_ioctl(&au.gm, AU68_GM_MAGIC, cmd, (void __user *)arg);
}

static ssize_t gm_read(struct file *f, char __user *buf, size_t len, loff_t *pos)
{
	struct au68_xfer x;
	size_t count[AU68_CHAN_MAX] = { 0 };
	struct au68_trigger t = { &x, count, 500, O_NONBLOCK };

	if (!au.gm.inited)
		return 0;
	memset(&x, 0, sizeof(x));
	if (au.gm.rec_ch >= 0 && au.gm.rec_ch < AU68_CHAN_MAX) {
		x.bitmap = 1u << au.gm.rec_ch;
		count[au.gm.rec_ch] = len;
		x.length[au.gm.rec_ch] = len;
	}
	x.kbuf_ptr = (unsigned int)(uintptr_t)buf;
	return kdrv_audioio_trigger(AU68_TRIGGER_RX, &t);
}

static ssize_t gm_write(struct file *f, const char __user *buf, size_t len, loff_t *pos)
{
	struct au68_xfer x;
	size_t count = len;
	struct au68_trigger t = { &x, &count, 500, O_NONBLOCK };

	if (!au.gm.inited)
		return 0;
	memset(&x, 0, sizeof(x));
	x.ssp_idx = au.gm.pb_ch;
	x.bitmap = au.gm.pb_ch;
	x.kbuf_ptr = (unsigned int)(uintptr_t)buf;
	return kdrv_audioio_trigger(AU68_TRIGGER_TX, &t);
}

static const struct file_operations gm_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= gm_ioctl,
	.compat_ioctl	= gm_ioctl,
	.read		= gm_read,
	.write		= gm_write,
};

static struct miscdevice gm_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "gm_audev",
	.fops	= &gm_fops,
};

/* ---- /proc/dsp ---- */

static int ssp_status_show(struct seq_file *m, void *v)
{
	int s, i;

	mutex_lock(&au.lock);
	seq_printf(m, "open %d, route %d, au_dal_mode %d, engine %s\n", au.open,
		   dma_route_sel, au_dal_mode, au68e.running ? "running" : "stopped");
	for (s = 0; s < AU68_SSP_PORTS; s++) {
		seq_printf(m, "slot %d: SSP %d base 0x%08x rec %d pb %d ch %d size %d rate %d "
			   "sspclk %d bclk %d master %d stereo %d ratio %d lv %d\n", s,
			   audio_ssp_num[s], au68_ssp_base(audio_ssp_num[s]), audio_in_enable[s],
			   audio_out_enable[s], audio_ssp_chan[s], sample_size[s], sample_rate[s],
			   ssp_clock[s], bit_clock[s], audio_ssp_master[s], audio_is_stereo[s],
			   resample_ratio[s], lv_snd_ch[s]);
	}
	if (au.open) {
		seq_printf(m, "record channels %d (period %d bytes x %d):", au.lay.rec_ch,
			   au68_get_param(AU68_PARM_BUF_SZ), AU68_PERIODS);
		for (i = 0; i < au.lay.rec_ch; i++)
			seq_printf(m, " %d=s%d.%d", i, au.lay.rec_slot[i], au.lay.rec_tdm[i]);
		seq_printf(m, "\nplayback devices %d:", au.lay.pb_dev);
		for (i = 0; i < au.lay.pb_dev; i++)
			seq_printf(m, " %d=s%d@%dHz", i, au.lay.pb_slot[i],
				   sample_rate[au.lay.pb_slot[i]] *
				   max(resample_ratio[au.lay.pb_slot[i]], 1));
		seq_puts(m, "\n");
		for (i = 0; i < au68e.nrx; i++)
			seq_printf(m, "rec %d: SSP%d TDM %d, FTDMAC020 #%d ch %d req %d, ring %u, "
				   "recorded %llu read %llu overruns %u\n", i,
				   au68e.slot_ssp[au68e.rx[i].slot], au68e.rx[i].tdm, au68e.rx[i].dmac,
				   au68e.rx[i].dch, au68e.rx[i].req, au68e.rx[i].ring,
				   au68e.rx[i].wr, au68e.rx[i].rd, au68e.rx[i].overrun);
		for (i = 0; i < au68e.ntx; i++) {
			struct au68_tx *t = &au68e.tx[i];
			int src = au.playout_ch[i];

			seq_printf(m, "play %d: SSP%d x%d %s, FTDMAC030 ch %d req %d, ring %u, "
				   "period %llu, written %llu, owner %d, underruns %u\n", i,
				   au68e.slot_ssp[t->slot], t->ratio,
				   t->och > 1 ? "stereo L=R" : "mono", t->dch, t->req, t->ring,
				   t->pb.cons, t->pb.filled, t->pb.owner, t->pb.underrun);
			seq_printf(m, "play %d: mode %d (%s), live source %d", i, pb_mode[i],
				   pb_mode[i] ? "playback" : "live sound", src);
			if (t->pb.lv.src >= 0 && t->pb.lv.src < au68e.nrx)
				seq_printf(m, ", live from %d, delay %d periods",
					   t->pb.lv.src, au68_live_delay(&t->pb.lv, (u32)t->pb.cons,
						   au68e.rx[t->pb.lv.src].wr_per));
			seq_printf(m, ", live periods %u, resyncs %u, played %u, gaps %u, stall %u\n",
				   t->pb.lv.periods, t->pb.lv.resyncs, t->pb.lv.played,
				   t->pb.lv.gaps, t->pb.stall);
		}
	}
	mutex_unlock(&au.lock);
	return 0;
}

static int int_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", *(int *)m->private);
	return 0;
}

static int int_open(struct inode *inode, struct file *file)
{
	return single_open(file, int_show, PDE_DATA(inode));
}

static ssize_t int_write(struct file *file, const char __user *ubuf, size_t len, loff_t *pos)
{
	int *p = ((struct seq_file *)file->private_data)->private, v;

	if (kstrtoint_from_user(ubuf, len, 0, &v))
		return -EINVAL;
	mutex_lock(&au.lock);
	*p = v;
	mutex_unlock(&au.lock);
	return len;
}

static const struct proc_ops int_ops = {
	.proc_open	= int_open,
	.proc_read	= seq_read,
	.proc_write	= int_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

/*
 * /proc/dsp/dsp_playmode and dsp_playch, as the vendor's: the current
 * playback device's PLAY_MODE (0 live sound, 1 playback) and live sound
 * source (PLAYOUT_CH); writes take 0..1 and 0..15.
 */
static int play_show(struct seq_file *m, void *v)
{
	struct au68_cfg c = { .param = (int)(uintptr_t)m->private };
	int val = kdrv_audioio_get(AU68_CFG_NORMAL, &c);

	if (c.param == AU68_PARM_PLAY_MODE)
		seq_printf(m, "current play mode = %d\n", val);
	else
		seq_printf(m, "current play ch = %d\n", val);
	return 0;
}

static int play_open(struct inode *inode, struct file *file)
{
	return single_open(file, play_show, PDE_DATA(inode));
}

static ssize_t play_write(struct file *file, const char __user *ubuf, size_t len, loff_t *pos)
{
	struct au68_cfg c = {
		.param = (int)(uintptr_t)((struct seq_file *)file->private_data)->private,
	};
	unsigned int v;

	if (kstrtouint_from_user(ubuf, len, 0, &v))
		return -EINVAL;
	if (v > (c.param == AU68_PARM_PLAY_MODE ? 1 : 15)) {
		if (c.param == AU68_PARM_PLAY_MODE)
			pr_info("[DSP] fail to set play mode. 0:LV_SOUND_MODE 1:PLACKBACK_MODE\n");
		else
			pr_info("[DSP] fail to set play ch. range is 0~15\n");
		return len;
	}
	c.value = v;
	kdrv_audioio_set(AU68_CFG_NORMAL, &c);
	return len;
}

static const struct proc_ops play_ops = {
	.proc_open	= play_open,
	.proc_read	= seq_read,
	.proc_write	= play_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static void au68_proc_init(void)
{
	au.proc = proc_mkdir("dsp", NULL);
	if (!au.proc)
		return;
	proc_create_single("dsp_dump_ssp_status", 0444, au.proc, ssp_status_show);
	proc_create_data("dsp_playch", 0644, au.proc, &play_ops, (void *)AU68_PARM_PLAYOUT_CH);
	proc_create_data("dsp_playmode", 0644, au.proc, &play_ops, (void *)AU68_PARM_PLAY_MODE);
	proc_create_data("dsp_drv_dbg", 0644, au.proc, &int_ops, &dbg_en);
	proc_create_data("playback_volume_active", 0644, au.proc, &int_ops, &au.vol_active);
}

static int au68_probe(struct platform_device *pdev)
{
	dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	au.dev = &pdev->dev;
	return 0;
}

static int au68_remove(struct platform_device *pdev)
{
	return 0;
}

static const struct of_device_id au68_of_match[] = {
	{ .compatible = "nvt,nvt_audio" },
	{ }
};
MODULE_DEVICE_TABLE(of, au68_of_match);

static struct platform_driver au68_driver = {
	.probe	= au68_probe,
	.remove	= au68_remove,
	.driver	= {
		.name = "nvt_audio",
		.of_match_table = au68_of_match,
	},
};

static int __init nvt_audio68_init(void)
{
	int ret;

	mutex_init(&au.lock);
	au68_engine_init();
	ret = platform_driver_register(&au68_driver);
	if (ret)
		return ret;
	if (!au.dev) {		/* no "nvt,nvt_audio" node: a device of our own */
		au.own_pdev = platform_device_register_simple("nvt_audio", -1, NULL, 0);
		if (IS_ERR(au.own_pdev))
			au.own_pdev = NULL;
	}
	au68_parse_dt();
	ret = misc_register(&gm_misc);
	if (ret) {
		pr_err("nvt_audio: cannot register gm_audev (%d)\n", ret);
		if (au.own_pdev)
			platform_device_unregister(au.own_pdev);
		platform_driver_unregister(&au68_driver);
		return ret;
	}
	au68_proc_init();
	if (!au_dal_mode) {
		ret = kdrv_audioio_open();
		if (ret)
			pr_warn("nvt_audio: not opened at load (%d)\n", ret);
		else
			au.gm.inited = 1;
	}
	pr_info("nvt_audio: open_nvt_audio (NA51068), %s\n",
		au_dal_mode ? "waiting for the HDAL's set-up" : "configured at load");
	return 0;
}

static void __exit nvt_audio68_exit(void)
{
	kdrv_audioio_close();
	au68_engine_exit();
	proc_remove(au.proc);
	misc_deregister(&gm_misc);
	if (au.own_pdev)
		platform_device_unregister(au.own_pdev);
	platform_driver_unregister(&au68_driver);
}

module_init(nvt_audio68_init);
module_exit(nvt_audio68_exit);
MODULE_DESCRIPTION("NA51068 audio configuration and engine API (open nvt_audio)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.14");
