// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_audio: the NA51103 audio interfaces ("nvt,nvt_dai", five DAI
 * windows: 0xf0850000, 0xf0860000, 0xf0220000, 0xf0230000 and the HDMI
 * audio port 0xf0870000) as record/playback engines for open_kflow_audio.
 * Interface: include/audioio/kdrv_audioio.h; registers: docs/audio.md.
 *
 * Each DAI has a record path (multi-channel DMA, one buffer plane per TDM
 * slot), a playback path (TX1 DMA), the TX loopback record (TXLB DMA, the
 * vendor's engines 0x6010 + DAI 0..3) and, ours only, a second playback
 * path on TX2 (engine 0x7010 + DAI) heard through the TX mixer. A path
 * keeps a queue of buffers;
 * the address registers hold the next one while the DMA fills or plays the
 * current. Enabling the DMA makes it take the programmed buffer; at each
 * "done" interrupt the current one is finished (its owner's callback runs)
 * and the DMA has taken the next, so the driver programs the one after.
 * With nothing programmed when a buffer finishes, the path stops and counts
 * an over/underrun; the next trigger starts it again. Done events come from
 * INTSTATUS (TX1 bit 0, TX2 bit 1, RX bit 2), from INTSTATUS2 (TXLB bit 0)
 * and from INTSTATUS3, whose bit 0 is TX1 and bits 1..20 the record
 * channels (the vendor ISR's mapping).
 *
 * Configuration comes from the module parameters, overridden by the
 * device tree's audio_i2s_part (as the vendor module does).
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include "dai_logic.h"

#define NDAI	KDRV_AUDIO_MAX_DAI

static int kdrv_audioio_debug_level = 1;
module_param(kdrv_audioio_debug_level, int, 0644);
MODULE_PARM_DESC(kdrv_audioio_debug_level, "Debug message level");

static int audio_i2s_mclk[NDAI];
static int audio_i2s_dataorder_type[NDAI];
static int audio_is_stereo[NDAI];
static int audio_i2s_master[NDAI] = { 1, 1, 1, 1, 1 };
static unsigned int audio_bit_clock[NDAI];
static unsigned int audio_sample_rate[NDAI] = { 8000, 8000, 8000, 8000, 48000 };
static unsigned int audio_sample_size[NDAI] = { 16, 16, 16, 16, 16 };
static int audio_tdm_chan[NDAI] = { 2, 2, 2, 2, 2 };
static int audio_enable[NDAI];
static int audio_i2s_num[NDAI] = { 0, 1, 2, 3, 4 };
module_param_array(audio_i2s_mclk, int, NULL, 0444);
MODULE_PARM_DESC(audio_i2s_mclk, "mclk rate of for each ssp interface");
module_param_array(audio_i2s_dataorder_type, int, NULL, 0444);
MODULE_PARM_DESC(audio_i2s_dataorder_type, "i2s TDM Data order type");
module_param_array(audio_is_stereo, int, NULL, 0444);
MODULE_PARM_DESC(audio_is_stereo, "is stereo on for each ssp interface");
module_param_array(audio_i2s_master, int, NULL, 0444);
MODULE_PARM_DESC(audio_i2s_master, "dsp ssp_x is master/slave");
module_param_array(audio_bit_clock, uint, NULL, 0444);
MODULE_PARM_DESC(audio_bit_clock, "bit clock for each ssp interface");
module_param_array(audio_sample_rate, uint, NULL, 0444);
MODULE_PARM_DESC(audio_sample_rate, "sample rate of for each ssp interface");
module_param_array(audio_sample_size, uint, NULL, 0444);
MODULE_PARM_DESC(audio_sample_size, "sample size of for each ssp interface");
module_param_array(audio_tdm_chan, int, NULL, 0444);
MODULE_PARM_DESC(audio_tdm_chan, "ssp channel count for each ssp interface");
module_param_array(audio_enable, int, NULL, 0444);
MODULE_PARM_DESC(audio_enable, "is record enable for each ssp interface");
module_param_array(audio_i2s_num, int, NULL, 0444);
MODULE_PARM_DESC(audio_i2s_num, "SSP index for each dsp interface");

#define au_err(fmt, ...) do { \
	if (kdrv_audioio_debug_level >= 1) \
		pr_err("nvt_audio: " fmt, ##__VA_ARGS__); \
} while (0)
#define au_dbg(fmt, ...) do { \
	if (kdrv_audioio_debug_level >= 6) \
		pr_info("nvt_audio: " fmt, ##__VA_ARGS__); \
} while (0)

/* how long the TXLB start waits for its load and its stop for each bit, in us */
#define DAI_TXLB_POLL_US	10000

struct dai_path {
	bool open;
	bool running;
	struct dai_queue dq;
	unsigned int xrun;		/* over/underruns */
	unsigned int done;		/* buffers completed */
};

struct dai {
	int id;
	bool present;			/* window mapped */
	void __iomem *base;
	int irq;
	struct clk *clk;
	char clk_name[24];		/* the board tree's: its window's address, ".dai", 2..5 */
	bool clk_on;
	bool active;			/* a path is open: registers usable */
	struct dai_cfg cfg;
	spinlock_t lock;		/* registers, paths */
	struct dai_path path[KDRV_AUDIO_PATHS];	/* RX, TX, TXLB, TX2 */
	unsigned int rx_planes;		/* planes of the running record */
};

static struct dai dais[NDAI];
static DEFINE_MUTEX(open_lock);
static struct platform_device *au_pdev;
static struct proc_dir_entry *au_proc;

static u32 rd(struct dai *d, u32 off)
{
	return readl(d->base + off);
}

static void wr(struct dai *d, u32 off, u32 v)
{
	writel(v, d->base + off);
}

static void rmw(struct dai *d, u32 off, u32 clr, u32 set)
{
	wr(d, off, (rd(d, off) & ~clr) | set);
}

static struct dai *handle_dai(unsigned int h, struct dai_path **pp)
{
	unsigned int n = KDRV_AUDIO_HANDLE_DAI(h), p = KDRV_AUDIO_HANDLE_PATH(h);

	if (n >= NDAI || p >= KDRV_AUDIO_PATHS || !dais[n].present)
		return NULL;
	if (pp)
		*pp = &dais[n].path[p];
	return &dais[n];
}

static bool dai_any_open(struct dai *d)
{
	unsigned int p;

	for (p = 0; p < KDRV_AUDIO_PATHS; p++)
		if (d->path[p].open)
			return true;
	return false;
}

/* poll until (reg & mask) == want, up to DAI_TXLB_POLL_US; 0 or -1 */
static int dai_poll(struct dai *d, u32 off, u32 mask, u32 want)
{
	unsigned int us;

	for (us = 0; us < DAI_TXLB_POLL_US; us++) {
		if ((rd(d, off) & mask) == want)
			return 0;
		udelay(1);
	}
	return (rd(d, off) & mask) == want ? 0 : -1;
}

/* ---- configuration ---- */

static void dai_load_params(void)
{
	int n;

	for (n = 0; n < NDAI; n++) {
		struct dai_cfg *c = &dais[n].cfg;

		c->enable = audio_enable[n];
		c->i2s_num = audio_i2s_num[n];
		c->tdm_chan = audio_tdm_chan[n];
		c->stereo = audio_is_stereo[n];
		c->width = audio_sample_size[n];
		c->rate = audio_sample_rate[n];
		c->bit_clock = audio_bit_clock[n];
		c->master = audio_i2s_master[n];
		c->data_order = audio_i2s_dataorder_type[n];
		c->mclk = audio_i2s_mclk[n];
	}
}

/* audio_i2s_part { i2s = < 8 or 9 cells per DAI x 5 >; } */
static void dai_load_dt(void)
{
	struct device_node *np = of_find_node_by_name(NULL, "audio_i2s_part");
	u32 cells[NDAI * 9];
	int cnt, per, n;

	if (!np)
		return;
	cnt = of_property_count_u32_elems(np, "i2s");
	if (cnt != NDAI * 8 && cnt != NDAI * 9) {
		au_err("audio_i2s_part/i2s has %d cells, want %d or %d\n", cnt, NDAI * 8, NDAI * 9);
		goto out;
	}
	if (of_property_read_u32_array(np, "i2s", cells, cnt))
		goto out;
	per = cnt / NDAI;
	for (n = 0; n < NDAI; n++)
		dai_cfg_from_tuple(&dais[n].cfg, cells + n * per, per);
out:
	of_node_put(np);
}

static void dai_clk_on(struct dai *d)
{
	if (d->clk_on || IS_ERR_OR_NULL(d->clk))
		return;
	if (!clk_prepare_enable(d->clk))
		d->clk_on = true;
}

static void dai_clk_off(struct dai *d)
{
	if (!d->clk_on)
		return;
	clk_disable_unprepare(d->clk);
	d->clk_on = false;
}

/* program the whole configuration; the DAI must be idle */
static void dai_apply_cfg(struct dai *d)
{
	const struct dai_cfg *c = &d->cfg;
	u32 fmt = dai_fmt_field(c);

	if (dai_cfg_check(d->id, c)) {
		au_err("dai%d: bad configuration (%u ch, %u bit, %u Hz, ratio %u)\n", d->id,
		       c->tdm_chan, c->width, c->rate, dai_cfg_ratio(c));
		return;
	}
	if (c->master && !IS_ERR_OR_NULL(d->clk))
		clk_set_rate(d->clk, c->mclk ? c->mclk : c->rate * 256);
	rmw(d, DAI_CONFIG, 0, CONFIG_I2S_EN | (d->id == 4 ? 0 : CONFIG_OPEN_BITS));
	wr(d, DAI_I2SCONFIG, dai_i2s_reg(rd(d, DAI_I2SCONFIG), c));
	rmw(d, DAI_TXFMT, 0xffff, fmt);
	wr(d, DAI_RXFMT, fmt);
}

/* ---- the queue in the hardware ---- */

static void dai_program(struct dai *d, unsigned int p, const struct kdrv_audio_trigger *t)
{
	if (p == KDRV_AUDIO_PATH_RX) {
		unsigned int k, n = d->rx_planes, plane = t->buf.size / n;


		for (k = 0; k < n; k++) {
			u32 dma = DAI_RXM_ADDR(DAI_RX_SLOT_CH(k));

			wr(d, dma, t->buf.addr_pa + k * plane);
			wr(d, dma + DMA_ADDR_HI, 0);
			wr(d, dma + DMA_SIZE, (plane / 4) & DAI_DMA_SIZE_MAX);
		}
	} else {
		u32 dma = dai_path_dma(d->id, p);

		wr(d, dma, t->buf.addr_pa);
		wr(d, dma + DMA_ADDR_HI, 0);
		wr(d, dma + DMA_SIZE, (t->buf.size / 4) & DAI_DMA_SIZE_MAX);
	}
	d->path[p].dq.nxt_valid = 1;
}

static void dai_program_next(struct dai *d, unsigned int p)
{
	struct kdrv_audio_trigger *t = dq_next_to_program(&d->path[p].dq);

	if (t)
		dai_program(d, p, t);
}

static void dai_halt(struct dai *d, unsigned int p);

/*
 * The TX loopback record starts as the vendor's aud_record_txlb(): the
 * first buffer programmed, INTSTATUS2 cleared, its load interrupt off,
 * the DMA enabled; once it has taken the buffer (the raw load bit) the
 * second goes in, the done interrupt on, then the loopback itself.
 */
static int dai_start_txlb(struct dai *d)
{
	struct dai_path *pa = &d->path[KDRV_AUDIO_PATH_TXLB];

	if (rd(d, DAI_CTRL) & CTRL_TXLB_DMA) {
		au_err("dai%d: txlb busy\n", d->id);
		return -66;
	}
	if (dai_txlb_ratio_mismatch(rd(d, DAI_CONFIG), rd(d, DAI_I2SCONFIG)))
		au_err("dai%d: I2S CKRatio Not Match\n", d->id);
	pa->dq.cur_valid = 0;
	pa->dq.nxt_valid = 0;
	dai_program_next(d, KDRV_AUDIO_PATH_TXLB);
	wr(d, DAI_INT_STS1, STS1_LB_ALL);
	rmw(d, DAI_INT_EN1, STS1_LB_LOAD, 0);
	pa->running = true;
	rmw(d, DAI_CTRL, 0, CTRL_DAI_EN | CTRL_TXLB_DMA);
	if (dai_poll(d, DAI_INT_STS1, STS1_LB_LOAD, STS1_LB_LOAD)) {
		/* the DMA never took the buffer: off again, the path stopped */
		au_err("dai%d: txlb polling dma load done timeout\n", d->id);
		dai_halt(d, KDRV_AUDIO_PATH_TXLB);
		return -ETIMEDOUT;
	}
	wr(d, DAI_INT_STS1, STS1_LB_LOAD);
	pa->dq.nxt_valid = 0;
	pa->dq.cur_valid = 1;
	dai_program_next(d, KDRV_AUDIO_PATH_TXLB);
	rmw(d, DAI_INT_EN1, 0, STS1_LB_DONE);
	rmw(d, DAI_CTRL, 0, CTRL_TXLB_EN);
	return 0;
}

static int dai_start(struct dai *d, unsigned int p)
{
	struct dai_path *pa = &d->path[p];

	switch (p) {
	case KDRV_AUDIO_PATH_TXLB:
		return dai_start_txlb(d);
	case KDRV_AUDIO_PATH_RX:
		d->rx_planes = dai_rx_planes(&d->cfg);
		rmw(d, DAI_CH_EN_DONE, CH_RX_BITS, CH_RX_MASK(d->rx_planes));
		rmw(d, DAI_INT_EN0, 0, STS0_RX_DONE);
		break;
	case KDRV_AUDIO_PATH_TX:
		rmw(d, DAI_CH_EN_DONE, 0, CH_TX1);
		rmw(d, DAI_INT_EN0, 0, STS0_TX_DONE(0));
		break;
	case KDRV_AUDIO_PATH_TX2:
		/* TX2's format in FMTCFG0 [31:16]; the mixer makes it heard (INFERRED) */
		rmw(d, DAI_TXFMT, 0xffff0000u, dai_fmt_field(&d->cfg) << 16);
		rmw(d, DAI_CONFIG, 0, CONFIG_TX_MIXER);
		rmw(d, DAI_INT_EN0, 0, STS0_TX_DONE(1));
		break;
	}
	pa->dq.cur_valid = 0;
	pa->dq.nxt_valid = 0;
	dai_program_next(d, p);
	pa->running = true;
	/* enabling the DMA makes it take the programmed buffer */
	rmw(d, DAI_CTRL, 0, CTRL_DAI_EN | dai_path_ctrl(p));
	pa->dq.nxt_valid = 0;
	pa->dq.cur_valid = 1;
	dai_program_next(d, p);
	return 0;
}

/*
 * The vendor's aud_stop_txlb() as it was meant (it clears the RX enable,
 * bit 14, where it means the loopback's, bit 15): the loopback off, then
 * its DMA, each waited for; its interrupts off and cleared.
 */
static void dai_halt_txlb(struct dai *d)
{
	rmw(d, DAI_CTRL, CTRL_TXLB_EN, 0);
	if (dai_poll(d, DAI_CTRL, CTRL_TXLB_EN, 0))
		au_err("dai%d: txlb stop timeout\n", d->id);
	rmw(d, DAI_CTRL, CTRL_TXLB_DMA, 0);
	if (dai_poll(d, DAI_CTRL, CTRL_TXLB_DMA, 0))
		au_err("dai%d: txlb dma stop timeout\n", d->id);
	rmw(d, DAI_INT_EN1, STS1_LB_ALL, 0);
	wr(d, DAI_INT_STS1, STS1_LB_ALL);
}

static void dai_halt(struct dai *d, unsigned int p)
{
	u32 others;

	if (p == KDRV_AUDIO_PATH_TXLB) {
		dai_halt_txlb(d);
	} else {
		rmw(d, DAI_CTRL, dai_path_ctrl(p), 0);
		if (p == KDRV_AUDIO_PATH_TX2)
			rmw(d, DAI_CONFIG, CONFIG_TX_MIXER, 0);
	}
	others = rd(d, DAI_CTRL) & (CTRL_RX_EN | CTRL_TX_EN(0) | CTRL_TX_EN(1) | CTRL_TXLB_EN);
	if (!others)
		rmw(d, DAI_CTRL, CTRL_DAI_EN, 0);
	d->path[p].running = false;
	d->path[p].dq.cur_valid = 0;
	d->path[p].dq.nxt_valid = 0;
}

/* complete the oldest buffer of a path; called with the lock held, which it drops */
static void dai_complete(struct dai *d, unsigned int p, int status, unsigned long *flags)
{
	struct kdrv_audio_trigger t;
	struct kdrv_audio_done done;

	dq_pop(&d->path[p].dq, &t);
	if (!status)
		d->path[p].done++;
	spin_unlock_irqrestore(&d->lock, *flags);
	if (t.cb) {
		done.status = status;
		done.timestamp = (unsigned int)jiffies;
		done.buf = t.buf;
		t.cb(&done, t.user);
	}
	spin_lock_irqsave(&d->lock, *flags);
}

/*
 * Is the DMA still in the buffer the driver thinks is current? Its current
 * address register (plane 0 for record) tells a "done" that belongs to the
 * other path or channel apart from a real one (see dai_thread()).
 */
static bool dai_still_in_cur(struct dai *d, unsigned int p)
{
	const struct kdrv_audio_trigger *cur = dq_at(&d->path[p].dq, 0);
	u32 pos = rd(d, dai_path_dma(d->id, p) + DMA_CUR);
	u32 len = p == KDRV_AUDIO_PATH_RX ? cur->buf.size / d->rx_planes : cur->buf.size;

	return pos >= cur->buf.addr_pa && pos < cur->buf.addr_pa + len;
}

/*
 * A path's buffer is done: the DMA has taken the one in the address
 * registers (the next one) and goes on with it. Complete the finished one,
 * program the one after; with nothing programmed the DMA would refill a
 * buffer already handed back, so the path stops (an over/underrun).
 */
static void dai_path_done(struct dai *d, unsigned int p, unsigned long *flags)
{
	struct dai_path *pa = &d->path[p];

	if (!pa->running || !pa->dq.cur_valid)
		return;
	if (pa->dq.nxt_valid && dai_still_in_cur(d, p))
		return;
	pa->dq.cur_valid = 0;
	dai_complete(d, p, 0, flags);
	if (!pa->running)
		return;
	if (!pa->dq.nxt_valid) {
		pa->xrun++;
		dai_halt(d, p);
		return;
	}
	pa->dq.nxt_valid = 0;
	pa->dq.cur_valid = 1;
	dai_program_next(d, p);
}

static irqreturn_t dai_hardirq(int irq, void *data)
{
	struct dai *d = data;
	u32 pend;

	if (!READ_ONCE(d->active))	/* registers are not clocked */
		return IRQ_NONE;
	pend = (rd(d, DAI_INT_STS0) & rd(d, DAI_INT_EN0)) |
		   (rd(d, DAI_INT_STS1) & rd(d, DAI_INT_EN1)) |
		   (rd(d, DAI_CH_STS_DONE) & rd(d, DAI_CH_EN_DONE)) |
		   (rd(d, DAI_CH_STS_LOAD) & rd(d, DAI_CH_EN_LOAD)) |
		   (rd(d, DAI_CH_STS_C8) & rd(d, DAI_CH_EN_C8));

	return pend ? IRQ_WAKE_THREAD : IRQ_NONE;
}

static irqreturn_t dai_thread(int irq, void *data)
{
	struct dai *d = data;
	unsigned long flags;
	u32 s0, s1, chd;

	spin_lock_irqsave(&d->lock, flags);
	s0 = rd(d, DAI_INT_STS0) & rd(d, DAI_INT_EN0);
	s1 = rd(d, DAI_INT_STS1) & rd(d, DAI_INT_EN1);
	chd = rd(d, DAI_CH_STS_DONE) & rd(d, DAI_CH_EN_DONE);
	/* status registers are write-1-to-clear; take what was seen */
	wr(d, DAI_INT_STS0, s0);
	wr(d, DAI_INT_STS1, s1);
	wr(d, DAI_CH_STS_DONE, chd);
	wr(d, DAI_CH_STS_LOAD, rd(d, DAI_CH_STS_LOAD));	/* loads are not used */
	wr(d, DAI_CH_STS_C8, rd(d, DAI_CH_STS_C8) & rd(d, DAI_CH_EN_C8));

	if ((s0 & STS0_RX_DONE) || (chd & CH_RX_BITS))
		dai_path_done(d, KDRV_AUDIO_PATH_RX, &flags);
	if ((s0 & STS0_TX_DONE(0)) || (chd & CH_TX1))
		dai_path_done(d, KDRV_AUDIO_PATH_TX, &flags);
	if (s0 & STS0_TX_DONE(1))
		dai_path_done(d, KDRV_AUDIO_PATH_TX2, &flags);
	if (s1 & STS1_LB_DONE)
		dai_path_done(d, KDRV_AUDIO_PATH_TXLB, &flags);
	spin_unlock_irqrestore(&d->lock, flags);
	return IRQ_HANDLED;
}

/* ---- the kdrv interface ---- */

int kdrv_audioio_open(unsigned int chip, unsigned int engine)
{
	int h = dai_engine_handle(engine);
	struct dai_path *pa;
	struct dai *d;

	if (chip != 0 || h < 0)
		return -1;
	d = handle_dai(h, &pa);
	if (!d || !d->cfg.enable)
		return -1;
	mutex_lock(&open_lock);
	if (!dai_any_open(d)) {
		dai_clk_on(d);
		dai_apply_cfg(d);
		/* the vendor writes the loopback's format here, once */
		wr(d, DAI_TXLBFMT, dai_txlb_fmt(&d->cfg));
	}
	pa->open = true;
	WRITE_ONCE(d->active, true);
	mutex_unlock(&open_lock);
	au_dbg("open engine %#x -> handle %d\n", engine, h);
	return h;
}
EXPORT_SYMBOL(kdrv_audioio_open);

static void dai_stop_path(struct dai *d, unsigned int p)
{
	unsigned long flags;

	spin_lock_irqsave(&d->lock, flags);
	if (d->path[p].running)
		dai_halt(d, p);
	while (d->path[p].dq.count)
		dai_complete(d, p, -1, &flags);
	spin_unlock_irqrestore(&d->lock, flags);
}

/*
 * The last path is closed: every interrupt off and its status cleared
 * before the registers stop being clocked. A done that a path raised just
 * before its halt and that the CPU has not taken yet would otherwise keep
 * the line asserted while dai_hardirq() no longer reads the registers:
 * an interrupt storm the kernel ends by disabling the line ("nobody
 * cared"), which then stops every later job of the DAI.
 */
static void dai_quiesce(struct dai *d)
{
	unsigned long flags;

	spin_lock_irqsave(&d->lock, flags);
	wr(d, DAI_INT_EN0, 0);
	wr(d, DAI_INT_EN1, 0);
	wr(d, DAI_CH_EN_DONE, 0);
	wr(d, DAI_CH_EN_LOAD, 0);
	wr(d, DAI_CH_EN_C8, 0);
	wr(d, DAI_INT_STS0, ~0u);
	wr(d, DAI_INT_STS1, ~0u);
	wr(d, DAI_CH_STS_DONE, ~0u);
	wr(d, DAI_CH_STS_LOAD, ~0u);
	wr(d, DAI_CH_STS_C8, ~0u);
	spin_unlock_irqrestore(&d->lock, flags);
}

int kdrv_audioio_close(unsigned int handle)
{
	struct dai_path *pa;
	struct dai *d = handle_dai(handle, &pa);

	if (!d || !pa->open)
		return -1;
	dai_stop_path(d, KDRV_AUDIO_HANDLE_PATH(handle));
	/*
	 * A completion the interrupt thread took off the queue just before
	 * the stop may still be in its callback (dai_complete() calls it
	 * without the lock): when close returns, none of this DAI's callbacks
	 * runs any more, so the caller may free what they use (process
	 * context, as open_lock).
	 */
	if (d->irq > 0)
		synchronize_irq(d->irq);
	mutex_lock(&open_lock);
	pa->open = false;
	if (!dai_any_open(d)) {
		dai_quiesce(d);
		WRITE_ONCE(d->active, false);
		dai_clk_off(d);
	}
	mutex_unlock(&open_lock);
	return 0;
}
EXPORT_SYMBOL(kdrv_audioio_close);

static bool dai_busy(struct dai *d)
{
	unsigned int p;

	for (p = 0; p < KDRV_AUDIO_PATHS; p++)
		if (d->path[p].running)
			return true;
	return false;
}

int kdrv_audioio_set(unsigned int handle, unsigned int id, void *param)
{
	unsigned int p = KDRV_AUDIO_HANDLE_PATH(handle);
	struct dai_path *pa;
	struct dai *d = handle_dai(handle, &pa);
	struct dai_cfg c;
	unsigned int v = param ? *(unsigned int *)param : 0;
	int ret = 0;

	if (!d || !pa->open)
		return KDRV_AUDIO_E_NOT_OPEN;
	switch (id) {
	case KDRV_AUDIO_CAP_STOP:
	case KDRV_AUDIO_CAP_STOP_CLOSE:
	case KDRV_AUDIO_OUT_STOP:
	case KDRV_AUDIO_OUT_STOP_CLOSE:
		if ((id >> 24 == 2) != !dai_path_is_tx(p))
			return KDRV_AUDIO_E_NOT_OPEN;
		dai_stop_path(d, p);
		return 0;
	}
	if (!param)
		return KDRV_AUDIO_E_NOT_OPEN;
	/*
	 * The loopback's format is FMTCFG2, fixed at the first open: only the
	 * whole-DAI parameters on its handle. (The vendor's set() checks the
	 * TX path's open flag for a TXLB handle instead of its own.)
	 */
	if (p == KDRV_AUDIO_PATH_TXLB && id >> 24 != 1)
		return KDRV_AUDIO_E_NOT_OPEN;

	mutex_lock(&open_lock);
	c = d->cfg;
	switch (id) {
	case KDRV_AUDIO_GLOBAL_SAMPLE_RATE:
		c.bit_clock = dai_cfg_ratio(&d->cfg) * v;	/* keep the ratio */
		c.rate = v;
		break;
	case KDRV_AUDIO_GLOBAL_BIT_WIDTH:
		c.width = v;
		break;
	case KDRV_AUDIO_GLOBAL_BITCLK_RATIO:
		c.bit_clock = v * c.rate;
		break;
	case KDRV_AUDIO_GLOBAL_OPMODE:
		c.master = !!v;
		break;
	case KDRV_AUDIO_GLOBAL_DATA_ORDER:
		c.data_order = v;
		break;
	case KDRV_AUDIO_CAP_CHANNEL_NUMBER:
	case KDRV_AUDIO_OUT_CHANNEL_NUMBER:
		c.tdm_chan = v;
		break;
	case KDRV_AUDIO_CAP_STEREO:
	case KDRV_AUDIO_OUT_STEREO:
		c.stereo = !!v;
		break;
	default:
		ret = KDRV_AUDIO_E_NOT_OPEN;
		goto out;
	}
	if (dai_cfg_check(d->id, &c) || dai_busy(d)) {
		ret = KDRV_AUDIO_E_NOT_OPEN;
		goto out;
	}
	d->cfg = c;
	dai_apply_cfg(d);
out:
	mutex_unlock(&open_lock);
	return ret;
}
EXPORT_SYMBOL(kdrv_audioio_set);

int kdrv_audioio_get(unsigned int handle, unsigned int id, void *param)
{
	unsigned int p = KDRV_AUDIO_HANDLE_PATH(handle);
	struct dai_path *pa;
	struct dai *d = handle_dai(handle, &pa);
	unsigned int *v = param;
	unsigned long flags;

	if (!d || !pa->open || !v)
		return KDRV_AUDIO_E_NOT_OPEN;
	switch (id) {
	case KDRV_AUDIO_GLOBAL_SAMPLE_RATE:	*v = d->cfg.rate; break;
	case KDRV_AUDIO_GLOBAL_IS_BUSY:		*v = dai_busy(d); break;
	case KDRV_AUDIO_GLOBAL_BIT_WIDTH:	*v = d->cfg.width; break;
	case KDRV_AUDIO_GLOBAL_BITCLK_RATIO:	*v = dai_cfg_ratio(&d->cfg); break;
	case KDRV_AUDIO_GLOBAL_OPMODE:		*v = d->cfg.master; break;
	case KDRV_AUDIO_GLOBAL_DATA_ORDER:	*v = d->cfg.data_order; break;
	case KDRV_AUDIO_GLOBAL_READY:		*v = !dai_cfg_check(d->id, &d->cfg); break;
	case KDRV_AUDIO_CAP_CHANNEL_NUMBER:
	case KDRV_AUDIO_OUT_CHANNEL_NUMBER:
		*v = p == KDRV_AUDIO_PATH_TXLB ? 1 : d->cfg.tdm_chan;
		break;
	case KDRV_AUDIO_CAP_STEREO:
	case KDRV_AUDIO_OUT_STEREO:		*v = d->cfg.stereo; break;
	case KDRV_AUDIO_CAP_QUEUE_DEPTH:
	case KDRV_AUDIO_OUT_QUEUE_DEPTH:	*v = DAI_QUEUE_LEN; break;
	case KDRV_AUDIO_CAP_OVERRUN:
	case KDRV_AUDIO_OUT_UNDERRUN:
	case KDRV_AUDIO_CAP_QUEUED:
	case KDRV_AUDIO_OUT_QUEUED:
		spin_lock_irqsave(&d->lock, flags);
		if (id == KDRV_AUDIO_CAP_OVERRUN || id == KDRV_AUDIO_OUT_UNDERRUN)
			*v = d->path[p].xrun;
		else
			*v = d->path[p].dq.count;
		spin_unlock_irqrestore(&d->lock, flags);
		break;
	default:
		return KDRV_AUDIO_E_NOT_OPEN;
	}
	return 0;
}
EXPORT_SYMBOL(kdrv_audioio_get);

int kdrv_audioio_trigger(unsigned int handle, struct kdrv_audio_trigger *t)
{
	unsigned int p = KDRV_AUDIO_HANDLE_PATH(handle);
	struct dai_path *pa;
	struct dai *d = handle_dai(handle, &pa);
	unsigned long flags;
	unsigned int unit;

	if (!d || !pa->open || !t)
		return KDRV_AUDIO_E_NOT_OPEN;
	unit = dai_path_unit(p, &d->cfg);
	if (!t->buf.addr_pa || !t->buf.size || t->buf.size % unit ||
	    t->buf.size / unit > DAI_DMA_SIZE_MAX || (t->buf.addr_pa & 3))
		return KDRV_AUDIO_E_NOT_OPEN;

	spin_lock_irqsave(&d->lock, flags);
	if (dq_push(&pa->dq, t)) {
		spin_unlock_irqrestore(&d->lock, flags);
		return KDRV_AUDIO_E_FULL;
	}
	if (!pa->running) {
		if (pa->dq.count >= dai_path_start_depth(p) && dai_start(d, p)) {
			/*
			 * The path did not start (the loopback's DMA busy, or it
			 * never took the buffer) and stays stopped: this buffer
			 * goes back to the caller with the error, the ones
			 * queued before it complete with an error, as at a stop.
			 */
			dq_unpush(&pa->dq);
			while (pa->dq.count)
				dai_complete(d, p, -1, &flags);
			spin_unlock_irqrestore(&d->lock, flags);
			return KDRV_AUDIO_E_NOT_OPEN;
		}
	} else if (!pa->dq.nxt_valid)
		dai_program_next(d, p);
	spin_unlock_irqrestore(&d->lock, flags);
	return 0;
}
EXPORT_SYMBOL(kdrv_audioio_trigger);

/* ---- /proc/nvt_audio ---- */

static int dump_dts_show(struct seq_file *m, void *v)
{
	int n;

	seq_puts(m, "audio_i2s_part (or module parameters):\n");
	seq_puts(m, "dai  i2s_num enable tdm_chan stereo size rate   bit_clock master order\n");
	for (n = 0; n < NDAI; n++) {
		const struct dai_cfg *c = &dais[n].cfg;

		seq_printf(m, "%d%s  %7u %6u %8u %6u %4u %6u %9u %6u %5u\n", n,
			   n == 4 ? "h" : " ", c->i2s_num, c->enable, c->tdm_chan, c->stereo,
			   c->width, c->rate, c->bit_clock, c->master, c->data_order);
	}
	seq_puts(m, "    0: (i2s), 1: (i2s2), 2: (i2s3), 3: (i2s4), 4: (hdmi)\n");
	return 0;
}

static int dump_ch_cfg_show(struct seq_file *m, void *v)
{
	static const char *const pname[] = { "rx", "tx", "txlb", "tx2" };
	int n, p;

	for (n = 0; n < NDAI; n++) {
		struct dai *d = &dais[n];

		if (!d->present)
			continue;
		seq_printf(m, "dai%d: %s, %s, ratio %u, ctrl %#x config %#x i2s %#x rxfmt %#x txfmt %#x txlbfmt %#x\n",
			   n, d->cfg.enable ? "enabled" : "disabled",
			   d->cfg.master ? "master" : "slave", dai_cfg_ratio(&d->cfg),
			   d->active ? rd(d, DAI_CTRL) : 0, d->active ? rd(d, DAI_CONFIG) : 0,
			   d->active ? rd(d, DAI_I2SCONFIG) : 0,
			   d->active ? rd(d, DAI_RXFMT) : 0, d->active ? rd(d, DAI_TXFMT) : 0,
			   d->active ? rd(d, DAI_TXLBFMT) : 0);
		for (p = 0; p < KDRV_AUDIO_PATHS; p++)
			if (d->path[p].open)
				seq_printf(m, "  %-4s open%s, queued %u, done %u, xrun %u\n",
					   pname[p], d->path[p].running ? " running" : "",
					   d->path[p].dq.count, d->path[p].done, d->path[p].xrun);
	}
	return 0;
}

static int dump_buf_show(struct seq_file *m, void *v)
{
	seq_puts(m, "PCM dumping to a file is not implemented in open_nvt_audio;\n");
	seq_puts(m, "use /proc/videograph/kflow_audioio/dump_data.\n");
	return 0;
}

static int debug_level_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", kdrv_audioio_debug_level);
	return 0;
}

static ssize_t debug_level_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	char buf[16];
	int v;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	if (kstrtoint(strim(buf), 0, &v))
		return -EINVAL;
	kdrv_audioio_debug_level = v;
	return len;
}

static ssize_t ignore_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	return len;
}

#define AU_PROC(name, wfn) \
static int name##_open(struct inode *i, struct file *f) \
{ \
	return single_open(f, name##_show, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, .proc_read = seq_read, .proc_lseek = seq_lseek, \
	.proc_release = single_release, .proc_write = wfn, \
}
AU_PROC(dump_dts, ignore_write);
AU_PROC(dump_ch_cfg, ignore_write);
AU_PROC(dump_buf, ignore_write);
AU_PROC(debug_level, debug_level_write);

static void au_proc_init(void)
{
	au_proc = proc_mkdir("nvt_audio", NULL);
	if (!au_proc)
		return;
	proc_create("dump_dts", 0644, au_proc, &dump_dts_ops);
	proc_create("dump_ch_cfg", 0644, au_proc, &dump_ch_cfg_ops);
	proc_create("dump_buf", 0644, au_proc, &dump_buf_ops);
	proc_create("kdrv_audioio_debug_level", 0644, au_proc, &debug_level_ops);
}

/* ---- platform driver ---- */

static int nvt_audio_probe(struct platform_device *pdev)
{
	int n, ret;

	for (n = 0; n < NDAI; n++) {
		struct dai *d = &dais[n];
		struct resource *r = platform_get_resource(pdev, IORESOURCE_MEM, n);

		d->irq = platform_get_irq_optional(pdev, n);
		if (!r || d->irq < 0) {
			dev_warn(&pdev->dev, "dai%d: no window or interrupt\n", n);
			continue;
		}
		d->base = devm_ioremap(&pdev->dev, r->start, resource_size(r));
		if (!d->base)
			continue;
		/*
		 * the clock the tree names after the window: "f0850000.dai" ..
		 * "f0870000.dai5" on AArch32, "2f0850000.dai" .. on AArch64
		 */
		if (n)
			snprintf(d->clk_name, sizeof(d->clk_name), "%llx.dai%d",
				 (unsigned long long)r->start, n + 1);
		else
			snprintf(d->clk_name, sizeof(d->clk_name), "%llx.dai",
				 (unsigned long long)r->start);
		d->clk = clk_get(NULL, d->clk_name);
		if (IS_ERR(d->clk)) {
			dev_info(&pdev->dev, "dai%d: no clock %s\n", n, d->clk_name);
			d->clk = NULL;
		}
		ret = devm_request_threaded_irq(&pdev->dev, d->irq, dai_hardirq, dai_thread, IRQF_ONESHOT,
						d->clk_name, d);
		if (ret) {
			dev_err(&pdev->dev, "dai%d: irq %d: %d\n", n, d->irq, ret);
			if (d->clk)
				clk_put(d->clk);
			d->clk = NULL;
			continue;
		}
		d->present = true;
	}
	au_pdev = pdev;
	return 0;
}

static int nvt_audio_remove(struct platform_device *pdev)
{
	int n, p;

	for (n = 0; n < NDAI; n++) {
		struct dai *d = &dais[n];

		if (!d->present)
			continue;
		for (p = 0; p < KDRV_AUDIO_PATHS; p++)
			if (d->path[p].open)
				dai_stop_path(d, p);
		dai_clk_off(d);
		if (d->clk)
			clk_put(d->clk);
		d->present = false;
	}
	au_pdev = NULL;
	return 0;
}

static const struct of_device_id nvt_audio_of_match[] = {
	{ .compatible = "nvt,nvt_dai" },
	{ }
};
MODULE_DEVICE_TABLE(of, nvt_audio_of_match);

static struct platform_driver nvt_audio_driver = {
	.probe = nvt_audio_probe,
	.remove = nvt_audio_remove,
	.driver = {
		.name = "nvt_audio",
		.of_match_table = nvt_audio_of_match,
	},
};

static int __init nvt_audio_init(void)
{
	int n;

	for (n = 0; n < NDAI; n++) {
		dais[n].id = n;
		spin_lock_init(&dais[n].lock);
	}
	dai_load_params();
	dai_load_dt();
	au_proc_init();
	return platform_driver_register(&nvt_audio_driver);
}

static void __exit nvt_audio_exit(void)
{
	platform_driver_unregister(&nvt_audio_driver);
	proc_remove(au_proc);
}

module_init(nvt_audio_init);
module_exit(nvt_audio_exit);
MODULE_DESCRIPTION("NA51103 audio interfaces (open kdrv_audioio)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.000");
