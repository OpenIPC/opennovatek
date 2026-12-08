// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_audio: the codecs of the HDAL audio flow (see
 * au_codec_logic.h). Record jobs with a coded channel are finished by an
 * ordered work queue after their channels are encoded in place; playback
 * jobs with a coded stream are decoded into a buffer of their own, which
 * the engine plays instead of the job's.
 */
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <kwrap/cpu.h>
#include "kflow_logic.h"
#include "au_codec_logic.h"
#include "au_codec.h"

static struct workqueue_struct *au_codec_wq;
static struct au_enc_state *enc[AU_CODEC_RX_DEVS][AU_MAX_CH];
static struct au_dec_state *dec[AU_CODEC_TX_DEVS];
static DEFINE_MUTEX(au_codec_lock);		/* enc[], dec[] allocation */

struct au_codec_rx_work {
	struct work_struct work;
	struct video_entity_job_t *job;
	unsigned int dev, rate, nch, gen;
};

int au_codec_rx_coded(struct video_entity_job_t *job)
{
	return au_rx_job_coded(job->in_prop.p, job->in_prop.max_p_num ?
			       job->in_prop.max_p_num : MAX_HUGE_PROPERTIES);
}

/* a kernel address of a job buffer (process context) */
static void *codec_map(const struct video_buf_t *b, bool *unmap)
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

static struct au_enc_state *enc_get(unsigned int dev, unsigned int ch)
{
	struct au_enc_state *s;

	mutex_lock(&au_codec_lock);
	s = enc[dev][ch];
	if (!s)
		s = enc[dev][ch] = vzalloc(sizeof(*s));
	mutex_unlock(&au_codec_lock);
	return s;
}

static void rx_work_fn(struct work_struct *w)
{
	struct au_codec_rx_work *rw = container_of(w, struct au_codec_rx_work, work);
	struct video_entity_job_t *job = rw->job;
	struct video_buf_t *b = &job->out_buf.buf[0];
	unsigned int imax = job->in_prop.max_p_num ? job->in_prop.max_p_num : MAX_HUGE_PROPERTIES;
	unsigned int omax = job->out_prop.max_p_num ? job->out_prop.max_p_num :
			    MAX_PROCESS_PROPERTIES;
	struct video_property_t *o = job->out_prop.p;
	unsigned int i, stride = 0, off[AU_MAX_CH] = { 0 }, has_off[AU_MAX_CH] = { 0 };
	bool unmap, ok = true;
	u8 *va = codec_map(b, &unmap);

	if (!va || !o) {
		ok = false;
		goto out;
	}
	/*
	 * the layout the record flow used: the job's own channel offsets
	 * (in, as open_usr_proc's au grab), else planes at the distance it
	 * reported (out, pch 0)
	 */
	for (i = 0; job->in_prop.p && i < imax && job->in_prop.p[i].id; i++)
		if (job->in_prop.p[i].id == AU_PROP_BUF_OFFSET && job->in_prop.p[i].pch < AU_MAX_CH) {
			off[job->in_prop.p[i].pch] = job->in_prop.p[i].value;
			has_off[job->in_prop.p[i].pch] = 1;
		}
	for (i = 0; i < omax && o[i].id; i++)
		if (o[i].id == AU_PROP_BUF_OFFSET && o[i].pch == 0) {
			stride = o[i].value;
			break;
		}
	for (i = 0; i < omax && o[i].id; i++) {
		unsigned int ch = o[i].pch, t, start;
		struct au_enc_state *s;

		if (o[i].id != AU_PROP_BUF_LENGTH || ch >= AU_MAX_CH)
			continue;
		t = au_rx_ch_type(job->in_prop.p, imax, ch);
		if (!au_ct_coded(t))
			continue;
		start = has_off[ch] ? off[ch] : stride * ch;
		/* (the offsets come from the job: no wrap-around in the check) */
		if (start > b->size || o[i].value > b->size - start ||
		    !(s = enc_get(rw->dev, ch))) {
			ok = false;
			continue;
		}
		if (s->gen != rw->gen) {	/* the first job of a new recording */
			au_enc_reset(s);
			s->gen = rw->gen;
		}
		if (au_enc_setup(s, t, rw->rate, rw->nch) < 0) {
			ok = false;
			continue;
		}
		vos_cpu_dcache_sync((VOS_ADDR)(unsigned long)(va + start), ALIGN(o[i].value, 64),
				    VOS_DMA_FROM_DEVICE);
		o[i].value = au_enc_plane(s, va + start, o[i].value);
		vos_cpu_dcache_sync((VOS_ADDR)(unsigned long)(va + start), ALIGN(o[i].value + 1, 64),
				    VOS_DMA_TO_DEVICE);
	}
	if (unmap)
		memunmap(va);
out:
	job->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
	if (job->callback)
		job->callback(job);
	kfree(rw);
}

int au_codec_rx_finish(struct video_entity_job_t *job, unsigned int dev, unsigned int rate,
		       unsigned int nch, unsigned int gen)
{
	struct au_codec_rx_work *rw;

	if (dev >= AU_CODEC_RX_DEVS || !au_codec_wq)
		return -1;
	rw = kzalloc(sizeof(*rw), GFP_ATOMIC);
	if (!rw)
		return -1;
	INIT_WORK(&rw->work, rx_work_fn);
	rw->job = job;
	rw->dev = dev;
	rw->rate = rate;
	rw->nch = nch;
	rw->gen = gen;
	queue_work(au_codec_wq, &rw->work);
	return 0;
}

void *au_codec_tx_decode(struct video_entity_job_t *job, unsigned int dev, const void *in,
			 unsigned int len, unsigned int out_ch, unsigned int rate,
			 unsigned int *out_len)
{
	unsigned int max = job->in_prop.max_p_num ? job->in_prop.max_p_num : MAX_HUGE_PROPERTIES;
	unsigned int t = 0, bound;
	struct au_dec_state *s;
	void *out;

	*out_len = 0;
	if (!au_prop_find(job->in_prop.p, max, AU_PROP_DEC_TYPE, &t) || !au_ct_coded(t & 0xf) ||
	    dev >= AU_CODEC_TX_DEVS || !in)
		return NULL;
	t &= 0xf;
	/* the bitstream the datain put (the buffer may be larger) */
	if (au_prop_find(job->in_prop.p, max, ID_BITSTREAM_SIZE, &bound) && bound && bound < len)
		len = bound;
	mutex_lock(&au_codec_lock);
	s = dec[dev];
	if (!s)
		s = dec[dev] = vzalloc(sizeof(*s));
	mutex_unlock(&au_codec_lock);
	if (!s)
		return ERR_PTR(-ENOMEM);
	if (s->rate != rate || s->nch != out_ch) {
		s->rate = rate;
		s->nch = out_ch;
		s->ready = 0;
	}
	bound = au_dec_bound(t, in, len, out_ch);
	out = bound ? kmalloc(bound, GFP_KERNEL) : NULL;	/* the engine's DMA reads it */
	if (!out)
		return ERR_PTR(-ENOMEM);
	*out_len = au_dec_run(s, t, in, len, out, out_ch, bound) & ~3u;
	vos_cpu_dcache_sync((VOS_ADDR)(unsigned long)out, ALIGN(*out_len ? *out_len : 4, 64),
			    VOS_DMA_TO_DEVICE);
	return out;
}

int au_codec_init(void)
{
	au_codec_wq = alloc_ordered_workqueue("au_codec", 0);
	return au_codec_wq ? 0 : -ENOMEM;
}

void au_codec_exit(void)
{
	unsigned int d, c;

	if (au_codec_wq)
		destroy_workqueue(au_codec_wq);	/* runs what is queued */
	au_codec_wq = NULL;
	for (d = 0; d < AU_CODEC_RX_DEVS; d++)
		for (c = 0; c < AU_MAX_CH; c++) {
			vfree(enc[d][c]);
			enc[d][c] = NULL;
		}
	for (d = 0; d < AU_CODEC_TX_DEVS; d++) {
		vfree(dec[d]);
		dec[d] = NULL;
	}
}
