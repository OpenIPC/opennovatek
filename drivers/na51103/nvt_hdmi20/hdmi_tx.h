/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 HDMI transmitter (hdmi@0 "nvt,hdmi_top", 0xF0880000): the
 * register sequences for the picture and for the sound from the SoC's
 * HDMI audio port, over an I/O callback so tests/nvt_hdmi20_test.c can
 * record them. Register map and the PHY settings by TMDS clock:
 * docs/videoout-lcd310-hdmi.md. Everything waits with a bound.
 */
#ifndef _NVT_HDMI20_TX_H_
#define _NVT_HDMI20_TX_H_

#ifndef HOST_TEST
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/types.h>
#endif

#define HT_SYS		0x000
#define  HT_SYS_RESET	(1u << 2 | 1u << 0)	/* pulsed at start */
#define  HT_SYS_EN	(1u << 4)
#define  HT_SYS_CLK_OK	(1u << 12)		/* pixel clock from the LCD stable */
#define  HT_SYS_HPD	(1u << 13)		/* hotplug */
#define  HT_SYS_RSEN	(1u << 14)		/* a powered receiver on the link */
#define  HT_SYS_AUD_MUTE (1u << 16)		/* audio samples sent as zero */
#define  HT_SYS_COMP	(0x3Fu << 24)		/* input component order */
#define  HT_SYS_COMP_RGB (0u << 24 | 1u << 26 | 2u << 28)
#define HT_INT_STS	0x020			/* write 1 to clear */
#define HT_INT_EN	0x024
#define  HT_INT_RSEN	(1u << 1)
#define  HT_INT_HPD	(1u << 2)
#define  HT_INT_ACR	(1u << 5)		/* audio clock regeneration overrun */
#define HT_INT_ACK	0x028
#define HT_AUD_CTRL	0x070
#define  HT_AUD_SW_CTS	(1u << 0)		/* CTS from HT_CTS_SW (else measured) */
#define  HT_AUD_ACR	(1u << 1)		/* N/CTS packets (set at reset) */
#define  HT_AUD_EN	(1u << 4)		/* audio sample packets from the I2S port */
#define  HT_AUD_N_SHIFT	8			/* [27:8] the ACR N */
#define  HT_AUD_N_MASK	(0xFFFFFu << HT_AUD_N_SHIFT)
#define HT_CTS_SW	0x074			/* [19:0] */
#define HT_CTS_HW	0x078			/* [19:0] the CTS measured (read) */
#define HT_AUD_CS0	0x080			/* IEC 60958 status: [27:24] rate */
#define  HT_AUD_CS0_FS	(0xFu << 24)
#define HT_AUD_CS1	0x084			/* [3:0] word length code */
#define HT_HDMI_CTRL	0x088			/* bit 0: HDMI (1) or DVI (0) */
#define  HT_MUTE_STS	(1u << 10)
#define  HT_AUD_FIFO(v)	(((v) >> 16) & 0x1F)	/* samples in the audio FIFO */
#define HT_PKT		0x090			/* InfoFrame / packet enables */
#define  HT_PKT_AVI	(3u << 0)		/* AVI enable + repeat */
#define  HT_PKT_AUD	(3u << 4)		/* audio InfoFrame */
#define  HT_PKT_VSI	(3u << 8)
#define  HT_PKT_GCP	(3u << 10)
#define  HT_PKT_OPEN	0x1511u			/* what the vendor turns on at open */
#define HT_AVI		0x100			/* five words */
#define HT_AUDIF	0x140			/* audio InfoFrame, four words */
#define HT_VSI		0x170			/* three words (4K VICs' HDMI_VIC) */
#define HT_MUTE		0x1B0			/* 0x10 sound and picture, 0x01 muted */
#define HT_SCDC		0x2C0			/* scrambling control */
#define HT_SRC		0x500			/* [1:0] 1 LCD310 #0, 2 LCD310 #1 */
#define HT_PHY(n)	((n) < 0x80 ? 0x200 + 4 * (n) : 0x600 + 4 * ((n) - 0x80))

struct ht_io {
	void *ctx;
	void (*w)(void *ctx, unsigned int off, unsigned int val);
	unsigned int (*r)(void *ctx, unsigned int off);
	void (*msleep)(void *ctx, unsigned int ms);
};

static inline void ht_w(const struct ht_io *io, unsigned int off, unsigned int v)
{
	io->w(io->ctx, off, v);
}

static inline unsigned int ht_r(const struct ht_io *io, unsigned int off)
{
	return io->r(io->ctx, off);
}

static inline void ht_set(const struct ht_io *io, unsigned int off, unsigned int clr,
			  unsigned int set)
{
	ht_w(io, off, (ht_r(io, off) & ~clr) | set);
}

/* the per-lane trims (PHY 0x7B, 0x9D..0x9F [7:5] and [4:0]) */
static inline void ht_lanes(const struct ht_io *io, unsigned int clr, const unsigned char v[4])
{
	static const unsigned char reg[4] = { 0x7B, 0x9D, 0x9E, 0x9F };
	int i;

	for (i = 0; i < 4; i++)
		ht_set(io, HT_PHY(reg[i]), clr, v[i]);
}

/*
 * Power the PHY up for a TMDS clock of tmds_khz (the pixel clock at 8 bits
 * a colour). trim: the eFuse word pair (resistor [4:0], lane VL [15:5] and
 * the next word's bit 0), or NULL for the defaults. hot_term: the
 * vendor's Termination_enhance for 220..330 MHz.
 */
static inline void ht_phy_on(const struct ht_io *io, unsigned int tmds_khz,
			     const unsigned short *trim, int hot_term)
{
	unsigned char v[4];
	unsigned int vl;

	ht_w(io, HT_PHY(0x09), 0x43);
	ht_w(io, HT_PHY(0x05), 0x05);
	ht_w(io, HT_PHY(0x01), 0x01);
	ht_w(io, HT_PHY(0x07), 0x3C);
	ht_w(io, HT_PHY(0x08), 0x00);
	io->msleep(io->ctx, 1);
	ht_w(io, HT_PHY(0x07), 0x34);
	ht_w(io, HT_PHY(0x05), 0x05);
	ht_w(io, HT_PHY(0x06), 0x00);
	ht_set(io, HT_PHY(0x00), 0x10, tmds_khz <= 27000 ? 0x10 : 0);
	ht_set(io, HT_PHY(0x05), ~0x33u & 0xFF,
	       tmds_khz <= 27000 ? 0xC8 : tmds_khz <= 80000 ? 0xC4 : 0x04);
	ht_w(io, HT_PHY(0x08), 0x08);
	io->msleep(io->ctx, 10);
	ht_w(io, HT_PHY(0x01), 0x00);

	/* the impedance and per-lane swing trims */
	vl = trim ? (trim[0] >> 5 | (unsigned int)trim[1] << 11) : 0x1000;
	if (trim && vl < 0x1000) {
		ht_w(io, HT_PHY(0x0C), trim[0] & 0x1F);
		v[0] = ((vl >> 9) & 7) << 5;
		v[1] = (vl & 7) << 5;
		v[2] = ((vl >> 3) & 7) << 5;
		v[3] = ((vl >> 6) & 7) << 5;
	} else {
		if (trim)
			ht_w(io, HT_PHY(0x0C), trim[0] & 0x1F);
		else
			ht_w(io, HT_PHY(0x0C), 0x0D);
		v[0] = v[1] = v[2] = v[3] = 0x80;
	}
	ht_lanes(io, 0xE0, v);

	/* by TMDS clock: pre-emphasis and the PLL band */
	if (tmds_khz <= 110000) {
		v[0] = v[1] = v[2] = v[3] = 0;
		ht_lanes(io, 0x1F, v);
		ht_w(io, HT_PHY(0x08), 0x08);
		ht_w(io, HT_PHY(0x98), 0x00);
		ht_w(io, HT_PHY(0x99), 0x00);
		ht_w(io, HT_PHY(0x0E), 0x00);
		ht_w(io, HT_PHY(0x9B), 0x00);
	} else if (tmds_khz <= 220000) {
		v[0] = v[1] = v[2] = v[3] = 0;
		ht_lanes(io, 0x1F, v);
		ht_w(io, HT_PHY(0x08), 0x18);
		ht_w(io, HT_PHY(0x98), 0x11);
		ht_w(io, HT_PHY(0x99), 0x00);
		ht_w(io, HT_PHY(0x0E), 0x01);
		ht_w(io, HT_PHY(0x9B), 0x11);
	} else if (tmds_khz <= 330000) {
		if (hot_term)
			ht_w(io, HT_PHY(0x0B), 0x0D);
		v[0] = v[1] = v[2] = 4;
		v[3] = 0;
		ht_lanes(io, 0x1F, v);
		ht_w(io, HT_PHY(0x08), 0x48);
		ht_w(io, HT_PHY(0x98), 0x44);
		ht_w(io, HT_PHY(0x99), 0x01);
		ht_w(io, HT_PHY(0x0E), hot_term ? 0x14 : 0x12);
		ht_w(io, HT_PHY(0x9B), hot_term ? 0x44 : 0x22);
	} else {
		ht_w(io, HT_PHY(0x0B), 0x05);
		v[0] = v[1] = v[2] = v[3] = 0x1B;
		ht_lanes(io, 0x1F, v);
		ht_w(io, HT_PHY(0x08), 0xF8);
		ht_w(io, HT_PHY(0x98), 0xFF);
		ht_w(io, HT_PHY(0x99), 0x0F);
		ht_w(io, HT_PHY(0x0E), 0x33);
	}
	ht_w(io, HT_PHY(0x7C), 0x0F);
	ht_w(io, HT_PHY(0x9A), 0x00);
	io->msleep(io->ctx, 10);
	ht_w(io, HT_PHY(0x7C), 0x0F);
	ht_w(io, HT_PHY(0x0D), 0xF8);
	ht_w(io, HT_PHY(0x09), 0x43);
}

/* CEA-861 AVI InfoFrame v2, RGB, BT.709, the picture's aspect, no scan info */
static inline void ht_avi(const struct ht_io *io, unsigned int vic, unsigned int aspect)
{
	unsigned char f[17] = { 0x82, 0x02, 0x0D, 0,
				0x10,				/* RGB, active format present */
				(unsigned char)(2u << 6 | (aspect & 3) << 4 | 8),
				0, (unsigned char)vic, 0 };
	unsigned char sum = 0;
	int i;

	for (i = 0; i < 17; i++)
		sum += f[i];
	f[3] = -sum;
	ht_w(io, HT_AVI + 0x0, f[0] | f[1] << 8 | f[2] << 16 | (unsigned int)f[3] << 24);
	ht_w(io, HT_AVI + 0x4, f[4] | f[5] << 8 | f[6] << 16 | (unsigned int)f[7] << 24);
	ht_w(io, HT_AVI + 0x8, f[8] | f[9] << 8 | f[10] << 16 | (unsigned int)f[11] << 24);
	ht_w(io, HT_AVI + 0xC, 0);
	ht_w(io, HT_AVI + 0x10, 0);
}

/* the HDMI_VIC vendor InfoFrame the 4K VICs 93..95 and 98 also need */
static inline void ht_vsi(const struct ht_io *io, unsigned int vic)
{
	unsigned int hvic = vic == 95 ? 1 : vic == 94 ? 2 : vic == 93 ? 3 : vic == 98 ? 4 : 0;

	ht_set(io, HT_PKT, HT_PKT_VSI, 0);
	if (!hvic)
		return;
	ht_w(io, HT_VSI + 4, 0x20000C03);		/* OUI 00-0C-03, HDMI_Video_Format 1 */
	ht_w(io, HT_VSI + 8, hvic);
	ht_w(io, HT_VSI + 0, (0x4Au - hvic) << 24 | 0x050181);
	ht_set(io, HT_PKT, 0, HT_PKT_VSI);
}

/*
 * An LPCM sample rate: the audio clock regeneration N (HDMI 1.4 table
 * 7-1, the value for "other" TMDS clocks, as the vendor's for every
 * clock; the transmitter measures CTS itself) and the IEC 60958 channel
 * status code. NULL for a rate HDMI does not carry.
 */
struct ht_audio_rate {
	unsigned int hz, n;
	unsigned char cs_fs;
};

static inline const struct ht_audio_rate *ht_audio_rate(unsigned int hz)
{
	static const struct ht_audio_rate r[] = {
		{ 32000, 4096, 0x3 }, { 44100, 6272, 0x0 }, { 48000, 6144, 0x2 },
	};
	unsigned int i;

	for (i = 0; i < sizeof(r) / sizeof(r[0]); i++)
		if (r[i].hz == hz)
			return &r[i];
	return NULL;
}

/*
 * The CTS a sink regenerates fs from, f_TMDS * N / (128 * fs), in 32 bits
 * (the N here are multiples of 128, the rates of 100)
 */
static inline unsigned int ht_audio_cts(unsigned int tmds_khz, const struct ht_audio_rate *r)
{
	unsigned int d = r->hz / 100;

	return (tmds_khz * 10 * (r->n / 128) + d / 2) / d;
}

/*
 * CEA-861 audio InfoFrame: two channels, everything else "refer to the
 * stream header" (the IEC 60958 channel status carries rate and size).
 */
static inline void ht_audio_infoframe(const struct ht_io *io)
{
	unsigned char f[14] = { 0x84, 0x01, 0x0A, 0, 0x01 };	/* CC = 1: 2 channels */
	unsigned char sum = 0;
	int i;

	for (i = 0; i < 14; i++)
		sum += f[i];
	f[3] = -sum;
	ht_w(io, HT_AUDIF + 0x0, f[0] | f[1] << 8 | f[2] << 16 | (unsigned int)f[3] << 24);
	ht_w(io, HT_AUDIF + 0x4, f[4] | f[5] << 8 | f[6] << 16 | (unsigned int)f[7] << 24);
	ht_w(io, HT_AUDIF + 0x8, 0);
	ht_w(io, HT_AUDIF + 0xC, 0);
}

/*
 * Set the audio path up for 16-bit two-channel LPCM at hz from the
 * transmitter's I2S port (the SoC's HDMI audio port feeds it): N, CTS
 * measured by the transmitter, channel status, InfoFrame. Sample packets
 * start with ht_audio_on(). -EINVAL for a rate HDMI does not carry.
 */
static inline int ht_audio_setup(const struct ht_io *io, unsigned int hz)
{
	const struct ht_audio_rate *r = ht_audio_rate(hz);

	if (!r)
		return -EINVAL;
	ht_set(io, HT_AUD_CTRL, HT_AUD_N_MASK | HT_AUD_SW_CTS | HT_AUD_EN,
	       r->n << HT_AUD_N_SHIFT | HT_AUD_ACR);
	ht_set(io, HT_AUD_CS0, HT_AUD_CS0_FS, (unsigned int)r->cs_fs << 24);
	ht_set(io, HT_AUD_CS1, 0xF, 0x2);			/* 16 bits */
	ht_audio_infoframe(io);
	return 0;
}

static inline void ht_audio_on(const struct ht_io *io, int on)
{
	if (on) {
		ht_set(io, HT_SYS, HT_SYS_AUD_MUTE, 0);
		ht_set(io, HT_PKT, 0, HT_PKT_AUD);
		ht_set(io, HT_AUD_CTRL, 0, HT_AUD_EN);
	} else {
		ht_set(io, HT_AUD_CTRL, HT_AUD_EN, 0);
		ht_set(io, HT_PKT, HT_PKT_AUD, 0);
	}
}

/* 0, or -ETIMEDOUT when bit of reg did not reach want in about ms */
static inline int ht_wait(const struct ht_io *io, unsigned int reg, unsigned int bit,
			  unsigned int want, unsigned int ms)
{
	unsigned int i;

	for (i = 0; i <= ms; i++) {
		if (!!(ht_r(io, reg) & bit) == !!want)
			return 0;
		io->msleep(io->ctx, 1);
	}
	return -ETIMEDOUT;
}

static inline int ht_mute(const struct ht_io *io, int mute)
{
	ht_w(io, HT_MUTE, mute ? 0x01 : 0x10);
	/* the applied state reads back in HDMI_CTRL bit 10: set while muted */
	return ht_wait(io, HT_HDMI_CTRL, HT_MUTE_STS, mute, 100);
}

struct ht_mode {
	unsigned int pclk_khz;
	unsigned int vic;		/* 0: a VESA timing */
	unsigned int aspect;		/* 1 4:3, 2 16:9, 0 none */
	unsigned int src;		/* 1 LCD310 #0, 2 LCD310 #1 */
	int dvi;			/* the sink has no HDMI block */
	unsigned int audio_hz;		/* LPCM sample rate sent, 0 none (always 0 for DVI) */
};

/* the whole start: 0, or -ETIMEDOUT if no pixel clock came from the LCD */
static inline int ht_start(const struct ht_io *io, const struct ht_mode *m,
			   const unsigned short *trim, int hot_term)
{
	int ret, audio;

	ht_set(io, HT_SYS, 0, HT_SYS_RESET);
	ht_set(io, HT_SYS, HT_SYS_RESET, 0);
	ht_w(io, HT_SCDC, 0);
	ht_phy_on(io, m->pclk_khz, trim, hot_term);
	ht_set(io, HT_INT_EN, 0, HT_INT_RSEN | HT_INT_HPD | HT_INT_ACR);
	ht_set(io, HT_PKT, 0, HT_PKT_OPEN);
	ht_set(io, HT_SYS, 0, HT_SYS_EN);
	ht_set(io, HT_PKT, HT_PKT_VSI, 0);
	ht_mute(io, 1);

	ht_w(io, HT_INT_ACK, ht_r(io, HT_INT_ACK));
	ht_avi(io, m->vic, m->aspect);
	ht_vsi(io, m->vic);
	ht_set(io, HT_SRC, 3, m->src & 3);
	ht_set(io, HT_SYS, HT_SYS_COMP, HT_SYS_COMP_RGB);
	/* audio only to an HDMI sink: DVI has no data islands */
	audio = !m->dvi && !ht_audio_setup(io, m->audio_hz);
	ret = ht_wait(io, HT_SYS, HT_SYS_CLK_OK, 1, 100);
	ht_set(io, HT_HDMI_CTRL, 1, m->dvi ? 0 : 1);
	if (!m->dvi)
		ht_set(io, HT_PKT, 0, HT_PKT_AVI | HT_PKT_GCP);
	ht_audio_on(io, audio);
	ht_mute(io, 0);
	return ret;
}

static inline void ht_stop(const struct ht_io *io)
{
	ht_w(io, HT_PHY(0x09), 0x42);			/* the PHY's TMDS off */
	ht_w(io, HT_INT_EN, 0);
	ht_w(io, HT_INT_STS, 0xFFFFFFFF);
	ht_audio_on(io, 0);
	ht_set(io, HT_PKT, HT_PKT_VSI | HT_PKT_AVI | HT_PKT_GCP, 0);
}

#endif /* _NVT_HDMI20_TX_H_ */
