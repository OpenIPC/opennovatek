// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_audio (NA51068): the PCM engine. The hardware is programmed as
 * the vendor's nvt_audio.ko programs it (docs/audio68.md has the values):
 *
 * - record: an FTSSP010 port receives TDM frames and, with channel expand,
 *   splits them into per-channel FIFOs; each channel has an FTDMAC020
 *   channel (request line from the vendor's routing) that copies its
 *   samples into a ring of 16 periods, its descriptors chained in a loop;
 * - playback: an FTDMAC030 channel feeds the port's TX FIFO from a ring
 *   of 16 periods, chained the same way.
 *
 * Progress comes from the DMA channels' descriptor counter (CFG [19:16],
 * which counts the descriptors loaded and so names the period in use),
 * polled from a timer, as the vendor does: there are no audio interrupts.
 * Readers take whole periods behind the DMA; writers fill periods ahead of
 * it; periods the DMA has played are cleared unless refilled, so a writer
 * that stops leaves silence, not a loop. Live sound (a record channel
 * copied into a playback device's ring, the vendor's LV_SOUND_MODE) runs
 * in the same poll: au68_pb_tick() in au68_logic.h.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include "au68_engine.h"

#define AU68_POLL_MS	10
#define D20_BASE0	0xFA100000
#define D20_BASE1	0xFA200000
#define D30_BASE	0xFCA00000
#define D30_FIRST_CH	7	/* from the top: the kernel's ftdmac030 has 0..4 */

struct au68_engine au68e;

static inline void wr(void __iomem *b, unsigned int off, u32 v)
{
	writel(v, b + off);
}

static inline u32 rd(void __iomem *b, unsigned int off)
{
	return readl(b + off);
}

static void __iomem *ssp_base(int id)
{
	if (id < 0 || id >= AU68_SSP_MAX)
		return NULL;
	if (!au68e.ssp[id] && au68_ssp_base(id))
		au68e.ssp[id] = ioremap(au68_ssp_base(id), 0x1000);
	return au68e.ssp[id];
}

/* a looping chain of 16 descriptors over a ring; the first is in the registers */
static void build_chain(u32 *lld, dma_addr_t lld_pa, dma_addr_t ring, unsigned int period,
			u32 src, u32 dst, int rx, u32 ctrl, unsigned int units, int words)
{
	int i;

	for (i = 0; i < AU68_PERIODS; i++) {
		u32 *d = lld + i * 8;
		dma_addr_t buf = ring + i * period;

		d[0] = rx ? src : buf;
		d[1] = rx ? buf : dst;
		d[2] = lld_pa + ((i + 1) % AU68_PERIODS) * 32;
		d[3] = ctrl;
		d[4] = units;
		if (words > 5)
			d[5] = 0;
	}
	wmb();
}

/* ---- record ---- */

static int rx_start(struct au68_rx *c, void __iomem *ssp, int ssp_id)
{
	void __iomem *d = au68e.d20[c->dmac];
	unsigned int units = c->period / 2;
	u32 ctrl = au68_d20_lld_ctrl(2);
	u32 src = au68_ssp_base(ssp_id) + au68_ssp_data(c->tdm);

	c->ring = AU68_PERIODS * c->period;
	c->va = dma_alloc_coherent(au68e.dev, c->ring, &c->pa, GFP_KERNEL);
	c->lld = dma_alloc_coherent(au68e.dev, AU68_PERIODS * 32, &c->lld_pa, GFP_KERNEL);
	if (!c->va || !c->lld)
		return -ENOMEM;
	memset(c->va, 0, c->ring);
	build_chain(c->lld, c->lld_pa, c->pa, c->period, src, 0, 1, ctrl, units, 5);
	/* the vendor's order: clear, handshake, the first block, the chain */
	wr(d, D20_TC_CLR, 1u << c->dch);
	wr(d, D20_ERR_CLR, 1u << c->dch);
	wr(d, D20_CH(c->dch) + DCH_CFG, 0x80 | c->req << 3);
	wr(d, D20_CH(c->dch) + DCH_SRC, src);
	wr(d, D20_CH(c->dch) + DCH_DST, c->pa);
	wr(d, D20_CH(c->dch) + DCH_LLP, c->lld_pa + 32);
	wr(d, D20_CH(c->dch) + DCH_SIZE, units);
	wr(d, D20_CH(c->dch) + DCH_CSR, au68_d20_csr(2));
	/* the counter is the controller's: it need not restart at 0 */
	c->cnt = (rd(d, D20_CH(c->dch) + DCH_CFG) >> 16) & 0xF;
	c->seen_ns = ktime_get_ns();
	c->rd = c->wr = 0;
	c->wr_per = 0;
	return 0;
}

static void rx_go(struct au68_rx *c)
{
	void __iomem *d = au68e.d20[c->dmac];

	wr(d, D20_CH(c->dch) + DCH_CSR, rd(d, D20_CH(c->dch) + DCH_CSR) | D20_CSR_EN);
}

static void rx_stop(struct au68_rx *c)
{
	void __iomem *d = au68e.d20[c->dmac];
	int i;

	if (d && c->va) {
		wr(d, D20_CH(c->dch) + DCH_CSR, rd(d, D20_CH(c->dch) + DCH_CSR) | D20_CSR_ABT);
		for (i = 0; i < 100 && (rd(d, D20_CH(c->dch) + DCH_CSR) & D20_CSR_EN); i++)
			udelay(10);
		wr(d, D20_CH(c->dch) + DCH_CFG, 0);
	}
	if (c->va)
		dma_free_coherent(au68e.dev, c->ring, c->va, c->pa);
	if (c->lld)
		dma_free_coherent(au68e.dev, AU68_PERIODS * 32, c->lld, c->lld_pa);
	c->va = NULL;
	c->lld = NULL;
}

/*
 * periods completed since the last poll: the counter names the one in use
 * (modulo the ring), the clock how many rings a late poll missed
 */
static unsigned int dma_advance(void __iomem *d, int dch, unsigned int *cnt, u64 period_ns,
				u64 *seen_ns)
{
	unsigned int now = (rd(d, D20_CH(dch) + DCH_CFG) >> 16) & 0xF;
	u64 t = ktime_get_ns();
	unsigned int n = au68_dma_periods((now - *cnt) & 0xF, t - *seen_ns, period_ns);

	*cnt = now;
	*seen_ns = t;
	return n;
}

/* a period's time: rate (Hz) samples of 16 bits a second */
static u64 period_ns(unsigned int period, unsigned int rate)
{
	return rate ? div_u64((u64)period / 2 * NSEC_PER_SEC, rate) : 0;
}

/* ---- playback ---- */

static int tx_start(struct au68_tx *t, void __iomem *ssp, int ssp_id)
{
	void __iomem *d = au68e.d30;
	unsigned int units = t->period / 2;
	u32 dst = au68_ssp_base(ssp_id) + SSP_DATA;

	t->ring = AU68_PERIODS * t->period;
	t->va = dma_alloc_coherent(au68e.dev, t->ring, &t->pa, GFP_KERNEL);
	t->lld = dma_alloc_coherent(au68e.dev, AU68_PERIODS * 32, &t->lld_pa, GFP_KERNEL);
	t->rs = kmalloc(t->period, GFP_KERNEL);
	if (!t->va || !t->lld || !t->rs)
		return -ENOMEM;
	memset(t->va, 0, t->ring);
	build_chain(t->lld, t->lld_pa, t->pa, t->period, 0, dst, 0, au68_d30_ctrl(2), units, 6);
	wr(d, D30_TC_CLR, 1u << t->dch);
	wr(d, D30_ERR_CLR, 1u << t->dch);
	wr(d, D30_CH(t->dch) + DCH_CFG, 1u << 13 | t->req << 9);
	wr(d, D30_CH(t->dch) + DCH_SRC, t->pa);
	wr(d, D30_CH(t->dch) + DCH_DST, dst);
	wr(d, D30_CH(t->dch) + DCH_LLP, t->lld_pa + 32);
	wr(d, D30_CH(t->dch) + DCH_SIZE, units);
	wr(d, D30_CH(t->dch) + DCH_CSR, au68_d30_ctrl(2));
	t->cnt = (rd(d, D30_CH(t->dch) + DCH_CFG) >> 16) & 0xF;
	t->seen_ns = ktime_get_ns();
	au68_pb_init(&t->pb, t->va, t->period, t->ratio, t->och);
	t->prev = 0;
	return 0;
}

static void tx_go(struct au68_tx *t)
{
	void __iomem *d = au68e.d30;

	wr(d, D30_CH(t->dch) + DCH_CSR, rd(d, D30_CH(t->dch) + DCH_CSR) | D30_CTRL_EN);
}

static void tx_stop(struct au68_tx *t)
{
	void __iomem *d = au68e.d30;
	int i;

	if (d && t->va) {
		/* the vendor's stop: its bit in CH_EN written 0 */
		wr(d, D30_CH_EN, ~(1u << t->dch));
		for (i = 0; i < 100 && (rd(d, D30_CH(t->dch) + DCH_CSR) & D30_CTRL_EN); i++)
			udelay(10);
		wr(d, D30_CH(t->dch) + DCH_CFG, 0);
	}
	if (t->va)
		dma_free_coherent(au68e.dev, t->ring, t->va, t->pa);
	if (t->lld)
		dma_free_coherent(au68e.dev, AU68_PERIODS * 32, t->lld, t->lld_pa);
	kfree(t->rs);
	t->va = NULL;
	t->lld = NULL;
	t->rs = NULL;
}

/* ---- the poll ---- */

static void au68_poll(unsigned long data)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&au68e.lock, flags);
	for (i = 0; i < au68e.nrx; i++) {
		struct au68_rx *c = &au68e.rx[i];
		unsigned int n = dma_advance(au68e.d20[c->dmac], c->dch, &c->cnt, c->period_ns,
					     &c->seen_ns);

		c->wr += (u64)n * c->period;
		c->wr_per += n;
		if (c->wr - c->rd > c->ring - c->period) {	/* the reader fell behind */
			c->rd = c->wr - (c->ring - c->period);
			c->overrun++;
		}
	}
	for (i = 0; i < au68e.ntx; i++) {
		struct au68_tx *t = &au68e.tx[i];
		unsigned int n = dma_advance(au68e.d30, t->dch, &t->cnt, t->period_ns,
					     &t->seen_ns);
		int mode = au68e.pb_mode ? READ_ONCE(au68e.pb_mode[i]) : 1;
		int src = au68e.lv_src ? READ_ONCE(au68e.lv_src[i]) : -1;
		struct au68_src s = { NULL, 0, 0 };

		if (src >= 0 && src < au68e.nrx) {
			s.ring = au68e.rx[src].va;
			s.period = au68e.rx[src].period;
			s.wr = au68e.rx[src].wr_per;
		}
		au68_pb_tick(&t->pb, n, mode, src, s.ring ? &s : NULL);
	}
	spin_unlock_irqrestore(&au68e.lock, flags);
	wake_up_all(&au68e.wq);
	if (au68e.running)
		mod_timer(&au68e.timer, jiffies + max(1UL, msecs_to_jiffies(AU68_POLL_MS)));
}

/* ---- start / stop ---- */

int au68_engine_start(struct device *dev, const struct au68_conf *c, const struct au68_layout *l)
{
	int s, i, ret, nd20[2] = { 0, 0 }, nd30 = D30_FIRST_CH;

	memset(&au68e.rx, 0, sizeof(au68e.rx));
	memset(&au68e.tx, 0, sizeof(au68e.tx));
	au68e.dev = dev;
	au68e.nrx = au68e.ntx = 0;
	if (!au68e.d20[0]) {
		au68e.d20[0] = ioremap(D20_BASE0, 0x1000);
		au68e.d20[1] = ioremap(D20_BASE1, 0x1000);
		au68e.d30 = ioremap(D30_BASE, 0x1000);
	}
	if (!au68e.d20[0] || !au68e.d20[1] || !au68e.d30)
		return -ENOMEM;
	wr(au68e.d20[0], D20_CSR, rd(au68e.d20[0], D20_CSR) | 1);
	wr(au68e.d20[1], D20_CSR, rd(au68e.d20[1], D20_CSR) | 1);

	for (s = 0; s < AU68_SSP_PORTS; s++) {
		int id = c->a[AU68_ARR_SSP_IDX][s], ch = c->a[AU68_ARR_SSP_CHAN][s];
		int master = c->a[AU68_ARR_IS_MASTER][s], size = c->a[AU68_ARR_SAMPLE_SZ][s];
		int rec = c->a[AU68_ARR_REC_EN][s] == 1, play = c->a[AU68_ARR_PB_EN][s] == 1;
		unsigned int rate = play ? au68_out_rate(c, s) : c->a[AU68_ARR_SAMPLE_RATE][s];
		void __iomem *ssp;
		u32 cr1;
		int och;

		if (!au68_slot_used(c, s))
			continue;
		ssp = ssp_base(id);
		if (!ssp || size != 16)
			return -EINVAL;		/* 16-bit PCM only (every board) */
		och = play ? au68_tx_wire_ch(id, rec) : 1;
		cr1 = au68_ssp_cr1(master, size, max(ch, och), rate, c->a[AU68_ARR_BIT_CLK][s],
				   c->a[AU68_ARR_SSP_CLK][s]);
		if (!cr1)
			return -EINVAL;
		/* the vendor's set-up (the HDMI SSP in stereo) */
		wr(ssp, SSP_ICR, 0);
		wr(ssp, SSP_CR2, SSP_CR2_RESET);
		wr(ssp, SSP_CR0, au68_ssp_cr0(master, max(ch, och)));
		wr(ssp, SSP_CR1, cr1);
		wr(ssp, SSP_CR3, au68_ssp_cr3(size, och));
		au68e.slot_ssp[s] = id;
		if (rec) {
			wr(ssp, SSP_CR2, SSP_CR2_RXFCLR);
			for (i = 0; i < ch && au68e.nrx < AU68_CHAN_MAX; i++) {
				struct au68_rx *r = &au68e.rx[au68e.nrx];

				if (au68_rx_route(id, i, &r->dmac, &r->req) || nd20[r->dmac] >= 8)
					return -EINVAL;
				r->dch = nd20[r->dmac]++;
				r->slot = s;
				r->tdm = i;
				r->period = au68_period_bytes(c->a[AU68_ARR_SAMPLE_RATE][s]);
				r->period_ns = period_ns(r->period, c->a[AU68_ARR_SAMPLE_RATE][s]);
				ret = rx_start(r, ssp, id);
				au68e.nrx++;
				if (ret)
					return ret;
			}
			wr(ssp, SSP_ICR, SSP_ICR_RX);
			wr(ssp, SSP_CR2, SSP_CR2_EN | SSP_CR2_RXEN);
			for (i = au68e.nrx - ch; i < au68e.nrx; i++)
				rx_go(&au68e.rx[i]);
		}
		if (play) {
			struct au68_tx *t = &au68e.tx[au68e.ntx];
			int ratio = max(c->a[AU68_ARR_RESAMPLE_RATIO][s], 1);

			t->req = au68_tx_req(id);
			if (t->req < 0 || nd30 < 5)
				return -EINVAL;
			t->dch = nd30--;
			t->slot = s;
			t->ratio = ratio;
			t->och = och;
			t->period = au68_period_bytes(c->a[AU68_ARR_SAMPLE_RATE][s]) * ratio * och;
			t->period_ns = period_ns(t->period / och, rate);
			ret = tx_start(t, ssp, id);
			au68e.ntx++;
			if (ret)
				return ret;
			/* TX FIFO cleared and primed with silence, then on */
			wr(ssp, SSP_CR2, rd(ssp, SSP_CR2) | SSP_CR2_TXFCLR);
			for (i = 0; i < SSP_TX_PRIME; i++)
				wr(ssp, SSP_DATA, 0);
			wr(ssp, SSP_ICR, rd(ssp, SSP_ICR) | SSP_ICR_TX);
			tx_go(t);
			wr(ssp, SSP_CR2, (rd(ssp, SSP_CR2) & ~(SSP_CR2_TXFCLR | SSP_CR2_RXFCLR)) |
			   SSP_CR2_EN | SSP_CR2_TXDOE | SSP_CR2_TXEN);
		}
	}
	au68e.running = 1;
	setup_timer(&au68e.timer, au68_poll, 0);
	mod_timer(&au68e.timer, jiffies + 1);
	return 0;
}

/* the poll stopped, waiting transfers woken (they return); nothing freed */
void au68_engine_halt(void)
{
	if (au68e.running) {
		au68e.running = 0;
		del_timer_sync(&au68e.timer);
	}
	wake_up_all(&au68e.wq);
}

void au68_engine_stop(void)
{
	int i;

	au68_engine_halt();
	for (i = 0; i < AU68_SSP_PORTS; i++) {
		void __iomem *ssp = ssp_base(au68e.slot_ssp[i]);

		if (au68e.slot_ssp[i] >= 0 && ssp) {
			wr(ssp, SSP_CR2, 0);
			wr(ssp, SSP_ICR, 0);
		}
		au68e.slot_ssp[i] = -1;
	}
	for (i = 0; i < AU68_CHAN_MAX; i++)
		rx_stop(&au68e.rx[i]);
	for (i = 0; i < AU68_SSP_PORTS; i++)
		tx_stop(&au68e.tx[i]);
	au68e.nrx = au68e.ntx = 0;
	wake_up_all(&au68e.wq);
}

void au68_engine_init(void)
{
	int i;

	spin_lock_init(&au68e.lock);
	init_waitqueue_head(&au68e.wq);
	for (i = 0; i < AU68_SSP_PORTS; i++)
		au68e.slot_ssp[i] = -1;
}

void au68_engine_exit(void)
{
	int i;

	au68_engine_stop();
	for (i = 0; i < AU68_SSP_MAX; i++)
		if (au68e.ssp[i])
			iounmap(au68e.ssp[i]);
	if (au68e.d20[0])
		iounmap(au68e.d20[0]);
	if (au68e.d20[1])
		iounmap(au68e.d20[1]);
	if (au68e.d30)
		iounmap(au68e.d30);
	memset(au68e.ssp, 0, sizeof(au68e.ssp));
	au68e.d20[0] = au68e.d20[1] = NULL;
	au68e.d30 = NULL;
}

/* ---- transfers ---- */

static int copy_out(void *dst_k, unsigned long dst_u, int user, const void *src, size_t n)
{
	if (user)
		return copy_to_user((void __user *)dst_u, src, n) ? -EFAULT : 0;
	memcpy(dst_k, src, n);
	return 0;
}

/* bytes of record channel ch ready, and where (a run up to the ring's end) */
static size_t rx_ready(struct au68_rx *c, size_t *off)
{
	size_t avail = c->wr - c->rd;
	u32 pos;

	div_u64_rem(c->rd, c->ring, &pos);

	*off = pos;
	return min_t(size_t, avail, c->ring - pos);
}

/*
 * Copy the transfer's channels out. The channels of one transfer move in
 * step: each takes no more than the least any of them has, so a
 * multi-channel frame stays aligned.
 */
int au68_engine_read(struct au68_xfer *x, int timeout_ms, int nonblock)
{
	unsigned long end = jiffies + msecs_to_jiffies(max(timeout_ms, 0));
	unsigned long base = x->kbuf_ptr;
	int user = base < PAGE_OFFSET, total = 0, ch;

	for (;;) {
		u64 common = U64_MAX;
		unsigned long flags;
		int want_any = 0;

		spin_lock_irqsave(&au68e.lock, flags);
		for (ch = 0; ch < au68e.nrx; ch++)
			if ((x->bitmap & (1u << ch)) && x->buf_pos[ch] < x->length[ch]) {
				common = min(common, au68e.rx[ch].wr - au68e.rx[ch].rd);
				want_any = 1;
			}
		spin_unlock_irqrestore(&au68e.lock, flags);
		if (!want_any)
			break;
		if (common && common != U64_MAX) {
			for (ch = 0; ch < au68e.nrx; ch++) {
				struct au68_rx *c = &au68e.rx[ch];
				size_t left, off, n;

				if (!(x->bitmap & (1u << ch)) || x->buf_pos[ch] >= x->length[ch])
					continue;
				left = min_t(u64, common, x->length[ch] - x->buf_pos[ch]);
				while (left) {
					spin_lock_irqsave(&au68e.lock, flags);
					n = min(left, rx_ready(c, &off));
					spin_unlock_irqrestore(&au68e.lock, flags);
					if (!n)
						break;
					if (copy_out((void *)(base + x->offset[ch] + x->buf_pos[ch]),
						     base + x->offset[ch] + x->buf_pos[ch], user,
						     c->va + off, n))
						return -EFAULT;
					spin_lock_irqsave(&au68e.lock, flags);
					c->rd += n;
					spin_unlock_irqrestore(&au68e.lock, flags);
					x->buf_pos[ch] += n;
					total += n;
					left -= n;
				}
			}
			break;
		}
		if (nonblock || time_after_eq(jiffies, end) || !au68e.running)
			break;
		if (wait_event_interruptible_timeout(au68e.wq, !au68e.running || au68e_rx_any(x),
						     max(1L, (long)(end - jiffies))) < 0)
			return -ERESTARTSYS;
	}
	x->time_stamp = jiffies;
	return total;
}

bool au68e_rx_any(const struct au68_xfer *x)
{
	int ch;

	for (ch = 0; ch < au68e.nrx; ch++)
		if ((x->bitmap & (1u << ch)) && x->buf_pos[ch] < x->length[ch] &&
		    au68e.rx[ch].wr != au68e.rx[ch].rd)
			return true;
	return false;
}

/* bytes the device can take now (in its input rate) */
static size_t tx_room(struct au68_tx *t)
{
	return (u32)au68_pb_room(&t->pb) / (t->ratio * t->och);
}

/* PB_OWNER of a device: 1 an application has it (live sound stops), 0 the driver */
void au68_engine_own(int dev, int own)
{
	unsigned long flags;

	if (dev < 0 || dev >= au68e.ntx)
		return;
	spin_lock_irqsave(&au68e.lock, flags);
	au68_pb_own(&au68e.tx[dev].pb, own);
	spin_unlock_irqrestore(&au68e.lock, flags);
}

int au68_engine_owner(int dev)
{
	return dev >= 0 && dev < au68e.ntx ? READ_ONCE(au68e.tx[dev].pb.owner) : 0;
}

int au68_engine_write(int dev, const void *src_k, unsigned long src_u, int user, size_t len,
		      int timeout_ms, int nonblock, int vol)
{
	struct au68_tx *t;
	unsigned long end = jiffies + msecs_to_jiffies(max(timeout_ms, 0));
	size_t done = 0;

	if (dev < 0 || dev >= au68e.ntx)
		return -EINVAL;
	t = &au68e.tx[dev];
	len &= ~1UL;
	while (done < len) {
		unsigned long flags;
		size_t n, in, out;
		u32 pos;
		short *tmp = t->rs;
		int i, grow;

		spin_lock_irqsave(&au68e.lock, flags);
		n = min(tx_room(t), len - done);
		spin_unlock_irqrestore(&au68e.lock, flags);
		n = min_t(size_t, n & ~1UL, t->period / (t->ratio * t->och));
		if (!n) {
			if (nonblock || time_after_eq(jiffies, end) || !au68e.running)
				break;
			if (wait_event_interruptible_timeout(au68e.wq, !au68e.running || tx_room(t),
							     max(1L, (long)(end - jiffies))) < 0)
				break;
			continue;
		}
		/*
		 * the input, at the device's rate, with the volume; expanded
		 * (up-sampled, left = right) in place from the staging's end
		 */
		grow = t->ratio * t->och > 1;
		if (user) {
			if (copy_from_user(tmp + (grow ? t->period / 2 - n / 2 : 0),
					   (const void __user *)(src_u + done), n))
				return done ? done : -EFAULT;
		} else {
			memcpy(tmp + (grow ? t->period / 2 - n / 2 : 0),
			       (const char *)src_k + done, n);
		}
		in = n / 2;
		if (grow) {
			short *inp = tmp + t->period / 2 - in;

			for (i = 0; i < in; i++)
				inp[i] = au68_volume(inp[i], vol);
			out = au68_expand(inp, in, t->ratio, t->och, &t->prev, tmp);
		} else {
			for (i = 0; i < in; i++)
				tmp[i] = au68_volume(tmp[i], vol);
			out = in;
		}
		/* into the ring, wrapping */
		spin_lock_irqsave(&au68e.lock, flags);
		div_u64_rem(au68_pb_write_pos(&t->pb), t->ring, &pos);
		for (i = 0; i < out; i++)
			((short *)t->va)[(pos / 2 + i) % (t->ring / 2)] = tmp[i];
		t->pb.filled += out * 2;
		spin_unlock_irqrestore(&au68e.lock, flags);
		done += n;
	}
	return done;
}
