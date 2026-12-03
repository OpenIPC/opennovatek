// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: the kdrv API (vcap_kdrv_*), the kernel side of
 * every /dev/vcap0 ioctl (docs/vcap316-sw.md sections 2.3 and 4). The
 * input-device commands work before HOST_INIT; the rest need the device
 * HOST_INIT builds.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include "vcap_int.h"

static DEFINE_MUTEX(kdrv_lock);
static struct vcap_input_dev_t *kdrv_vi[VCAP_VI_MAX];
static struct vcap_input_dev_t *kdrv_twin[VCAP_VI_MAX];	/* vi_dup: the primary's twin */
static int twin_of[VCAP_VI_MAX] = { -1, -1, -1, -1 };

/*
 * vi_dup: the VI that gets a copy of vi's input (the vendor's
 * vcap_input_device_get_vi_dup_idx): BT.656 on a two-port TDM mode,
 * VI0 -> VI2, VI1 -> VI3; BT.1120 1CH_BYPASS, VI0 -> VI1, VI2 -> VI3.
 */
static int dup_idx(int vi, u32 fmt, u32 tdm)
{
	int t = -1;

	if (!vcap_vi_dup)
		return -1;
	if (fmt == VCAP_IOC_VI_FMT_BT656 &&
	    (tdm == VCAP_IOC_VI_TDM_2CH_DUALEDGE || tdm == VCAP_IOC_VI_TDM_2CH_2P_BYPASS ||
	     tdm == VCAP_IOC_VI_TDM_4CH_2P_MUX || tdm == VCAP_IOC_VI_TDM_3CH_2P_MIX1 ||
	     tdm == VCAP_IOC_VI_TDM_3CH_2P_MIX2 || tdm == VCAP_IOC_VI_TDM_1CH_2P_DUP))
		t = vi + 2;
	else if (fmt == VCAP_IOC_VI_FMT_BT1120 && tdm == VCAP_IOC_VI_TDM_1CH_BYPASS)
		t = vi + 1;
	return t > vi && t < VCAP_VI_MAX ? t : -1;
}

int vcap_kdrv_vi_twin(int vi)
{
	return vi >= 0 && vi < VCAP_VI_MAX ? READ_ONCE(twin_of[vi]) : -1;
}

/* the twin follows the primary's channel settings */
static void twin_sync(int vi)
{
	int t = vcap_kdrv_vi_twin(vi);
	struct vcap_input_dev_t *d = kdrv_vi[vi], *tw = t >= 0 ? kdrv_twin[vi] : NULL;
	unsigned long flags;
	int i;

	if (!d || !tw)
		return;
	local_irq_save(flags);
	memcpy(tw->ch, d->ch, sizeof(tw->ch));
	for (i = 0; i < 2; i++) {
		tw->data_swap[i] = d->data_swap[i];
		tw->clk_inv[i] = d->clk_inv[i];
		tw->clk_dly[i] = d->clk_dly[i];
		tw->clk_div[i] = d->clk_div[i];
	}
	local_irq_restore(flags);
	vcap_input_apply_clk(t);
}

/* settings kept per channel that the hardware path does not use (yet) */
struct kdrv_ch {
	u32 dma_ovf_drop[VCAP_PATH_MAX];
	u32 scaler[VCAP_PATH_MAX][22];
	struct vcap_ioc_mask_win_t win[VCAP_IOC_MASK_WIN_MAX];
	u8 win_enb[VCAP_IOC_MASK_WIN_MAX];	/* path bits */
};
static struct kdrv_ch kch[VCAP_CH_MAX];
static u32 dma_param[3][8];

#define CHK_CVI(chip, vcap, vi) ((chip) == 0 && (vcap) == 0 && (vi) < VCAP_VI_MAX)
#define CHK_CH(chip, vcap, vi, ch) (CHK_CVI(chip, vcap, vi) && (ch) < VCAP_INPUT_CH_MAX)

static struct vcap_host *host0(void)
{
	return vcap_hosts[0];
}

static struct vcap_dev *need_dev(void)
{
	struct vcap_host *h = host0();

	return h ? h->dev : NULL;
}

u32 vcap_kdrv_get_version(void)
{
	return VCAP_KDRV_VERSION;
}
EXPORT_SYMBOL(vcap_kdrv_get_version);

int vcap_kdrv_get_hw_ability(struct vcap_ioc_hw_ability_t *a)
{
	a->vi_max = 4;
	a->vi_ch_max = 4;
	a->scaler_max = 4;
	a->scaler_h_size_max = 4088;
	a->scaler_h_ratio_max = 16;
	a->scaler_v_ratio_max = 16;
	a->scaler_h_ratio_qty_max = 8;
	a->scaler_v_ratio_qty_max = 4;
	a->scaler_ability = 0xf;
	a->mask_win_max = 8;
	a->palette_max = 8;
	a->md_mb_x_num_max = 256;
	a->md_mb_y_num_max = 256;
	a->patgen_ability = 1;
	a->dma_out_fmt_ability = 0xf;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_hw_ability);

static void lim(struct vcap_ioc_limit_xywh_t *l, u8 xa, u8 ya, u8 wa, u8 ha, u16 wmin, u16 hmin,
		u16 wmax, u16 hmax)
{
	l->x_align = xa; l->y_align = ya; l->w_align = wa; l->h_align = ha;
	l->w_min = wmin; l->h_min = hmin; l->w_max = wmax; l->h_max = hmax;
}

int vcap_kdrv_get_hw_limit(struct vcap_ioc_hw_limit_t *l)
{
	int i;

	l->vi_ch.w_align = 4; l->vi_ch.h_align = 1;
	l->vi_ch.w_min = 64; l->vi_ch.h_min = 1; l->vi_ch.w_max = 4096; l->vi_ch.h_max = 4096;
	l->md.mb_x_align = 8; l->md.mb_y_align = 1;
	l->md.mb_x_size_align = 16; l->md.mb_y_size_align = 16;
	l->md.mb_x_size_min = 16; l->md.mb_y_size_min = 16;
	l->md.mb_x_size_max = 32; l->md.mb_y_size_max = 32;
	lim(&l->mask_win, 2, 1, 4, 1, 4, 1, 4096, 4096);
	lim(&l->sc, 2, 1, 4, 1, 64, 1, 4096, 4096);
	lim(&l->tc, 2, 1, 4, 1, 64, 1, 4096, 4096);
	l->scaler.w_align = 4; l->scaler.h_align = 1;
	l->scaler.w_min = 64; l->scaler.h_min = 1; l->scaler.w_max = 4088; l->scaler.h_max = 4096;
	l->dma.md_addr_align = 16; l->dma.yuv_addr_align = 8;
	l->dma.ext_hori_align = 2; l->dma.ext_vert_align = 1;
	l->dma.ext_hori_max = 65535; l->dma.ext_vert_max = 255;
	for (i = 0; i < 2; i++) {	/* [0] YUV420, [1] YUV422 */
		l->dma.yuv_w_align[i] = i ? 4 : 8;
		l->dma.yuv_h_align[i] = i ? 1 : 2;
		l->dma.yuv_w_min[i] = 64; l->dma.yuv_h_min[i] = i ? 1 : 2;
		l->dma.yuv_w_max[i] = 8184; l->dma.yuv_h_max[i] = 4592;
		l->dma.yuv_sce_w_align[i] = 32; l->dma.yuv_sce_h_align[i] = i ? 1 : 2;
		l->dma.yuv_sce_w_min[i] = 64; l->dma.yuv_sce_h_min[i] = i ? 1 : 2;
		l->dma.yuv_sce_w_max[i] = 8160; l->dma.yuv_sce_h_max[i] = 4592;
		l->dma.yuv_mb_w_align[i] = 16; l->dma.yuv_mb_h_align[i] = 16;
		l->dma.yuv_mb_w_min[i] = 64; l->dma.yuv_mb_h_min[i] = 16;
		l->dma.yuv_mb_w_max[i] = 8176; l->dma.yuv_mb_h_max[i] = 4592;
	}
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_hw_limit);

/* ---- host ---- */

int vcap_kdrv_host_init(u8 host, struct vcap_ioc_host_t *cfg)
{
	struct vcap_host *h = host < VCAP_HOST_MAX ? vcap_hosts[host] : NULL;
	unsigned int i, n;
	int r;

	if (!h)
		return -1;
	mutex_lock(&h->mlock);
	if (h->sys_inited) {
		mutex_unlock(&h->mlock);
		vcap_err("%s already initialized\n", h->name);
		return -1;
	}
	memset(h->pd.vi_mode, 0, sizeof(h->pd.vi_mode));
	n = cfg->nr_of_vi < VCAP_IOC_HOST_VI_MAX ? cfg->nr_of_vi : VCAP_IOC_HOST_VI_MAX;
	for (i = 0; i < n && i < VCAP_VI_MAX; i++) {
		u8 vi = cfg->vi[i].vi, mode = cfg->vi[i].mode;

		if (cfg->vi[i].chip || cfg->vi[i].vcap || vi >= VCAP_VI_MAX)
			continue;
		h->pd.vi_mode[vi] = mode >= 1 && mode < VCAP_IOC_VI_MODE_MAX ? mode : 0;
	}
	h->pd.md_enable = VCAP_IOC_HOST_MD_ENABLE(cfg->md);
	h->pd.md_x_max = VCAP_IOC_HOST_MD_X_MAX(cfg->md);
	h->pd.md_y_max = VCAP_IOC_HOST_MD_Y_MAX(cfg->md);
	h->pd.md_buf_src = VCAP_IOC_HOST_MD_BUF_SRC(cfg->md);
	r = vcap_dev_construct(h);
	if (!r)
		h->sys_inited = true;
	mutex_unlock(&h->mlock);
	return r ? -1 : 0;
}
EXPORT_SYMBOL(vcap_kdrv_host_init);

void vcap_kdrv_host_uninit(u8 host)
{
	struct vcap_host *h = host < VCAP_HOST_MAX ? vcap_hosts[host] : NULL;

	if (!h)
		return;
	mutex_lock(&h->mlock);
	vcap_dev_deconstruct(h);
	h->sys_inited = false;
	mutex_unlock(&h->mlock);
}
EXPORT_SYMBOL(vcap_kdrv_host_uninit);

int vcap_kdrv_host_get_scaler_rule(u8 host, struct vcap_ioc_host_scaler_rule_t *r)
{
	struct vcap_host *h = host < VCAP_HOST_MAX ? vcap_hosts[host] : NULL;

	if (!h)
		return -1;
	memcpy(r->rule, h->rules, sizeof(r->rule));
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_host_get_scaler_rule);

int vcap_kdrv_host_set_scaler_rule(u8 host, struct vcap_ioc_host_scaler_rule_t *r)
{
	struct vcap_host *h = host < VCAP_HOST_MAX ? vcap_hosts[host] : NULL;
	unsigned long flags;

	if (!h)
		return -1;
	spin_lock_irqsave(&h->lock, flags);
	memcpy(h->rules, r->rule, sizeof(r->rule));
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_host_set_scaler_rule);

int vcap_kdrv_host_get_frame_filter(u8 host, struct vcap_ioc_host_frame_filter_t *f)
{
	struct vcap_host *h = host < VCAP_HOST_MAX ? vcap_hosts[host] : NULL;

	if (!h || f->filter >= VCAP_ERR_COUNT)
		return -1;
	f->mask = (h->frame_filter >> f->filter) & 1;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_host_get_frame_filter);

int vcap_kdrv_host_set_frame_filter(u8 host, struct vcap_ioc_host_frame_filter_t *f)
{
	struct vcap_host *h = host < VCAP_HOST_MAX ? vcap_hosts[host] : NULL;

	if (!h || f->filter >= VCAP_ERR_COUNT)
		return -1;
	if (f->mask)
		h->frame_filter |= BIT(f->filter);
	else
		h->frame_filter &= ~BIT(f->filter);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_host_set_frame_filter);

/* ---- fds ---- */

u32 vcap_kdrv_vg_fd_make(u8 chip, u8 vcap, u8 vi, u8 ch, u8 path)
{
	if (!CHK_CH(chip, vcap, vi, ch) || path >= VCAP_PATH_MAX)
		return 0;
	return vcap_fd(chip, vi * 4 + ch, path);
}
EXPORT_SYMBOL(vcap_kdrv_vg_fd_make);

int vcap_kdrv_vg_fd_convert(u32 fd, u8 *chip, u8 *vcap, u8 *vi, u8 *ch, u8 *path)
{
	*chip = EM_FD_CHIP(fd);
	*vcap = 0;
	*vi = (fd >> 14) & 3;
	*ch = (fd >> 12) & 3;
	*path = fd & 0xff;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_vg_fd_convert);

int vcap_kdrv_vg_get_info(u8 host, struct vcap_ioc_vg_info_t *info)
{
	int vi, c, n = 0;

	if (host)
		return -1;
	info->nr_of_path = VCAP_PATH_MAX;
	for (vi = 0; vi < VCAP_VI_MAX; vi++) {
		struct vcap_input_dev_t *d = vcap_input_get(vi);

		if (!d || d->is_dup)
			continue;
		for (c = 0; c < VCAP_INPUT_CH_MAX && n < 32; c++) {
			struct vcap_input_ch_t x;
			struct vcap_in in;

			if (vcap_input_get_ch(vi, c, &x) || !x.active)
				continue;
			vcap_vi_input(&x, d->tdm, &in);
			if (x.org_width > 0 && in.width > (u32)x.org_width)
				in.width = x.org_width;
			info->vch[n].vch_id = x.vch_id;
			info->vch[n].chip_vcap = 0;
			info->vch[n].vi_ch = vi | c << 4;
			info->vch[n].fps = x.fps;
			info->vch[n].info = (in.width & 0x3fff) | (in.height & 0x3fff) << 14 |
					    (x.prog ? 1 << 28 : 0) | (x.vlos ? 1 << 29 : 0);
			n++;
		}
	}
	info->nr_of_vch = n;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_vg_get_info);

/* ---- VIs ---- */

static int ch_format_default(int vi_fmt)
{
	return vi_fmt == VCAP_IOC_VI_FMT_BT1120 ? VCAP_INPUT_FMT_BT1120 :
	       vi_fmt == VCAP_IOC_VI_FMT_CSI ? VCAP_INPUT_FMT_CSI_16BIT : VCAP_INPUT_FMT_BT656;
}

int vcap_kdrv_vi_register(u8 chip, u8 vcap, u8 vi, struct vcap_ioc_vi_t *cfg)
{
	struct vcap_input_dev_t *d;
	u32 chs;
	int c;

	if (!CHK_CVI(chip, vcap, vi) || cfg->src >= VCAP_IOC_VI_SRC_MAX ||
	    cfg->format >= VCAP_IOC_VI_FMT_MAX || cfg->tdm >= VCAP_IOC_VI_TDM_MAX)
		return -1;
	mutex_lock(&kdrv_lock);
	if (kdrv_vi[vi] || vcap_input_get(vi)) {
		mutex_unlock(&kdrv_lock);
		vcap_err("kdrv vi#%d already registered\n", vi);
		return -1;
	}
	d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d) {
		mutex_unlock(&kdrv_lock);
		return -1;
	}
	d->index = vi;
	snprintf(d->name, sizeof(d->name), "vi_%d.%d.%d", chip, vcap, vi);
	d->vi_idx = vcap * 4 + vi;
	d->vi_src = cfg->src;
	d->vi_fmt = cfg->format;
	d->tdm = cfg->tdm;
	d->id_extract = cfg->id_extract;
	d->latch_edge = cfg->latch_edge ? 1 : 0;
	for (c = 0; c < VCAP_IOC_VI_VPORT_MAX; c++) {
		d->data_swap[c] = !!cfg->vport[c].data_swap;
		d->clk_pin[c] = cfg->vport[c].clk_pin;
		d->clk_inv[c] = !!cfg->vport[c].clk_inv;
		d->clk_dly[c] = cfg->vport[c].clk_dly & 0x1f;
	}
	chs = vcap_tdm_ch_mask(cfg->tdm);
	for (c = 0; c < VCAP_INPUT_CH_MAX; c++) {
		struct vcap_input_ch_t *x = &d->ch[c];

		if (!(chs & BIT(c)))
			continue;
		x->active = 1;
		x->width = x->org_width = 1280;
		x->height = x->org_height = 720;
		x->prog = 1;
		x->fps = 25;
		x->timeout_ms = 120;
		x->vch_id = c + (vi % 4) * 4;
		x->format = ch_format_default(cfg->format);
	}
	if (vcap_input_device_register(d)) {
		kfree(d);
		mutex_unlock(&kdrv_lock);
		return -1;
	}
	vcap_input_device_proc_init(d);
	kdrv_vi[vi] = d;
	/* vi_dup: a twin input on another VI, the same pins and channels */
	c = dup_idx(vi, cfg->format, cfg->tdm);
	if (c >= 0) {
		struct vcap_input_dev_t *tw = kmemdup(d, sizeof(*d), GFP_KERNEL);

		if (!tw || vcap_input_get(c)) {
			kfree(tw);
			vcap_input_device_proc_remove(d);
			vcap_input_device_deregister(d);
			kdrv_vi[vi] = NULL;
			kfree(d);
			mutex_unlock(&kdrv_lock);
			vcap_err("kdrv vi#%d: its twin vi#%d is taken\n", vi, c);
			return -1;
		}
		tw->vi_idx = vcap * 4 + c;
		tw->index = c;
		tw->is_dup = 1;
		snprintf(tw->name, sizeof(tw->name), "vi_%d.%d.%d", chip, vcap, c);
		if (vcap_input_device_register(tw)) {
			kfree(tw);
		} else {
			kdrv_twin[vi] = tw;
			WRITE_ONCE(twin_of[vi], c);
		}
	}
	mutex_unlock(&kdrv_lock);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_vi_register);

void vcap_kdrv_vi_deregister(u8 chip, u8 vcap, u8 vi)
{
	struct vcap_input_dev_t *d;

	if (!CHK_CVI(chip, vcap, vi))
		return;
	mutex_lock(&kdrv_lock);
	d = kdrv_vi[vi];
	kdrv_vi[vi] = NULL;
	if (kdrv_twin[vi]) {
		WRITE_ONCE(twin_of[vi], -1);
		vcap_input_device_deregister(kdrv_twin[vi]);
		kfree(kdrv_twin[vi]);
		kdrv_twin[vi] = NULL;
	}
	mutex_unlock(&kdrv_lock);
	if (!d)
		return;
	vcap_input_device_proc_remove(d);
	vcap_input_device_deregister(d);
	kfree(d);
}
EXPORT_SYMBOL(vcap_kdrv_vi_deregister);

int vcap_kdrv_get_vi_info(u8 chip, u8 vcap, u8 vi, struct vcap_ioc_vi_t *cfg)
{
	struct vcap_input_dev_t *d = CHK_CVI(chip, vcap, vi) ? vcap_input_get(vi) : NULL;
	int c;

	if (!d)
		return -1;
	cfg->src = d->vi_src;
	cfg->format = d->vi_fmt;
	cfg->tdm = d->tdm;
	cfg->id_extract = d->id_extract;
	cfg->latch_edge = d->latch_edge;
	for (c = 0; c < VCAP_IOC_VI_VPORT_MAX; c++) {
		cfg->vport[c].data_swap = d->data_swap[c];
		cfg->vport[c].clk_pin = d->clk_pin[c];
		cfg->vport[c].clk_inv = d->clk_inv[c];
		cfg->vport[c].clk_dly = d->clk_dly[c];
		cfg->vport[c].clk_pdly = 0;
	}
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_vi_info);

int vcap_kdrv_get_vi_vport_param(u8 chip, u8 vcap, u8 vi, u8 vport, u32 pid,
				 struct vcap_ioc_vi_vport_param_t *p)
{
	struct vcap_input_dev_t *d = CHK_CVI(chip, vcap, vi) ? vcap_input_get(vi) : NULL;

	if (!d || vport >= VCAP_IOC_VI_VPORT_MAX)
		return -1;
	switch (pid) {
	case VCAP_IOC_VI_VPORT_PARAM_CLK_INV: p->value = d->clk_inv[vport]; break;
	case VCAP_IOC_VI_VPORT_PARAM_CLK_DELAY: p->value = d->clk_dly[vport]; break;
	case VCAP_IOC_VI_VPORT_PARAM_CLK_PDELAY: p->value = 0; break;
	case VCAP_IOC_VI_VPORT_PARAM_DATA_SWAP: p->value = d->data_swap[vport]; break;
	default: return -1;
	}
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_vi_vport_param);

static int set_vport(u8 vi, u8 vport, u32 pid, struct vcap_ioc_vi_vport_param_t *p);

int vcap_kdrv_set_vi_vport_param(u8 chip, u8 vcap, u8 vi, u8 vport, u32 pid,
				 struct vcap_ioc_vi_vport_param_t *p)
{
	int r;

	if (!CHK_CVI(chip, vcap, vi) || !vcap_input_get(vi) || vport >= VCAP_IOC_VI_VPORT_MAX)
		return -1;
	r = set_vport(vi, vport, pid, p);
	twin_sync(vi);
	return r;
}
EXPORT_SYMBOL(vcap_kdrv_set_vi_vport_param);

static int set_vport(u8 vi, u8 vport, u32 pid, struct vcap_ioc_vi_vport_param_t *p)
{
	switch (pid) {
	case VCAP_IOC_VI_VPORT_PARAM_CLK_INV:
		return vcap_input_device_set_clk_inv(vi, vport, !!p->value);
	case VCAP_IOC_VI_VPORT_PARAM_CLK_DELAY:
		return p->value > 0x1f ? -1 : vcap_input_device_set_clk_delay(vi, vport, p->value & 0xf);
	case VCAP_IOC_VI_VPORT_PARAM_CLK_PDELAY:
		return 0;
	case VCAP_IOC_VI_VPORT_PARAM_DATA_SWAP:
		return vcap_input_device_set_data_swap(vi, vport, !!p->value);
	}
	return -1;
}

int vcap_kdrv_get_vi_ch_norm(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_vi_ch_norm_t *n)
{
	struct vcap_input_dev_t *d = CHK_CH(chip, vcap, vi, ch) ? vcap_input_get(vi) : NULL;
	struct vcap_input_ch_t *x;

	if (!d)
		return -1;
	x = &d->ch[ch];
	n->cap_width = x->width;
	n->cap_height = x->height;
	n->org_width = x->org_width;
	n->org_height = x->org_height;
	n->fps = x->fps;
	n->format = x->format;
	n->prog = x->prog;
	n->data_rate = x->ds2;
	n->data_latch = x->format == VCAP_INPUT_FMT_BT656DE || x->format == VCAP_INPUT_FMT_BT1120DE;
	n->horiz_dup = x->h_scaling == 2 ? 1 : x->h_scaling == 3 ? 2 : x->h_scaling == 1 ? 3 : 0;
	n->data_src = x->data_src;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_vi_ch_norm);

static void norm_apply(struct vcap_input_dev_t *d, int ch, const struct vcap_ioc_vi_ch_norm_t *n)
{
	struct vcap_input_ch_t *x = &d->ch[ch];

	if (n->cap_width)
		x->width = n->cap_width;
	if (n->cap_height)
		x->height = n->cap_height;
	if (n->org_width)
		x->org_width = n->org_width;
	if (n->org_height)
		x->org_height = n->org_height;
	if (n->fps)
		x->fps = n->fps;
	x->format = vcap_norm_format(n->format, n->data_latch, d->tdm, ch);
	x->prog = !!n->prog;
	/* byte-duplicated data: half rate; pixel-duplicated lines: drop the copies [inf] */
	x->ds2 = n->data_rate ? 1 : 0;
	x->h_scaling = n->horiz_dup == 1 ? 2 : n->horiz_dup == 2 ? 3 : n->horiz_dup == 3 ? 1 : 0;
	x->data_src = n->data_src ? 1 : 0;
	x->timeout_ms = x->fps ? max(3000 / x->fps, 60) : 120;
}

int vcap_kdrv_set_vi_ch_norm(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_vi_ch_norm_t *n)
{
	struct vcap_input_dev_t *d = CHK_CH(chip, vcap, vi, ch) ? vcap_input_get(vi) : NULL;

	if (!d || !d->ch[ch].active)
		return -1;
	norm_apply(d, ch, n);
	if (d->tdm == VCAP_IOC_VI_TDM_1CH_2P_DUP && ch == 0)
		norm_apply(d, 2, n);
	twin_sync(vi);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_vi_ch_norm);

int vcap_kdrv_get_vi_ch_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			      struct vcap_ioc_vi_ch_param_t *p)
{
	struct vcap_input_dev_t *d = CHK_CH(chip, vcap, vi, ch) ? vcap_input_get(vi) : NULL;
	struct vcap_input_ch_t *x;

	if (!d || !d->ch[ch].active)
		return -1;
	x = &d->ch[ch];
	switch (pid) {
	case VCAP_IOC_VI_CH_PARAM_DATA_RANGE: p->value = 0; break;
	case VCAP_IOC_VI_CH_PARAM_YC_SWAP: p->value = x->yc_swap; break;
	case VCAP_IOC_VI_CH_PARAM_FPS: p->value = x->fps; break;
	case VCAP_IOC_VI_CH_PARAM_TIMEOUT_MS: p->value = x->timeout_ms; break;
	case VCAP_IOC_VI_CH_PARAM_VCH_ID: p->value = x->vch_id; break;
	case VCAP_IOC_VI_CH_PARAM_VLOS: p->value = x->vlos; break;
	case VCAP_IOC_VI_CH_PARAM_CSI_VC: p->value = x->csi_ch_src; break;
	default: return -1;
	}
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_vi_ch_param);

static int set_ch_param(u8 vi, u8 ch, u32 pid, struct vcap_ioc_vi_ch_param_t *p);

int vcap_kdrv_set_vi_ch_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			      struct vcap_ioc_vi_ch_param_t *p)
{
	int r;

	if (!CHK_CH(chip, vcap, vi, ch) || !vcap_input_get(vi))
		return -1;
	r = set_ch_param(vi, ch, pid, p);
	twin_sync(vi);
	return r;
}
EXPORT_SYMBOL(vcap_kdrv_set_vi_ch_param);

static int set_ch_param(u8 vi, u8 ch, u32 pid, struct vcap_ioc_vi_ch_param_t *p)
{
	struct vcap_input_dev_t *d = vcap_input_get(vi);
	struct vcap_input_ch_t *x;

	if (!d || !d->ch[ch].active)
		return -1;
	x = &d->ch[ch];
	switch (pid) {
	case VCAP_IOC_VI_CH_PARAM_DATA_RANGE:
		return 0;
	case VCAP_IOC_VI_CH_PARAM_YC_SWAP:
		x->yc_swap = p->value <= 3 ? p->value : 0;
		return 0;
	case VCAP_IOC_VI_CH_PARAM_FPS:
		if (!p->value)
			return -1;
		x->fps = p->value;
		return 0;
	case VCAP_IOC_VI_CH_PARAM_TIMEOUT_MS:
		if (!p->value)
			return -1;
		x->timeout_ms = p->value;
		return 0;
	case VCAP_IOC_VI_CH_PARAM_VCH_ID:
		x->vch_id = p->value;
		return 0;
	case VCAP_IOC_VI_CH_PARAM_VLOS:
		if (p->value > 1)
			return -1;
		x->vlos = p->value;
		vcap_input_device_notify(vi, ch, p->value ? VCAP_INPUT_NOTIFY_SIGNAL_LOSS :
					 VCAP_INPUT_NOTIFY_SIGNAL_PRESENT);
		return 0;
	case VCAP_IOC_VI_CH_PARAM_CSI_VC:
		if (p->value > 3)
			return -1;
		x->csi_ch_src = p->value;
		return 0;
	}
	return -1;
}


int vcap_kdrv_get_vi_ch_path_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
				   struct vcap_ioc_path_param_t *p)
{
	if (!CHK_CH(chip, vcap, vi, ch) || p->path >= VCAP_PATH_MAX || pid != 0 || !need_dev())
		return -1;
	p->value = kch[vi * 4 + ch].dma_ovf_drop[p->path];
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_vi_ch_path_param);

int vcap_kdrv_set_vi_ch_path_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
				   struct vcap_ioc_path_param_t *p)
{
	if (!CHK_CH(chip, vcap, vi, ch) || p->path >= VCAP_PATH_MAX || pid != 0 || !need_dev())
		return -1;
	kch[vi * 4 + ch].dma_ovf_drop[p->path] = (p->value == 1 || p->value == 2) ? p->value : 0;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_vi_ch_path_param);

/*
 * Per-path scaler settings: the manual coefficients (pids 7..14 with
 * COEF_ADJUSTMENT), map select (15 with MAP_ADJUSTMENT) and H step offset
 * (16) reach SD_CTRL / SD_HCOEF / SD_VCOEF with the path's next frame;
 * the algorithm selections (3..6, ALG_ADJUSTMENT), FIELD_ORDER_SWAP and
 * CHROMA_SRC are kept, their SD_CTRL bits are not known.
 */
void vcap_kdrv_sd_override(int vch, int p, struct vcap_sd_override *ov)
{
	const u32 *v = kch[vch].scaler[p];
	int i;

	ov->coef_adj = v[18] <= 3 ? v[18] : 0;
	ov->map_adj = v[20] == 1;
	ov->map_select = v[15] & 1;
	ov->hstep_offset = v[16] & 0x3ffff;
	for (i = 0; i < 4; i++) {
		ov->v_coef[i] = (short)v[7 + i];
		ov->h_coef[i] = (short)v[11 + i];
	}
}

int vcap_kdrv_get_scaler_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			       struct vcap_ioc_path_param_t *p)
{
	if (!CHK_CH(chip, vcap, vi, ch) || p->path >= VCAP_PATH_MAX || pid >= 22 ||
	    pid == 1 || pid == 2 || pid == 17 || !need_dev())
		return -1;
	p->value = kch[vi * 4 + ch].scaler[p->path][pid];
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_scaler_param);

int vcap_kdrv_set_scaler_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid,
			       struct vcap_ioc_path_param_t *p)
{
	if (!CHK_CH(chip, vcap, vi, ch) || p->path >= VCAP_PATH_MAX || pid >= 22 ||
	    pid == 1 || pid == 2 || pid == 17 || !need_dev())
		return -1;
	kch[vi * 4 + ch].scaler[p->path][pid] = p->value;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_scaler_param);

/* DMA burst intervals and watermarks (cfg/global ids 7..20) */
static int dma_reg(u32 dma_ch, u32 pid, u32 *off, u32 *shift, u32 *mask)
{
	if (dma_ch <= 1) {
		switch (pid) {
		case 0: *off = DMA0_BURST + dma_ch * 4; *shift = 0; *mask = 0xffff; return 0;
		case 1: *off = DMA0_BURST + dma_ch * 4; *shift = 16; *mask = 0xffff; return 0;
		case 3: *off = DMA0_WM + dma_ch * 4; *shift = 0; *mask = 0xff; return 0;
		case 4: *off = DMA0_WM + dma_ch * 4; *shift = 8; *mask = 0xff; return 0;
		case 5: *off = DMA0_WM + dma_ch * 4; *shift = 16; *mask = 0x7f; return 0;
		case 6: *off = DMA0_WM + dma_ch * 4; *shift = 24; *mask = 0x7f; return 0;
		case 7: *off = 0; return 0;
		}
	} else if (dma_ch == 2) {
		switch (pid) {
		case 1: *off = DMA0_BURST + 8; *shift = 0; *mask = 0xffff; return 0;
		case 2: *off = DMA0_BURST + 8; *shift = 16; *mask = 0xffff; return 0;
		}
	}
	return -1;
}

int vcap_kdrv_get_dma_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_dma_param_t *p)
{
	struct vcap_dev *d = need_dev();
	u32 off, sh, m;

	if (chip || vcap || !d || dma_reg(p->dma_ch, pid, &off, &sh, &m))
		return -1;
	p->value = off ? (vcap_rd(d, off) >> sh) & m : dma_param[p->dma_ch][pid];
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_dma_param);

int vcap_kdrv_set_dma_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_dma_param_t *p)
{
	struct vcap_dev *d = need_dev();
	u32 off, sh, m;

	if (chip || vcap || !d || dma_reg(p->dma_ch, pid, &off, &sh, &m))
		return -1;
	if (!off) {
		dma_param[p->dma_ch][pid] = p->value & 3;	/* traffic control: no register here */
		return 0;
	}
	if (p->value > m)
		return -1;
	vcap_wr(d, off, (vcap_rd(d, off) & ~(m << sh)) | p->value << sh);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_dma_param);

int vcap_kdrv_get_palette_color(u8 chip, u8 vcap, struct vcap_ioc_palette_t *p)
{
	struct vcap_dev *d = need_dev();

	if (chip || vcap || !d || p->p_id >= VCAP_IOC_PALETTE_MAX)
		return -1;
	p->color_yuv = d->palette[p->p_id];
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_palette_color);

int vcap_kdrv_set_palette_color(u8 chip, u8 vcap, struct vcap_ioc_palette_t *p)
{
	struct vcap_dev *d = need_dev();

	if (chip || vcap || !d || p->p_id >= VCAP_IOC_PALETTE_MAX)
		return -1;
	vcap_dev_set_palette(d, p->p_id, p->color_yuv);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_palette_color);

/* ---- motion and tamper detection (vcap_md.c) ---- */

#define MD_ARGS_OK(chip, vcap, vi, ch) (CHK_CH(chip, vcap, vi, ch) && need_dev())

int vcap_kdrv_set_md_ctrl(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_ctrl_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_ctrl(host0(), vi * 4 + ch, !!p->enable);
}
EXPORT_SYMBOL(vcap_kdrv_set_md_ctrl);

int vcap_kdrv_get_md_info(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_info_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_info(host0(), vi * 4 + ch, p);
}
EXPORT_SYMBOL(vcap_kdrv_get_md_info);

int vcap_kdrv_get_md_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, struct vcap_ioc_md_param_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch) || pid >= VCAP_MD_PARAM_MAX)
		return -1;
	return vcap_md_param(host0(), vi * 4 + ch, false, false, pid, p->level, &p->value);
}
EXPORT_SYMBOL(vcap_kdrv_get_md_param);

int vcap_kdrv_set_md_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, struct vcap_ioc_md_param_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch) || pid >= VCAP_MD_PARAM_MAX)
		return -1;
	return vcap_md_param(host0(), vi * 4 + ch, true, false, pid, p->level, &p->value);
}
EXPORT_SYMBOL(vcap_kdrv_set_md_param);

int vcap_kdrv_set_md_mb_level(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_mb_level_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_mb_level(host0(), vi * 4 + ch, p);
}
EXPORT_SYMBOL(vcap_kdrv_set_md_mb_level);

int vcap_kdrv_md_buffer_assign(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_buf_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_buf_assign(host0(), vi * 4 + ch, p);
}
EXPORT_SYMBOL(vcap_kdrv_md_buffer_assign);

int vcap_kdrv_md_buffer_release(u8 chip, u8 vcap, u8 vi, u8 ch)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_buf_release(host0(), vi * 4 + ch);
}
EXPORT_SYMBOL(vcap_kdrv_md_buffer_release);

int vcap_kdrv_set_md_reset(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_ctrl_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_reset(host0(), vi * 4 + ch);
}
EXPORT_SYMBOL(vcap_kdrv_set_md_reset);

int vcap_kdrv_get_md_mb_size(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_mb_size_t *p)
{
	u32 size;

	if (!MD_ARGS_OK(chip, vcap, vi, ch) || vcap_md_mb_size(host0(), vi * 4 + ch, false, &size))
		return -1;
	p->x_size = p->y_size = size;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_md_mb_size);

int vcap_kdrv_set_md_mb_size(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_md_mb_size_t *p)
{
	u32 size = p->x_size;

	if (!MD_ARGS_OK(chip, vcap, vi, ch) || p->y_size != p->x_size)
		return -1;
	return vcap_md_mb_size(host0(), vi * 4 + ch, true, &size);
}
EXPORT_SYMBOL(vcap_kdrv_set_md_mb_size);

int vcap_kdrv_get_td_info(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_td_info_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_td_info(host0(), vi * 4 + ch, p);
}
EXPORT_SYMBOL(vcap_kdrv_get_td_info);

int vcap_kdrv_get_td_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, struct vcap_ioc_td_param_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_param(host0(), vi * 4 + ch, false, true, pid, 0, &p->value);
}
EXPORT_SYMBOL(vcap_kdrv_get_td_param);

int vcap_kdrv_set_td_param(u8 chip, u8 vcap, u8 vi, u8 ch, u32 pid, struct vcap_ioc_td_param_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch))
		return -1;
	return vcap_md_param(host0(), vi * 4 + ch, true, true, pid, 0, &p->value);
}
EXPORT_SYMBOL(vcap_kdrv_set_td_param);

/* ---- privacy masks: into the channel's registers at the next frame ---- */

/* vi_dup: a twin channel draws its primary's windows, enabled by path bits 7:4 */
static int mask_owner(int vch, int *shift)
{
	int vi;

	for (vi = 0; vi < VCAP_VI_MAX; vi++)
		if (READ_ONCE(twin_of[vi]) == vch / 4) {
			*shift = 4;
			return vi * 4 + vch % 4;
		}
	*shift = 0;
	return vch;
}

static void mask_regs(int vch, int w, u32 *x, u32 *y)
{
	int esh, own = mask_owner(vch, &esh);
	struct vcap_ioc_mask_win_t *m = &kch[own].win[w];
	struct vcap_dev *d = need_dev();
	u32 sw = 0, sh = 0, prog = 1, x0, y0, ww, hh;

	if (d) {
		sw = d->ch[vch].in.width;
		sh = d->ch[vch].in.height;
		prog = d->ch[vch].in.prog;
	}
	x0 = m->x_start;
	y0 = m->y_start;
	ww = m->width;
	hh = m->height;
	/* a window on a virtual plane bg_w x bg_h, scaled to the source */
	if (m->bg_width && m->bg_height && sw && sh) {
		x0 = x0 * sw / m->bg_width;
		ww = DIV_ROUND_UP(ww * sw, m->bg_width);
		y0 = DIV_ROUND_UP(y0 * sh, m->bg_height);
		hh = DIV_ROUND_UP(hh * sh, m->bg_height);
	}
	x0 &= ~1u;
	ww = (ww + 3) & ~3u;
	if (!prog) {
		y0 /= 2;
		hh /= 2;
	}
	*x = (x0 & 0xfff) | (m->color & 7) << 12 | (ww ? ((x0 + ww - 1) & 0xfff) << 16 : 0);
	*y = (y0 & 0xfff) | (m->alpha & 7) << 12 | (hh ? ((y0 + hh - 1) & 0xfff) << 16 : 0) |
	     ((kch[own].win_enb[w] >> esh) & 0xf) << 28;
}

/* the channel's mask registers, at its start (host lock held) */
void vcap_kdrv_mask_fill(int vch, u32 *want)
{
	int w;

	for (w = 0; w < VCAP_IOC_MASK_WIN_MAX; w++)
		mask_regs(vch, w, &want[CH_MASK_X(w) / 4], &want[CH_MASK_Y(w) / 4]);
}

static void mask_commit(int vch)
{
	struct vcap_host *h = host0();
	int t = vcap_kdrv_vi_twin(vch / 4), c, w;
	unsigned long flags;

	if (!h)
		return;
	spin_lock_irqsave(&h->lock, flags);
	for (c = vch; c >= 0; c = c == vch && t >= 0 ? t * 4 + vch % 4 : -1)
		if (h->dev && h->dev->ch[c].active)
			for (w = 0; w < VCAP_IOC_MASK_WIN_MAX; w++)
				mask_regs(c, w, &h->dev->ch[c].want[CH_MASK_X(w) / 4],
					  &h->dev->ch[c].want[CH_MASK_Y(w) / 4]);
	spin_unlock_irqrestore(&h->lock, flags);
	tasklet_hi_schedule(&h->tasklet);
}

int vcap_kdrv_set_mask_ctrl(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_mask_ctrl_t *p)
{
	int vch = vi * 4 + ch;

	if (!MD_ARGS_OK(chip, vcap, vi, ch) || p->win_idx >= VCAP_IOC_MASK_WIN_MAX ||
	    p->path >= (vcap_vi_dup ? 2 * VCAP_PATH_MAX : VCAP_PATH_MAX))
		return -1;
	if (p->win_enb)
		kch[vch].win_enb[p->win_idx] |= BIT(p->path);
	else
		kch[vch].win_enb[p->win_idx] &= ~BIT(p->path);
	mask_commit(vch);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_mask_ctrl);

int vcap_kdrv_get_mask_win(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_mask_win_t *p)
{
	struct vcap_ioc_mask_win_t *m;

	if (!MD_ARGS_OK(chip, vcap, vi, ch) || p->win_idx >= VCAP_IOC_MASK_WIN_MAX)
		return -1;
	m = &kch[vi * 4 + ch].win[p->win_idx];
	p->x_start = m->x_start;
	p->y_start = m->y_start;
	p->width = m->width;
	p->height = m->height;
	p->bg_width = m->bg_width;
	p->bg_height = m->bg_height;
	p->color = m->color;
	p->alpha = m->alpha;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_mask_win);

int vcap_kdrv_set_mask_win(u8 chip, u8 vcap, u8 vi, u8 ch, struct vcap_ioc_mask_win_t *p)
{
	if (!MD_ARGS_OK(chip, vcap, vi, ch) || p->win_idx >= VCAP_IOC_MASK_WIN_MAX ||
	    p->color >= VCAP_IOC_PALETTE_MAX || p->alpha > 7)
		return -1;
	kch[vi * 4 + ch].win[p->win_idx] = *p;
	mask_commit(vi * 4 + ch);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_mask_win);

/* ---- pattern generator ---- */

static const u16 pg_size[9][2] = {
	{ 640, 480 }, { 640, 480 }, { 1280, 720 }, { 1280, 720 }, { 1920, 1080 },
	{ 1920, 1080 }, { 960, 1080 }, { 960, 1080 }, { 1920, 1080 },
};
static const u8 pg_fps[9] = { 25, 30, 25, 30, 25, 30, 25, 30, 15 };

int vcap_kdrv_get_patgen_info(u8 chip, u8 vcap, struct vcap_ioc_patgen_info_t *p)
{
	struct vcap_dev *d = need_dev();
	u32 n;

	if (chip || vcap || !d)
		return -1;
	n = d->pg_norm < 9 ? d->pg_norm : 3;
	p->enable = d->pg_enable;
	p->norm = n;
	p->mode = d->pg_mode;
	p->width = pg_size[n][0];
	p->height = pg_size[n][1];
	p->frame_rate = pg_fps[n];
	p->fix_pattern = d->pg_fix;
	p->lfsr_init_tap = d->pg_seed;
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_patgen_info);

int vcap_kdrv_get_patgen_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p)
{
	struct vcap_dev *d = need_dev();

	if (chip || vcap || !d)
		return -1;
	switch (pid) {
	case VCAP_IOC_PATGEN_PARAM_NORM: p->value = d->pg_norm; break;
	case VCAP_IOC_PATGEN_PARAM_ENABLE: p->value = d->pg_enable; break;
	case VCAP_IOC_PATGEN_PARAM_MODE: p->value = d->pg_mode; break;
	case VCAP_IOC_PATGEN_PARAM_FIX_PATTERN: p->value = d->pg_fix; break;
	case VCAP_IOC_PATGEN_PARAM_LFSR_INIT_TAP: p->value = d->pg_seed; break;
	default: return -1;
	}
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_patgen_param);

int vcap_kdrv_set_patgen_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p)
{
	struct vcap_host *h = host0();
	struct vcap_dev *d = need_dev();
	unsigned long flags;

	if (chip || vcap || !d)
		return -1;
	switch (pid) {
	case VCAP_IOC_PATGEN_PARAM_NORM: if (p->value > 8) return -1; d->pg_norm = p->value; break;
	case VCAP_IOC_PATGEN_PARAM_ENABLE: d->pg_enable = !!p->value; break;
	case VCAP_IOC_PATGEN_PARAM_MODE: if (p->value > 2) return -1; d->pg_mode = p->value; break;
	case VCAP_IOC_PATGEN_PARAM_FIX_PATTERN: d->pg_fix = p->value; break;
	case VCAP_IOC_PATGEN_PARAM_LFSR_INIT_TAP: d->pg_seed = p->value; break;
	default: return -1;
	}
	spin_lock_irqsave(&h->lock, flags);
	vcap_dev_patgen_apply(d);
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_patgen_param);

/* pid 0: MD timestamp (0x6400 bit 27) */
int vcap_kdrv_get_misc_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p)
{
	struct vcap_dev *d = need_dev();

	if (chip || vcap || !d || pid)
		return -1;
	p->value = !!(vcap_rd(d, GCTRL0) & GCTRL0_MD_TIMESTAMP);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_get_misc_param);

int vcap_kdrv_set_misc_param(u8 chip, u8 vcap, u32 pid, struct vcap_ioc_chip_param_t *p)
{
	struct vcap_dev *d = need_dev();
	u32 v;

	if (chip || vcap || !d || pid)
		return -1;
	v = vcap_rd(d, GCTRL0);
	vcap_wr(d, GCTRL0, p->value ? v | GCTRL0_MD_TIMESTAMP : v & ~GCTRL0_MD_TIMESTAMP);
	return 0;
}
EXPORT_SYMBOL(vcap_kdrv_set_misc_param);

int vcap_kdrv_init(void)
{
	return 0;
}

void vcap_kdrv_exit(void)
{
	int vi;

	for (vi = 0; vi < VCAP_VI_MAX; vi++)
		vcap_kdrv_vi_deregister(0, 0, vi);
}
