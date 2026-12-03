// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: motion and tamper detection (docs/vcap316-hw.md
 * 8.1). Each channel has an MD block in its register area (region at
 * +0x138/+0x13C, parameters +0x140..+0x18F, buffer addresses
 * +0x1F0..+0x1FC) and three DDR buffers: GAU (the model, 32 bytes a MB
 * and a 16-byte trailer), EVT (events, 2 bits a MB, 64-byte rows) and LVL
 * (which of the four parameter levels each MB uses, same layout). 0x6438
 * bit ch runs it, 0x643C bit ch restarts its learning.
 *
 * The MD registers are channel registers like the scaler's: while the
 * channel runs they reach the hardware through the update list of its
 * next frame, otherwise they are written at once. The buffers come from
 * the driver (cap_md[3] / HOST_INIT buf_src 0, allocated on first use) or
 * from the library (MD_BUFFER_ASSIGN). The App reads the events from
 * EVT (MD_GET_INFO gives its addresses); tamper alarms go to em as
 * VG_TAMPER_ALARM / VG_TAMPER_ALARM_RELEASE.
 */
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include "vcap_int.h"

/* a channel register word changed in want[]: now if the channel is idle */
static void md_commit(struct vcap_dev *d, int ch, u32 off)
{
	struct vcap_ch *c = &d->ch[ch];
	u32 w = off / 4;

	if (c->active)
		return;
	c->hw[w] = c->want[w];
	vcap_wr(d, VCAP_CH_BASE(ch) + off, c->hw[w]);
}

static bool md_bufs(struct vcap_ch *c)
{
	return c->md_gau.pa && c->md_evt.pa && c->md_lvl.pa;
}

static void md_regs_bufs(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];

	c->want[CH_MD_DMA(0) / 4] = c->md_gau.pa & ~0xfu;
	c->want[CH_MD_DMA(1) / 4] = c->md_lvl.pa & ~0xfu;
	c->want[CH_MD_DMA(2) / 4] = c->md_evt.pa & ~0xfu;
	c->want[CH_MD_DMA(3) / 4] = c->md_evt.pa & ~0xfu;
}

static void md_regs_region(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];
	u32 *w = c->want;

	w[CH_MD(0x138) / 4] = vcap_md_reg_start(&c->md_rgn);
	w[CH_MD(0x13c) / 4] = vcap_md_reg_mb(&c->md_rgn);
	w[CH_MD(0x140) / 4] = (w[CH_MD(0x140) / 4] & ~0xffffu) | (8192 / (c->md_rgn.size * c->md_rgn.size));
}

static void md_hw_on(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];

	if (!c->active || !c->md_req || !md_bufs(c) || vcap_md_region_check(&c->md_rgn))
		return;
	vcap_wr(d, MD_EN, vcap_rd(d, MD_EN) | BIT(ch));
	vcap_wr(d, MD_RESET, vcap_rd(d, MD_RESET) | BIT(ch));
	c->md_on = true;
}

static void md_hw_off(struct vcap_dev *d, int ch)
{
	vcap_wr(d, MD_EN, vcap_rd(d, MD_EN) & ~BIT(ch));
	d->ch[ch].md_on = false;
}

/* device bring-up: the defaults of every channel that exists (step 17) */
void vcap_md_ch_init(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];
	u32 off;

	vcap_md_defaults(c->want);
	for (off = CH_MD(0x140); off < CH_MD_END; off += 4)
		md_commit(d, ch, off);
}

/* channel start (host lock): region for the capture size, buffers, then run */
void vcap_md_ch_start(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];
	struct vcap_input_dev_t *in = vcap_input_get(c->vi);
	u32 h = c->in.prog ? c->in.height : c->in.height / 2;

	vcap_md_region_auto(c->in.width, h, c->md_size_user, in ? vcap_tdm_hw(in->tdm) : 0,
			    c->sub, d->md_x_max, d->md_y_max, &c->md_rgn);
	md_regs_region(d, ch);
	md_regs_bufs(d, ch);
}

/* after ch_setup wrote the registers */
static void md_after_start(struct vcap_dev *d, int ch)
{
	md_hw_on(d, ch);
}

void vcap_md_ch_stop(struct vcap_dev *d, int ch)
{
	md_hw_off(d, ch);
	d->ch[ch].td_alarm = false;
}

/* a frame's MD status (interrupt, host lock): count it, follow the tamper alarm */
void vcap_md_frame(struct vcap_host *h, int ch, bool md_done, bool tamper)
{
	struct vcap_ch *c = &h->dev->ch[ch];

	if (!c->md_on)
		return;
	if (md_done)
		c->md_frames++;
	else
		return;
	if (tamper)
		c->md_tamper_frames++;
	if (tamper != c->td_alarm) {
		c->td_alarm = tamper;
		h->notify_pending[ch] |= tamper ? NOTIFY_TAMPER_ON : NOTIFY_TAMPER_OFF;
	}
}

/* ---- buffers ---- */

static int buf_alloc(struct device *dev, struct vcap_md_buf *b, u32 size)
{
	dma_addr_t pa;

	b->va = dma_alloc_coherent(dev, size, &pa, GFP_KERNEL);
	if (!b->va)
		return -ENOMEM;
	b->pa = pa;
	b->size = size;
	b->ddr_id = 0;
	b->own = true;
	return 0;
}

static void buf_free(struct device *dev, struct vcap_md_buf *b)
{
	if (b->va) {
		if (b->own)
			dma_free_coherent(dev, b->size, b->va, b->pa);
		else
			memunmap(b->va);
	}
	memset(b, 0, sizeof(*b));
}

/* driver buffers for a channel (mlock held, may sleep) */
static int md_alloc(struct vcap_host *h, int ch)
{
	struct vcap_dev *d = h->dev;
	struct vcap_ch *c = &d->ch[ch];
	struct device *dev = &h->pdev->dev;
	struct vcap_md_buf g = { 0 }, e = { 0 }, l = { 0 };
	unsigned long flags;

	if (md_bufs(c))
		return 0;
	if (d->md_buf_src) {
		vcap_err("ch#%d: MD buffers come from the library (MD_BUFFER_ASSIGN)\n", ch);
		return -1;
	}
	if (buf_alloc(dev, &g, vcap_md_gau_size(d->md_x_max, d->md_y_max)) ||
	    buf_alloc(dev, &e, vcap_md_evt_size(d->md_y_max)) ||
	    buf_alloc(dev, &l, vcap_md_evt_size(d->md_y_max))) {
		buf_free(dev, &g);
		buf_free(dev, &e);
		buf_free(dev, &l);
		vcap_err("ch#%d: no memory for the MD buffers\n", ch);
		return -1;
	}
	spin_lock_irqsave(&h->lock, flags);
	c->md_gau = g;
	c->md_evt = e;
	c->md_lvl = l;
	md_regs_bufs(d, ch);
	md_commit(d, ch, CH_MD_DMA(0));
	md_commit(d, ch, CH_MD_DMA(1));
	md_commit(d, ch, CH_MD_DMA(2));
	md_commit(d, ch, CH_MD_DMA(3));
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

void vcap_md_free(struct vcap_host *h, struct vcap_dev *d)
{
	int ch;

	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		buf_free(&h->pdev->dev, &d->ch[ch].md_gau);
		buf_free(&h->pdev->dev, &d->ch[ch].md_evt);
		buf_free(&h->pdev->dev, &d->ch[ch].md_lvl);
	}
}

/* ---- the kdrv side ---- */

static struct vcap_dev *md_dev(struct vcap_host *h, int ch)
{
	struct vcap_dev *d = h ? h->dev : NULL;

	if (!d || ch < 0 || ch >= VCAP_CH_MAX || !d->ch[ch].exists)
		return NULL;
	return d;
}

int vcap_md_ctrl(struct vcap_host *h, int ch, bool en)
{
	struct vcap_dev *d;
	unsigned long flags;
	int r = 0;

	mutex_lock(&h->mlock);
	d = md_dev(h, ch);
	if (!d || !d->md_support) {
		r = -1;
		goto out;
	}
	if (en && md_alloc(h, ch)) {
		r = -1;
		goto out;
	}
	spin_lock_irqsave(&h->lock, flags);
	d->ch[ch].md_req = en;
	if (en)
		md_hw_on(d, ch);	/* or at the channel's start */
	else
		vcap_md_ch_stop(d, ch);
	spin_unlock_irqrestore(&h->lock, flags);
out:
	mutex_unlock(&h->mlock);
	return r;
}

int vcap_md_info(struct vcap_host *h, int ch, struct vcap_ioc_md_info_t *p)
{
	struct vcap_dev *d;
	struct vcap_ch *c;
	unsigned long flags;

	spin_lock_irqsave(&h->lock, flags);
	d = md_dev(h, ch);
	if (!d) {
		spin_unlock_irqrestore(&h->lock, flags);
		return -1;
	}
	c = &d->ch[ch];
	p->enable = c->md_on;
	p->mb_x_start = c->md_rgn.x_start;
	p->mb_y_start = c->md_rgn.y_start;
	p->mb_x_num = c->md_rgn.x_num;
	p->mb_y_num = c->md_rgn.y_num;
	p->mb_x_size = p->mb_y_size = c->md_rgn.size ? c->md_rgn.size :
				      (c->md_size_user ? c->md_size_user : 16);
	p->event_pa = c->md_evt.pa;
	p->event_va = (u32)(unsigned long)c->md_evt.va;
	p->event_size = c->md_evt.size;
	p->event_ddrid = c->md_evt.ddr_id;
	p->level_pa = c->md_lvl.pa;
	p->level_va = (u32)(unsigned long)c->md_lvl.va;
	p->level_size = c->md_lvl.size;
	p->level_ddrid = c->md_lvl.ddr_id;
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

int vcap_md_param(struct vcap_host *h, int ch, bool set, bool td, u32 pid, u32 level, u32 *val)
{
	struct vcap_dev *d;
	unsigned long flags;
	u32 before[VCAP_CH_WORDS], off;
	int r;

	spin_lock_irqsave(&h->lock, flags);
	d = md_dev(h, ch);
	if (!d) {
		spin_unlock_irqrestore(&h->lock, flags);
		return -1;
	}
	if (!set) {
		r = td ? vcap_td_param_get(d->ch[ch].want, pid, val) :
			 vcap_md_param_get(d->ch[ch].want, pid, level, val);
		spin_unlock_irqrestore(&h->lock, flags);
		return r;
	}
	/* the output mode only changes while MD is stopped */
	if (!td && pid == 4 && d->ch[ch].md_on) {
		spin_unlock_irqrestore(&h->lock, flags);
		return -1;
	}
	memcpy(before, d->ch[ch].want, sizeof(before));
	r = td ? vcap_td_param_set(d->ch[ch].want, pid, *val) :
		 vcap_md_param_set(d->ch[ch].want, pid, level, *val);
	if (!r)
		for (off = CH_MD(0x140); off < CH_MD_END; off += 4)
			if (before[off / 4] != d->ch[ch].want[off / 4])
				md_commit(d, ch, off);
	spin_unlock_irqrestore(&h->lock, flags);
	return r;
}

/* the levels of a rectangle of MBs, in LVL */
int vcap_md_mb_level(struct vcap_host *h, int ch, const struct vcap_ioc_md_mb_level_t *p)
{
	struct vcap_dev *d;
	struct vcap_ch *c;
	unsigned long flags;
	u32 x, y;
	int r = -1;

	spin_lock_irqsave(&h->lock, flags);
	d = md_dev(h, ch);
	if (!d || p->level > 3)
		goto out;
	c = &d->ch[ch];
	/* LVL: 256 MBs (64 bytes) per row, as many rows as the buffer holds */
	if (!c->md_lvl.va || !vcap_md_span_ok(p->x_start, p->x_num, 256) ||
	    !vcap_md_span_ok(p->y_start, p->y_num, c->md_lvl.size / VCAP_MD_ROW_BYTES))
		goto out;
	for (y = p->y_start; y < p->y_start + p->y_num; y++)
		for (x = p->x_start; x < p->x_start + p->x_num; x++)
			vcap_md_map_set(c->md_lvl.va, x, y, p->level);
	wmb();
	r = 0;
out:
	spin_unlock_irqrestore(&h->lock, flags);
	return r;
}

int vcap_md_buf_assign(struct vcap_host *h, int ch, const struct vcap_ioc_md_buf_t *p)
{
	struct vcap_md_buf g = { 0 }, e = { 0 }, l = { 0 };
	struct vcap_dev *d;
	unsigned long flags;
	int r = -1;

	mutex_lock(&h->mlock);
	d = md_dev(h, ch);
	if (!d || d->ch[ch].md_on || md_bufs(&d->ch[ch]))
		goto out;
	if ((p->sta.paddr | p->event.paddr | p->level.paddr) & 0xf || !p->sta.paddr ||
	    !p->event.paddr || !p->level.paddr)
		goto out;
	if (p->sta.size < vcap_md_gau_size(p->mb_x_num_max, p->mb_y_num_max) ||
	    p->event.size < vcap_md_evt_size(p->mb_y_num_max) ||
	    p->level.size < vcap_md_evt_size(p->mb_y_num_max))
		goto out;
	if ((u64)p->sta.paddr + p->sta.size > 0x100000000ull ||
	    (u64)p->event.paddr + p->event.size > 0x100000000ull ||
	    (u64)p->level.paddr + p->level.size > 0x100000000ull)
		goto out;
	g = (struct vcap_md_buf){ p->sta.paddr, p->sta.size, p->sta.ddr_id };
	e = (struct vcap_md_buf){ p->event.paddr, p->event.size, p->event.ddr_id };
	l = (struct vcap_md_buf){ p->level.paddr, p->level.size, p->level.ddr_id };
	g.va = memremap(g.pa, g.size, MEMREMAP_WB);
	e.va = memremap(e.pa, e.size, MEMREMAP_WB);
	l.va = memremap(l.pa, l.size, MEMREMAP_WB);
	if (!g.va || !e.va || !l.va) {
		buf_free(&h->pdev->dev, &g);
		buf_free(&h->pdev->dev, &e);
		buf_free(&h->pdev->dev, &l);
		goto out;
	}
	memset(g.va, 0, g.size);
	memset(e.va, 0, e.size);
	memset(l.va, 0, l.size);
	spin_lock_irqsave(&h->lock, flags);
	d->ch[ch].md_gau = g;
	d->ch[ch].md_evt = e;
	d->ch[ch].md_lvl = l;
	md_regs_bufs(d, ch);
	md_commit(d, ch, CH_MD_DMA(0));
	md_commit(d, ch, CH_MD_DMA(1));
	md_commit(d, ch, CH_MD_DMA(2));
	md_commit(d, ch, CH_MD_DMA(3));
	if (d->ch[ch].md_req)
		md_hw_on(d, ch);
	spin_unlock_irqrestore(&h->lock, flags);
	r = 0;
out:
	mutex_unlock(&h->mlock);
	return r;
}

int vcap_md_buf_release(struct vcap_host *h, int ch)
{
	struct vcap_md_buf g, e, l;
	struct vcap_dev *d;
	unsigned long flags;
	int r = -1;

	mutex_lock(&h->mlock);
	d = md_dev(h, ch);
	if (!d)
		goto out;
	spin_lock_irqsave(&h->lock, flags);
	vcap_md_ch_stop(d, ch);
	g = d->ch[ch].md_gau;
	e = d->ch[ch].md_evt;
	l = d->ch[ch].md_lvl;
	memset(&d->ch[ch].md_gau, 0, sizeof(g));
	memset(&d->ch[ch].md_evt, 0, sizeof(e));
	memset(&d->ch[ch].md_lvl, 0, sizeof(l));
	spin_unlock_irqrestore(&h->lock, flags);
	buf_free(&h->pdev->dev, &g);
	buf_free(&h->pdev->dev, &e);
	buf_free(&h->pdev->dev, &l);
	r = 0;
out:
	mutex_unlock(&h->mlock);
	return r;
}

int vcap_md_reset(struct vcap_host *h, int ch)
{
	struct vcap_dev *d;
	unsigned long flags;
	int r = -1;

	spin_lock_irqsave(&h->lock, flags);
	d = md_dev(h, ch);
	if (d) {
		if (d->ch[ch].md_on)
			vcap_wr(d, MD_RESET, vcap_rd(d, MD_RESET) | BIT(ch));
		r = 0;
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return r;
}

/* 16 or 32: the region is recomputed, MD paused around it */
int vcap_md_mb_size(struct vcap_host *h, int ch, bool set, u32 *size)
{
	struct vcap_dev *d;
	struct vcap_ch *c;
	unsigned long flags;
	int r = -1;

	spin_lock_irqsave(&h->lock, flags);
	d = md_dev(h, ch);
	if (!d)
		goto out;
	c = &d->ch[ch];
	if (!set) {
		*size = c->md_rgn.size ? c->md_rgn.size : (c->md_size_user ? c->md_size_user : 16);
		r = 0;
		goto out;
	}
	if (*size != 16 && *size != 32)
		goto out;
	c->md_size_user = *size;
	if (c->active) {
		bool on = c->md_on;

		if (on)
			md_hw_off(d, ch);
		vcap_md_ch_start(d, ch);
		if (on)
			md_hw_on(d, ch);
	}
	r = 0;
out:
	spin_unlock_irqrestore(&h->lock, flags);
	return r;
}

int vcap_td_info(struct vcap_host *h, int ch, struct vcap_ioc_td_info_t *p)
{
	struct vcap_dev *d;
	unsigned long flags;
	u32 type = 0;
	int r = -1;

	spin_lock_irqsave(&h->lock, flags);
	d = md_dev(h, ch);
	if (d) {
		vcap_td_param_get(d->ch[ch].want, 0, &type);
		p->type = type;
		p->alarm = d->ch[ch].td_alarm;
		r = 0;
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return r;
}

/* called by ch_setup after the channel's registers are in */
void vcap_md_ch_started(struct vcap_dev *d, int ch)
{
	md_after_start(d, ch);
}
