// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmLT8612C: replacement for Xiongmai's XmLT8612C.ko. Despite the
 * name the chip is a Lontium LT8619C HDMI receiver (chip ID 0x16 0x04)
 * with a BT.1120 16-bit output, followed by an NVP6201 encoder. Both sit
 * on one GPIO-I2C bus (GPIO2_8 SCL, GPIO2_9 SDA) from open_XmGpioI2c, the
 * LT8619C at 8-bit address 0x64, the NVP6201 at nvp_I2CADR (0x66).
 *
 * Load: hold the NVP6201 in reset, pulse the LT8619C reset, check the chip
 * ID, load the EDID and the HDCP key, set up the receiver and I2S audio,
 * create /dev/xmlt8612c.
 * XM_LT8612C_INIT (ioctl 1, once from Sofia): one pass of the receiver's
 * input check (clock, PLL, H-sync, AVI info), BT.1120 output timing for
 * what was found, then the NVP6201 leaves reset and gets its set-up.
 */
#define pr_fmt(fmt) "xm_lt8612c: " fmt

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>

#include <xm/xm_gpio.h>
#include <xm/xm_gpioi2c.h>
#include <xm/xm_lt8612c.h>
#include <xm/xm_pins.h>
#include <nvt_compat.h>

#include "lt8619c_seq.h"

#define LT8619C_ADDR		0x64	/* 8-bit */
#define LT_I2C_DEMUX		0x1a000	/* updis | slow, as the vendor */
#define LT_PG_RX		0x80
#define LT_PG_TOP		0x60

static int nvp_I2CADR = NVP6201_ADDR;
module_param(nvp_I2CADR, int, 0444);
MODULE_PARM_DESC(nvp_I2CADR, "NVP6201 8-bit I2C address (default 0x66)");

/* Not in the vendor module, which had these pins compiled in. */
static int g_aLtReset[2] = { 2, 2 };		/* P_GPIO2, Linux GPIO 66 */
static int g_aLtReset_n;
module_param_array(g_aLtReset, int, &g_aLtReset_n, 0444);
MODULE_PARM_DESC(g_aLtReset, "LT8619C reset pin as group,num (default 2,2)");

static int g_aNvpReset[2] = { 3, 12 };		/* E_GPIO12, Linux GPIO 108 */
static int g_aNvpReset_n;
module_param_array(g_aNvpReset, int, &g_aNvpReset_n, 0444);
MODULE_PARM_DESC(g_aNvpReset, "NVP6201 reset pin as group,num (default 3,12)");

struct lt_input {
	bool clk, pll, hsync, hdmi;
	u8 vic, colorspace, depth, colorimetry, ex_colorimetry, quant, pr;
	struct lt8619c_timing t;
	u32 frame_counter;
};

static struct {
	struct mutex lock;
	u32 bus;
	struct lt_input in;
} lt;

/* --- register access ------------------------------------------------------- */

static int lt_xfer(u8 dev, u8 reg, u8 *data, u32 len, bool read)
{
	struct xm_i2c_msg msg = {
		.addr_bytes = 1,
		.dev_addr = dev,
		.reg_addr_bytes = 1,
		.reg_addr = reg,
		.len = len,
		.data = data,
	};
	struct xm_i2c_rw rw = { .handle = lt.bus, .count = 1, .msgs = &msg };

	return read ? XmGpioI2cApi_read(&rw) : XmGpioI2cApi_write(&rw);
}

static void lt_wr_dev(u8 dev, u8 reg, u8 val)
{
	lt_xfer(dev, reg, &val, 1, false);
}

static void lt_wr(u8 reg, u8 val)
{
	lt_wr_dev(LT8619C_ADDR, reg, val);
}

static u8 lt_rd(u8 reg)
{
	u8 val = 0;

	lt_xfer(LT8619C_ADDR, reg, &val, 1, true);
	return val;
}

static void lt_page(u8 page)
{
	lt_wr(LT8619C_PAGE, page);
}

static void lt_run_dev(u8 dev, const struct lt_step *s, unsigned int n)
{
	unsigned int i;
	u8 v;

	for (i = 0; i < n; i++) {
		switch (s[i].op) {
		case LT_WR:
			lt_wr_dev(dev, s[i].reg, s[i].val);
			break;
		case LT_RMW:
			v = 0;
			lt_xfer(dev, s[i].reg, &v, 1, true);
			lt_wr_dev(dev, s[i].reg, (v & s[i].mask) | s[i].val);
			break;
		case LT_MS:
			msleep(s[i].val);
			break;
		}
	}
}

static void lt_run(const struct lt_step *s, unsigned int n)
{
	lt_run_dev(LT8619C_ADDR, s, n);
}

/* --- reset pins (open_XmGpio one-shot outputs) ------------------------------ */

static int lt_pin(const char *owner, const int *pin, int high)
{
	int ret = high ? XmGpioApi_setHigh(owner, pin[0], pin[1], 0) :
			 XmGpioApi_setLow(owner, pin[0], pin[1], 0);

	if (ret)
		pr_err("%s GPIO%d_%d: %d\n", owner, pin[0], pin[1], ret);
	return ret;
}

/* --- input check (ioctl 1) ------------------------------------------------- */

static void lt_clear_input(void)
{
	memset(&lt.in, 0, sizeof(lt.in));
}

/* Pixel repetition: register 0x97 bits 7:6 on page 0x60, 0x1b on 0x80. */
static void lt_set_repetition(u8 pr)
{
	u8 r97, r1b;

	lt_page(LT_PG_TOP);
	r97 = lt_rd(0x97);
	if (pr == 1) {
		r97 |= 0x40;
		r1b = 0x20;
	} else if (pr == 3) {
		r97 = (r97 & 0x7f) | 0x80;
		r1b = 0x60;
	} else {
		r97 &= 0x3f;
		r1b = 0x00;
	}
	lt_wr(0x97, r97);
	lt_page(LT_PG_RX);
	lt_wr(0x1b, r1b);
}

static void lt_read_avi(void)
{
	struct lt_input *in = &lt.in;

	in->hdmi = (lt_rd(0x13) >> 1) & 1;
	if (!in->hdmi) {
		/* DVI: no AVI frame; vendor defaults (BT.709, full range) */
		in->vic = 0;
		in->colorspace = LT_CS_RGB;
		in->depth = 0;
		in->colorimetry = LT_COLORIMETRY_709;
		in->ex_colorimetry = 0;
		in->quant = LT_QUANT_FULL;
		in->pr = 0;
	} else {
		in->vic = lt_rd(0x74) & 0x7f;
		in->colorspace = lt_rd(0x71) & 0x60;
		in->depth = lt_rd(0x16) & 0xf0;
		in->colorimetry = lt_rd(0x72) & 0xc0;
		in->ex_colorimetry = lt_rd(0x73) & 0x70;
		in->quant = lt_rd(0x73) & 0x0c;
		in->pr = lt_rd(0x75) & 0x0f;
	}
	lt_set_repetition(in->pr);
}

static void lt_read_timing(void)
{
	struct lt8619c_timing *t = &lt.in.t;
	u8 r;

	lt_page(LT_PG_TOP);
	t->h_active = lt_rd(0x22) << 8 | lt_rd(0x23);
	t->v_active = (lt_rd(0x20) & 0x0f) << 8 | lt_rd(0x21);
	lt.in.frame_counter = lt_rd(0x10) << 16 | lt_rd(0x11) << 8 |
			      lt_rd(0x12);
	t->h_sync = (lt_rd(0x14) & 0x0f) << 8 | lt_rd(0x15);
	t->v_sync = lt_rd(0x13);
	t->h_bp = (lt_rd(0x18) & 0x0f) << 8 | lt_rd(0x19);
	t->v_bp = lt_rd(0x16);
	t->h_total = lt_rd(0x1e) << 8 | lt_rd(0x1f);
	t->v_total = (lt_rd(0x1c) & 0x0f) << 8 | lt_rd(0x1d);
	r = lt_rd(0x24);
	t->h_pol = r & 1;
	t->v_pol = (r >> 1) & 1;
}

static void lt_setup_output(void)
{
	struct lt_step regs[LT8619C_BT_REGS_MAX];
	unsigned int n, tries;
	u8 r52, r53, r60;

	lt_page(LT_PG_TOP);
	lt_wr(0x07, 0xfe);
	if (!lt8619c_csc(lt.in.colorspace, lt.in.quant, lt.in.colorimetry,
			 &r52, &r53)) {
		lt_wr(0x52, r52);
		lt_wr(0x53, r53);
	}
	if (!lt.in.hsync)
		return;

	lt_read_timing();

	/* wait for the video PLL, kicking its reset up to four times */
	lt_page(LT_PG_RX);
	for (tries = 0; tries < 4 && !(lt_rd(0x87) & 0x20); tries++) {
		lt_page(LT_PG_TOP);
		lt_wr(0x0e, lt_rd(0x0e) & 0xfd);
		msleep(5);
		lt_wr(0x0e, 0xff);
		lt_page(LT_PG_RX);
	}

	lt_page(LT_PG_TOP);
	r60 = lt_rd(0x60);
	n = lt8619c_bt_regs(&lt.in.t, lt.in.hdmi, lt.in.vic, r60, regs);
	lt_run(regs, n);
}

static void lt_check_hsync(void)
{
	int i;
	u8 r;

	if (!(lt_rd(0x13) & 1)) {
		if (lt.in.hsync)
			pr_info("H-sync lost\n");
		lt.in.hsync = false;
		return;
	}
	if (lt.in.hsync)
		return;

	for (i = 0; i < 8; i++) {
		if (!(lt_rd(0x13) & 1)) {
			pr_info("H-sync not stable\n");
			return;
		}
	}
	lt.in.hsync = true;
	/* restart the video path now that the input is stable */
	lt_page(LT_PG_TOP);
	r = lt_rd(0x0d);
	lt_wr(0x0d, r & 0xf8);
	lt_wr(0x0d, r | 0x06);
	lt_wr(0x0d, r | 0x01);
	pr_info("H-sync stable\n");
}

static void lt_report(void)
{
	const struct lt8619c_timing *t = &lt.in.t;
	u32 tmds, audio;

	lt_page(LT_PG_RX);
	tmds = ((lt_rd(0x44) & 7) << 16) | lt_rd(0x45) << 8 | lt_rd(0x46);
	audio = (lt_rd(0x11) & 3) << 8 | lt_rd(0x12);
	if (lt.in.hdmi)
		pr_info("HDMI VIC %u colorspace 0x%02x depth 0x%02x colorimetry 0x%02x/0x%02x range 0x%02x PR %u\n",
			lt.in.vic, lt.in.colorspace, lt.in.depth,
			lt.in.colorimetry, lt.in.ex_colorimetry, lt.in.quant,
			lt.in.pr);
	else
		pr_info("DVI input\n");
	pr_info("TMDS %u kHz, %ux%u total %ux%u, sync %u/%u back porch %u/%u, polarity %c/%c, audio %u kHz\n",
		tmds, t->h_active, t->v_active, t->h_total, t->v_total,
		t->h_sync, t->v_sync, t->h_bp, t->v_bp,
		t->h_pol ? '+' : '-', t->v_pol ? '+' : '-', audio);
}

static void lt_check_input(void)
{
	lt_page(LT_PG_RX);
	if (!(lt_rd(0x44) & 0x08)) {
		if (lt.in.clk)
			pr_info("TMDS clock gone\n");
		else
			pr_info("no TMDS clock\n");
		lt_clear_input();
		return;
	}

	if (!lt.in.clk) {
		lt.in.clk = true;
		pr_info("TMDS clock detected\n");
		lt_run(lt8619c_clk_detected, lt8619c_clk_detected_len);
		lt_page(LT_PG_RX);
	}
	if (!(lt_rd(0x87) & 0x10)) {
		pr_info("PLL not locked\n");
		lt_clear_input();
		return;
	}
	lt.in.pll = true;

	msleep(100);
	lt_page(LT_PG_RX);
	lt_check_hsync();
	if (lt.in.hsync) {
		lt_page(LT_PG_RX);
		lt_read_avi();
	}
	lt_setup_output();
	if (lt.in.hsync)
		lt_report();
	else
		memset(&lt.in.t, 0, sizeof(lt.in.t));
}

static int lt_start_encoder(void)
{
	struct lt_step seq[NVP6201_SEQ_MAX];
	unsigned int n;
	int ret;

	ret = lt_pin("nvp61xx_rstb", g_aNvpReset, 1);
	if (ret)
		return ret;
	msleep(100);
	n = nvp6201_init_seq(0, seq);
	lt_run_dev(nvp_I2CADR & 0xff, seq, n);
	return 0;
}

/* --- /dev/xmlt8612c ------------------------------------------------------------- */

static long xm_lt8612c_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	int ret;

	if (cmd != XM_LT8612C_INIT)
		return -ENOTTY;

	mutex_lock(&lt.lock);
	lt_check_input();
	ret = lt_start_encoder();
	mutex_unlock(&lt.lock);
	return ret;
}

static const struct file_operations xm_lt8612c_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xm_lt8612c_ioctl,
	NVT_COMPAT_PTR_IOCTL
	.llseek = no_llseek,
};

static struct miscdevice xm_lt8612c_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "xmlt8612c",
	.fops = &xm_lt8612c_fops,
};

/* --- load ------------------------------------------------------------------------------ */

static int lt_request_bus(void)
{
	struct xm_gpioi2c_request req = {
		.speed = XM_GPIOI2C_SPEED_STANDARD,
		.scl = { .group = 2, .num = 8, .owner = "LT8619C_GI2C_SC",
			 .demux_ctrl = LT_I2C_DEMUX },
		.sda = { .group = 2, .num = 9, .owner = "LT8619C_GI2C_SD",
			 .demux_ctrl = LT_I2C_DEMUX },
	};
	int ret = XmGpioI2cApi_request(&req, 1);

	if (ret) {
		pr_err("I2C on GPIO2_8/GPIO2_9: %d\n", ret);
		return ret;
	}
	lt.bus = req.handle;
	return 0;
}

static void lt_load_edid(void)
{
	lt_page(LT_PG_RX);
	lt_wr(0x06, lt_rd(0x06) & 0xf7);	/* hot-plug low while loading */
	lt_wr(0x8e, 0x07);
	lt_wr(0x8f, 0x00);
	lt_xfer(LT8619C_ADDR, 0x90, (u8 *)lt8619c_edid, LT8619C_EDID_LEN,
		false);
	lt_wr(0x8e, 0x02);
	msleep(300);
	lt_page(LT_PG_RX);
	lt_wr(0x06, lt_rd(0x06) | 0x08);
}

static void lt_load_hdcp_key(void)
{
	int i;
	bool ok = false;

	lt_page(LT_PG_RX);
	lt_wr(0xb2, 0x50);
	lt_wr(0xa3, 0x77);
	for (i = 0; i < 6 && !ok; i++) {
		msleep(50);
		ok = lt_rd(0xc0) & 0x08;
	}
	lt_wr(0xb2, 0xd0);
	lt_wr(0xa3, 0x57);
	if (!ok)
		pr_warn("HDCP key load not confirmed\n");
}

static int __init xm_lt8612c_init(void)
{
	u8 id0, id1;
	int ret;

	if (g_aLtReset_n == 1 || g_aNvpReset_n == 1 ||
	    xm_gpio_to_linux(g_aLtReset[0], g_aLtReset[1]) < 0 ||
	    xm_gpio_to_linux(g_aNvpReset[0], g_aNvpReset[1]) < 0 ||
	    nvp_I2CADR <= 0 || nvp_I2CADR > 0xfe) {
		pr_err("bad module parameters\n");
		return -EINVAL;
	}
	mutex_init(&lt.lock);

	/* encoder held in reset until ioctl 1; receiver reset pulse */
	ret = lt_pin("nvp61xx_rstb", g_aNvpReset, 0);
	if (!ret)
		ret = lt_pin("lt8619c_rstb", g_aLtReset, 0);
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	ret = lt_pin("lt8619c_rstb", g_aLtReset, 1);
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	msleep(10);

	ret = lt_request_bus();
	if (ret)
		return ret;

	lt_page(LT_PG_TOP);
	id0 = lt_rd(0x00);
	id1 = lt_rd(0x01);
	if (id0 != LT8619C_CHIP_ID0 || id1 != LT8619C_CHIP_ID1) {
		pr_err("no LT8619C (chip ID 0x%02x 0x%02x)\n", id0, id1);
		ret = -ENODEV;
		goto err_bus;
	}

	lt_load_edid();
	lt_load_hdcp_key();
	lt_run(lt8619c_rx_init, lt8619c_rx_init_len);
	lt_run(lt8619c_audio_i2s, lt8619c_audio_i2s_len);

	ret = misc_register(&xm_lt8612c_misc);
	if (ret)
		goto err_bus;
	pr_info("LT8619C ready, BT.1120 16-bit output, I2S 2ch audio\n");
	return 0;

err_bus:
	XmGpioI2cApi_cancelRequest(lt.bus);
	return ret;
}
module_init(xm_lt8612c_init);

static void __exit xm_lt8612c_exit(void)
{
	misc_deregister(&xm_lt8612c_misc);
	XmGpioI2cApi_cancelRequest(lt.bus);
}
module_exit(xm_lt8612c_exit);

MODULE_DESCRIPTION("LT8619C HDMI receiver + NVP6201 on Xiongmai GPIO-I2C (XmLT8612C replacement)");
MODULE_LICENSE("GPL");
