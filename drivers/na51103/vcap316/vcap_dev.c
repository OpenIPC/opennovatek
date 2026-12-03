// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: the capture device (vcap0.0): bring-up, VI and
 * channel setup, the LLI command lists, the interrupt and the host
 * tasklet. Register behaviour from docs/vcap316-hw.md.
 *
 * Each path of a channel that exists owns 4 normal tables (8 LLI slots)
 * and 5 null slots; the rest of the SRAM is a pool of 12-slot update
 * tables. A frame is handed to the hardware by turning the null slot the
 * path is parked on into a NEXT_CMD to a new normal table, whose chain
 * ends on a fresh null slot. The interrupt is the sync-timer tick (the
 * only unmasked source); on each tick the handler retires the frames
 * whose STATUS0 the hardware marked ready, and the tasklet links the
 * next ones.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <plat/efuse_protected.h>
#include <plat/nvt-sramctl.h>
#include <plat/top.h>
#include <plat/nvt_jiffies.h>
#include "vcap_int.h"

static int skip_efuse;
module_param(skip_efuse, int, 0444);
MODULE_PARM_DESC(skip_efuse, "Build the capture device even if the eFuse says the SKU has none (bring-up)");

static const char *const clk_names[] = {
	"vcap_aclk_m0", "vcap_aclk_m1", "vcap_aclk_m2", "vcap_mclk", "vcap_patclk",
};

/* pattern generator norms: width/height (0x6484), V-blank, H-blank, interval, clock */
static const struct {
	u16 w, h, vblank, hblank, interval;
	u32 clk;
} patgen_norm[] = {
	{ 640, 480, 20, 640, 4, 24000000 },	{ 640, 480, 20, 320, 4, 24000000 },
	{ 640, 720, 30, 700, 2, 37125000 },	{ 1280, 720, 30, 740, 4, 74250000 },
	{ 960, 1080, 45, 720, 2, 74250000 },	{ 960, 1080, 45, 280, 2, 74250000 },
	{ 960, 1080, 45, 720, 4, 74250000 },	{ 960, 1080, 45, 280, 4, 74250000 },
	{ 1920, 1080, 45, 560, 4, 74250000 },
};

static const u32 palette_default[8] = {
	0x8080eb, 0x808010, 0xf05a52, 0x6ef029, 0x9210d2, 0x515b51, 0xa15b51, 0x3fcb69,
};

u32 vcap_rd(struct vcap_dev *d, u32 off)
{
	return readl(d->base + off);
}

void vcap_wr(struct vcap_dev *d, u32 off, u32 v)
{
	writel(v, d->base + off);
}

static void vcap_set(struct vcap_dev *d, u32 off, u32 bits)
{
	vcap_wr(d, off, vcap_rd(d, off) | bits);
}

static void vcap_clr(struct vcap_dev *d, u32 off, u32 bits)
{
	vcap_wr(d, off, vcap_rd(d, off) & ~bits);
}

static void lli_wr(struct vcap_dev *d, int slot, u32 data, u32 ctrl)
{
	writel(data, d->base + LLI_SLOT_OFF(slot));
	writel(ctrl, d->base + LLI_SLOT_OFF(slot) + 4);
}

static void lli_rd(struct vcap_dev *d, int slot, u32 *data, u32 *ctrl)
{
	*data = readl(d->base + LLI_SLOT_OFF(slot));
	*ctrl = readl(d->base + LLI_SLOT_OFF(slot) + 4);
}

/* LL_CUR / LL_NEXT hold the slot's offset from the SRAM base */
static void ll_ptr_wr(struct vcap_dev *d, int ch, int p, u32 reg, int slot)
{
	writew((slot * 8) & 0xfff8, d->base + VCAP_CH_BASE(ch) + reg);
}

static u32 ts_now(struct vcap_dev *d)
{
	return vcap_rd(d, TS_NOW);
}

/* ---- slot pools (under the host lock) ---- */

static int null_alloc(struct vcap_path *pa)
{
	int i;

	for (i = 0; i < VCAP_NULL_TABS; i++)
		if (!(pa->null_used & BIT(i))) {
			pa->null_used |= BIT(i);
			return pa->null_base + i;
		}
	return -1;
}

static void null_free(struct vcap_path *pa, int slot)
{
	if (slot >= pa->null_base && slot < pa->null_base + VCAP_NULL_TABS)
		pa->null_used &= ~BIT(slot - pa->null_base);
}

static int normal_alloc(struct vcap_path *pa)
{
	int i;

	for (i = 0; i < VCAP_NORMAL_TABS; i++)
		if (!(pa->normal_used & BIT(i))) {
			pa->normal_used |= BIT(i);
			return i;
		}
	return -1;
}

static int upd_slot(struct vcap_dev *d, int idx)
{
	return d->upd_base + idx * VCAP_UPD_SLOTS;
}

static int upd_alloc_n(struct vcap_dev *d, int n, int *out)
{
	int i, got = 0;

	for (i = 0; i < d->upd_count && got < n; i++)
		if (!test_bit(i, d->upd_used))
			out[got++] = i;
	if (got < n)
		return -1;
	for (i = 0; i < n; i++)
		set_bit(out[i], d->upd_used);
	return 0;
}

static void table_free(struct vcap_dev *d, struct vcap_path *pa, struct vcap_table *t)
{
	int i;

	for (i = 0; i < t->n_upd; i++)
		clear_bit(t->upd[i], d->upd_used);
	null_free(pa, t->entry_null);
	pa->normal_used &= ~BIT(t - pa->tabs);
	list_del(&t->node);
	pa->nlinked--;
}

/* park a path on a fresh null slot: everything linked is dropped */
static void path_park_new(struct vcap_dev *d, int ch, int p)
{
	struct vcap_path *pa = &d->ch[ch].path[p];
	int slot;

	pa->null_used = 0;
	pa->normal_used = 0;
	INIT_LIST_HEAD(&pa->linked);
	pa->nlinked = 0;
	slot = null_alloc(pa);
	lli_wr(d, slot, 0, vcap_lli_null_ctrl(ch, p));
	ll_ptr_wr(d, ch, p, CH_LL_NEXT(p), slot);
	ll_ptr_wr(d, ch, p, CH_LL_CUR(p), slot);
	pa->park = slot;
}

/* ---- job items ---- */

static void table_fail(struct vcap_host *h, struct vcap_table *t)
{
	int i;

	if (t->item)
		vcap_vg_item_done(h, t->item, ITEM_FAIL, 0);
	for (i = 0; i < t->nrep; i++)
		vcap_vg_item_done(h, t->rep[i], ITEM_FAIL, 0);
	t->nrep = 0;
}

static void path_fail_all(struct vcap_host *h, int ch, int p)
{
	struct vcap_dev *d = h->dev;
	struct vcap_path *pa = &d->ch[ch].path[p];
	struct vcap_table *t, *n;
	struct vcap_item *it;

	list_for_each_entry_safe(t, n, &pa->linked, node) {
		table_fail(h, t);
		table_free(d, pa, t);
	}
	while (kfifo_get(&pa->fifo, &it))
		vcap_vg_item_done(h, it, ITEM_FAIL, 0);
}

/* the registers of the channel the CPU writes directly (all but SUBCH, DMA, LL) */
static bool param_word(int w)
{
	u32 off = w * 4;

	if (off < 0x008)			/* SUBCH */
		return false;
	if (off >= 0x1b0 && off < 0x1f0)	/* DMA addresses: per frame, in the table */
		return false;
	if (off >= 0x230)			/* LL pointers */
		return false;
	return true;
}

/* write the committed parameters by CPU (after stop: updates never executed) */
static void ch_replay(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];
	int w;

	for (w = 0; w < VCAP_CH_WORDS; w++)
		if (param_word(w))
			vcap_wr(d, VCAP_CH_BASE(ch) + w * 4, c->hw[w]);
}

/* ---- VI and channel setup ---- */

static void vi_pinmux(struct vcap_dev *d, struct vcap_input_dev_t *in)
{
	PIN_GROUP_CONFIG cfg = { .pin_function = PIN_FUNC_VCAP };
	int vi = in->vi_idx % 4, pin = in->clk_pin[0];
	u32 want = 0;

	if (in->vi_src < VCAP_IOC_VI_SRC_XCAP0_1)
		want |= BIT(in->vi_src & 7);
	else if (in->vi_src < VCAP_IOC_VI_SRC_CSI0)
		want |= 3u << ((in->vi_src - VCAP_IOC_VI_SRC_XCAP0_1) * 2);
	if (vi == 3 && pin == 2)
		want |= PIN_VCAP_CFG_CAP3_CLK_3RD_PINMUX;
	else
		want |= (pin ? 0x200u : 0x100u) << (vi * 2);
	if (nvt_pinmux_capture(&cfg, 1)) {
		vcap_wrn("vi#%d: pinmux read failed\n", vi);
		return;
	}
	if ((cfg.config & want) == want)
		return;
	cfg.config |= want;
	if (nvt_pinmux_update(&cfg, 1))
		vcap_wrn("vi#%d: pinmux update failed\n", vi);
}

/* clock delay / invert of XCAP n (0x6200) and the VI's input mux (0x6208) */
void vcap_dev_vi_clk_apply(struct vcap_dev *d, int vi, int vport)
{
	struct vcap_input_dev_t *in = vcap_input_get(vi);
	u32 v, b, x;

	if (!in || vport != 0)
		return;
	/* the clock of a VI is the XCAP it takes data from */
	x = in->vi_src < VCAP_IOC_VI_SRC_XCAP0_1 ? (in->vi_src & 3) :
	    ((in->vi_src - VCAP_IOC_VI_SRC_XCAP0_1) * 2) & 3;
	b = (in->clk_dly[0] & 0xf) | (in->clk_dly[0] ? 0x80 : 0) | (in->clk_inv[0] ? 0x40 : 0);
	v = vcap_rd(d, VI_CLK_DLY);
	v = (v & ~(0xffu << (x * 8))) | b << (x * 8);
	vcap_wr(d, VI_CLK_DLY, v);
	/* clocks from source x; data: DAT0_HI8 = DAT2_LO8 = 4 (single edge) [inf] */
	v = (x & 3) | (x & 3) << 4 | 1 << 16 | 1 << 17;
	if (in->data_swap[0])
		v |= 3 << 24;
	if (in->data_swap[1])
		v |= 3 << 26;
	vcap_wr(d, VI_MUX(vi), v);
}

static void vi_global_setup(struct vcap_dev *d, int vi, struct vcap_input_dev_t *in)
{
	u32 chid = in->id_extract, chs = vcap_tdm_ch_mask(in->tdm), s;

	if (chid != 0 && chid != 2 && chid != 3)
		chid = 1;
	if (!vcap_cap_pinctrl)
		vi_pinmux(d, in);
	vcap_dev_vi_clk_apply(d, vi, 0);
	vcap_wr(d, VI_CTRL(vi), vcap_tdm_hw(in->tdm) | chid << 6 | VI_CTRL_DEFAULT);
	for (s = 0; s < 4; s++) {
		u32 fmt = in->ch[s].format;

		if (!(chs & BIT(s)))
			continue;
		vcap_wr(d, VI_CH_CFG(vi, s), (vcap_rd(d, VI_CH_CFG(vi, s)) & ~0x107u) | (fmt & 7) |
			(fmt == VCAP_INPUT_FMT_BT656DE ? 1 << 8 : 0));
	}
	vcap_set(d, VI_CTRL(vi), VI_CTRL_DEMUX_RST);
	mdelay(1);
	vcap_clr(d, VI_CTRL(vi), VI_CTRL_DEMUX_RST);
	d->vi_setup[vi] = true;
}

/* first start of a channel: the VI channel, then the parameter defaults */
static int ch_setup(struct vcap_dev *d, int ch)
{
	struct vcap_ch *c = &d->ch[ch];
	struct vcap_input_dev_t *in = vcap_input_get(c->vi);
	u32 b = VCAP_CH_BASE(ch), *r = c->want;
	int p;

	if (!in) {
		vcap_err("ch#%d: vi#%d has no input device\n", ch, c->vi);
		return -1;
	}
	if (vcap_input_get_ch(c->vi, c->sub, &c->icfg) || !c->icfg.active) {
		vcap_err("ch#%d: input channel not active\n", ch);
		return -1;
	}
	if (c->icfg.width <= 0 || c->icfg.height <= 0) {
		vcap_err("ch#%d: input size %dx%d\n", ch, c->icfg.width, c->icfg.height);
		return -1;
	}
	if (c->icfg.format == VCAP_INPUT_FMT_CSI_16BIT && in->vi_fmt != VCAP_IOC_VI_FMT_CSI) {
		vcap_err("ch#%d: CSI format on a parallel VI\n", ch);
		return -1;
	}
	if (!d->vi_setup[c->vi])
		vi_global_setup(d, c->vi, in);
	vcap_wr(d, VI_CH_CFG(c->vi, c->sub), vcap_vi_ch_cfg(&c->icfg));
	vcap_wr(d, VI_CH_SIZE(c->vi, c->sub), vcap_vi_ch_size(&c->icfg, in->tdm));
	if (c->icfg.data_src)
		vcap_set(d, CH_MEM_SRC, BIT(ch));
	else
		vcap_clr(d, CH_MEM_SRC, BIT(ch));
	vcap_vi_input(&c->icfg, in->tdm, &c->in);
	c->timeout_ms = c->icfg.timeout_ms > 0 ? c->icfg.timeout_ms : 1000;
	c->timeout_cnt = 0;

	/* vcap_dev_ch_param_init: identity scaler, full-size crops; MD kept */
	for (p = 0; p < VCAP_CH_WORDS; p++)
		if (!VCAP_MD_WORD(p))
			r[p] = 0;
	for (p = 0; p < VCAP_PATH_MAX; p++) {
		u32 w = c->in.width > 0xff8 ? 0xff8 : c->in.width & ~3u;
		u32 hf = c->in.prog ? c->in.height : c->in.height / 2;

		r[CH_SC_X(p) / 4] = w << 16;
		r[CH_SC_Y(p) / 4] = hf << 16;
		r[CH_SD_CTRL(p) / 4] = 0x100;
		r[CH_SD_STEP(p) / 4] = 0x10001000;
		r[CH_SD_DIV(p) / 4] = 0x10001000;
		r[CH_SD_AVG(p) / 4] = 0x0208;
		r[CH_SD_HCOEF(p, 1) / 4] = 0x00400000;
		r[CH_SD_VCOEF(p, 1) / 4] = 0x00400000;
		r[CH_SD_OUT(p) / 4] = w | hf << 16;
		r[CH_TC_X(p) / 4] = (w - 1) << 16;
		r[CH_TC_Y(p) / 4] = (hf - 1) << 16;
	}
	vcap_kdrv_mask_fill(ch, r);
	vcap_md_ch_start(d, ch);
	memcpy(c->hw, r, sizeof(c->hw));
	writel(0, d->base + b + 0x0);
	writel(0, d->base + b + 0x4);
	ch_replay(d, ch);
	vcap_input_module_get(c->vi);
	c->active = true;
	vcap_md_ch_started(d, ch);
	return 0;
}

static void ch_kick(struct vcap_dev *d, int ch)
{
	u32 b = VCAP_CH_BASE(ch), busy = 0;
	int p;

	if (!(vcap_rd(d, CH_EN) & BIT(ch))) {
		vcap_set(d, CH_EN, BIT(ch));
		return;
	}
	for (p = 0; p < VCAP_PATH_MAX; p++) {
		u16 sub = readw(d->base + b + CH_SUBCH(p));
		u16 cur = readw(d->base + b + CH_LL_CUR(p)), nxt = readw(d->base + b + CH_LL_NEXT(p));

		if ((sub & SUBCH_RUN) || ((cur ^ nxt) & 0xfff8))
			busy = 1;
	}
	if (!busy) {
		if (vcap_rd(d, CH_2ND_EN) & BIT(ch)) {
			vcap_set(d, PATH_STOP(ch), 0xfu << ((ch % 8) * 4));
			vcap_clr(d, PATH_STOP(ch), 0xfu << ((ch % 8) * 4));
		}
		vcap_clr(d, CH_EN, BIT(ch));
		vcap_set(d, CH_EN, BIT(ch));
	}
}

static void ch_shutdown(struct vcap_host *h, int ch)
{
	struct vcap_dev *d = h->dev;
	struct vcap_ch *c = &d->ch[ch];
	int p;

	for (p = 0; p < VCAP_PATH_MAX; p++)
		if (c->path[p].state == PATH_START)
			return;
	vcap_clr(d, CH_EN, BIT(ch));
	vcap_md_ch_stop(d, ch);
	if (c->active)
		vcap_input_module_put(c->vi);
	c->active = false;
}

/* ---- linking a frame ---- */

/*
 * Build and fire one frame on (ch, p): it (NULL for a dummy frame: captured,
 * not written) with the frame's DMA values fr. Parameter registers that
 * differ from what the hardware has go into update tables first. 0, or -1
 * when the tables ran out (nothing changed then).
 */
static int link_frame(struct vcap_dev *d, int ch, int p, struct vcap_item *it,
		      const struct vcap_frame_regs *fr)
{
	struct vcap_ch *c = &d->ch[ch];
	struct vcap_path *pa = &c->path[p];
	u32 b = VCAP_CH_BASE(ch), off[VCAP_CH_WORDS], val[VCAP_CH_WORDS];
	int n = 0, ntab, idx, tslot, tail, w, i, k, slot;
	int upd[VCAP_UPD_TABS_MAX];
	struct vcap_table *t;

	for (w = 0; w < VCAP_CH_WORDS; w++)
		if (param_word(w) && c->want[w] != c->hw[w]) {
			off[n] = b + w * 4;
			val[n++] = c->want[w];
		}
	ntab = DIV_ROUND_UP(n, VCAP_UPD_PER_TAB);
	if (ntab > VCAP_UPD_TABS_MAX)
		return -1;
	idx = normal_alloc(pa);
	if (idx < 0)
		return -1;
	tail = null_alloc(pa);
	if (tail < 0 || (ntab && upd_alloc_n(d, ntab, upd))) {
		if (tail >= 0)
			null_free(pa, tail);
		pa->normal_used &= ~BIT(idx);
		vcap_log(1, "ch#%d-p%d: out of LLI tables\n", ch, p);
		return -1;
	}
	t = &pa->tabs[idx];
	t->normal = pa->normal_base + idx * VCAP_NORMAL_SLOTS;
	t->entry_null = pa->park;
	t->tail_null = tail;
	t->n_upd = ntab;
	memcpy(t->upd, upd, ntab * sizeof(int));
	t->item = it;
	t->nrep = 0;

	/* the new park point */
	lli_wr(d, tail, 0, vcap_lli_null_ctrl(ch, p));
	/* update tables: 11 UPDATEs each, chained, the last one to the park point */
	for (k = 0, i = 0; k < ntab; k++) {
		int s = upd_slot(d, upd[k]), m;

		for (m = 0; m < VCAP_UPD_PER_TAB && i < n; m++, i++)
			lli_wr(d, s + m, val[i], vcap_lli_ctrl_reg(LLI_OP_UPDATE, ch, 0xf, off[i]));
		if (k + 1 < ntab)
			lli_wr(d, s + m, 0, vcap_lli_ctrl_ptr(LLI_OP_NEXT_CMD, ch, p,
							     LLI_SLOT_OFF(upd_slot(d, upd[k + 1]))));
		else
			lli_wr(d, s + m, 0, vcap_lli_ctrl_ptr(LLI_OP_NEXT_LLI, ch, p, LLI_SLOT_OFF(tail)));
	}
	/* the normal table */
	tslot = t->normal;
	lli_wr(d, tslot + 0, 0, vcap_lli_ctrl_ptr(LLI_OP_STATUS0, ch, p, 0));
	lli_wr(d, tslot + 1, 0, vcap_lli_ctrl_ptr(LLI_OP_STATUS1, ch, p, 0));
	lli_wr(d, tslot + 2, fr->addr0, vcap_lli_ctrl_reg(LLI_OP_UPDATE, ch, 0xf, b + CH_DMA_ADDR0(p)));
	lli_wr(d, tslot + 3, fr->addr1, vcap_lli_ctrl_reg(LLI_OP_UPDATE, ch, 0xf, b + CH_DMA_ADDR1(p)));
	lli_wr(d, tslot + 4, fr->skip, vcap_lli_ctrl_reg(LLI_OP_UPDATE, ch, 0xf, b + CH_DMA_SKIP(p)));
	lli_wr(d, tslot + 5, fr->uvofs, vcap_lli_ctrl_reg(LLI_OP_UPDATE, ch, 0xf, b + CH_DMA_UVOFS(p)));
	lli_wr(d, tslot + 6, vcap_half_val(p, fr->subch),
	       vcap_lli_ctrl_reg(LLI_OP_UPDATE, ch, vcap_half_be(p), b + (p / 2) * 4));
	slot = ntab ? upd_slot(d, upd[0]) : tail;
	lli_wr(d, tslot + 7, 0, vcap_lli_ctrl_ptr(ntab ? LLI_OP_NEXT_CMD : LLI_OP_NEXT_LLI, ch, p,
						  LLI_SLOT_OFF(slot)));
	wmb();
	/* fire: the parked null slot jumps to the new table */
	lli_wr(d, pa->park, 0, vcap_lli_ctrl_ptr(LLI_OP_NEXT_CMD, ch, p, LLI_SLOT_OFF(tslot)));
	pa->park = tail;
	t->link_time = ts_now(d);
	list_add_tail(&t->node, &pa->linked);
	pa->nlinked++;
	for (w = 0; w < VCAP_CH_WORDS; w++)
		if (param_word(w))
			c->hw[w] = c->want[w];
	ch_kick(d, ch);
	return 0;
}

/*
 * Frame-rate up-conversion (/proc/videograph/vcap0/repeat_dummy): a target
 * rate above the input's makes each frame stand for target / input jobs;
 * the extra ones are taken from the FIFO now, so they complete right after
 * the frame, as dummies (repeat_status 0xfefefefe), and the frame reports
 * how many repeat it.
 */
static void take_repeats(struct vcap_host *h, int ch, int p, struct vcap_item *it)
{
	struct vcap_ch *c = &h->dev->ch[ch];
	struct vcap_path *pa = &c->path[p];
	struct vcap_table *t = list_last_entry(&pa->linked, struct vcap_table, node);
	u32 n, src = c->in.fps, tgt = it->prm.target_fps;
	struct vcap_item *r;

	if (!vcap_vg_repeat_dummy || it->prm.fps_ratio || !src || tgt <= src)
		return;
	pa->up_acc += tgt;
	n = pa->up_acc / src;
	pa->up_acc -= n * src;
	while (n > 1 && t->nrep < VCAP_REP_MAX && kfifo_get(&pa->fifo, &r)) {
		r->state = ITEM_ONGOING;
		t->rep[t->nrep++] = r;
		n--;
	}
}

/* the next frame of a running path: a job, a dummy for frame-rate control, or nothing */
static void path_feed(struct vcap_host *h, int ch, int p)
{
	struct vcap_dev *d = h->dev;
	struct vcap_ch *c = &d->ch[ch];
	struct vcap_path *pa = &c->path[p];
	struct vcap_sd_override ov;
	struct vcap_frame_regs fr;
	struct vcap_item *it;
	int r;

	while (pa->nlinked < VCAP_NORMAL_TABS && kfifo_peek(&pa->fifo, &it)) {
		struct vcap_job_prm *jp = &it->prm;
		u32 pa_addr = it->job->out_buf.buf[0].addr_pa;

		if (pa->fps_src != c->in.fps || pa->fps_target != jp->target_fps ||
		    pa->fps_ratio != jp->fps_ratio) {
			pa->fps_src = c->in.fps;
			pa->fps_target = jp->target_fps;
			pa->fps_ratio = jp->fps_ratio;
			vcap_fps_setup(&pa->fps, c->in.fps, jp->target_fps, jp->fps_ratio);
		}
		if (!vcap_fps_take(&pa->fps)) {
			memset(&fr, 0, sizeof(fr));
			fr.subch = SUBCH_RUN | SUBCH_DMA_BLOCK;
			if (link_frame(d, ch, p, NULL, &fr))
				return;
			continue;
		}
		vcap_kdrv_sd_override(ch, p, &ov);
		r = vcap_path_compute(&c->in, jp, pa_addr, h->rules, &ov, p, c->want, &fr);
		if (r) {
			vcap_err("ch#%d-p%d: job#%u: path setup error %d (input %ux%u%c)\n", ch, p,
				 it->job->id, r, c->in.width, c->in.height, c->in.prog ? 'P' : 'I');
			memcpy(c->want, c->hw, sizeof(c->want));
			kfifo_skip(&pa->fifo);
			vcap_vg_item_done(h, it, ITEM_FAIL, 0);
			continue;
		}
		if (link_frame(d, ch, p, it, &fr)) {
			memcpy(c->want, c->hw, sizeof(c->want));
			return;
		}
		kfifo_skip(&pa->fifo);
		it->state = ITEM_ONGOING;
		take_repeats(h, ch, p, it);
	}
}

/* ---- the host tasklet ---- */

static void ch_timeout(struct vcap_host *h, int ch)
{
	struct vcap_dev *d = h->dev;
	struct vcap_ch *c = &d->ch[ch];
	int p;

	vcap_log(1, "ch#%d timeout!(T:%ums)\n", ch, c->timeout_cnt);
	c->diag[DIAG_GRAB_TIMEOUT]++;
	vcap_clr(d, CH_EN, BIT(ch));
	for (p = 0; p < VCAP_PATH_MAX; p++) {
		struct vcap_path *pa = &c->path[p];
		struct vcap_table *t, *n;

		if (pa->state != PATH_START)
			continue;
		h->notify_pending[ch] |= BIT(p);
		pa->timeout++;
		list_for_each_entry_safe(t, n, &pa->linked, node) {
			table_fail(h, t);
			table_free(d, pa, t);
		}
		vcap_set(d, PATH_STOP(ch), PATH_STOP_BIT(ch, p));
		writew(0, d->base + VCAP_CH_BASE(ch) + CH_SUBCH(p));
		path_park_new(d, ch, p);
		vcap_clr(d, PATH_STOP(ch), PATH_STOP_BIT(ch, p));
	}
	ch_replay(d, ch);
	c->timeout_cnt = 0;
}

void vcap_host_tasklet(unsigned long data)
{
	struct vcap_host *h = (struct vcap_host *)data;
	struct vcap_dev *d;
	unsigned long flags;
	int ch, p;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (!d)
		goto out;
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		struct vcap_ch *c = &d->ch[ch];

		if (!c->exists)
			continue;
		if (c->active && c->timeout_cnt >= c->timeout_ms)
			ch_timeout(h, ch);
		for (p = 0; p < VCAP_PATH_MAX; p++) {
			struct vcap_path *pa = &c->path[p];

			if (pa->state != PATH_START && !kfifo_is_empty(&pa->fifo)) {
				if (!c->active && ch_setup(d, ch)) {
					path_fail_all(h, ch, p);
					continue;
				}
				pa->state = PATH_START;
			}
			if (pa->state == PATH_START)
				path_feed(h, ch, p);
		}
	}
	/* timestamp timer re-sync from system time */
	if (d->ts_sync_ms && get_nvt_jiffies() - d->ts_last >= d->ts_sync_ms) {
		d->ts_last = get_nvt_jiffies();
		vcap_wr(d, TS_PRESET, d->ts_last);
	}
out:
	spin_unlock_irqrestore(&h->lock, flags);
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		u32 m = READ_ONCE(h->notify_pending[ch]);

		if (!m)
			continue;
		h->notify_pending[ch] = 0;
		for (p = 0; p < VCAP_PATH_MAX; p++)
			if (m & BIT(p))
				vcap_vg_notify(h, ch, p, VG_HW_DELAYED);
		if (m & NOTIFY_TAMPER_ON)
			vcap_vg_notify(h, ch, -1, VG_TAMPER_ALARM);
		if (m & NOTIFY_TAMPER_OFF)
			vcap_vg_notify(h, ch, -1, VG_TAMPER_ALARM_RELEASE);
	}
}

/* ---- interrupt ---- */

static void path_retire(struct vcap_host *h, int ch, int p)
{
	struct vcap_dev *d = h->dev;
	struct vcap_ch *c = &d->ch[ch];
	struct vcap_path *pa = &c->path[p];
	struct vcap_table *t, *n;

	list_for_each_entry_safe(t, n, &pa->linked, node) {
		u32 s0d, s0c, s1d, s1c, errs, en_d, en_c;
		int r;

		lli_rd(d, t->normal, &s0d, &s0c);
		lli_rd(d, t->normal + 1, &s1d, &s1c);
		r = vcap_status_decode(s0d, s0c, s1c, ch, p, h->frame_filter, &errs);
		if (r == VCAP_FRAME_NOT_READY) {
			/* a newer table done before this one: the list jumped */
			struct vcap_table *nx = list_is_last(&t->node, &pa->linked) ? NULL :
						list_next_entry(t, node);
			u32 nd, nc;

			if (!nx)
				break;
			lli_rd(d, nx->normal, &nd, &nc);
			if (!(nd & 1))
				break;
			pa->jump++;
			r = VCAP_FRAME_FAIL;
		}
		if (r == VCAP_FRAME_ID_MISMATCH) {
			pa->mismatch++;
			c->diag[DIAG_LL_MISMATCH]++;
			r = VCAP_FRAME_FAIL;
		}
		if (errs & VCAP_ERR_VI_FIFO_FULL)
			c->diag[DIAG_VI_FIFO_FULL]++;
		if (errs & VCAP_ERR_PIXEL_LACK)
			c->diag[DIAG_PIXEL_LACK]++;
		if (errs & VCAP_ERR_PIXEL_FATAL_LACK)
			c->diag[DIAG_PIXEL_FATAL_LACK]++;
		if (errs & VCAP_ERR_LINE_LACK)
			c->diag[DIAG_LINE_LACK]++;
		if (errs & VCAP_ERR_CM_OVF)
			c->diag[DIAG_CM_OVF]++;
		if (errs & VCAP_ERR_SD_FAIL)
			c->diag[DIAG_SD_FAIL]++;
		if (errs & VCAP_ERR_SD_JOB_OVF)
			c->diag[DIAG_SD_JOB_OVF]++;
		if (errs & VCAP_ERR_DMA_OVF)
			c->diag[DIAG_DMA_OVF]++;
		/* a frame that ended within 5 ms of its link started before it */
		if (r == VCAP_FRAME_OK && s1d - t->link_time <= 5) {
			pa->null_frame++;
			r = VCAP_FRAME_FAIL;
		}
		/* the null slot that led here must now jump to this table */
		lli_rd(d, t->entry_null, &en_d, &en_c);
		if (en_d || (en_c & 0xffff) != (LLI_SLOT_OFF(t->normal) & 0xffff))
			vcap_log(1, "ch#%d-p%d: null table mismatch %08x %08x\n", ch, p, en_d, en_c);
		c->frame_cnt = s0d >> 16;
		if (s1c & BIT(21))	/* MD ran on this frame: done, tamper */
			vcap_md_frame(h, ch, s1c & BIT(16), s1c & BIT(18));
		if (t->item) {
			int st = r == VCAP_FRAME_OK ? ITEM_FINISH : ITEM_FAIL, i;

			/* up-conversion: the jobs after it repeat this frame */
			t->item->repeat = st == ITEM_FINISH ? t->nrep : 0;
			vcap_vg_item_done(h, t->item, st, s1d);
			for (i = 0; i < t->nrep; i++) {
				t->rep[i]->dummy = true;
				vcap_vg_item_done(h, t->rep[i], st, s1d);
			}
			t->nrep = 0;
		}
		else
			pa->dummy++;
		if (r == VCAP_FRAME_OK)
			pa->done++;
		else
			pa->fail++;
		table_free(d, pa, t);
		c->timeout_cnt = 0;
	}
}

static irqreturn_t vcap_irq(int irq, void *data)
{
	struct vcap_host *h = data;
	struct vcap_dev *d;
	u32 dma, fe, noclk, llerr, sync, f58, meas, pg, i, md_done, md_tamper;
	int ch, p;

	spin_lock(&h->lock);
	d = h->dev;
	if (!d) {
		spin_unlock(&h->lock);
		return IRQ_NONE;
	}
	sync = vcap_rd(d, FLAG_SYNC);
	fe = vcap_rd(d, FLAG_FRAME_END);
	dma = vcap_rd(d, FLAG_DMA);
	noclk = vcap_rd(d, FLAG_VI_NOCLK);
	llerr = vcap_rd(d, FLAG_LL_ERR);
	f58 = vcap_rd(d, FLAG_6658);
	meas = vcap_rd(d, FLAG_MEASURE);
	pg = vcap_rd(d, FLAG_PATGEN);
	if (!(sync | fe | dma | noclk | llerr | f58 | meas | pg)) {
		spin_unlock(&h->lock);
		return IRQ_NONE;
	}
	vcap_wr(d, FLAG_DMA, dma);
	vcap_wr(d, FLAG_FRAME_END, fe);
	vcap_wr(d, FLAG_VI_NOCLK, noclk);
	vcap_wr(d, FLAG_LL_ERR, llerr);
	vcap_wr(d, FLAG_SYNC, sync);
	vcap_wr(d, FLAG_6658, f58);
	vcap_wr(d, FLAG_MEASURE, meas);
	vcap_wr(d, FLAG_PATGEN, 0x30000000);
	md_tamper = vcap_rd(d, FLAG_MD_TAMPER);
	md_done = vcap_rd(d, FLAG_MD_DONE);
	for (i = FLAG_MD_RJAM; i <= FLAG_MD_DMA_DONE; i += 4)
		vcap_wr(d, i, vcap_rd(d, i));
	d->irqs++;
	if (sync & FLAG_SYNC_TICK)
		d->ticks++;
	if (pg & (1 << 28))
		d->patgen_start++;
	if (pg & (1 << 29))
		d->patgen_end++;
	if (dma)
		d->dma_err++;
	if (llerr)
		d->ll_err++;
	if (sync & FLAG_TS_OVF)
		d->ts_ovf++;

	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		struct vcap_ch *c = &d->ch[ch];
		bool linked = false;

		if (!c->active)
			continue;
		if (noclk & BIT(ch))
			c->diag[DIAG_VI_NOCLK]++;
		for (p = 0; p < VCAP_PATH_MAX; p++)
			linked |= c->path[p].nlinked > 0;
		if (linked && (sync & FLAG_SYNC_TICK))
			c->timeout_cnt += d->tick_ms;
		/* an idle channel reports MD in the flags, a busy one in STATUS1 */
		if (!linked && (md_done & BIT(ch)))
			vcap_md_frame(h, ch, true, md_tamper & BIT(ch));
		if (!(fe & BIT(ch)))
			continue;
		for (p = 0; p < VCAP_PATH_MAX; p++)
			if (c->path[p].nlinked)
				path_retire(h, ch, p);
	}
	for (i = 0; i < VCAP_VI_MAX; i++) {
		struct vcap_input_dev_t *in = d->vi_setup[i] ? vcap_input_get(i) : NULL;
		u32 dm;

		if (!in)
			continue;
		/* demux 0 carries ch0/1, demux 1 ch2/3 */
		dm = (vcap_tdm_ch_mask(in->tdm) & 3 ? 1 : 0) | (vcap_tdm_ch_mask(in->tdm) & 0xc ? 2 : 0);
		if ((dm & 1) && !(sync & BIT(i * 2)))
			d->demux_nr[i * 2]++;
		if ((dm & 2) && !(sync & BIT(i * 2 + 1)))
			d->demux_nr[i * 2 + 1]++;
	}
	spin_unlock(&h->lock);
	tasklet_hi_schedule(&h->tasklet);
	return IRQ_HANDLED;
}

/* ---- jobs from the vg layer (host lock held by the caller) ---- */

int vcap_dev_putjob(struct vcap_host *h, int ch, int p, struct vcap_item *it)
{
	struct vcap_dev *d = h->dev;

	if (!d || !d->ch[ch].exists)
		return -1;
	if (!kfifo_put(&d->ch[ch].path[p].fifo, it))
		return -1;
	it->state = ITEM_STANDBY;
	return 0;
}

int vcap_dev_stop(struct vcap_host *h, int ch, int p)
{
	struct vcap_dev *d = h->dev;
	struct vcap_path *pa;

	if (!d || !d->ch[ch].exists)
		return -1;
	pa = &d->ch[ch].path[p];
	if (pa->state == PATH_START) {
		vcap_set(d, PATH_STOP(ch), PATH_STOP_BIT(ch, p));
		writew(0, d->base + VCAP_CH_BASE(ch) + CH_SUBCH(p));
	}
	path_fail_all(h, ch, p);
	path_park_new(d, ch, p);
	if (pa->state == PATH_START) {
		ch_replay(d, ch);
		vcap_clr(d, PATH_STOP(ch), PATH_STOP_BIT(ch, p));
		pa->state = PATH_STOP;
		ch_shutdown(h, ch);
	}
	return 0;
}

/* ---- bring-up ---- */

void vcap_dev_set_palette(struct vcap_dev *d, int i, u32 c)
{
	d->palette[i] = c & 0xffffff;
	vcap_wr(d, VCAP_PALETTE(i), d->palette[i]);
}

void vcap_dev_patgen_apply(struct vcap_dev *d)
{
	u32 n = d->pg_norm < ARRAY_SIZE(patgen_norm) ? d->pg_norm : 3, ctrl;

	vcap_clr(d, GCTRL1, GCTRL1_PATGEN_EN);
	vcap_wr(d, PATGEN_SIZE, patgen_norm[n].h << 16 | patgen_norm[n].w);
	vcap_wr(d, PATGEN_FIX, d->pg_fix);
	vcap_wr(d, PATGEN_SEED, d->pg_seed);
	ctrl = patgen_norm[n].hblank << 16 | patgen_norm[n].vblank << 8 |
	       patgen_norm[n].interval << 4 | (d->pg_mode & 3);
	vcap_wr(d, PATGEN_CTRL, ctrl | 4);
	vcap_wr(d, PATGEN_CTRL, ctrl);
	if (d->pg_enable)
		vcap_set(d, GCTRL1, GCTRL1_PATGEN_EN);
}

static void dev_reset(struct vcap_dev *d)
{
	u32 v, i;

	if (vcap_rd(d, GCTRL1) & GCTRL1_CAPTURE_EN) {
		vcap_set(d, GCTRL1, GCTRL1_DMA_STOP_REQ);
		for (i = 0; i < 10; i++) {
			if ((vcap_rd(d, FLAG_DMA) & FLAG_DMA_STOPPED) == FLAG_DMA_STOPPED)
				break;
			mdelay(1);
		}
		if (i == 10)
			vcap_err("DMA stop handshake timed out\n");
	}
	vcap_wr(d, GCTRL1, vcap_rd(d, GCTRL1) & 0xeeffffff);
	vcap_set(d, GCTRL0, GCTRL0_SW_RESET);
	mdelay(1);
	vcap_clr(d, GCTRL0, GCTRL0_SW_RESET);
	v = vcap_rd(d, GCTRL0);
	for (i = 0; i < VCAP_CH_MAX; i++)
		vcap_wr(d, GCTRL0, (v & ~GCTRL0_FRMCNT_MASK) | i << 8 | 0x13);
	vcap_wr(d, GCTRL0, v | 0x13);
	vcap_wr(d, FLAG_DMA, FLAG_DMA_STOPPED);
}

static void dev_defaults(struct vcap_dev *d)
{
	u32 off;
	int vi;

	vcap_wr(d, GCTRL0, GCTRL0_TIMER_GATING);
	for (off = 0x6404; off <= 0x64ac; off += 4)
		vcap_wr(d, off, (off == DMA0_WM || off == DMA1_WM) ? DMA_WM_DEFAULT : 0);
	for (vi = 0; vi < VCAP_VI_MAX; vi++)
		for (off = 0; off < 0x28; off += 4)
			vcap_wr(d, VI_BASE(vi) + off, off ? 0 : VI_CTRL_DEFAULT);
	for (off = 0x6200; off < 0x6220; off += 4)
		vcap_wr(d, off, 0);
	for (off = 0x6300; off < 0x6320; off += 4)
		vcap_wr(d, off, 0);
	for (off = 0x6500; off <= 0x655c; off += 4)
		vcap_wr(d, off, 0xffffffff);
	for (off = 0x6600; off <= 0x667c; off += 4)
		vcap_wr(d, off, 0xffffffff);
	for (off = 0x6680; off <= 0x67ec; off += 4)
		vcap_wr(d, off, off == FLAG_6718 ? 0xffffffff : 0);
	for (off = 0; off < VCAP_CH_MAX * VCAP_CH_STRIDE; off += 4)
		vcap_wr(d, off, 0);
}

static void dev_timers(struct vcap_dev *d)
{
	struct vcap_host_pdata *pd = &d->host->pd;

	vcap_set(d, GCTRL0, GCTRL0_TIMER_GATING);
	vcap_wr(d, TS_DIV, 0);
	vcap_wr(d, TS_PRESET, 0);
	vcap_wr(d, SYNC_DIV, 0);
	vcap_wr(d, TS_DIV, pd->tclk_freq / 1000 - 1);
	vcap_wr(d, SYNC_DIV, pd->tclk_freq / pd->sync_time_div - 1);
	vcap_clr(d, GCTRL0, GCTRL0_TIMER_GATING);
}

static void dev_init(struct vcap_dev *d)
{
	int ch, p, i;

	dev_reset(d);
	dev_defaults(d);
	for (ch = 0; ch < VCAP_CH_MAX; ch++)
		if (d->ch[ch].exists)
			vcap_md_ch_init(d, ch);
	for (i = 0; i < 8; i++)
		vcap_dev_set_palette(d, i, palette_default[i]);
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		for (p = 0; p < VCAP_PATH_MAX; p++) {
			if (d->ch[ch].exists)
				path_park_new(d, ch, p);
			else
				writew(0, d->base + VCAP_CH_BASE(ch) + CH_LL_NEXT(p));
		}
	}
	/* global setup: LL latch trick, wait MD done, no MD timestamp, LLI mode */
	vcap_wr(d, GCTRL0, (vcap_rd(d, GCTRL0) | GCTRL0_LL_LATCH | GCTRL0_WAIT_MD_DONE) &
		~GCTRL0_MD_TIMESTAMP);
	vcap_wr(d, GCTRL1, (vcap_rd(d, GCTRL1) & ~GCTRL1_DEV_MODE_MASK) | GCTRL1_DEV_MODE_LLI);
	vcap_wr(d, CH_MEM_SRC, 0);
	vcap_wr(d, CH_MEM_ROLL, 0);
	dev_timers(d);
	vcap_dev_patgen_apply(d);
	/* start */
	vcap_set(d, GCTRL1, GCTRL1_CAPTURE_EN);
	d->ts_last = get_nvt_jiffies();
	vcap_wr(d, TS_PRESET, d->ts_last);
	if (vcap_rd(d, GCTRL1) & GCTRL1_SINGLE_FIRE)
		vcap_wrn("single fire still pending\n");
	vcap_set(d, GCTRL1, GCTRL1_SINGLE_FIRE);
}

static void dev_clocks(struct vcap_dev *d, struct device *dev, bool on)
{
	struct vcap_host_pdata *pd = &d->host->pd;
	int i;

	if (!on) {
		for (i = ARRAY_SIZE(clk_names) - 1; i >= 0; i--)
			if (!IS_ERR_OR_NULL(d->clk[i])) {
				clk_disable_unprepare(d->clk[i]);
				clk_put(d->clk[i]);
				d->clk[i] = NULL;
			}
		return;
	}
	for (i = 0; i < ARRAY_SIZE(clk_names); i++) {
		d->clk[i] = clk_get(dev, clk_names[i]);
		if (IS_ERR(d->clk[i])) {
			vcap_wrn("no clock %s\n", clk_names[i]);
			d->clk[i] = NULL;
			continue;
		}
		if (i == 3) {		/* mclk from pll19 (or pll0) */
			struct clk *parent = clk_get(dev, pd->mclk_src ? "pll0" : "pll19");

			if (!IS_ERR(parent)) {
				if (!pd->mclk_src)
					clk_set_rate(parent, clk_round_rate(parent, pd->mclk_freq));
				clk_set_parent(d->clk[i], parent);
				clk_put(parent);
			}
		}
		if (i == 4) {		/* the pattern generator's norm clock */
			u32 n = pd->patgen_norm < ARRAY_SIZE(patgen_norm) ? pd->patgen_norm : 3;

			clk_set_rate(d->clk[i], clk_round_rate(d->clk[i], patgen_norm[n].clk));
		}
		if (clk_prepare_enable(d->clk[i])) {
			vcap_wrn("clock %s not enabled\n", clk_names[i]);
			clk_put(d->clk[i]);
			d->clk[i] = NULL;
		}
	}
}

static void vcap_watchdog(struct timer_list *t);

int vcap_dev_construct(struct vcap_host *h)
{
	struct platform_device *pdev = h->pdev;
	struct vcap_host_pdata *pd = &h->pd;
	struct resource *res;
	struct vcap_dev *d;
	unsigned long flags;
	int vi, ch, p, slot, ret, any = 0;

	for (vi = 0; vi < VCAP_VI_MAX; vi++)
		any |= pd->vi_mode[vi];
	if (!pd->power_mode && !any) {
		vcap_info("%s: no VI enabled, device not built (power_mode=0)\n", h->name);
		return 0;
	}
	if (efuse_check_available_extend2(EFUSE_ABILITY_VCAP1_AVL, 0, NVT_EFUSE_VERSION) != 1) {
		if (!skip_efuse) {
			vcap_err("%s: the chip has no capture block (eFuse)\n", h->name);
			return -ENODEV;
		}
		vcap_wrn("%s: eFuse says no capture block; skip_efuse=1\n", h->name);
	}
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -ENODEV;
	d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->host = h;
	d->lock = &h->lock;
	d->base = ioremap(res->start, VCAP_MAP_SIZE);
	if (!d->base) {
		ret = -ENOMEM;
		goto err_free;
	}
	dev_clocks(d, &pdev->dev, true);
	nvt_disable_sram_shutdown(VCAP_SD);
	d->sram_on = true;
	d->hw_cap = vcap_rd(d, HW_CAPABILITY);
	for (slot = 0; slot < LLI_SLOTS * 2; slot++)
		writel(0, d->base + LLI_BASE + slot * 4);

	/* LLI slots for the channels the VI modes create */
	slot = 0;
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		struct vcap_ch *c = &d->ch[ch];

		c->vi = ch / 4;
		c->sub = ch % 4;
		/* with vi_dup a twin VI needs no mode of its own: every channel gets slots */
		c->exists = vcap_vi_dup ? true :
			    !!(vcap_vi_mode_ch_mask(pd->vi_mode[c->vi]) & BIT(c->sub));
		for (p = 0; p < VCAP_PATH_MAX; p++) {
			struct vcap_path *pa = &c->path[p];

			INIT_KFIFO(pa->fifo);
			INIT_LIST_HEAD(&pa->linked);
			if (!c->exists)
				continue;
			pa->normal_base = slot;
			slot += VCAP_NORMAL_TABS * VCAP_NORMAL_SLOTS;
			pa->null_base = slot;
			slot += VCAP_NULL_TABS;
		}
	}
	d->upd_base = slot;
	d->upd_count = (LLI_SLOTS - slot) / VCAP_UPD_SLOTS;
	d->upd_used = bitmap_zalloc(d->upd_count, GFP_KERNEL);
	if (!d->upd_used) {
		ret = -ENOMEM;
		goto err_unmap;
	}
	d->tick_ms = h->sync_time_unit ? h->sync_time_unit : 1;
	d->ts_sync_ms = pd->ts_sync_time > 0 ? pd->ts_sync_time * 1000 : 0;
	d->md_support = pd->md_enable;
	d->md_buf_src = pd->md_buf_src;
	d->md_x_max = pd->md_x_max > 0 && pd->md_x_max <= 256 ? pd->md_x_max : 256;
	d->md_y_max = pd->md_y_max > 0 && pd->md_y_max <= 256 ? pd->md_y_max : 256;
	d->pg_enable = pd->patgen_en;
	d->pg_norm = pd->patgen_norm;
	d->pg_fix = 0x10801080;
	d->pg_seed = 0x12345678;
	d->sel_ch = 0;

	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0) {
		ret = d->irq;
		goto err_bitmap;
	}
	ret = request_irq(d->irq, vcap_irq, IRQF_SHARED, h->name, h);
	if (ret) {
		vcap_err("%s: irq %d: %d\n", h->name, d->irq, ret);
		goto err_bitmap;
	}
	dev_init(d);
	spin_lock_irqsave(&h->lock, flags);
	h->dev = d;
	spin_unlock_irqrestore(&h->lock, flags);
	/* the sync tick is the interrupt */
	vcap_clr(d, STS_MASK_SYNC, FLAG_SYNC_TICK);
	timer_setup(&d->watchdog, vcap_watchdog, 0);
	d->wd_ticks = d->ticks;
	mod_timer(&d->watchdog, jiffies + HZ);
	vcap_proc_dev_init(h);
	vcap_info("%s.0: built, %d LLI update tables, capability %08x, tick %u ms\n", h->name,
		  d->upd_count, d->hw_cap, d->tick_ms);
	return 0;

err_bitmap:
	bitmap_free(d->upd_used);
err_unmap:
	nvt_enable_sram_shutdown(VCAP_SD);
	dev_clocks(d, &pdev->dev, false);
	iounmap(d->base);
err_free:
	kfree(d);
	return ret;
}

void vcap_dev_deconstruct(struct vcap_host *h)
{
	struct vcap_dev *d = h->dev;
	unsigned long flags;
	int ch, p;

	if (!d)
		return;
	vcap_proc_dev_remove(h);
	spin_lock_irqsave(&h->lock, flags);
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		if (!d->ch[ch].exists)
			continue;
		for (p = 0; p < VCAP_PATH_MAX; p++)
			vcap_dev_stop(h, ch, p);
	}
	vcap_wr(d, STS_MASK_SYNC, 0xffffffff);
	vcap_clr(d, GCTRL1, GCTRL1_CAPTURE_EN | GCTRL1_PATGEN_EN);
	vcap_wr(d, MD_EN, 0);
	h->dev = NULL;
	spin_unlock_irqrestore(&h->lock, flags);
	del_timer_sync(&d->watchdog);
	free_irq(d->irq, h);
	tasklet_kill(&h->tasklet);
	vcap_md_free(h, d);
	dev_clocks(d, &h->pdev->dev, false);
	if (d->sram_on)
		nvt_enable_sram_shutdown(VCAP_SD);
	iounmap(d->base);
	bitmap_free(d->upd_used);
	kfree(d);
}

/*
 * Fatal reset (the vendor's vcap_lli_reset; dbg_mode 99, or the watchdog
 * when the sync tick stops): every job fails back, the block is reset and
 * brought up again, channels restart with their next job. MD parameters
 * survive. Host lock held.
 */
void vcap_dev_fatal_reset(struct vcap_host *h)
{
	struct vcap_dev *d = h->dev;
	static u32 md[VCAP_CH_MAX][VCAP_CH_WORDS];
	int ch, p, w;

	if (!d)
		return;
	vcap_err("Fatal Reset!\n");
	d->fatal_resets++;
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		struct vcap_ch *c = &d->ch[ch];

		if (!c->exists)
			continue;
		for (p = 0; p < VCAP_PATH_MAX; p++) {
			path_fail_all(h, ch, p);
			if (c->path[p].state == PATH_START)
				h->notify_pending[ch] |= BIT(p);
			c->path[p].state = PATH_IDLE;
			c->path[p].fps_src = 0;
		}
		if (c->active)
			vcap_input_module_put(c->vi);
		c->active = false;
		c->md_on = false;
		memcpy(md[ch], c->want, sizeof(md[ch]));
	}
	memset(d->vi_setup, 0, sizeof(d->vi_setup));
	dev_init(d);
	for (ch = 0; ch < VCAP_CH_MAX; ch++) {
		struct vcap_ch *c = &d->ch[ch];

		if (!c->exists)
			continue;
		for (w = 0; w < VCAP_CH_WORDS; w++)
			if (VCAP_MD_WORD(w)) {
				c->want[w] = c->hw[w] = md[ch][w];
				vcap_wr(d, VCAP_CH_BASE(ch) + w * 4, md[ch][w]);
			}
	}
	vcap_clr(d, STS_MASK_SYNC, FLAG_SYNC_TICK);
	tasklet_hi_schedule(&h->tasklet);
}

static void vcap_watchdog(struct timer_list *t)
{
	struct vcap_dev *d = from_timer(d, t, watchdog);
	struct vcap_host *h = d->host;
	unsigned long flags;

	spin_lock_irqsave(&h->lock, flags);
	if (h->dev == d) {
		if (d->ticks == d->wd_ticks)
			vcap_dev_fatal_reset(h);
		d->wd_ticks = d->ticks;
		mod_timer(&d->watchdog, jiffies + HZ);
	}
	spin_unlock_irqrestore(&h->lock, flags);
}

void vcap_dev_clear_diag(struct vcap_dev *d, int ch)
{
	int c, p;

	for (c = 0; c < VCAP_CH_MAX; c++) {
		if (ch >= 0 && ch < VCAP_CH_MAX && c != ch)
			continue;
		memset(d->ch[c].diag, 0, sizeof(d->ch[c].diag));
		for (p = 0; p < VCAP_PATH_MAX; p++) {
			struct vcap_path *pa = &d->ch[c].path[p];

			pa->done = pa->fail = pa->dummy = pa->null_frame = 0;
			pa->jump = pa->mismatch = pa->timeout = 0;
		}
	}
	if (ch < 0 || ch >= VCAP_CH_MAX) {
		d->dma_err = d->ll_err = d->ts_ovf = 0;
		memset(d->demux_nr, 0, sizeof(d->demux_nr));
		d->patgen_start = d->patgen_end = 0;
	}
}
