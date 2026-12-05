// SPDX-License-Identifier: GPL-2.0
/* Host test of open_nvt_hdmi20's EDID parser and transmitter sequences. */
#include "host.h"
#include <errno.h>
#include "../nvt_hdmi20/hdmi_edid.h"
#include "../nvt_hdmi20/hdmi_tx.h"

/* ---- a fake register file that logs writes ---- */

static unsigned int regs[0x1000 / 4];
static unsigned int log_off[4096], log_val[4096], nlog;
static unsigned int slept;

static void fw(void *ctx, unsigned int off, unsigned int val)
{
	(void)ctx;
	regs[off / 4] = val;
	if (nlog < 4096) {
		log_off[nlog] = off;
		log_val[nlog++] = val;
	}
	/* the model: mute state follows 0x1B0 bit 0 */
	if (off == HT_MUTE)
		regs[HT_HDMI_CTRL / 4] = (regs[HT_HDMI_CTRL / 4] & ~HT_MUTE_STS) |
					 (val & 1 ? HT_MUTE_STS : 0);
}

static unsigned int fr(void *ctx, unsigned int off)
{
	(void)ctx;
	return regs[off / 4];
}

static void fs(void *ctx, unsigned int ms)
{
	(void)ctx;
	slept += ms;
}

static const struct ht_io io = { NULL, fw, fr, fs };

static int last_write(unsigned int off, unsigned int *val)
{
	int i;

	for (i = nlog - 1; i >= 0; i--)
		if (log_off[i] == off) {
			*val = log_val[i];
			return 1;
		}
	return 0;
}

/* ---- an EDID: a 1080p monitor with a CEA block ---- */

static void dtd(unsigned char *d, unsigned int pclk10k, unsigned int ha, unsigned int hb,
		unsigned int va, unsigned int vb)
{
	memset(d, 0, 18);
	d[0] = pclk10k & 0xFF;
	d[1] = pclk10k >> 8;
	d[2] = ha & 0xFF;
	d[3] = hb & 0xFF;
	d[4] = (ha >> 8) << 4 | hb >> 8;
	d[5] = va & 0xFF;
	d[6] = vb & 0xFF;
	d[7] = (va >> 8) << 4 | vb >> 8;
}

static void checksum(unsigned char *b)
{
	unsigned char s = 0;
	int i;

	for (i = 0; i < 127; i++)
		s += b[i];
	b[127] = -s;
}

static void make_edid(unsigned char *e)
{
	static const unsigned char hdr[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
	unsigned char *x = e + 128;
	int i;

	memset(e, 0, 256);
	memcpy(e, hdr, 8);
	e[0x12] = 1;
	e[0x13] = 3;
	e[0x23] = 0x21;				/* 640x480@60, 800x600@60 */
	e[0x24] = 0x08;				/* 1024x768@60 */
	for (i = 0; i < 8; i++)
		e[0x26 + 2 * i] = e[0x27 + 2 * i] = 1;
	e[0x26] = (1280 / 8) - 31;		/* 1280x1024@60 (5:4) */
	e[0x27] = 2 << 6 | 0;
	e[0x28] = (1680 / 8) - 31;		/* 1680x1050@60 (16:10) */
	e[0x29] = 0;
	dtd(e + 0x36, 14850, 1920, 280, 1080, 45);	/* 1080p60 */
	e[0x48 + 3] = 0xFD;			/* a range-limits descriptor, no timing */
	e[126] = 1;
	checksum(e);

	x[0] = 2;
	x[1] = 3;
	x[3] = 0xF0;				/* underscan, audio, 4:4:4, 4:2:2 */
	i = 4;
	x[i++] = 2 << 5 | 4;			/* video data block, 4 SVDs */
	x[i++] = 0x80 | 16;			/* 1080p60 native */
	x[i++] = 4;
	x[i++] = 31;
	x[i++] = 95;				/* 2160p30 */
	x[i++] = 3 << 5 | 7;			/* HDMI VSDB */
	x[i++] = 0x03;
	x[i++] = 0x0C;
	x[i++] = 0x00;
	x[i++] = 0x10;
	x[i++] = 0x00;
	x[i++] = 0x00;
	x[i++] = 60;				/* max TMDS 300 MHz */
	x[2] = i;
	dtd(x + i, 7425, 1280, 370, 720, 30);	/* 720p60 */
	checksum(x);
}

static int has(const struct edid_info *e, unsigned int w, unsigned int h, unsigned int hz, int p)
{
	int i;

	for (i = 0; i < MAX_EDID_NU && e->is_valid[i]; i++)
		if (e->w[i] == w && e->h[i] == h && e->refresh_rate[i] == hz &&
		    e->is_progress[i] == p)
			return 1;
	return 0;
}

static void test_edid(void)
{
	static unsigned char raw[256];
	static struct edid_info e;
	struct hdmi_edid_caps c;
	int n;

	CHECK(sizeof(struct edid_info) == 0x1408);
	make_edid(raw);
	n = hdmi_edid_parse(raw, sizeof(raw), &e, &c);
	CHECK(n > 0);
	CHECK(e.bEdidValid);
	CHECK_EQ(e.u32Edidlength, 256);
	CHECK(!memcmp(e.u8Edid, raw, 256));
	CHECK(has(&e, 1280, 1024, 60, 1));
	CHECK(has(&e, 1680, 1050, 60, 1));
	CHECK(has(&e, 640, 480, 60, 1));
	CHECK(has(&e, 800, 600, 60, 1));
	CHECK(has(&e, 1024, 768, 60, 1));
	CHECK(has(&e, 1920, 1080, 60, 1));
	CHECK(has(&e, 1280, 720, 60, 1));
	CHECK(has(&e, 1920, 1080, 50, 1));
	CHECK(has(&e, 3840, 2160, 30, 1));
	CHECK_EQ(n, 9);				/* 1080p60 and 720p60 not twice */
	CHECK(c.hdmi && c.ycbcr444 && c.underscan);
	CHECK_EQ(c.nsvd, 4);
	CHECK_EQ(c.svd[0], 0x80 | 16);		/* the native flag kept (HDMI_IOC_GET_SVD, as the vendor) */
	CHECK_EQ(c.max_tmds_khz, 300000);
	/* a DVI monitor: the extension's checksum broken, so ignored */
	raw[200] ^= 1;
	n = hdmi_edid_parse(raw, sizeof(raw), &e, &c);
	CHECK(!c.hdmi && n == 6);
	raw[1] = 0;
	CHECK_EQ(hdmi_edid_parse(raw, sizeof(raw), &e, &c), -1);
}

static void test_start(void)
{
	struct ht_mode m = { 148500, 16, 2, 1, 0 };
	unsigned short trim[2] = { 0x0D | 0x155 << 5, 0 };
	unsigned int v;
	unsigned char sum;
	int i, ret;

	memset(regs, 0, sizeof(regs));
	nlog = 0;
	regs[HT_SYS / 4] = HT_SYS_CLK_OK;
	ret = ht_start(&io, &m, trim, 0);
	CHECK_EQ(ret, 0);
	/* the reset pulse: set then cleared */
	CHECK(log_off[0] == HT_SYS && (log_val[0] & HT_SYS_RESET) == HT_SYS_RESET);
	CHECK(log_off[1] == HT_SYS && !(log_val[1] & HT_SYS_RESET));
	/* the PHY at 148.5 MHz: the 110..220 MHz band */
	CHECK(last_write(HT_PHY(0x08), &v) && v == 0x18);
	CHECK(last_write(HT_PHY(0x98), &v) && v == 0x11);
	CHECK(last_write(HT_PHY(0x0E), &v) && v == 0x01);
	CHECK(last_write(HT_PHY(0x05), &v) && v == 0x05);	/* 0x05 & 0x33 | 0x04 */
	CHECK(last_write(HT_PHY(0x0C), &v) && v == 0x0D);
	/* VL 0x155 = 101 010 101: lanes 0x9D, 0x9E, 0x9F get 5, 2, 5 in [7:5] */
	CHECK(last_write(HT_PHY(0x9D), &v) && v == 5 << 5);
	CHECK(last_write(HT_PHY(0x9E), &v) && v == 2 << 5);
	CHECK(last_write(HT_PHY(0x9F), &v) && v == 5 << 5);
	CHECK_EQ(HT_PHY(0x9D), 0x674);
	/* AVI InfoFrame: header, VIC 16, 16:9, sums to zero */
	CHECK_EQ(regs[HT_AVI / 4] & 0xFFFFFF, 0x0D0282);
	CHECK_EQ(regs[(HT_AVI + 4) / 4] >> 24, 16);
	CHECK_EQ((regs[(HT_AVI + 4) / 4] >> 8) & 0xFF, 0xA8);
	sum = 0;
	for (i = 0; i < 12; i++)
		sum += regs[(HT_AVI + (i & ~3)) / 4] >> (8 * (i & 3));
	CHECK_EQ(sum, 0);
	CHECK_EQ(regs[HT_SRC / 4] & 3, 1);
	CHECK_EQ(regs[HT_SYS / 4] & HT_SYS_COMP, HT_SYS_COMP_RGB);
	CHECK(regs[HT_HDMI_CTRL / 4] & 1);
	CHECK(regs[HT_PKT / 4] & HT_PKT_AVI);
	CHECK(!(regs[HT_PKT / 4] & HT_PKT_VSI));
	CHECK_EQ(regs[HT_MUTE / 4], 0x10);
	CHECK(!(regs[HT_HDMI_CTRL / 4] & HT_MUTE_STS));

	/* 2160p30 (297 MHz): the 220..330 band and the HDMI_VIC InfoFrame */
	m.pclk_khz = 297000;
	m.vic = 95;
	nlog = 0;
	ht_start(&io, &m, NULL, 0);
	CHECK(last_write(HT_PHY(0x08), &v) && v == 0x48);
	CHECK(last_write(HT_PHY(0x9B), &v) && v == 0x22);
	CHECK(last_write(HT_PHY(0x0C), &v) && v == 0x0D);
	CHECK(last_write(HT_PHY(0x9D), &v) && v == (0x80 | 4));
	CHECK(regs[HT_PKT / 4] & HT_PKT_VSI);
	CHECK_EQ(regs[(HT_VSI + 8) / 4], 1);
	CHECK_EQ(regs[HT_VSI / 4], (0x4Au - 1) << 24 | 0x050181);

	/* DVI, and no clock from the LCD: a bounded wait */
	m.pclk_khz = 65000;
	m.vic = 0;
	m.dvi = 1;
	regs[HT_SYS / 4] = 0;
	slept = 0;
	ret = ht_start(&io, &m, NULL, 0);
	CHECK_EQ(ret, -ETIMEDOUT);
	CHECK(slept < 200);
	CHECK(!(regs[HT_HDMI_CTRL / 4] & 1));
	CHECK(last_write(HT_PHY(0x05), &v) && v == 0xC5);

	ht_stop(&io);
	CHECK_EQ(regs[HT_PHY(0x09) / 4], 0x42);
	CHECK_EQ(regs[HT_INT_EN / 4], 0);
}

int main(void)
{
	test_edid();
	test_start();
	TEST_DONE();
}
