// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: what is NA51103's (NT98331) own around the shared
 * VCAP316 driver: the eFuse check, clocks, SRAM power, the TOP capture
 * pinmux, the VI input mux at 0x6200/0x6208 and the HW_ABILITY /
 * HW_LIMIT values (docs/vcap316-hw.md 4, 5; docs/vcap316-sw.md 4.5).
 * Another chip that shares the driver supplies its own vcap_plat.c.
 */
#include <linux/clk.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <plat/efuse_protected.h>
#include <plat/nvt-sramctl.h>
#include <plat/top.h>
#include "vcap_int.h"

static int skip_efuse;
module_param(skip_efuse, int, 0444);
MODULE_PARM_DESC(skip_efuse, "Build the capture device even if the eFuse says the SKU has none (bring-up)");

static const char *const clk_names[] = {
	"vcap_aclk_m0", "vcap_aclk_m1", "vcap_aclk_m2", "vcap_mclk", "vcap_patclk",
};

/* the eFuse says whether this SKU has the block (0x1005, VCAP1_AVL) */
bool vcap_plat_available(struct vcap_host *h)
{
	if (efuse_check_available_extend2(EFUSE_ABILITY_VCAP1_AVL, 0, NVT_EFUSE_VERSION) == 1)
		return true;
	if (!skip_efuse) {
		vcap_err("%s: the chip has no capture block (eFuse)\n", h->name);
		return false;
	}
	vcap_wrn("%s: eFuse says no capture block; skip_efuse=1\n", h->name);
	return true;
}

void vcap_plat_sram(bool on)
{
	if (on)
		nvt_disable_sram_shutdown(VCAP_SD);
	else
		nvt_enable_sram_shutdown(VCAP_SD);
}

void vcap_plat_clocks(struct vcap_dev *d, struct device *dev, bool on)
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
		if (i == 4)		/* the pattern generator's norm clock */
			clk_set_rate(d->clk[i], clk_round_rate(d->clk[i],
							       vcap_dev_patgen_clk(pd->patgen_norm)));
		if (clk_prepare_enable(d->clk[i])) {
			vcap_wrn("clock %s not enabled\n", clk_names[i]);
			clk_put(d->clk[i]);
			d->clk[i] = NULL;
		}
	}
}

void vcap_plat_vi_pinmux(struct vcap_dev *d, struct vcap_input_dev_t *in)
{
	PIN_GROUP_CONFIG cfg = { .pin_function = PIN_FUNC_VCAP };
	int vi = in->vi_idx % 4, pin = in->clk_pin[0];
	u32 want = 0;

	if (vcap_cap_pinctrl)		/* left to the device tree */
		return;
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
	a->mask_win_max = 8;
	a->palette_max = 8;
	a->md_mb_x_num_max = 256;
	a->md_mb_y_num_max = 256;
	a->patgen_ability = 1;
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
}
