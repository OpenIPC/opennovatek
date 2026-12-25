// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_audio (NA51068): the em entities the HDAL's audio in and out
 * run on (usr_proc's au grab / au render triggers, vpd's audio graphs):
 *
 * - "acap68", TYPE_AU_GRAB: a record job on record device d (the fd's
 *   engine; minor when the engine is 0 and the minor names another device)
 *   holds au_frame_samples (0xc02) samples of each channel the job names
 *   (au_channel_bmp 0xc03, else all of the device's), at the channel's
 *   au_buf_offset (0xc05) in the job's buffer, or in the vendor layout
 *   (equal planes) without offsets; the output properties say where (the
 *   NA51103 layout helpers, ../../na51103/kflow_audio/kflow_logic.h).
 * - "aout68", TYPE_AU_RENDER: a playback job's input buffer, 16-bit mono
 *   at the record rate, goes to playback device d (the fd's minor: the
 *   SDK's library opens device n as engine 1 minor n); the job finishes once
 *   all of it is queued (au_bs_length 0x700 = its size).
 *
 * The data moves through open_nvt_audio's kdrv_audioio_trigger() without
 * waiting, from a work item every 10 ms; jobs queue in order per device.
 * Jobs fail while the engine is not open (no AU_DEV_INIT_DSP yet).
 *
 * putjob and stop run under em's em_ops_lock (a spinlock, interrupts
 * off): they only queue and mark jobs. A stop moves the device's jobs to
 * a dead list, or marks the one the worker is moving data for; the worker
 * fails them (their mapping undone, memunmap sleeps) and destroys the
 * device's codec states (a mutex, vfree) in process context.
 */
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <kflow_common/em.h>
#include <audioio/audio68.h>
#include <audioio/au68_codec.h>
#include <kwrap/cpu.h>
#include "../../na51103/kflow_audio/kflow_logic.h"
#include "au68_vg.h"

#define VG_DEVS		4
#define VG_POLL_MS	10

struct vg_job {
	struct list_head list;
	struct video_entity_job_t *job;
	void *va;
	bool unmap;
	int started;
	bool cancel;			/* stopped while the worker had it */
	struct au_rx_fill fill;		/* record */
	unsigned int coded_len[AU_MAX_CH];	/* record: a coded channel's bytes (0: PCM) */
	unsigned int pos;		/* playback: bytes queued */
	unsigned int len;		/* playback: bytes to play */
	void *pcm;			/* playback: a coded job's decoded PCM */
};

static struct {
	spinlock_t lock;
	struct list_head rx[VG_DEVS], tx[VG_DEVS];
	struct list_head dead;		/* stopped, to fail from the worker */
	struct vg_job *cur;		/* the job the worker is moving data for */
	struct delayed_work work;
	int up;
	struct au68_vg_stats st;
	/* the codec type of each record channel / playback device that coded (to destroy at stop) */
	unsigned char enc_type[AU68_CHAN_MAX], dec_type[VG_DEVS];
	/* devices stopped (bit d) whose codec states the worker destroys */
	unsigned long codec_stop_rx, codec_stop_tx;
} vg;

static int vg_param(int id)
{
	struct au68_cfg c = { .param = id };

	return kdrv_audioio_get(AU68_CFG_NORMAL, &c);
}

static void *vg_map(const struct video_buf_t *b, bool *unmap)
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
	*unmap = true;
	return memremap(b->addr_pa, b->size, MEMREMAP_WB);
}

static void vg_finish(struct vg_job *j, bool ok)
{
	if (j->unmap && j->va && j->va != j->pcm)
		memunmap(j->va);
	kfree(j->pcm);
	j->job->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
	if (ok)
		vg.st.done++;
	else
		vg.st.failed++;
	if (j->job->callback)
		j->job->callback(j->job);
	kfree(j);
}

/*
 * The device of an entity fd. The SDK's library opens a playback device n
 * as engine 1 minor n (audioout_init_p(): pif_alloc_user_fd_for_hdal(0x80,
 * 0, 1, n); its graphs' render sns 0x80000100 + n) and a record device n
 * as engine 0 minor n: a render's device is its minor. A record fd with
 * an engine names that engine's device (as before).
 */
static unsigned int vg_dev(unsigned int fd)
{
	unsigned int e = EM_FD_ENGINE(fd), m = EM_FD_MINOR(fd);

	if (EM_FD_TYPE(fd) == TYPE_AU_RENDER)
		return m < VG_DEVS ? m : VG_DEVS;
	return e ? e : m < VG_DEVS ? m : 0;
}

static unsigned int prop_max(const struct video_property_t *p, unsigned int max)
{
	return max ? max : MAX_HUGE_PROPERTIES;
}

/* property id of channel pch (any channel when pch < 0); 1: found */
static int prop_get(const struct video_property_t *p, unsigned int max, unsigned int id, int pch,
		    unsigned int *v)
{
	unsigned int i;

	for (i = 0; p && i < max && p[i].id; i++)
		if (p[i].id == id && (pch < 0 || p[i].pch == (unsigned int)pch)) {
			*v = p[i].value;
			return 1;
		}
	return 0;
}

/*
 * The codecs (the registry of kflow_audio68.c, as the vendor's flow): a
 * record channel's type is in ID_AU_TYPE_BUFLEN (type [3:0], the device's
 * channel [15:4]); 1 is PCM. The setting is the vendor's (au68_codec.h).
 */
static unsigned int rx_ch_type(const struct video_property_t *p, unsigned int max, unsigned int ch)
{
	unsigned int i;

	for (i = 0; p && i < max && p[i].id; i++)
		if (p[i].id == ID_AU_TYPE_BUFLEN && ((p[i].value >> 4) & 0xfff) == ch)
			return p[i].value & 0xf;
	return AU_TYPE_PCM;
}

/* record: the job's coded channels encoded in place; false: a codec failed or is missing */
static bool rx_encode(struct vg_job *j, int first)
{
	struct video_entity_job_t *job = j->job;
	unsigned int max = prop_max(job->in_prop.p, job->in_prop.max_p_num), ch, t, len, rate = 8000, bits = 16;
	struct au68_codec_funs fc, *f = &fc;
	struct au68_codec_setting s;
	struct module *owner;
	int r;

	prop_get(job->in_prop.p, max, ID_AU_SAMPLE_RATE, -1, &rate);
	prop_get(job->in_prop.p, max, ID_AU_SAMPLE_BITS, -1, &bits);
	for (ch = 0; ch < AU_MAX_CH; ch++) {
		if (!(j->fill.mask & (1u << ch)))
			continue;
		t = rx_ch_type(job->in_prop.p, max, ch);
		if (t <= AU_TYPE_PCM)
			continue;
		if (t >= AU_TYPE_MAX || !au68_codec_get(t, f, &owner))
			f = NULL;
		if (!f || !f->encode || first + ch >= AU68_CHAN_MAX) {
			if (f)
				au68_codec_put(owner);
			pr_err("au68_vg: no encoder for codec type %u (channel %u)\n", t, first + ch);
			return false;
		}
		memset(&s, 0, sizeof(s));
		s.enc_type = t - 2;
		s.ch = first + ch;
		s.out_max = j->fill.len;
		if (t == AU_TYPE_AAC) {
			s.aac_rate = rate;
			s.aac_sample_size = bits;
			s.aac_channels = 1;
		} else if (t == AU_TYPE_ALAW || t == AU_TYPE_ULAW) {
			s.g711_law = t == AU_TYPE_ALAW ? AU68_G711_ENC_ALAW : AU68_G711_ENC_ULAW;
			s.g711_on = 1;
		}
		len = 0;
		r = f->encode(&s, j->fill.len, (unsigned int *)(j->va + j->fill.off[ch]),
			      (unsigned int *)(j->va + j->fill.off[ch]), &len);
		au68_codec_put(owner);
		if (r || len > j->fill.len) {
			pr_err("au68_vg: codec type %u: encode failed (channel %u)\n", t, first + ch);
			return false;
		}
		/* the bitstream is read by user space, maybe through an uncached view */
		if (len)
			vos_cpu_dcache_sync((VOS_ADDR)(unsigned long)(j->va + j->fill.off[ch]),
					    ALIGN(len, 64), VOS_DMA_TO_DEVICE);
		vg.enc_type[first + ch] = t;
		/* ~0u: coded, nothing out yet (AAC waits for a whole frame) */
		j->coded_len[ch] = len ? len : ~0u;
	}
	return true;
}

/* record: the coded channels' lengths in the reported properties */
static void rx_coded_props(struct vg_job *j)
{
	struct video_property_t *p = j->job->out_prop.p;
	unsigned int max = j->job->out_prop.max_p_num ? j->job->out_prop.max_p_num :
			   MAX_PROCESS_PROPERTIES, i;

	for (i = 0; p && i < max && p[i].id; i++)
		if (p[i].id == ID_AU_BUF_LENGTH && p[i].pch < AU_MAX_CH && j->coded_len[p[i].pch])
			p[i].value = j->coded_len[p[i].pch] == ~0u ? 0 : j->coded_len[p[i].pch];
}

/* playback: a coded job decoded to 16-bit mono PCM at j->pcm; false: it cannot play */
static bool tx_decode(struct vg_job *j, int dev, unsigned int len)
{
	struct video_entity_job_t *job = j->job;
	unsigned int max = prop_max(job->in_prop.p, job->in_prop.max_p_num), t = 0, n, k, frames = 0;
	struct au68_codec_funs fc, *f = &fc;
	struct au68_codec_setting s;
	const unsigned char *in = j->va;
	struct module *owner;
	int r;

	if (!prop_get(job->in_prop.p, max, ID_AU_DEC_TYPE, -1, &t) || (t & 0xf) <= AU_TYPE_PCM)
		return true;
	t &= 0xf;
	if (t >= AU_TYPE_MAX || !au68_codec_get(t, f, &owner))
		f = NULL;
	if (!f || !f->decode) {
		if (f)
			au68_codec_put(owner);
		pr_err("au68_vg: no decoder for codec type %u (device %d)\n", t, dev);
		return false;
	}
	if (prop_get(job->in_prop.p, max, ID_BITSTREAM_SIZE, -1, &n) && n && n < len)
		len = n;
	/* the output: G.711 two bytes a byte; AAC 2048 bytes an ADTS frame (or one raw unit) */
	if (t == AU_TYPE_AAC) {
		for (k = 0; k + 7 <= len; k++)
			if (in[k] == 0xff && (in[k + 1] & 0xf6) == 0xf0) {
				n = ((in[k + 3] & 3) << 11) | (in[k + 4] << 3) | (in[k + 5] >> 5);
				frames++;
				k += n > 7 ? n - 1 : 0;
			}
		n = (frames ? frames : 1) * 2048;
	} else {
		n = 2 * len;
	}
	j->pcm = kmalloc(n ? n : 4, GFP_KERNEL);
	if (!j->pcm) {
		au68_codec_put(owner);
		return false;
	}
	memset(&s, 0, sizeof(s));
	s.ch = dev;
	s.out_max = n;
	if (!prop_get(job->in_prop.p, max, ID_AU_SAMPLE_RATE, -1, &s.rate))
		s.rate = 8000;
	if (t == AU_TYPE_ALAW || t == AU_TYPE_ULAW) {
		s.g711_law = t == AU_TYPE_ALAW ? AU68_G711_DEC_ALAW : AU68_G711_DEC_ULAW;
		s.g711_on = 1;
	}
	n = 0;
	r = f->decode(&s, len, (unsigned int *)j->va, j->pcm, &n);
	au68_codec_put(owner);
	if (r || n > s.out_max) {
		pr_err("au68_vg: codec type %u: decode failed (device %d)\n", t, dev);
		return false;
	}
	if (j->unmap)
		memunmap(j->va);
	j->unmap = false;
	j->va = j->pcm;
	j->len = n & ~1u;
	vg.dec_type[dev] = t;
	return true;
}

/* record: set the job up against device dev's channels; false: it cannot run */
static bool rx_begin(struct vg_job *j, int dev, int *first)
{
	struct video_entity_job_t *job = j->job;
	struct video_buf_t *b = &job->out_buf.buf[0];
	unsigned int max = prop_max(job->in_prop.p, job->in_prop.max_p_num);
	unsigned int fs = AU_DEFAULT_FRAME_SAMPLES, bmp = 0, v;
	int n = nvt_audio68_rec_dev(dev, first);

	if (n <= 0)
		return false;
	if (au_prop_find(job->in_prop.p, max, AU_PROP_FRAME_SAMPLES, &v) && v)
		fs = v;
	if (au_prop_find(job->in_prop.p, max, AU_PROP_CH_BMP, &v))
		bmp = v;
	j->va = vg_map(b, &j->unmap);
	if (au_rx_fill_init(&j->fill, j->va, b->size, n, bmp, job->in_prop.p, max, fs, 2))
		return false;
	if (j->fill.mask >> n)		/* channels the device does not have */
		return false;
	j->started = 1;
	return true;
}

/* record: move what is there; true when the job is full */
static bool rx_step(struct vg_job *j, int first)
{
	struct au68_xfer x;
	size_t count[AU68_CHAN_MAX] = { 0 };
	struct au68_trigger t = { &x, count, 0, O_NONBLOCK };
	unsigned int ch, want = j->fill.len - j->fill.filled, least = want;

	if (!want)
		return true;
	memset(&x, 0, sizeof(x));
	x.kbuf_ptr = (unsigned int)(unsigned long)j->va;
	for (ch = 0; ch < AU_MAX_CH; ch++) {
		if (!(j->fill.mask & (1u << ch)) || first + ch >= AU68_CHAN_MAX)
			continue;
		x.bitmap |= 1u << (first + ch);
		x.offset[first + ch] = j->fill.off[ch] + j->fill.filled;
		x.length[first + ch] = want;
	}
	/* channels of one device move in step: take what all of them have */
	if (kdrv_audioio_trigger(AU68_TRIGGER_RX, &t) < 0)
		return false;
	for (ch = 0; ch < AU68_CHAN_MAX; ch++)
		if (x.bitmap & (1u << ch))
			least = min(least, x.buf_pos[ch]);
	j->fill.filled += least;
	return j->fill.filled >= j->fill.len;
}

/* playback: queue what fits; true when all of it is queued */
static bool tx_step(struct vg_job *j, int dev)
{
	struct video_buf_t *b = &j->job->in_buf.buf[0];
	struct au68_xfer x;
	size_t count;
	struct au68_trigger t = { &x, &count, 0, O_NONBLOCK };
	int n;

	if (!j->started) {
		j->va = vg_map(b, &j->unmap);
		if (!j->va)
			return false;
		j->len = b->size & ~1u;
		j->started = 1;
		if (!tx_decode(j, dev, b->size)) {
			j->started = 2;		/* failed: the job ends */
			return false;
		}
	}
	if (j->pos >= j->len)
		return true;
	memset(&x, 0, sizeof(x));
	x.ssp_idx = dev;
	x.bitmap = dev;
	x.kbuf_ptr = (unsigned int)(unsigned long)j->va;
	x.buf_pos[dev] = j->pos;
	count = j->len - j->pos;
	n = kdrv_audioio_trigger(AU68_TRIGGER_TX, &t);
	if (n > 0)
		j->pos += n;
	return j->pos >= j->len;
}

/*
 * a stopped device's codec states go (the vendor's enc_destory / dec_destory
 * at stop); from the worker: the codec's destroy takes a mutex and vfree()s,
 * and the worker may be coding with the state
 */
static void codec_stop(unsigned int d, bool tx)
{
	struct au68_codec_funs f;
	struct module *owner;
	unsigned int ch;
	int first = 0, n;

	if (tx) {
		if (d < VG_DEVS && vg.dec_type[d]) {
			if (au68_codec_get(vg.dec_type[d], &f, &owner)) {
				if (f.dec_destory)
					f.dec_destory(d);
				au68_codec_put(owner);
			}
			vg.dec_type[d] = 0;
		}
		return;
	}
	n = nvt_audio68_rec_dev(d, &first);
	for (ch = 0; n > 0 && ch < (unsigned int)n && first + ch < AU68_CHAN_MAX; ch++) {
		if (!vg.enc_type[first + ch])
			continue;
		if (au68_codec_get(vg.enc_type[first + ch], &f, &owner)) {
			if (f.enc_destory)
				f.enc_destory(first + ch);
			au68_codec_put(owner);
		}
		vg.enc_type[first + ch] = 0;
	}
}

/* the codec states of the devices stopped since the worker last looked */
static void codec_reap(void)
{
	unsigned long flags, rx, tx;
	unsigned int d;

	spin_lock_irqsave(&vg.lock, flags);
	rx = vg.codec_stop_rx;
	tx = vg.codec_stop_tx;
	vg.codec_stop_rx = vg.codec_stop_tx = 0;
	spin_unlock_irqrestore(&vg.lock, flags);
	for (d = 0; d < VG_DEVS; d++) {
		if (rx & BIT(d))
			codec_stop(d, false);
		if (tx & BIT(d))
			codec_stop(d, true);
	}
}

/* the stopped jobs fail, the stopped devices' codec states go */
static void vg_reap(void)
{
	struct vg_job *j, *n;
	unsigned long flags;
	LIST_HEAD(gone);

	spin_lock_irqsave(&vg.lock, flags);
	list_splice_init(&vg.dead, &gone);
	spin_unlock_irqrestore(&vg.lock, flags);
	list_for_each_entry_safe(j, n, &gone, list) {
		list_del(&j->list);
		vg_finish(j, false);
	}
	codec_reap();
}

/*
 * the first job of a queue, now the worker's (after the codec states of a
 * stop before it went); *newest: the graph version of the queue's last job
 */
static struct vg_job *vg_take(struct list_head *q, unsigned int *newest)
{
	struct vg_job *j;
	unsigned long flags;

	codec_reap();
	spin_lock_irqsave(&vg.lock, flags);
	j = list_first_entry_or_null(q, struct vg_job, list);
	vg.cur = j;
	if (newest)
		*newest = j ? list_last_entry(q, struct vg_job, list)->job->ver : 0;
	spin_unlock_irqrestore(&vg.lock, flags);
	return j;
}

/*
 * The worker is done with j for now: off its queue if finished (or
 * stopped meanwhile: then failed). true if it left the queue.
 */
static bool vg_release(struct vg_job *j, bool finished, bool ok)
{
	unsigned long flags;
	bool cancel;

	spin_lock_irqsave(&vg.lock, flags);
	vg.cur = NULL;
	cancel = j->cancel;
	if (finished || cancel)
		list_del(&j->list);
	spin_unlock_irqrestore(&vg.lock, flags);
	if (cancel)
		vg_finish(j, false);
	else if (finished)
		vg_finish(j, ok);
	return finished || cancel;
}

static void vg_work(struct work_struct *w)
{
	unsigned long flags;
	bool more = false;
	int d;

	vg_reap();
	for (d = 0; d < VG_DEVS; d++) {
		struct vg_job *j;
		int first = 0;

		/* record: the oldest job of each device */
		for (;;) {
			bool ok = true, full;
			unsigned int newest;

			j = vg_take(&vg.rx[d], &newest);
			if (!j)
				break;
			/*
			 * A job of a replaced graph version that has no samples
			 * yet goes back at once (failed): the new version's jobs
			 * (another channel set: a path started or stopped) wait
			 * behind it, 20 of 128 ms each for 1024-sample jobs, and
			 * gs does not pass the old version's output on.
			 */
			if (j->job->ver != newest && (!j->started || !j->fill.filled)) {
				vg.st.dropped++;
				vg_release(j, true, false);
				continue;
			}
			if (!j->started)
				ok = rx_begin(j, d, &first);
			else if (nvt_audio68_rec_dev(d, &first) <= 0)
				ok = false;
			full = ok && rx_step(j, first);
			if (ok && full)
				ok = rx_encode(j, first);
			if (ok && full) {
				struct video_entity_job_t *job = j->job;

				au_rx_out_props(job->out_prop.p, job->out_prop.max_p_num ?
						job->out_prop.max_p_num : MAX_PROCESS_PROPERTIES,
						&j->fill);
				rx_coded_props(j);
			}
			if (!vg_release(j, !ok || full, ok))
				break;
		}
		/* playback */
		for (;;) {
			bool done, finished = true;

			j = vg_take(&vg.tx[d], NULL);
			if (!j)
				break;
			if ((int)d >= vg_param(AU68_PARM_MAXPB_CH)) {
				done = false;
			} else {
				done = tx_step(j, d);
				/* finished: all queued, or it cannot play (not mapped, decode failed) */
				finished = done || j->started == 2 || !j->va;
				if (finished)
					au_tx_out_props(j->job->out_prop.p,
							j->job->out_prop.max_p_num ?
							j->job->out_prop.max_p_num :
							MAX_PROCESS_PROPERTIES, j->pos);
			}
			if (!vg_release(j, finished, done))
				break;
		}
	}
	vg_reap();
	spin_lock_irqsave(&vg.lock, flags);
	for (d = 0; d < VG_DEVS; d++)
		more |= !list_empty(&vg.rx[d]) || !list_empty(&vg.tx[d]);
	more |= !list_empty(&vg.dead);
	spin_unlock_irqrestore(&vg.lock, flags);
	if (more && vg.up)
		schedule_delayed_work(&vg.work, max(1UL, msecs_to_jiffies(VG_POLL_MS)));
}

static int vg_put(struct video_entity_job_t *job, bool tx)
{
	unsigned int d = vg_dev(job->fd);
	struct vg_job *j;
	unsigned long flags;

	/* em_ops_lock held: no kdrv_audioio_get (its mutex) */
	if (d >= VG_DEVS || nvt_audio68_ssp_used() <= 0)
		goto fail;
	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j)
		goto fail;
	j->job = job;
	spin_lock_irqsave(&vg.lock, flags);
	list_add_tail(&j->list, tx ? &vg.tx[d] : &vg.rx[d]);
	if (tx)
		vg.st.render++;
	else
		vg.st.grab++;
	spin_unlock_irqrestore(&vg.lock, flags);
	schedule_delayed_work(&vg.work, 0);
	return 0;
fail:
	job->status = JOB_STATUS_FAIL;
	vg.st.failed++;
	if (job->callback)
		job->callback(job);
	return 0;
}

static int rx_putjob(void *param)
{
	return vg_put(param, false);
}

static int tx_putjob(void *param)
{
	return vg_put(param, true);
}

/*
 * stop (em_ops_lock held: no waiting, no unmapping): the device's queued
 * jobs go to the dead list, the one the worker has is marked, its codec
 * states are marked to go; the worker fails them and destroys them at once
 */
static void vg_stop_dev(unsigned int d, bool tx)
{
	struct vg_job *j, *n;
	unsigned long flags;

	if (d >= VG_DEVS)
		return;
	spin_lock_irqsave(&vg.lock, flags);
	list_for_each_entry_safe(j, n, tx ? &vg.tx[d] : &vg.rx[d], list) {
		if (j == vg.cur)
			j->cancel = true;
		else
			list_move_tail(&j->list, &vg.dead);
	}
	if (tx)
		vg.codec_stop_tx |= BIT(d);
	else
		vg.codec_stop_rx |= BIT(d);
	spin_unlock_irqrestore(&vg.lock, flags);
	mod_delayed_work(system_wq, &vg.work, 0);
}

static int rx_stop(unsigned int fd)
{
	vg_stop_dev(vg_dev(fd), false);
	return 0;
}

static int tx_stop(unsigned int fd)
{
	vg_stop_dev(vg_dev(fd), true);
	return 0;
}

/* at unload, the worker stopped: every job fails */
static void vg_flush(struct list_head *q)
{
	struct vg_job *j, *n;

	list_for_each_entry_safe(j, n, q, list) {
		list_del(&j->list);
		vg_finish(j, false);
	}
}

static struct video_entity_ops_t rx_ops = { .putjob = rx_putjob, .stop = rx_stop };
static struct video_entity_ops_t tx_ops = { .putjob = tx_putjob, .stop = tx_stop };
static struct video_entity_t rx_entity = {
	.type = TYPE_AU_GRAB, .name = "acap68", .chips = 1, .engines = VG_DEVS, .minors = 8,
	.ops = &rx_ops,
};
static struct video_entity_t tx_entity = {
	.type = TYPE_AU_RENDER, .name = "aout68", .chips = 1, .engines = VG_DEVS, .minors = 8,
	.ops = &tx_ops,
};

int au68_vg_init(void)
{
	int d, ret;

	spin_lock_init(&vg.lock);
	for (d = 0; d < VG_DEVS; d++) {
		INIT_LIST_HEAD(&vg.rx[d]);
		INIT_LIST_HEAD(&vg.tx[d]);
	}
	INIT_LIST_HEAD(&vg.dead);
	INIT_DELAYED_WORK(&vg.work, vg_work);
	vg.up = 1;
	ret = video_entity_register(&rx_entity);
	if (ret)
		return ret;
	ret = video_entity_register(&tx_entity);
	if (ret)
		video_entity_deregister(&rx_entity);
	return ret;
}

void au68_vg_exit(void)
{
	int d;

	video_entity_deregister(&tx_entity);
	video_entity_deregister(&rx_entity);
	vg.up = 0;
	cancel_delayed_work_sync(&vg.work);
	vg_flush(&vg.dead);
	for (d = 0; d < VG_DEVS; d++) {
		vg_flush(&vg.rx[d]);
		vg_flush(&vg.tx[d]);
	}
}

void au68_vg_stats(struct au68_vg_stats *s)
{
	*s = vg.st;
}
