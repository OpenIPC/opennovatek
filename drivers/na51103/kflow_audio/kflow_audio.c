// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_audio: the HDAL audio flow on NA51103. Two em entities,
 * "acap" (record, TYPE_AU_GRAB: devices 0..3 the DAIs' RX, 4..7 their TX
 * loopback) and "aout" (playback, TYPE_AU_RENDER: devices 0..4 the DAIs'
 * TX1, 5..9 their TX2), run em jobs on the open_nvt_audio engines;
 * /dev/kflow_audioio configures the devices (ioctls in
 * include/audioio/kflow_audioio.h) and /proc/videograph/kflow_audioio
 * shows them. Live sound plays one recorded channel on playback devices
 * in the kernel, converted to each one's rate (integer ratios).
 *
 * Record: once a device is opened (KFLOW_AUDIOIO_IOC_FD_OPEN) its engine
 * records continuously into a ring of driver-owned blocks (one plane per
 * TDM slot, 1/au_ls_fps s each). Every finished block is copied into the
 * record jobs in order: a job holds au_frame_samples (0xc02) samples of
 * each channel, plane k at k * size / channels, and finishes when full
 * with its plane distance (0xc05) and channel lengths (0xc06) as output
 * properties. Live sound targets get the same block. A loopback device
 * (4 + DAI, the vendor's LB device) records what the DAI plays, one plain
 * plane (mono, or stereo interleaved); it opens only while the DAI's RX
 * device is open, as the vendor's.
 *
 * Playback: jobs are played from their own buffer (volume applied in
 * place, as the vendor does) in the order put; when the engine is idle the
 * first is held back until kflow_audio_start_accum_ms of PCM is queued, so
 * playback does not start on a single short job and underrun at once.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/llist.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <audioio/kdrv_audioio.h>
#include <audioio/kflow_audioio.h>
#include <kwrap/cpu.h>
#include <nvt_compat.h>
#include "kflow_logic.h"
#include "au_codec.h"

/* ---- module parameters (the vendor's names; see README for which act) ---- */
static int rs_lib_buf_size = 0x4800;
module_param(rs_lib_buf_size, int, 0444);
MODULE_PARM_DESC(rs_lib_buf_size, "audioio_resample_lib_buf_size (no resampler here)");
static int kflow_au_open_timeout_ms = 2000;
module_param(kflow_au_open_timeout_ms, int, 0644);
MODULE_PARM_DESC(kflow_au_open_timeout_ms, "kflow_au_open_timeout_ms");
static int kflow_audio_flow_time;
module_param(kflow_audio_flow_time, int, 0644);
MODULE_PARM_DESC(kflow_audio_flow_time, "kflow_audio_flow_time");
static int audioio_tx_checker_duration;
module_param(audioio_tx_checker_duration, int, 0644);
MODULE_PARM_DESC(audioio_tx_checker_duration, "audioio_tx_checker_duration");
static int audioio_rx_checker_duration;
module_param(audioio_rx_checker_duration, int, 0644);
MODULE_PARM_DESC(audioio_rx_checker_duration, "audioio_rx_checker_duration");
static int kflow_audio_start_accum_ms = 80;
module_param(kflow_audio_start_accum_ms, int, 0644);
MODULE_PARM_DESC(kflow_audio_start_accum_ms, "kflow_audio_start_accum_ms");
static int kflow_audio_dbg_data;
module_param(kflow_audio_dbg_data, int, 0644);
MODULE_PARM_DESC(kflow_audio_dbg_data, "kflow_audio_dbg_data");
static int rx_resample;
module_param(rx_resample, int, 0444);
MODULE_PARM_DESC(rx_resample, "au_rx_resample (no resampler here)");
static int ls_resample;
module_param(ls_resample, int, 0444);
MODULE_PARM_DESC(ls_resample, "au_ls_resample (no resampler here)");
static int au_rx_show_delay_en;
module_param(au_rx_show_delay_en, int, 0644);
MODULE_PARM_DESC(au_rx_show_delay_en, "au_rx_show_delay_en");
/* v1.0.46 (the AArch64 firmware's) names this one show_delay */
module_param_named(show_delay, au_rx_show_delay_en, int, 0644);
MODULE_PARM_DESC(show_delay, "au_rx_show_delay_en");
static int rx_buffer_size = 0x5000;
module_param(rx_buffer_size, int, 0444);
MODULE_PARM_DESC(rx_buffer_size, "audio_rx_run_buffer_size");
static int audio_tx_run_buffer_size = 0x4b00;
module_param(audio_tx_run_buffer_size, int, 0444);
MODULE_PARM_DESC(audio_tx_run_buffer_size, "audio_tx_run_buffer_size");
/* v1.0.46's name of the same */
module_param_named(tx_buffer_size, audio_tx_run_buffer_size, int, 0444);
MODULE_PARM_DESC(tx_buffer_size, "audio_tx_run_buffer_size");
/* v1.0.46: multi-channel user buffers; accepted, not implemented */
static int au_user_multich;
module_param_named(user_multich, au_user_multich, int, 0444);
MODULE_PARM_DESC(user_multich, "au_user_multich (no effect here)");
static int au_ls_max_rx_ch_num = 16;
module_param(au_ls_max_rx_ch_num, int, 0444);
MODULE_PARM_DESC(au_ls_max_rx_ch_num, "au_ls_max_rx_ch_num");
static int au_ls_fps = 25;
module_param(au_ls_fps, int, 0444);
MODULE_PARM_DESC(au_ls_fps, "au_ls_fps: record blocks a second");
static int au_ls_blk_counts = 10;
module_param(au_ls_blk_counts, int, 0444);
MODULE_PARM_DESC(au_ls_blk_counts, "au_ls_blk_counts");
static int au_ls_blk_bits = 16;
module_param(au_ls_blk_bits, int, 0444);
MODULE_PARM_DESC(au_ls_blk_bits, "au_ls_blk_bits");
static int au_ls_blk_track = 1;
module_param(au_ls_blk_track, int, 0444);
MODULE_PARM_DESC(au_ls_blk_track, "au_ls_blk_track");
static int au_ls_blk_samples = 960;
module_param(au_ls_blk_samples, int, 0444);
MODULE_PARM_DESC(au_ls_blk_samples, "au_ls_blk_samples");

static int log_level;	/* /proc .../dbglevel: 0 none, 1 flow, 2 detail */
#define af_flow(fmt, ...) do { \
	if (log_level >= 1) \
		pr_info("kflow_audio: " fmt, ##__VA_ARGS__); \
} while (0)
#define af_err(fmt, ...) pr_err("kflow_audio: " fmt, ##__VA_ARGS__)

#define RX_DEVS		(KFLOW_AUDIOIO_LB_DEV0 + KFLOW_AUDIOIO_LB_DEVS)	/* RX, then loopback */
#define TX_DEVS		(KFLOW_AUDIOIO_TX2_DEV0 + KFLOW_AUDIOIO_TX2_DEVS)	/* TX1, then TX2 */
#define RX_BLOCKS	4	/* ring blocks in the engine */
#define LIVE_TARGETS	5
#define LIVE_MAX_INFLIGHT 4	/* live buffers queued on one playback device */
#define LIVE_PREFILL	2	/* blocks of silence a live target starts with */
#define MAX_MINORS	20	/* target rates per record device */

enum item_state { IT_QUEUED, IT_FILLING, IT_TRIGGERED };
static const char *const item_state_name[] = { "queued", "filling", "triggered" };

struct au_tx;

struct au_item {
	struct list_head list;
	struct llist_node unmap_node;	/* waiting for au_unmap_work */
	struct video_entity_job_t *job;
	struct au_tx *tx;		/* playback */
	enum item_state state;
	unsigned int put_ms;
	/* playback: the mapping of the job buffer, volume applied */
	void *va;
	bool unmap;
	bool prepared;
	/* playback of a coded stream: the decoded PCM played instead (au_codec) */
	void *dec;
	unsigned int dec_len;
	bool widened;			/* dec: the job's mono PCM made stereo */
};

struct au_cfg {
	unsigned int rate, width, stereo, tdm, master, ratio, depth;
};

struct au_tx {
	int dev;
	int handle;			/* -1: closed */
	unsigned int fd;
	bool fd_open;
	int live_refs;
	struct au_cfg cfg;		/* the DAI's (cfg.stereo: on the wire) */
	bool widen;			/* the HDMI port: mono PCM played as stereo, L = R */
	unsigned int volume;
	spinlock_t lock;
	struct list_head jobs;
	unsigned int triggered;		/* jobs in the engine */
	unsigned int live_inflight;
	struct delayed_work work;
	unsigned int put, done, failed;
};

struct au_live_target {
	struct au_tx *tx;
	unsigned int ch;
	struct au_rs rs;		/* the record rate to the playback rate */
};

struct au_rx {
	int dev;
	bool lb;			/* a TX loopback device */
	int handle;
	unsigned int fd;
	bool fd_open;
	struct au_cfg cfg;
	unsigned int target_rate[MAX_MINORS];
	/* the ring */
	bool ring_on;
	unsigned int planes, blk;	/* planes, bytes of a plane */
	unsigned int fb;		/* bytes of a sample frame of a plane */
	unsigned int nch;		/* channels: the planes, or a loopback's 1 or 2 interleaved */
	void *block[RX_BLOCKS];
	/* jobs */
	spinlock_t lock;
	struct list_head jobs;
	struct au_rx_fill fill;		/* of the first job when IT_FILLING */
	void *fill_va;
	bool fill_unmap;
	unsigned int frame_samples;
	unsigned int ch_bmp;
	struct au_live_target live[LIVE_TARGETS];
	unsigned int nlive;
	atomic_t cb_active;		/* record callbacks running */
	unsigned int codec_gen;		/* the recording: one more at each stop (under lock) */
	unsigned int put, done, failed, blocks;
};

static struct au_rx rxs[RX_DEVS];
static struct au_tx txs[TX_DEVS];
/* what the application plays on an HDMI device: 1 mono, 2 stereo, 0 not said yet */
static unsigned int hdmi_user_ch[TX_DEVS];

/* the kdrv engine of a device */
static unsigned int rx_engine(unsigned int dev)
{
	return dev >= KFLOW_AUDIOIO_LB_DEV0 ? KDRV_AUDIO_ENG_TXLB(dev - KFLOW_AUDIOIO_LB_DEV0) :
	       KDRV_AUDIO_ENG_RX(dev);
}

static unsigned int tx_engine(unsigned int dev)
{
	return dev >= KFLOW_AUDIOIO_TX2_DEV0 ? KDRV_AUDIO_ENG_TX2(dev - KFLOW_AUDIOIO_TX2_DEV0) :
	       KDRV_AUDIO_ENG_TX(dev);
}

static unsigned int dev_engine(bool tx, unsigned int dev)
{
	return tx ? tx_engine(dev) : rx_engine(dev);
}

/* the RX device a loopback device belongs to */
static struct au_rx *lb_partner(const struct au_rx *rx)
{
	return &rxs[rx->dev - KFLOW_AUDIOIO_LB_DEV0];
}
static DEFINE_MUTEX(dev_lock);		/* open/close/configure */
static struct proc_dir_entry *proc_root;

/* ---- buffers ---- */

/*
 * A kernel address for a job buffer: its kernel va when it has one (em
 * buffers from ms carry the kernel mapping), else the linear map of its
 * physical address, else (only where sleeping is allowed) a new mapping.
 */
static void *au_map(const struct video_buf_t *b, bool may_sleep, bool *unmap)
{
	unsigned long pfn = b->addr_pa >> PAGE_SHIFT;

	*unmap = false;
	if (!b->size)
		return NULL;
	if (b->addr_va >= PAGE_OFFSET)
		return (void *)(unsigned long)b->addr_va;
	if (!b->addr_pa)
		return NULL;
	if (pfn_valid(pfn) && !PageHighMem(pfn_to_page(pfn)))
		return phys_to_virt(b->addr_pa);
	if (!may_sleep)
		return NULL;
	*unmap = true;
	return memremap(b->addr_pa, b->size, MEMREMAP_WB);
}

/*
 * A finished item goes away: one with a mapping of its own (a highmem
 * buffer, au_map's memremap) is freed by a work item, since memunmap()
 * sleeps and the item ends in atomic context: em's stop under its
 * em_ops_lock (spinlock, interrupts off), the engine's completion.
 */
static LLIST_HEAD(au_unmap_list);

static void au_unmap_fn(struct work_struct *w)
{
	struct llist_node *n = llist_del_all(&au_unmap_list);
	struct au_item *it, *t;

	llist_for_each_entry_safe(it, t, n, unmap_node) {
		memunmap(it->va);
		kfree(it);
	}
}

static DECLARE_WORK(au_unmap_work, au_unmap_fn);

static void au_item_free(struct au_item *it)
{
	if (it->va && it->unmap) {
		if (llist_add(&it->unmap_node, &au_unmap_list))
			schedule_work(&au_unmap_work);
		return;
	}
	kfree(it);
}

static void au_sync(void *va, unsigned int size, VOS_DMA_DIRECTION dir)
{
	if (va && size)
		vos_cpu_dcache_sync((VOS_ADDR)(unsigned long)va, ALIGN(size, 64), dir);
}

static unsigned int now_ms(void)
{
	return jiffies_to_msecs(jiffies);
}

static void au_job_finish(struct video_entity_job_t *job, bool ok)
{
	job->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
	if (job->callback)
		job->callback(job);
}

static unsigned int out_prop_room(struct video_entity_job_t *job)
{
	return job->out_prop.max_p_num ? job->out_prop.max_p_num : MAX_PROCESS_PROPERTIES;
}

static void au_read_cfg(int handle, struct au_cfg *c, bool tx)
{
	kdrv_audioio_get(handle, KDRV_AUDIO_GLOBAL_SAMPLE_RATE, &c->rate);
	kdrv_audioio_get(handle, KDRV_AUDIO_GLOBAL_BIT_WIDTH, &c->width);
	kdrv_audioio_get(handle, tx ? KDRV_AUDIO_OUT_STEREO : KDRV_AUDIO_CAP_STEREO, &c->stereo);
	kdrv_audioio_get(handle, tx ? KDRV_AUDIO_OUT_CHANNEL_NUMBER : KDRV_AUDIO_CAP_CHANNEL_NUMBER,
			 &c->tdm);
	kdrv_audioio_get(handle, KDRV_AUDIO_GLOBAL_OPMODE, &c->master);
	kdrv_audioio_get(handle, KDRV_AUDIO_GLOBAL_BITCLK_RATIO, &c->ratio);
	kdrv_audioio_get(handle, tx ? KDRV_AUDIO_OUT_QUEUE_DEPTH : KDRV_AUDIO_CAP_QUEUE_DEPTH,
			 &c->depth);
}

/* the configuration of a device that is not open: open its engine for a moment */
static int au_peek_cfg(bool tx, int dev, struct au_cfg *c)
{
	int h = kdrv_audioio_open(0, dev_engine(tx, dev));

	if (h < 0)
		return -ENODEV;
	au_read_cfg(h, c, tx);
	kdrv_audioio_close(h);
	return 0;
}

/* ---- playback ---- */

static void tx_kick(struct au_tx *tx, unsigned long delay)
{
	mod_delayed_work(system_wq, &tx->work, delay);
}

static void tx_done(const struct kdrv_audio_done *d, void *user)
{
	struct au_item *it = user;
	struct au_tx *tx = it->tx;
	unsigned long flags;

	spin_lock_irqsave(&tx->lock, flags);
	list_del(&it->list);
	tx->triggered--;
	spin_unlock_irqrestore(&tx->lock, flags);
	kfree(it->dec);		/* played */
	au_tx_out_props(it->job->out_prop.p, out_prop_room(it->job),
			it->widened ? d->buf.size / 2 : d->buf.size);
	if (d->status)
		tx->failed++;
	else
		tx->done++;
	au_job_finish(it->job, !d->status);
	au_item_free(it);
	tx_kick(tx, 0);
}

static void tx_fail_queued(struct au_tx *tx)
{
	struct au_item *it, *n;
	unsigned long flags;
	LIST_HEAD(fail);

	spin_lock_irqsave(&tx->lock, flags);
	list_for_each_entry_safe(it, n, &tx->jobs, list)
		if (it->state != IT_TRIGGERED)
			list_move_tail(&it->list, &fail);
	spin_unlock_irqrestore(&tx->lock, flags);
	list_for_each_entry_safe(it, n, &fail, list) {
		kfree(it->dec);
		list_del(&it->list);
		tx->failed++;
		au_job_finish(it->job, false);
		au_item_free(it);
	}
}

static void tx_work(struct work_struct *w)
{
	struct au_tx *tx = container_of(to_delayed_work(w), struct au_tx, work);
	unsigned int fb, pending = 0, oldest = 0;
	struct au_item *it;
	unsigned long flags;

	if (tx->handle < 0) {
		tx_fail_queued(tx);
		return;
	}
	fb = au_tx_in_frame_bytes(tx->cfg.width, tx->cfg.stereo, tx->widen);
	spin_lock_irqsave(&tx->lock, flags);
	if (!tx->triggered && !tx->live_inflight) {
		bool first = true;

		list_for_each_entry(it, &tx->jobs, list) {
			pending += it->job->in_buf.buf[0].size;
			if (first)
				oldest = it->put_ms;
			first = false;
		}
		if (!first && au_bytes_to_ms(pending, tx->cfg.rate, fb) <
		    (unsigned int)kflow_audio_start_accum_ms &&
		    now_ms() - oldest < (unsigned int)kflow_audio_start_accum_ms) {
			spin_unlock_irqrestore(&tx->lock, flags);
			tx_kick(tx, msecs_to_jiffies(10));
			return;
		}
	}
	for (;;) {
		struct kdrv_audio_trigger t = { };
		struct video_buf_t *b;
		int ret;

		it = NULL;
		{
			struct au_item *p;

			list_for_each_entry(p, &tx->jobs, list)
				if (p->state == IT_QUEUED) {
					it = p;
					break;
				}
		}
		if (!it)
			break;
		b = &it->job->in_buf.buf[0];
		it->state = IT_TRIGGERED;
		tx->triggered++;
		spin_unlock_irqrestore(&tx->lock, flags);

		t.buf.ddr_id = b->ddr_id;
		t.buf.addr_pa = b->addr_pa;
		t.buf.size = b->size & ~3u;
		t.user = it;
		t.cb = tx_done;
		if (!it->prepared) {
			it->va = au_map(b, true, &it->unmap);
			/* a coded stream: its PCM, in a buffer of its own */
			it->dec = au_codec_tx_decode(it->job, tx->dev, it->va, b->size,
						     tx->cfg.stereo ? 2 : 1, tx->cfg.rate, &it->dec_len);
			if (IS_ERR(it->dec)) {
				it->dec = NULL;
				it->dec_len = 0;	/* plays nothing: fails */
				t.buf.size = 0;
			}
			/* mono PCM on the stereo HDMI port: each sample left and right */
			if (!it->dec && !IS_ERR_OR_NULL(it->va) && tx->widen && t.buf.size) {
				it->dec = kmalloc(t.buf.size * 2, GFP_KERNEL);
				if (it->dec) {
					it->dec_len = t.buf.size * 2;
					it->widened = true;
					au_widen(it->dec, it->va, t.buf.size, tx->cfg.width);
				} else {
					t.buf.size = 0;		/* plays nothing: fails */
				}
			}
			if (it->dec)
				t.buf.size = it->dec_len;
			if ((it->dec || it->va) && tx->volume != AU_DEFAULT_VOLUME &&
			    tx->cfg.width == 16)
				au_volume_s16(it->dec ? it->dec : it->va, t.buf.size / 2, tx->volume);
			au_sync(it->dec ? it->dec : it->va, t.buf.size, VOS_DMA_TO_DEVICE);
			it->prepared = true;
		}
		t.buf.addr_va = (unsigned long)it->va;
		if (it->dec) {
			t.buf.ddr_id = 0;
			t.buf.addr_pa = virt_to_phys(it->dec);
			t.buf.addr_va = (unsigned long)it->dec;
			t.buf.size = it->dec_len;
		}
		ret = t.buf.size ? kdrv_audioio_trigger(tx->handle, &t) : KDRV_AUDIO_E_NOT_OPEN;

		spin_lock_irqsave(&tx->lock, flags);
		if (ret == KDRV_AUDIO_E_FULL) {
			it->state = IT_QUEUED;	/* again after the next completion */
			tx->triggered--;
			break;
		}
		if (ret) {
			struct kdrv_audio_done d = { .status = -1 };

			it->state = IT_TRIGGERED;
			spin_unlock_irqrestore(&tx->lock, flags);
			d.buf = t.buf;
			tx_done(&d, it);
			spin_lock_irqsave(&tx->lock, flags);
		}
	}
	spin_unlock_irqrestore(&tx->lock, flags);
}

static int tx_putjob(void *param)
{
	struct video_entity_job_t *job = param;
	unsigned int dev = EM_FD_ENGINE(job->fd);
	struct au_item *it;
	struct au_tx *tx;
	unsigned long flags;

	if (dev >= TX_DEVS || txs[dev].handle < 0)
		goto fail;
	tx = &txs[dev];
	it = kzalloc(sizeof(*it), GFP_ATOMIC);
	if (!it)
		goto fail;
	it->job = job;
	it->tx = tx;
	it->put_ms = now_ms();
	spin_lock_irqsave(&tx->lock, flags);
	list_add_tail(&it->list, &tx->jobs);
	tx->put++;
	spin_unlock_irqrestore(&tx->lock, flags);
	tx_kick(tx, 0);
	return 0;
fail:
	au_job_finish(job, false);
	return 0;
}

static void tx_stop_dev(struct au_tx *tx)
{
	tx_fail_queued(tx);
	if (tx->handle >= 0)
		kdrv_audioio_set(tx->handle, KDRV_AUDIO_OUT_STOP, NULL);	/* aborts the rest */
}

static int tx_stop(unsigned int fd)
{
	unsigned int dev = EM_FD_ENGINE(fd);

	if (dev < TX_DEVS)
		tx_stop_dev(&txs[dev]);
	return 0;
}

/* ---- record ---- */

static void rx_ring_stop(struct au_rx *rx);

static void rx_fail_jobs(struct au_rx *rx)
{
	struct au_item *it, *n;
	unsigned long flags;
	LIST_HEAD(fail);

	spin_lock_irqsave(&rx->lock, flags);
	list_splice_init(&rx->jobs, &fail);
	rx->fill_va = NULL;
	rx->codec_gen++;	/* the next job codes afresh (au_codec) */
	spin_unlock_irqrestore(&rx->lock, flags);
	list_for_each_entry_safe(it, n, &fail, list) {
		list_del(&it->list);
		rx->failed++;
		au_job_finish(it->job, false);
		kfree(it);
	}
}

/* start filling the first job; false if it cannot be filled (then failed) */
static bool rx_job_begin(struct au_rx *rx, struct au_item *it)
{
	struct video_entity_job_t *job = it->job;
	struct video_buf_t *b = &job->out_buf.buf[0];
	unsigned int v, max = job->in_prop.max_p_num ? job->in_prop.max_p_num : MAX_HUGE_PROPERTIES;

	rx->frame_samples = AU_DEFAULT_FRAME_SAMPLES;
	if (au_prop_find(job->in_prop.p, max, AU_PROP_FRAME_SAMPLES, &v) && v)
		rx->frame_samples = v;
	rx->ch_bmp = 0;
	if (au_prop_find(job->in_prop.p, max, AU_PROP_CH_BMP, &v))
		rx->ch_bmp = v;
	rx->fill_va = au_map(b, false, &rx->fill_unmap);
	if (au_rx_fill_init(&rx->fill, rx->fill_va, b->size, au_rx_job_planes(rx->planes, rx->ch_bmp),
			    rx->ch_bmp, job->in_prop.p, max, rx->frame_samples, rx->fb)) {
		rx->fill_va = NULL;
		return false;
	}
	it->state = IT_FILLING;
	return true;
}

static void rx_live_out(struct au_rx *rx, const void *block);

static void rx_block_done(const struct kdrv_audio_done *d, void *user)
{
	struct au_rx *rx = user;
	void *block = (void *)(unsigned long)d->buf.addr_va;
	unsigned int pos = 0, gen;
	struct au_item *it, *n;
	unsigned long flags;
	LIST_HEAD(finished);
	LIST_HEAD(failed);

	atomic_inc(&rx->cb_active);
	smp_mb__after_atomic();
	if (d->status || !READ_ONCE(rx->ring_on))
		goto out;	/* stopped: the ring owner frees the blocks */
	rx->blocks++;
	au_sync(block, d->buf.size, VOS_DMA_FROM_DEVICE);

	spin_lock_irqsave(&rx->lock, flags);
	while (pos < rx->blk && !list_empty(&rx->jobs)) {
		it = list_first_entry(&rx->jobs, struct au_item, list);
		if (it->state != IT_FILLING && !rx_job_begin(rx, it)) {
			list_move_tail(&it->list, &failed);
			continue;
		}
		if (au_rx_fill_from(&rx->fill, block, rx->planes, rx->blk, &pos)) {
			struct video_entity_job_t *job = it->job;

			au_sync(rx->fill_va, job->out_buf.buf[0].size, VOS_DMA_TO_DEVICE);
			au_rx_out_props(job->out_prop.p, out_prop_room(job), &rx->fill);
			rx->fill_va = NULL;
			list_move_tail(&it->list, &finished);
		}
	}
	gen = rx->codec_gen;	/* of the jobs finished here: a stop after them starts a new one */
	spin_unlock_irqrestore(&rx->lock, flags);

	list_for_each_entry_safe(it, n, &failed, list) {
		list_del(&it->list);
		rx->failed++;
		au_job_finish(it->job, false);
		kfree(it);
	}
	list_for_each_entry_safe(it, n, &finished, list) {
		list_del(&it->list);
		rx->done++;
		/*
		 * coded channels: encoded and finished by the codec work queue;
		 * a coded job that cannot be queued fails (not PCM as if coded)
		 */
		if (rx->cfg.width != 16 || !au_codec_rx_coded(it->job))
			au_job_finish(it->job, true);
		else if (au_codec_rx_finish(it->job, rx->dev, rx->cfg.rate,
					    rx->lb && rx->cfg.stereo ? 2 : 1, gen))
			au_job_finish(it->job, false);
		kfree(it);
	}
	if (rx->nlive)
		rx_live_out(rx, block);

	/* back into the ring */
	if (rx->ring_on) {
		struct kdrv_audio_trigger t = { .buf = d->buf, .user = rx, .cb = rx_block_done };

		au_sync(block, d->buf.size, VOS_DMA_FROM_DEVICE);
		if (kdrv_audioio_trigger(rx->handle, &t))
			af_err("rx dev%d: cannot requeue a block\n", rx->dev);
	}
out:
	atomic_dec(&rx->cb_active);
}

static int rx_ring_start(struct au_rx *rx)
{
	unsigned int samples, i;

	au_read_cfg(rx->handle, &rx->cfg, false);
	if (rx->lb) {
		/* the loopback's buffers are plain: one plane, stereo interleaved */
		rx->planes = 1;
		rx->nch = rx->cfg.stereo ? 2 : 1;
		rx->fb = au_frame_bytes(rx->cfg.width, rx->cfg.stereo);
	} else {
		rx->planes = rx->cfg.tdm > 2 ? rx->cfg.tdm : 2;
		rx->nch = rx->planes;
		rx->fb = rx->cfg.width / 8;
	}
	samples = rx->cfg.rate / (au_ls_fps > 0 ? au_ls_fps : 25);
	rx->blk = ALIGN(samples * rx->fb, 64);
	for (i = 0; i < RX_BLOCKS; i++) {
		rx->block[i] = kzalloc(rx->planes * rx->blk, GFP_KERNEL);
		if (!rx->block[i])
			goto nomem;
	}
	rx->ring_on = true;
	for (i = 0; i < RX_BLOCKS; i++) {
		struct kdrv_audio_trigger t = {
			.buf = {
				.addr_pa = virt_to_phys(rx->block[i]),
				.addr_va = (unsigned long)rx->block[i],
				.size = rx->planes * rx->blk,
			},
			.user = rx,
			.cb = rx_block_done,
		};

		au_sync(rx->block[i], t.buf.size, VOS_DMA_FROM_DEVICE);
		if (kdrv_audioio_trigger(rx->handle, &t)) {
			af_err("rx dev%d: the engine refused the ring\n", rx->dev);
			rx_ring_stop(rx);
			return -EIO;
		}
	}
	af_flow("rx dev%d: ring of %u x %u planes x %u bytes\n", rx->dev, RX_BLOCKS, rx->planes,
		rx->blk);
	return 0;
nomem:
	while (i--) {
		kfree(rx->block[i]);
		rx->block[i] = NULL;
	}
	return -ENOMEM;
}

static void rx_ring_stop(struct au_rx *rx)
{
	unsigned int i;

	WRITE_ONCE(rx->ring_on, false);
	smp_mb();
	if (rx->handle >= 0)
		kdrv_audioio_set(rx->handle, KDRV_AUDIO_CAP_STOP, NULL);
	while (atomic_read(&rx->cb_active))
		usleep_range(500, 1000);
	for (i = 0; i < RX_BLOCKS; i++) {
		kfree(rx->block[i]);
		rx->block[i] = NULL;
	}
}

static int rx_putjob(void *param)
{
	struct video_entity_job_t *job = param;
	unsigned int dev = EM_FD_ENGINE(job->fd);
	struct au_item *it;
	struct au_rx *rx;
	unsigned long flags;

	if (dev >= RX_DEVS || !rxs[dev].ring_on)
		goto fail;
	rx = &rxs[dev];
	it = kzalloc(sizeof(*it), GFP_ATOMIC);
	if (!it)
		goto fail;
	it->job = job;
	it->put_ms = now_ms();
	spin_lock_irqsave(&rx->lock, flags);
	list_add_tail(&it->list, &rx->jobs);
	rx->put++;
	spin_unlock_irqrestore(&rx->lock, flags);
	return 0;
fail:
	au_job_finish(job, false);
	return 0;
}

static int rx_stop(unsigned int fd)
{
	unsigned int dev = EM_FD_ENGINE(fd);

	if (dev < RX_DEVS)
		rx_fail_jobs(&rxs[dev]);
	return 0;
}

/* ---- live sound ---- */

struct live_buf {
	struct au_tx *tx;
	void *va;
};

static void live_done(const struct kdrv_audio_done *d, void *user)
{
	struct live_buf *lb = user;
	unsigned long flags;

	spin_lock_irqsave(&lb->tx->lock, flags);
	lb->tx->live_inflight--;
	spin_unlock_irqrestore(&lb->tx->lock, flags);
	kfree(lb->va);
	kfree(lb);
}

/* queue one live buffer of samples on tx: src (16-bit mono), or silence */
static int live_send(struct au_tx *tx, const short *src, unsigned int samples)
{
	unsigned int size = samples * 2 * (tx->cfg.stereo ? 2 : 1);
	struct kdrv_audio_trigger t = { };
	struct live_buf *lb;
	unsigned long flags;

	spin_lock_irqsave(&tx->lock, flags);
	if (tx->live_inflight >= LIVE_MAX_INFLIGHT) {
		spin_unlock_irqrestore(&tx->lock, flags);
		return -EBUSY;
	}
	tx->live_inflight++;
	spin_unlock_irqrestore(&tx->lock, flags);
	lb = kmalloc(sizeof(*lb), GFP_ATOMIC);
	if (lb)
		lb->va = kzalloc(size, GFP_ATOMIC);
	if (!lb || !lb->va)
		goto undo;
	lb->tx = tx;
	if (src) {
		au_mono_to_out(lb->va, src, samples, tx->cfg.stereo);
		if (tx->volume != AU_DEFAULT_VOLUME)
			au_volume_s16(lb->va, size / 2, tx->volume);
	}
	au_sync(lb->va, size, VOS_DMA_TO_DEVICE);
	t.buf.addr_pa = virt_to_phys(lb->va);
	t.buf.addr_va = (unsigned long)lb->va;
	t.buf.size = size;
	t.user = lb;
	t.cb = live_done;
	if (!kdrv_audioio_trigger(tx->handle, &t))
		return 0;
	kfree(lb->va);
undo:
	kfree(lb);
	spin_lock_irqsave(&tx->lock, flags);
	tx->live_inflight--;
	spin_unlock_irqrestore(&tx->lock, flags);
	return -ENOMEM;
}

/*
 * Play one channel of a recorded block on every live target, converted to
 * its rate. A target whose engine has nothing queued (first block, or
 * after an underrun) gets LIVE_PREFILL blocks of silence first, so
 * playback runs that far behind the recording and a block arriving just
 * after the playback took its last buffer does not stop it.
 */
static void rx_live_out(struct au_rx *rx, const void *block)
{
	unsigned int samples = rx->blk / rx->fb, i, k, nlive, n;
	struct au_live_target live[LIVE_TARGETS];
	short *mono = NULL, *out;
	unsigned long flags;

	if (rx->cfg.width != 16)
		return;
	spin_lock_irqsave(&rx->lock, flags);
	nlive = rx->nlive;
	memcpy(live, rx->live, sizeof(live));
	spin_unlock_irqrestore(&rx->lock, flags);
	if (rx->nch > rx->planes) {	/* interleaved: one channel taken out */
		mono = kmalloc(samples * sizeof(short), GFP_ATOMIC);
		if (!mono)
			return;
	}
	for (i = 0; i < nlive; i++) {
		struct au_tx *tx = live[i].tx;
		unsigned int queued = 1;
		const short *src;

		if (tx->handle < 0 || live[i].ch >= rx->nch)
			continue;
		if (mono) {
			au_ch_extract(mono, (const short *)block + live[i].ch, samples, rx->nch);
			src = mono;
		} else {
			src = (const short *)((const char *)block + live[i].ch * rx->blk);
		}
		n = au_rs_out_len(&live[i].rs, samples);
		out = kmalloc(n * sizeof(short), GFP_ATOMIC);
		if (!out)
			continue;
		n = au_rs_run(&live[i].rs, out, src, samples);
		kdrv_audioio_get(tx->handle, KDRV_AUDIO_OUT_QUEUED, &queued);
		if (!queued)
			for (k = 0; k < LIVE_PREFILL; k++)
				live_send(tx, NULL, n);
		live_send(tx, out, n);
		kfree(out);
		/* the converter's state goes on with the target, if it is still there */
		spin_lock_irqsave(&rx->lock, flags);
		for (k = 0; k < rx->nlive; k++)
			if (rx->live[k].tx == tx)
				rx->live[k].rs.last = live[i].rs.last;
		spin_unlock_irqrestore(&rx->lock, flags);
	}
	kfree(mono);
}

/* ---- device open / close (dev_lock held) ---- */

static int rx_open(struct au_rx *rx)
{
	int ret;

	if (rx->handle >= 0)
		return 0;
	if (rx->lb && lb_partner(rx)->handle < 0) {
		af_err("RX chip(0) dev_no(%d), this is a loopback device. Open the corresponding RX chip(0) dev_no(%d) first.\n",
		       rx->dev, lb_partner(rx)->dev);
		return -EINVAL;
	}
	rx->handle = kdrv_audioio_open(0, rx_engine(rx->dev));
	if (rx->handle < 0)
		return -ENODEV;
	ret = rx_ring_start(rx);
	if (ret) {
		kdrv_audioio_close(rx->handle);
		rx->handle = -1;
	}
	return ret;
}

static void rx_close_if_unused(struct au_rx *rx)
{
	if (rx->handle < 0 || rx->fd_open || rx->nlive)
		return;
	rx_ring_stop(rx);
	rx_fail_jobs(rx);
	kdrv_audioio_close(rx->handle);
	rx->handle = -1;
}

/*
 * The HDMI port on the wire: stereo frames; the application's mono PCM
 * widened (L = R). -EBUSY if the DAI could not be switched (busy with the
 * other TX path in mono): mono PCM then plays as before, stereo cannot.
 */
static int tx_hdmi_stereo(struct au_tx *tx)
{
	unsigned int one = 1;

	if (!tx->cfg.stereo && !kdrv_audioio_set(tx->handle, KDRV_AUDIO_OUT_STEREO, &one))
		au_read_cfg(tx->handle, &tx->cfg, true);
	tx->widen = tx->cfg.stereo && hdmi_user_ch[tx->dev] == 1;
	return tx->cfg.stereo ? 0 : -EBUSY;
}

static int tx_open(struct au_tx *tx)
{
	if (tx->handle >= 0)
		return 0;
	tx->handle = kdrv_audioio_open(0, tx_engine(tx->dev));
	if (tx->handle < 0)
		return -ENODEV;
	au_read_cfg(tx->handle, &tx->cfg, true);
	if (au_tx_dev_hdmi(tx->dev)) {
		if (!hdmi_user_ch[tx->dev])
			hdmi_user_ch[tx->dev] = tx->cfg.stereo ? 2 : 1;
		tx_hdmi_stereo(tx);
	}
	return 0;
}

static void tx_close_if_unused(struct au_tx *tx)
{
	if (tx->handle < 0 || tx->fd_open || tx->live_refs)
		return;
	tx_stop_dev(tx);		/* its completions kick the work */
	cancel_delayed_work_sync(&tx->work);
	kdrv_audioio_close(tx->handle);
	tx->handle = -1;
}

/* wait until the engine says it can run, as long as kflow_au_open_timeout_ms */
static int wait_ready(int handle)
{
	unsigned int ready = 0;
	int waited = 0;

	for (;;) {
		if (kdrv_audioio_get(handle, KDRV_AUDIO_GLOBAL_READY, &ready))
			return -EIO;
		if (ready)
			return 0;
		if (waited >= kflow_au_open_timeout_ms)
			return -ETIMEDOUT;
		msleep(100);
		waited += 100;
	}
}

static int ioc_fd_open(unsigned int fd)
{
	unsigned int dev = EM_FD_ENGINE(fd);
	int ret;

	if (EM_FD_CHIP(fd))
		return -EINVAL;
	if (EM_FD_TYPE(fd) == TYPE_AU_RENDER) {
		struct au_tx *tx;

		if (dev >= TX_DEVS)
			return -EINVAL;
		tx = &txs[dev];
		if (tx->fd_open)
			return 1;
		ret = tx_open(tx);
		if (!ret)
			ret = wait_ready(tx->handle);
		if (ret) {
			tx_close_if_unused(tx);
			return ret;
		}
		tx->fd = fd;
		tx->fd_open = true;
		return 0;
	}
	if (EM_FD_TYPE(fd) == TYPE_AU_GRAB) {
		struct au_rx *rx;

		if (dev >= RX_DEVS)
			return -EINVAL;
		rx = &rxs[dev];
		if (rx->fd_open)
			return 1;
		ret = rx_open(rx);
		if (!ret)
			ret = wait_ready(rx->handle);
		if (ret) {
			rx_close_if_unused(rx);
			return ret;
		}
		rx->fd = fd;
		rx->fd_open = true;
		return 0;
	}
	return -EINVAL;
}

static int ioc_fd_close(unsigned int fd)
{
	unsigned int dev = EM_FD_ENGINE(fd);

	if (EM_FD_TYPE(fd) == TYPE_AU_RENDER && dev < TX_DEVS) {
		if (!txs[dev].fd_open)
			return 1;
		txs[dev].fd_open = false;
		tx_stop_dev(&txs[dev]);
		tx_close_if_unused(&txs[dev]);
		return 0;
	}
	if (EM_FD_TYPE(fd) == TYPE_AU_GRAB && dev < RX_DEVS) {
		if (!rxs[dev].fd_open)
			return 1;
		rxs[dev].fd_open = false;
		rx_fail_jobs(&rxs[dev]);
		rx_close_if_unused(&rxs[dev]);
		return 0;
	}
	return -EINVAL;
}

static int ioc_live(const struct kflow_audioio_livesound *ls)
{
	struct au_rs rs;
	struct au_rx *rx;
	struct au_tx *tx;
	unsigned long flags;
	unsigned int i;
	int ret;

	if (ls->rx_chip || ls->tx_chip || ls->rx_dev >= RX_DEVS || ls->tx_dev >= TX_DEVS)
		return -EINVAL;
	rx = &rxs[ls->rx_dev];
	tx = &txs[ls->tx_dev];

	for (i = 0; i < rx->nlive; i++)
		if (rx->live[i].tx == tx)
			break;
	if (!ls->enable) {
		if (i == rx->nlive)
			return 0;
		spin_lock_irqsave(&rx->lock, flags);
		rx->live[i] = rx->live[--rx->nlive];
		spin_unlock_irqrestore(&rx->lock, flags);
		tx->live_refs--;
		tx_close_if_unused(tx);
		rx_close_if_unused(rx);
		return 0;
	}
	if (i < rx->nlive) {
		spin_lock_irqsave(&rx->lock, flags);
		rx->live[i].ch = ls->rx_ch;
		spin_unlock_irqrestore(&rx->lock, flags);
		return 0;
	}
	if (rx->nlive >= LIVE_TARGETS || ls->rx_ch >= (unsigned int)au_ls_max_rx_ch_num)
		return -EINVAL;
	ret = tx_open(tx);
	if (ret)
		return ret;
	tx->live_refs++;
	ret = rx_open(rx);
	if (!ret && (au_rs_init(&rs, rx->cfg.rate, tx->cfg.rate) || rx->cfg.width != 16 ||
		     tx->cfg.width != 16)) {
		af_err("live sound needs rates that are integer multiples of each other and 16-bit PCM (%u -> %u Hz)\n",
		       rx->cfg.rate, tx->cfg.rate);
		ret = -EINVAL;
	}
	if (ret) {
		tx->live_refs--;
		tx_close_if_unused(tx);
		rx_close_if_unused(rx);
		return ret;
	}
	spin_lock_irqsave(&rx->lock, flags);
	rx->live[rx->nlive].tx = tx;
	rx->live[rx->nlive].ch = ls->rx_ch;
	rx->live[rx->nlive].rs = rs;
	rx->nlive++;
	spin_unlock_irqrestore(&rx->lock, flags);
	return 0;
}

/* ---- ioctls ---- */

static int dev_handle(unsigned int is_tx, unsigned int chip, unsigned int dev, int *h)
{
	if (chip || dev >= (is_tx ? TX_DEVS : RX_DEVS))
		return -EINVAL;
	*h = is_tx ? txs[dev].handle : rxs[dev].handle;
	return 0;
}

static unsigned int one_param_id(unsigned int is_tx, unsigned int id)
{
	switch (id) {
	case KFLOW_AUDIOIO_PARAM_CHANNEL_NUM:
		return is_tx ? KDRV_AUDIO_OUT_CHANNEL_NUMBER : KDRV_AUDIO_CAP_CHANNEL_NUMBER;
	case KFLOW_AUDIOIO_PARAM_OPMODE:
		return KDRV_AUDIO_GLOBAL_OPMODE;
	case KFLOW_AUDIOIO_PARAM_BITCLK:
		return KDRV_AUDIO_GLOBAL_BITCLK_RATIO;
	}
	return 0;
}

static void refresh_cfg(unsigned int is_tx, unsigned int dev)
{
	if (is_tx && txs[dev].handle >= 0) {
		au_read_cfg(txs[dev].handle, &txs[dev].cfg, true);
		if (au_tx_dev_hdmi(dev))	/* a one-param set may have made it mono */
			txs[dev].widen = txs[dev].cfg.stereo && hdmi_user_ch[dev] == 1;
	}
	if (!is_tx && rxs[dev].handle >= 0)
		au_read_cfg(rxs[dev].handle, &rxs[dev].cfg, false);
}

/* set or get one kdrv parameter: on the open engine, or on a short-lived one (init) */
static int one_param(struct kflow_audioio_one_param *p, bool set, bool init)
{
	unsigned int kid = one_param_id(p->is_tx, p->id);
	int h, ret, tmp = -1;

	if (!kid)
		return -EINVAL;
	ret = dev_handle(p->is_tx, p->chip, p->dev, &h);
	if (ret)
		return ret;
	if (set && !p->is_tx && rxs[p->dev].lb) {
		af_err("RX init dev_no(%d): can't set init param for the loopback device\n", p->dev);
		return -EINVAL;
	}
	if (h < 0) {
		if (!init)
			return -ENODEV;
		tmp = kdrv_audioio_open(0, dev_engine(p->is_tx, p->dev));
		if (tmp < 0)
			return -ENODEV;
		h = tmp;
	} else if (set && !p->is_tx && rxs[p->dev].ring_on) {
		return -EBUSY;	/* the vendor refuses while jobs are queued */
	}
	ret = set ? kdrv_audioio_set(h, kid, &p->value) : kdrv_audioio_get(h, kid, &p->value);
	if (tmp >= 0)
		kdrv_audioio_close(tmp);
	if (!ret && set)
		refresh_cfg(p->is_tx, p->dev);
	return ret ? -EINVAL : 0;
}

static int basic_param(struct kflow_audioio_basic_param *b, bool set)
{
	unsigned int prev_ch = 0;
	struct au_cfg c;
	int h, ret;

	ret = dev_handle(b->is_tx, b->chip, b->dev, &h);
	if (ret)
		return ret;
	if (!set) {
		ret = h >= 0 ? (au_read_cfg(h, &c, b->is_tx), 0) : au_peek_cfg(b->is_tx, b->dev, &c);
		if (ret)
			return ret;
		b->sample_rate = c.rate;
		b->sample_size = c.width;
		b->channel_type = b->is_tx && b->dev < TX_DEVS ?
				  au_tx_report_ch(b->dev, c.stereo, hdmi_user_ch[b->dev]) :
				  c.stereo ? 2 : 1;
		b->target_rate = !b->is_tx && b->minor < MAX_MINORS ?
				 rxs[b->dev].target_rate[b->minor] : 0;
		return 0;
	}
	if (h < 0)
		return -ENODEV;
	if (!b->is_tx && rxs[b->dev].lb) {
		/* the vendor's: the loopback follows its DAI */
		if (b->sample_rate || b->sample_size || b->channel_type)
			af_err("RX Warning. Loopback device's paramaters(sr,bit,mode) can't change. chip(%d) dev_no(%d)\n",
			       b->chip, b->dev);
		return 0;
	}
	if (!b->is_tx && rxs[b->dev].ring_on && (b->sample_rate || b->sample_size ||
						 b->channel_type)) {
		/* the record engine runs from open to close: stop it for the change */
		rx_ring_stop(&rxs[b->dev]);
		ret = 0;
		if (b->sample_rate && kdrv_audioio_set(h, KDRV_AUDIO_GLOBAL_SAMPLE_RATE, &b->sample_rate))
			ret = -EINVAL;
		if (b->sample_size && kdrv_audioio_set(h, KDRV_AUDIO_GLOBAL_BIT_WIDTH, &b->sample_size))
			ret = -EINVAL;
		if (b->channel_type) {
			unsigned int st = b->channel_type == 2;

			if (kdrv_audioio_set(h, KDRV_AUDIO_CAP_STEREO, &st))
				ret = -EINVAL;
		}
		if (rx_ring_start(&rxs[b->dev]) && !ret)
			ret = -EIO;
	} else {
		ret = 0;
		if (b->sample_rate && kdrv_audioio_set(h, KDRV_AUDIO_GLOBAL_SAMPLE_RATE, &b->sample_rate))
			ret = -EINVAL;
		if (b->sample_size && kdrv_audioio_set(h, KDRV_AUDIO_GLOBAL_BIT_WIDTH, &b->sample_size))
			ret = -EINVAL;
		if (b->channel_type && b->is_tx && au_tx_dev_hdmi(b->dev)) {
			/* the application's channels; the wire stays stereo */
			prev_ch = hdmi_user_ch[b->dev];
			hdmi_user_ch[b->dev] = b->channel_type == 2 ? 2 : 1;
		} else if (b->channel_type) {
			unsigned int st = b->channel_type == 2;

			if (kdrv_audioio_set(h, b->is_tx ? KDRV_AUDIO_OUT_STEREO : KDRV_AUDIO_CAP_STEREO,
					     &st))
				ret = -EINVAL;
		}
	}
	if (!b->is_tx && b->target_rate && b->minor < MAX_MINORS)
		rxs[b->dev].target_rate[b->minor] = b->target_rate;
	refresh_cfg(b->is_tx, b->dev);
	if (b->is_tx && au_tx_dev_hdmi(b->dev) && txs[b->dev].handle >= 0 &&
	    tx_hdmi_stereo(&txs[b->dev]) && hdmi_user_ch[b->dev] == 2) {
		/* stereo PCM on a DAI left mono: refused, as a failed OUT_STEREO set was */
		hdmi_user_ch[b->dev] = prev_ch;
		tx_hdmi_stereo(&txs[b->dev]);
		ret = -EINVAL;
	}
	return ret;
}

static long kflow_audioio_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *ua = (void __user *)arg;
	union {
		struct kflow_audioio_fd fd;
		struct kflow_audioio_hw_spec hw;
		struct kflow_audioio_dev_param dp;
		struct kflow_audioio_dev_status ds;
		struct kflow_audioio_volume vol;
		struct kflow_audioio_livesound ls;
		struct kflow_audioio_basic_param bp;
		struct kflow_audioio_one_param op;
		struct kflow_audioio_kdrv_status ks;
	} u;
	unsigned int sz = _IOC_SIZE(cmd);
	bool out = false;
	struct au_cfg c;
	int ret, h;

	if (_IOC_TYPE(cmd) != KFLOW_AUDIOIO_MAGIC || sz > sizeof(u))
		return -ENOTTY;
	if (copy_from_user(&u, ua, sz))
		return -EFAULT;

	mutex_lock(&dev_lock);
	switch (cmd) {
	case KFLOW_AUDIOIO_IOC_FD_OPEN:
		ret = ioc_fd_open(u.fd.fd);
		if (ret == 1) {
			af_flow("fd %#x already open\n", u.fd.fd);
			ret = 0;
		}
		break;
	case KFLOW_AUDIOIO_IOC_FD_CLOSE:
		ret = ioc_fd_close(u.fd.fd);
		if (ret == 1)
			ret = 0;
		break;
	case KFLOW_AUDIOIO_IOC_HW_SPEC_INFO:
		u.hw.in_align = 4;
		u.hw.out_align = 4;
		ret = 0;
		out = true;
		break;
	case KFLOW_AUDIOIO_IOC_GET_DEV_PARAM:
		ret = dev_handle(u.dp.is_tx, u.dp.chip, u.dp.dev, &h);
		if (!ret)
			ret = h >= 0 ? (au_read_cfg(h, &c, u.dp.is_tx), 0) :
			      au_peek_cfg(u.dp.is_tx, u.dp.dev, &c);
		if (!ret) {
			u.dp.sample_rate = c.rate;
			u.dp.sample_size = c.width;
			u.dp.channel_type = u.dp.is_tx && u.dp.dev < TX_DEVS ?
					    au_tx_report_ch(u.dp.dev, c.stereo,
							    hdmi_user_ch[u.dp.dev]) :
					    c.stereo ? 2 : 1;
			u.dp.channel_num = c.tdm;
			u.dp.is_master = c.master == 1;
			out = true;
		}
		break;
	case KFLOW_AUDIOIO_IOC_SET_DEV_PARAM:
		ret = 0;	/* the vendor ignores it too */
		break;
	case KFLOW_AUDIOIO_IOC_DEV_STATUS:
		ret = dev_handle(u.ds.is_tx, u.ds.chip, u.ds.dev, &h);
		if (ret)
			break;
		if (u.ds.is_tx) {
			struct au_tx *tx = &txs[u.ds.dev];

			u.ds.job_count = tx->put - tx->done - tx->failed;
			u.ds.xrun = u.ds.queued = 0;
			if (h >= 0) {
				kdrv_audioio_get(h, KDRV_AUDIO_OUT_UNDERRUN, &u.ds.xrun);
				kdrv_audioio_get(h, KDRV_AUDIO_OUT_QUEUED, &u.ds.queued);
			}
		} else {
			struct au_rx *rx = &rxs[u.ds.dev];

			u.ds.job_count = rx->put - rx->done - rx->failed;
			u.ds.xrun = u.ds.queued = 0;
			if (h >= 0) {
				kdrv_audioio_get(h, KDRV_AUDIO_CAP_OVERRUN, &u.ds.xrun);
				kdrv_audioio_get(h, KDRV_AUDIO_CAP_QUEUED, &u.ds.queued);
			}
		}
		out = true;
		break;
	case KFLOW_AUDIOIO_IOC_VOLUME:
		ret = dev_handle(1, u.vol.chip, u.vol.dev, &h);
		if (!ret)
			txs[u.vol.dev].volume = min(u.vol.volume, 100u);
		break;
	case KFLOW_AUDIOIO_IOC_LIVESOUND:
		ret = ioc_live(&u.ls);
		break;
	case KFLOW_AUDIOIO_IOC_GET_BASIC:
	case KFLOW_AUDIOIO_IOC_SET_BASIC:
		ret = basic_param(&u.bp, cmd == KFLOW_AUDIOIO_IOC_SET_BASIC);
		out = cmd == KFLOW_AUDIOIO_IOC_GET_BASIC && !ret;
		break;
	case KFLOW_AUDIOIO_IOC_GET_ONE_PARAM:
	case KFLOW_AUDIOIO_IOC_SET_ONE_PARAM:
	case KFLOW_AUDIOIO_IOC_GET_INIT_PARAM:
	case KFLOW_AUDIOIO_IOC_SET_INIT_PARAM:
		ret = one_param(&u.op, cmd == KFLOW_AUDIOIO_IOC_SET_ONE_PARAM ||
				       cmd == KFLOW_AUDIOIO_IOC_SET_INIT_PARAM,
				cmd == KFLOW_AUDIOIO_IOC_GET_INIT_PARAM ||
				cmd == KFLOW_AUDIOIO_IOC_SET_INIT_PARAM);
		out = !ret && (cmd == KFLOW_AUDIOIO_IOC_GET_ONE_PARAM ||
			       cmd == KFLOW_AUDIOIO_IOC_GET_INIT_PARAM);
		break;
	case KFLOW_AUDIOIO_IOC_KDRV_STATUS:
		ret = dev_handle(u.ks.is_tx, u.ks.chip, u.ks.dev, &h);
		if (!ret)
			ret = h >= 0 ? (kdrv_audioio_get(h, KDRV_AUDIO_GLOBAL_READY, &u.ks.ready) ?
					-EIO : 0) : -ENODEV;
		out = !ret;
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&dev_lock);
	if (!ret && out && copy_to_user(ua, &u, sz))
		ret = -EFAULT;
	return ret;
}

static const struct file_operations kflow_audioio_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = kflow_audioio_ioctl,
	NVT_COMPAT_PTR_IOCTL
};

static struct miscdevice kflow_audioio_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = KFLOW_AUDIOIO_DEV_NAME,
	.fops = &kflow_audioio_fops,
};

/* ---- em entities ---- */

static struct video_entity_ops_t rx_ops = { .putjob = rx_putjob, .stop = rx_stop };
static struct video_entity_ops_t tx_ops = { .putjob = tx_putjob, .stop = tx_stop };
static struct video_entity_t rx_entity = {
	.type = TYPE_AU_GRAB, .name = "acap", .chips = 1, .engines = RX_DEVS, .minors = 1,
	.ops = &rx_ops,
};
static struct video_entity_t tx_entity = {
	.type = TYPE_AU_RENDER, .name = "aout", .chips = 1, .engines = TX_DEVS, .minors = 1,
	.ops = &tx_ops,
};

/* ---- /proc/videograph/kflow_audioio ---- */

static void show_cfg(struct seq_file *m, const char *type, int dev, int handle, unsigned int eng,
		     const struct au_cfg *c, unsigned int queued)
{
	seq_printf(m, "   %s     0      %d: 0x%08x        %6u          %2u     %2u,         %4u          %4u   %4u   %s\n",
		   type, dev, eng, c->rate, c->width, c->stereo, c->tdm, c->ratio, queued,
		   handle < 0 ? "closed" : c->master ? "master" : "slave");
}

static int param_show(struct seq_file *m, void *v)
{
	int n;

	seq_puts(m, "#type  chip dev_no: kdrv_engine  sample_rate   bit_width   type,  channel_num  bitclk_ratio  queue  op_mode\n");
	mutex_lock(&dev_lock);
	for (n = 0; n < RX_DEVS; n++) {
		struct au_cfg c = rxs[n].cfg;
		unsigned int q = 0;

		if (rxs[n].handle >= 0)
			kdrv_audioio_get(rxs[n].handle, KDRV_AUDIO_CAP_QUEUED, &q);
		else if (au_peek_cfg(false, n, &c))
			memset(&c, 0, sizeof(c));
		show_cfg(m, rxs[n].lb ? "LB" : "RX", n, rxs[n].handle, rx_engine(n), &c, q);
	}
	for (n = 0; n < TX_DEVS; n++) {
		struct au_cfg c = txs[n].cfg;
		unsigned int q = 0;

		if (txs[n].handle >= 0)
			kdrv_audioio_get(txs[n].handle, KDRV_AUDIO_OUT_QUEUED, &q);
		else if (au_peek_cfg(true, n, &c))
			memset(&c, 0, sizeof(c));
		show_cfg(m, "TX", n, txs[n].handle, tx_engine(n), &c, q);
	}
	mutex_unlock(&dev_lock);
	seq_puts(m, "#  type: 0(mono) 1(stereo)\n");
	seq_puts(m, "Usage: echo [r|t] [dev#] [param] [value] > param\n");
	seq_puts(m, "#param: s(sr) w(bit) t(type) r(bitclk) m(mode) n(ch num) a(accumul time)\n");
	return 0;
}

static ssize_t param_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char buf[64], dir, p;
	unsigned int dev, val, id = 0;
	int h, ret;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ub, len))
		return -EFAULT;
	buf[len] = 0;
	if (sscanf(buf, "%c %u %c %u", &dir, &dev, &p, &val) != 4 || (dir != 'r' && dir != 't'))
		return -EINVAL;
	if (p == 'a') {
		kflow_audio_start_accum_ms = val;
		return len;
	}
	switch (p) {
	case 's': id = KDRV_AUDIO_GLOBAL_SAMPLE_RATE; break;
	case 'w': id = KDRV_AUDIO_GLOBAL_BIT_WIDTH; break;
	case 't': id = dir == 't' ? KDRV_AUDIO_OUT_STEREO : KDRV_AUDIO_CAP_STEREO; break;
	case 'r': id = KDRV_AUDIO_GLOBAL_BITCLK_RATIO; break;
	case 'm': id = KDRV_AUDIO_GLOBAL_OPMODE; break;
	case 'n': id = dir == 't' ? KDRV_AUDIO_OUT_CHANNEL_NUMBER : KDRV_AUDIO_CAP_CHANNEL_NUMBER; break;
	default: return -EINVAL;
	}
	mutex_lock(&dev_lock);
	ret = dev_handle(dir == 't', 0, dev, &h);
	if (!ret) {
		int tmp = h < 0 ? kdrv_audioio_open(0, dev_engine(dir == 't', dev)) : -1;

		ret = (h >= 0 || tmp >= 0) && !kdrv_audioio_set(h >= 0 ? h : tmp, id, &val) ?
		      0 : -EINVAL;
		if (tmp >= 0)
			kdrv_audioio_close(tmp);
		refresh_cfg(dir == 't', dev);
	}
	mutex_unlock(&dev_lock);
	pr_info("kflow_audio: Set param %s.\n", ret ? "failed" : "successfully");
	return ret ? ret : len;
}

static void show_jobs(struct seq_file *m, struct list_head *jobs, spinlock_t *lock)
{
	struct au_item *it;
	unsigned long flags;

	spin_lock_irqsave(lock, flags);
	list_for_each_entry(it, jobs, list)
		seq_printf(m, "   job(%u): fd(%#x) %s, put %u ms ago\n", it->job->id, it->job->fd,
			   item_state_name[it->state], now_ms() - it->put_ms);
	spin_unlock_irqrestore(lock, flags);
}

static int acap_job_show(struct seq_file *m, void *v)
{
	int n;

	for (n = 0; n < RX_DEVS; n++) {
		seq_printf(m, "RX dev(%d) items:\n", n);
		show_jobs(m, &rxs[n].jobs, &rxs[n].lock);
	}
	return 0;
}

static int aout_job_show(struct seq_file *m, void *v)
{
	int n;

	for (n = 0; n < TX_DEVS; n++) {
		seq_printf(m, " -> TX dev(%d) items:\n", n);
		show_jobs(m, &txs[n].jobs, &txs[n].lock);
	}
	return 0;
}

static int acap_param_show(struct seq_file *m, void *v)
{
	int n, k;

	for (n = 0; n < RX_DEVS; n++) {
		struct au_rx *rx = &rxs[n];

		seq_printf(m, "  dev(%d)%s: fd(%#x) kdrv_handle(%#x) %s, planes %u x %u bytes, frame_samples %u, ch_bmp %#x\n",
			   n, rx->lb ? " loopback" : "", rx->fd, rx->handle,
			   rx->ring_on ? "recording" : "idle", rx->planes, rx->blk, rx->frame_samples,
			   rx->ch_bmp);
		for (k = 0; k < MAX_MINORS; k++)
			if (rx->target_rate[k])
				seq_printf(m, "    ch%d target rate %u (not resampled)\n", k,
					   rx->target_rate[k]);
	}
	return 0;
}

static int aout_param_show(struct seq_file *m, void *v)
{
	int n;

	for (n = 0; n < TX_DEVS; n++)
		seq_printf(m, "  dev(%d)%s: fd(%#x) kdrv_handle(%#x) volume %u, accumulate %d ms\n", n,
			   n >= KFLOW_AUDIOIO_TX2_DEV0 ? " tx2" : "", txs[n].fd, txs[n].handle,
			   txs[n].volume, kflow_audio_start_accum_ms);
	return 0;
}

/*
 * The vendor's proc_audio_vg_info_show(): a line per present device, which
 * open_vpd's (and the vendor's) slvsys_parsing_AuRxInfoParam() /
 * AuTxInfoParam() read into the platform info's audio entries; libhdal's
 * audio capture and output find their devices there. Loopback (LB) rows
 * name the playback engine they record (the vendor's "tx(0x7001)"); our
 * TX2 devices are not in the table (the vendor has none: libhdal's
 * output devices stay what they were).
 */
#define VG_INFO_ROW "   %s     %d      %d: 0x%08x        %6u          %2u     %2u,         %4u          %4u   %4d   %s"

static int vg_info_show(struct seq_file *m, void *v)
{
	int n;

	seq_puts(m, "#type  chip dev_no: kdrv_engine  sample_rate   bit_width   type,  channel_num  bitclk_ratio  queue  op_mode Description\n");
	mutex_lock(&dev_lock);
	for (n = 0; n < RX_DEVS; n++) {
		struct au_cfg c = rxs[n].cfg;

		if (rxs[n].handle < 0 && au_peek_cfg(false, n, &c))
			continue;	/* no such device */
		if (rxs[n].lb)
			seq_printf(m, VG_INFO_ROW " tx(%#x)\n", "LB", 0, n, rx_engine(n), c.rate,
				   c.width, c.stereo, c.tdm, c.ratio, c.depth,
				   c.master ? "master" : " slave",
				   KDRV_AUDIO_ENG_TX(n - KFLOW_AUDIOIO_LB_DEV0));
		else
			seq_printf(m, VG_INFO_ROW "\n", "RX", 0, n, rx_engine(n), c.rate, c.width,
				   c.stereo, c.tdm, c.ratio, c.depth, c.master ? "master" : " slave");
	}
	for (n = 0; n < KFLOW_AUDIOIO_TX_DEVS; n++) {
		struct au_cfg c = txs[n].cfg;
		unsigned int eng = tx_engine(n);

		if (txs[n].handle < 0 && au_peek_cfg(true, n, &c))
			continue;
		seq_printf(m, VG_INFO_ROW " %s\n", "TX", 0, n, eng, c.rate, c.width, c.stereo,
			   c.tdm, c.ratio, c.depth, c.master ? "master" : " slave",
			   eng == 0x7004 ? "HDMI" : "");
	}
	mutex_unlock(&dev_lock);
	seq_puts(m, "#  type: 0(mono) 1(stereo)\n");
	return 0;
}

static int live_info_show(struct seq_file *m, void *v)
{
	int n;
	unsigned int i;

	mutex_lock(&dev_lock);
	for (n = 0; n < RX_DEVS; n++)
		for (i = 0; i < rxs[n].nlive; i++)
			seq_printf(m, "+live: RX dev(%d) ch(%u) -> TX dev(%d), %u buffers queued\n", n,
				   rxs[n].live[i].ch, rxs[n].live[i].tx->dev,
				   rxs[n].live[i].tx->live_inflight);
	mutex_unlock(&dev_lock);
	return 0;
}

static int engine_spec_show(struct seq_file *m, void *v)
{
	seq_puts(m, "kflow_audioio engine spec\n------------------------------------\n");
	seq_puts(m, " * In-Address alignment  : 4 (byte)\n * Out-Address alignment : 4 (byte)\n");
	return 0;
}

static int dbglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "TX/RX Log level = %d (0: none, 1: flow, 2: detail)\n", log_level);
	return 0;
}

static ssize_t dbglevel_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char buf[16];
	int v;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ub, len))
		return -EFAULT;
	buf[len] = 0;
	if (kstrtoint(strim(buf), 0, &v))
		return -EINVAL;
	log_level = v;
	return len;
}

static int dump_data_show(struct seq_file *m, void *v)
{
	seq_puts(m, "PCM dumping is not implemented in open_kflow_audio.\n");
	return 0;
}

static ssize_t ignore_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	return len;
}

#define AF_PROC(name, wfn) \
static int name##_open(struct inode *i, struct file *f) \
{ \
	return single_open(f, name##_show, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, .proc_read = seq_read, .proc_lseek = seq_lseek, \
	.proc_release = single_release, .proc_write = wfn, \
}
AF_PROC(engine_spec, ignore_write);
AF_PROC(dbglevel, dbglevel_write);
AF_PROC(dump_data, ignore_write);
AF_PROC(param, param_write);
AF_PROC(aout_job, ignore_write);
AF_PROC(aout_param, ignore_write);
AF_PROC(acap_job, ignore_write);
AF_PROC(acap_param, ignore_write);
/* read_iter: open_vpd reads vg_info with kernel_read() */
static int vg_info_open(struct inode *i, struct file *f)
{
	return single_open(f, vg_info_show, NULL);
}
static const struct proc_ops vg_info_ops = {
	.proc_open = vg_info_open, .proc_read_iter = seq_read_iter, .proc_lseek = seq_lseek,
	.proc_release = single_release, .proc_write = ignore_write,
};
AF_PROC(live_info, ignore_write);

static void proc_init(void)
{
	proc_root = proc_mkdir("videograph/kflow_audioio", NULL);
	if (!proc_root) {
		af_err("cannot create /proc/videograph/kflow_audioio (load open_log first)\n");
		return;
	}
	proc_create("engine_spec", 0644, proc_root, &engine_spec_ops);
	proc_create("dbglevel", 0644, proc_root, &dbglevel_ops);
	proc_create("dump_data", 0644, proc_root, &dump_data_ops);
	proc_create("param", 0644, proc_root, &param_ops);
	proc_create("aout_job", 0644, proc_root, &aout_job_ops);
	proc_create("aout_param", 0644, proc_root, &aout_param_ops);
	proc_create("acap_job", 0644, proc_root, &acap_job_ops);
	proc_create("acap_param", 0644, proc_root, &acap_param_ops);
	proc_create("vg_info", 0644, proc_root, &vg_info_ops);
	proc_create("live_info", 0644, proc_root, &live_info_ops);
}

/* ---- module ---- */

static int __init kflow_audio_init(void)
{
	int n, ret;

	for (n = 0; n < RX_DEVS; n++) {
		rxs[n].dev = n;
		rxs[n].lb = n >= KFLOW_AUDIOIO_LB_DEV0;
		rxs[n].handle = -1;
		spin_lock_init(&rxs[n].lock);
		atomic_set(&rxs[n].cb_active, 0);
		INIT_LIST_HEAD(&rxs[n].jobs);
		rxs[n].frame_samples = AU_DEFAULT_FRAME_SAMPLES;
	}
	for (n = 0; n < TX_DEVS; n++) {
		txs[n].dev = n;
		txs[n].handle = -1;
		txs[n].volume = AU_DEFAULT_VOLUME;
		spin_lock_init(&txs[n].lock);
		INIT_LIST_HEAD(&txs[n].jobs);
		INIT_DELAYED_WORK(&txs[n].work, tx_work);
	}
	BUILD_BUG_ON(RX_DEVS != AU_CODEC_RX_DEVS || TX_DEVS != AU_CODEC_TX_DEVS);
	ret = au_codec_init();
	if (ret)
		return ret;
	ret = video_entity_register(&rx_entity);
	if (ret) {
		au_codec_exit();
		return ret;
	}
	ret = video_entity_register(&tx_entity);
	if (ret)
		goto err_rx;
	ret = misc_register(&kflow_audioio_misc);
	if (ret)
		goto err_tx;
	proc_init();
	return 0;
err_tx:
	video_entity_deregister(&tx_entity);
err_rx:
	video_entity_deregister(&rx_entity);
	au_codec_exit();
	return ret;
}

static void __exit kflow_audio_exit(void)
{
	int n;

	misc_deregister(&kflow_audioio_misc);
	proc_remove(proc_root);
	mutex_lock(&dev_lock);
	for (n = 0; n < RX_DEVS; n++) {
		rxs[n].fd_open = false;
		rxs[n].nlive = 0;
	}
	for (n = 0; n < TX_DEVS; n++) {
		txs[n].fd_open = false;
		txs[n].live_refs = 0;
	}
	for (n = 0; n < RX_DEVS; n++)
		rx_close_if_unused(&rxs[n]);
	for (n = 0; n < TX_DEVS; n++)
		tx_close_if_unused(&txs[n]);
	mutex_unlock(&dev_lock);
	au_codec_exit();	/* record jobs it holds finish first */
	/*
	 * the paths are closed: nvt_audio's close waited for their last
	 * completions (which free items and kick the playback work), so
	 * nothing queues either work any more
	 */
	for (n = 0; n < TX_DEVS; n++)
		cancel_delayed_work_sync(&txs[n].work);
	video_entity_deregister(&tx_entity);
	video_entity_deregister(&rx_entity);
	flush_work(&au_unmap_work);
}

module_init(kflow_audio_init);
module_exit(kflow_audio_exit);
MODULE_DESCRIPTION("NA51103 HDAL audio flow (open kflow_audio)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.000");
