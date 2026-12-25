// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common on NA51068 (NT98321/NT98323): what is this chip's
 * own around the VCAP316 driver shared with NA51103 (../../na51103/vcap316,
 * which calls these). docs/vcap316-68.md has the registers and the tables.
 *
 * - No eFuse check: every NT9832x has the block.
 * - Clocks vcap_aclk_s, vcap_aclk_m0..2, vcap_mclk (from pll0 or pll8,
 *   mclk[0]), vcap_patclk (from pll9/pll6/pll8/pll13, cap_patgen[1]).
 * - SRAM VCAP316_SD.
 * - Pinmux in two TOP groups: PIN_FUNC_VCAP (pads) and PIN_FUNC_VCAPINT
 *   (which pads feed which VI), from the VI, its format, source and
 *   clock pin.
 * - The VI input mux is 0x6478 (a clock-delay nibble a VI) and 0x647C (a
 *   byte a VI: [0] clock invert, [1]/[6] port-1 clock source, [2]/[5]
 *   port-1 data source, [3]/[4] data swap of port 0/1, [7] delay on).
 * - HW_ABILITY / HW_LIMIT as vcap316_common 0.2.12 fills them.
 */
#include <linux/clk.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <plat/nvt-sramctl.h>
#include <plat/top.h>
#include "../../na51103/vcap316/vcap_int.h"
#include "vcap68_logic.h"


/* d->clk[] order */
enum { CLK_ACLK_S, CLK_ACLK_M0, CLK_ACLK_M1, CLK_ACLK_M2, CLK_MCLK, CLK_PATCLK, CLK_N };

static const char *const clk_names[CLK_N] = {
	"vcap_aclk_s", "vcap_aclk_m0", "vcap_aclk_m1", "vcap_aclk_m2", "vcap_mclk", "vcap_patclk",
};

static const char *const patclk_parents[] = { "pll9", "pll6", "pll8", "pll13" };

bool vcap_plat_available(struct vcap_host *h)
{
	return true;
}

void vcap_plat_sram(bool on)
{
	if (on)
		nvt_disable_sram_shutdown(VCAP316_SD);
	else
		nvt_enable_sram_shutdown(VCAP316_SD);
}

static void clk_parent(struct device *dev, struct clk *c, const char *name)
{
	struct clk *parent = clk_get(dev, name);

	if (IS_ERR(parent)) {
		vcap_wrn("no clock %s\n", name);
		return;
	}
	clk_set_parent(c, parent);
	clk_put(parent);
}

void vcap_plat_clocks(struct vcap_dev *d, struct device *dev, bool on)
{
	struct vcap_host_pdata *pd = &d->host->pd;
	int i;

	BUILD_BUG_ON(CLK_N != VCAP_PLAT_CLKS);
	if (!on) {
		for (i = CLK_N - 1; i >= 0; i--)
			if (!IS_ERR_OR_NULL(d->clk[i])) {
				clk_disable_unprepare(d->clk[i]);
				clk_put(d->clk[i]);
				d->clk[i] = NULL;
			}
		return;
	}
	for (i = 0; i < CLK_N; i++) {
		d->clk[i] = clk_get(dev, clk_names[i]);
		if (IS_ERR(d->clk[i])) {
			vcap_wrn("no clock %s\n", clk_names[i]);
			d->clk[i] = NULL;
			continue;
		}
		/* the PLLs are shared: only the mux and the clock's own divider are set */
		if (i == CLK_MCLK) {
			clk_parent(dev, d->clk[i], pd->mclk_src ? "pll8" : "pll0");
			clk_set_rate(d->clk[i], clk_round_rate(d->clk[i], pd->mclk_freq));
		}
		if (i == CLK_PATCLK) {
			clk_parent(dev, d->clk[i], patclk_parents[pd->patgen_clk & 3]);
			clk_set_rate(d->clk[i], clk_round_rate(d->clk[i],
							       vcap_dev_patgen_clk(pd->patgen_norm)));
		}
		if (clk_prepare_enable(d->clk[i])) {
			vcap_wrn("clock %s not enabled\n", clk_names[i]);
			clk_put(d->clk[i]);
			d->clk[i] = NULL;
		}
	}
}

/* ---- pinmux ---- */

/*
 * As the vendor: with cap_pinctrl=1 the pads are the device tree's (a
 * mismatch is reported), the internal mux is still set here.
 */
void vcap_plat_vi_pinmux(struct vcap_dev *d, struct vcap_input_dev_t *in)
{
	PIN_GROUP_CONFIG cfg[2] = { { .pin_function = PIN_FUNC_VCAP },
				    { .pin_function = PIN_FUNC_VCAPINT } };
	int vi = in->vi_idx % 4;
	struct vi_mux m;
	u32 want;

	if (vcap68_vi_mux(vi, in->vi_fmt == VCAP_IOC_VI_FMT_BT1120, in->vi_src, in->clk_pin[0],
			  &m)) {
		vcap_err("vi#%d: no pads for source %d (%s, clock pin %d)\n", vi, in->vi_src,
			 in->vi_fmt == VCAP_IOC_VI_FMT_BT1120 ? "BT1120" : "BT656", in->clk_pin[0]);
		return;
	}
	if (nvt_pinmux_capture(cfg, 2)) {
		vcap_wrn("vi#%d: pinmux read failed\n", vi);
		return;
	}
	want = (cfg[0].config & ~m.vcap_clr) | m.vcap_set;
	cfg[1].config = (cfg[1].config & ~m.int_clr) | m.int_set;
	if (vcap_cap_pinctrl) {
		if (want != cfg[0].config)
			vcap_wrn("vi#%d: pinmux 0x%08x, the VI wants 0x%08x\n", vi, cfg[0].config, want);
		if (nvt_pinmux_update(&cfg[1], 1))
			vcap_err("vi#%d: intmux setup failed (0x%08x)\n", vi, cfg[1].config);
		return;
	}
	cfg[0].config = want;
	if (nvt_pinmux_update(cfg, 2))
		vcap_err("vi#%d: pinmux and intmux setup failed (0x%08x 0x%08x)\n", vi,
			 cfg[0].config, cfg[1].config);
}

/* ---- the VI input mux ---- */

void vcap_dev_vi_clk_apply(struct vcap_dev *d, int vi, int vport)
{
	struct vcap_input_dev_t *in = vcap_input_get(vi);
	u32 v;

	if (!in || vi < 0 || vi >= VCAP_VI_MAX)
		return;
	v = vcap_rd(d, VI_INMUX_DLY);
	v = (v & ~(0xfu << (vi * 4))) | (in->clk_dly[0] & 0xf) << (vi * 4);
	vcap_wr(d, VI_INMUX_DLY, v);
	v = vcap_rd(d, VI_INMUX);
	v = (v & ~(0xffu << (vi * 8))) | (u32)vcap68_inmux_byte(in) << (vi * 8);
	vcap_wr(d, VI_INMUX, v);
}

/* ---- HW_ABILITY / HW_LIMIT ---- */

void vcap_plat_hw_ability(struct vcap_ioc_hw_ability_t *a)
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
	a->mask_win_max = 16;
	a->palette_max = 8;
	a->md_mb_x_num_max = 256;
	a->md_mb_y_num_max = 256;
	a->patgen_ability = 1;
	/* the vendor says 0x3f (MB formats too); this driver writes YUV420/422 and their SCE */
	a->dma_out_fmt_ability = 0xf;
}

static void lim(struct vcap_ioc_limit_xywh_t *l, u8 xa, u8 ya, u8 wa, u8 ha, u16 wmin, u16 hmin,
		u16 wmax, u16 hmax)
{
	l->x_align = xa; l->y_align = ya; l->w_align = wa; l->h_align = ha;
	l->w_min = wmin; l->h_min = hmin; l->w_max = wmax; l->h_max = hmax;
}

void vcap_plat_hw_limit(struct vcap_ioc_hw_limit_t *l)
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
	l->dma.ext_hori_min = 0; l->dma.ext_vert_min = 0;
	/* as 0.2.12 reports them (its horizontal maximum reads 2) */
	l->dma.ext_hori_max = 2; l->dma.ext_vert_max = 255;
	/*
	 * [0] YUV420, [1] YUV422. 0.2.12 fills only w_align, h_align and
	 * w_min of [1]; the rest of [1] is the [0] value or, for heights,
	 * NA51103's YUV422 rule (1 line).
	 */
	for (i = 0; i < 2; i++) {
		l->dma.yuv_w_align[i] = i ? 4 : 8;
		l->dma.yuv_h_align[i] = i ? 1 : 2;
		l->dma.yuv_w_min[i] = 64; l->dma.yuv_h_min[i] = i ? 1 : 2;
		l->dma.yuv_w_max[i] = 8192; l->dma.yuv_h_max[i] = 4592;
		l->dma.yuv_sce_w_align[i] = 32; l->dma.yuv_sce_h_align[i] = i ? 1 : 2;
		l->dma.yuv_sce_w_min[i] = 64; l->dma.yuv_sce_h_min[i] = i ? 1 : 2;
		l->dma.yuv_sce_w_max[i] = 8192; l->dma.yuv_sce_h_max[i] = 4592;
		l->dma.yuv_mb_w_align[i] = 16; l->dma.yuv_mb_h_align[i] = 16;
		l->dma.yuv_mb_w_min[i] = 64; l->dma.yuv_mb_h_min[i] = 16;
		l->dma.yuv_mb_w_max[i] = 8192; l->dma.yuv_mb_h_max[i] = 4592;
	}
}
