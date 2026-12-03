/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_nvt_audio (NA51068): the configuration logic, without the kernel,
 * so tests/audio68_test.c runs it on the host. See docs/audio68.md.
 *
 * The configuration is four slots (rows of the tree's audio_in_part /
 * audio_out_part, or the HDAL's AU_DEV_INIT_DSP record), each naming an
 * SSP and how it records and plays. From them come the record channels
 * (every recording slot's TDM channels, in slot order) and the playback
 * devices (every playing slot, in slot order).
 */
#ifndef _AU68_LOGIC_H_
#define _AU68_LOGIC_H_

#include <audioio/audio68.h>

#define AU68_DT_IN_COLS		9	/* audio_in_part: 4 rows */
#define AU68_DT_OUT_COLS	3	/* audio_out_part: 4 rows */

struct au68_conf {
	int a[AU68_ARR_MAX][AU68_SSP_PORTS];	/* indexed by enum au68_param_array */
};

/* SSP id -> register base (the vendor's platform table; 6 is the HDMI SSP) */
static inline unsigned int au68_ssp_base(int id)
{
	static const unsigned int base[AU68_SSP_MAX] = {
		0xFA300000, 0xFA320000, 0xFE500000, 0xFA360000,
		0xFE480000, 0xFE4A0000, 0xFE4C0000,
	};

	return id >= 0 && id < AU68_SSP_MAX ? base[id] : 0;
}

/* the clock name of an SSP (the NA51068 clock driver's), NULL without one */
static inline const char *au68_ssp_clk(int id)
{
	static const char *const name[AU68_SSP_MAX] = {
		"fa300000.ssp0", "fa320000.ssp1", "fe500000.ssp2", NULL,
		NULL, NULL, "fe4c0000.ssph",
	};

	return id >= 0 && id < AU68_SSP_MAX ? name[id] : NULL;
}

/*
 * audio_in_part row: SSP id, record enable, TDM channels, sample size,
 * sample rate, SSP clock, bit clock, master, live sound channel.
 */
static inline void au68_dt_in_row(struct au68_conf *c, int slot, const unsigned int *r)
{
	c->a[AU68_ARR_SSP_IDX][slot] = (int)r[0];
	c->a[AU68_ARR_REC_EN][slot] = (int)r[1];
	c->a[AU68_ARR_SSP_CHAN][slot] = (int)r[2];
	c->a[AU68_ARR_SAMPLE_SZ][slot] = (int)r[3];
	c->a[AU68_ARR_SAMPLE_RATE][slot] = (int)r[4];
	c->a[AU68_ARR_SSP_CLK][slot] = (int)r[5];
	c->a[AU68_ARR_BIT_CLK][slot] = (int)r[6];
	c->a[AU68_ARR_IS_MASTER][slot] = (int)r[7];
	c->a[AU68_ARR_LV_SND_CH][slot] = (int)r[8];
}

/* audio_out_part row: playback enable, resample ratio, playback map */
static inline void au68_dt_out_row(struct au68_conf *c, int slot, const unsigned int *r)
{
	c->a[AU68_ARR_PB_EN][slot] = (int)r[0];
	c->a[AU68_ARR_RESAMPLE_RATIO][slot] = (int)r[1];
	c->a[AU68_ARR_PB_CHMAP][slot] = (int)r[2];
}

/*
 * The highest record and playback rate taken (the vendor checked none):
 * up to 40 KiB periods, the shift and the ring sizes stay small.
 */
#define AU68_RATE_MAX		96000

/* bytes in one period of a channel's ring: 40 ms of 16-bit mono at 8 kHz, doubling */
static inline int au68_period_bytes(int rate)
{
	return rate > 0 && rate <= AU68_RATE_MAX ? 640 << (rate / 16000) : 640;
}

/*
 * The SSP clock the vendor uses: on SSP 0..3 a rate above 12.288 MHz is
 * moved to an integer divider of 250 MHz.
 */
static inline unsigned int au68_ssp_clock(int ssp, unsigned int hz)
{
	if (ssp >= 0 && ssp <= 3 && hz > 12288000)
		return 250000000u / (250000000u / hz);
	return hz;
}

/* a slot is used when it names an SSP and records or plays */
static inline int au68_slot_used(const struct au68_conf *c, int s)
{
	return c->a[AU68_ARR_SSP_IDX][s] >= 0 && c->a[AU68_ARR_SSP_IDX][s] < AU68_SSP_MAX &&
	       (c->a[AU68_ARR_REC_EN][s] == 1 || c->a[AU68_ARR_PB_EN][s] == 1);
}

/* 0, or why a used slot cannot run (the vendor's probe checks) */
static inline int au68_slot_check(const struct au68_conf *c, int s)
{
	int sz = c->a[AU68_ARR_SAMPLE_SZ][s], ch = c->a[AU68_ARR_SSP_CHAN][s];

	if (!au68_slot_used(c, s))
		return 0;
	if (sz != 8 && sz != 16 && sz != 32)
		return -1;
	if (c->a[AU68_ARR_SAMPLE_RATE][s] <= 0 || c->a[AU68_ARR_SSP_CLK][s] <= 0 ||
	    c->a[AU68_ARR_BIT_CLK][s] <= 0 || c->a[AU68_ARR_SAMPLE_RATE][s] > AU68_RATE_MAX)
		return -2;
	if (c->a[AU68_ARR_REC_EN][s] == 1 && (ch < 1 || ch > AU68_TDM_MAX))
		return -3;
	/* stereo record data only from a single (stereo) channel */
	if (c->a[AU68_ARR_REC_EN][s] == 1 && c->a[AU68_ARR_IS_STEREO][s] == 1 && ch != 1)
		return -4;
	/* the playback rate, record rate x ratio, as the record rate */
	if (c->a[AU68_ARR_PB_EN][s] == 1 && (c->a[AU68_ARR_RESAMPLE_RATIO][s] < 1 ||
	    c->a[AU68_ARR_RESAMPLE_RATIO][s] > AU68_RATE_MAX / c->a[AU68_ARR_SAMPLE_RATE][s]))
		return -5;
	return 0;
}

struct au68_layout {
	int ssp_used;			/* used slots */
	int rec_ch;			/* record channels */
	int pb_dev;			/* playback devices */
	int rec_slot[AU68_CHAN_MAX];	/* record channel -> slot */
	int rec_tdm[AU68_CHAN_MAX];	/* record channel -> TDM slot on that SSP */
	int pb_slot[AU68_SSP_PORTS];	/* playback device -> slot */
	int adc_ch, dac_ch;		/* first record channel / playback device of SSP 4 / 5, or -1 */
	int dma_route;			/* the vendor's dma_route_sel from the record SSPs */
};

/* lay the channels out; 0, or the first bad slot's check result */
static inline int au68_layout(const struct au68_conf *c, int dma_route, struct au68_layout *l)
{
	int s, i, rec0 = 0, rec1 = 0, ret;

	l->ssp_used = l->rec_ch = l->pb_dev = 0;
	l->adc_ch = l->dac_ch = -1;
	for (s = 0; s < AU68_SSP_PORTS; s++) {
		int id = c->a[AU68_ARR_SSP_IDX][s];

		if (!au68_slot_used(c, s))
			continue;
		ret = au68_slot_check(c, s);
		if (ret)
			return ret;
		l->ssp_used++;
		if (c->a[AU68_ARR_REC_EN][s] == 1) {
			if (id == 0)
				rec0 = 1;
			if (id == 1)
				rec1 = 1;
			if (id == 4)
				l->adc_ch = l->rec_ch;
			for (i = 0; i < c->a[AU68_ARR_SSP_CHAN][s] && l->rec_ch < AU68_CHAN_MAX; i++) {
				l->rec_slot[l->rec_ch] = s;
				l->rec_tdm[l->rec_ch++] = i;
			}
		}
		if (c->a[AU68_ARR_PB_EN][s] == 1) {
			if (id == 5)
				l->dac_ch = l->pb_dev;
			l->pb_slot[l->pb_dev++] = s;
		}
	}
	/* the vendor's: both SSP 0 and 1 record -> 2, SSP 1 -> 1, else as set */
	l->dma_route = rec0 && rec1 ? 2 : rec1 ? 1 : dma_route;
	return 0;
}

/* the playback rate of a slot: the record rate times its ratio */
static inline int au68_out_rate(const struct au68_conf *c, int s)
{
	int r = c->a[AU68_ARR_RESAMPLE_RATIO][s];

	return c->a[AU68_ARR_SAMPLE_RATE][s] * (r > 0 ? r : 1);
}

/* ---- the hardware programming (the vendor's values, docs/audio68.md) ---- */

/* FTSSP010 */
#define SSP_CR0			0x00
#define SSP_CR1			0x04
#define SSP_CR2			0x08
#define SSP_STATUS		0x0C
#define SSP_ICR			0x10
#define SSP_ISR			0x14
#define SSP_DATA		0x18
#define SSP_DATA1		0x70
#define SSP_CR3			0xB0
#define SSP_CR2_EN		(1u << 0)
#define SSP_CR2_TXDOE		(1u << 1)
#define SSP_CR2_RXFCLR		(1u << 2)
#define SSP_CR2_TXFCLR		(1u << 3)
#define SSP_CR2_RESET		(1u << 6)
#define SSP_CR2_RXEN		(1u << 7)
#define SSP_CR2_TXEN		(1u << 8)
#define SSP_ICR_RX		0x210	/* RX DMA, RX threshold 4 */
#define SSP_ICR_TX		0xC020	/* TX DMA, TX threshold 12 */
#define SSP_TX_PRIME		64	/* zero words written before TX starts */

/* the data register of TDM channel k */
static inline unsigned int au68_ssp_data(int k)
{
	return k ? SSP_DATA1 + 4 * (k - 1) : SSP_DATA;
}

/*
 * CR0: I2S, frame sync distance 1, active low; master bit 3; more than one
 * channel: the stereo frame (bit 2), split into TDM slots.
 */
static inline unsigned int au68_ssp_cr0(int master, int channels)
{
	return 0x3120 | (master ? 0x8 : 0) | (channels > 1 ? 0x4 : 0);
}

/*
 * CR1: [22:16] data length - 1 (a frame half: size x channels / 2 for
 * TDM), [31:24] padding to fill bclk / (2 rate), [15:0] the SCLK divider
 * when master (sspclk / (2 bclk) - 1). 0 when the clocks cannot give it.
 */
static inline unsigned int au68_ssp_cr1(int master, int size, int channels,
					unsigned int rate, unsigned int bclk,
					unsigned int sspclk)
{
	unsigned int bits = size * (channels > 1 ? channels / 2 : 1), pad, div = 0;

	if (!rate || !bclk || bits < 1 || bits > 128 || bclk / (2 * rate) < bits)
		return 0;
	pad = bclk / (2 * rate) - bits;
	if (pad > 0xFF)
		return 0;
	if (master) {
		if (!sspclk || sspclk / (2 * bclk) < 1)
			return 0;
		div = sspclk / (2 * bclk) - 1;
	}
	return pad << 24 | ((bits - 1) & 0x7F) << 16 | (div & 0xFFFF);
}

/* CR3: sample length, channel expand, one TX channel */
static inline unsigned int au68_ssp_cr3(int size)
{
	return ((size - 1) & 0x7F) << 8 | 0x18000;
}

/* FTDMAC020 (record) and FTDMAC030 (playback) */
#define D20_TC_CLR		0x08
#define D20_ERR_CLR		0x10
#define D20_CSR			0x24
#define D20_CH(n)		(0x100 + 0x20 * (n))
#define D30_TC_CLR		0x08
#define D30_ERR_CLR		0x10
#define D30_CH_EN		0x1C
#define D30_CH(n)		(0x100 + 0x20 * (n))
#define DCH_CSR			0x00	/* FTDMAC030: CTRL */
#define DCH_CFG			0x04
#define DCH_SRC			0x08
#define DCH_DST			0x0C
#define DCH_LLP			0x10
#define DCH_SIZE		0x14	/* FTDMAC030: CYC */
#define D20_CSR_EN		(1u << 0)
#define D20_CSR_ABT		(1u << 15)
#define D30_CTRL_EN		(1u << 16)

static inline unsigned int au68_width(int bytes)
{
	return bytes >= 4 ? 2 : bytes == 2 ? 1 : 0;
}

/* FTDMAC020 channel CSR for peripheral -> memory, the vendor's 0x90010AC0 for 16 bit */
static inline unsigned int au68_d20_csr(int sample_bytes)
{
	return 0x90010000u | au68_width(sample_bytes) << 11 | 2u << 8 | 0x80 | 2u << 5;
}

/* FTDMAC020 descriptor control: TC masked, widths, source fixed */
static inline unsigned int au68_d20_lld_ctrl(int sample_bytes)
{
	return 0x10000000u | au68_width(sample_bytes) << 25 | 2u << 22 | 2u << 20;
}

/* FTDMAC030 control for memory -> peripheral (the vendor's 0x32480000) */
static inline unsigned int au68_d30_ctrl(int sample_bytes)
{
	return 0x30000000u | au68_width(sample_bytes) << 25 | au68_width(sample_bytes) << 22 |
	       2u << 18;
}

/*
 * The request lines (the vendor's dma_route_reqsel; the same wiring in its
 * three tables): record channel k of SSP0 / SSP1 -> FTDMAC020 and request;
 * playback of an SSP -> FTDMAC030 request.
 */
static inline int au68_rx_route(int ssp, int k, int *dmac, int *req)
{
	if ((ssp != 0 && ssp != 1) || k < 0 || k >= 16)
		return -1;
	if (ssp == 0) {
		*dmac = k < 8 ? 0 : 1;
		*req = k & 7;
	} else {
		*dmac = k < 8 ? 1 : 0;
		*req = 8 + (k & 7);
	}
	return 0;
}

static inline int au68_tx_req(int ssp)
{
	switch (ssp) {
	case 0: return 2;
	case 1: return 3;
	case 2: return 4;
	case 6: return 6;
	}
	return -1;
}

/* where a DMA position (bytes into a ring) puts the period index */
static inline unsigned int au68_ring_pos(unsigned int addr, unsigned int base, unsigned int size)
{
	return addr >= base && addr < base + size ? addr - base : 0;
}

/* linear up-sampling by ratio r of n 16-bit samples, prev the last input */
static inline int au68_upsample(const short *in, int n, int r, short *prev, short *out)
{
	int i, j, o = 0;

	for (i = 0; i < n; i++) {
		int a = *prev, b = in[i];

		for (j = 1; j <= r; j++)
			out[o++] = (short)(a + (b - a) * j / r);
		*prev = in[i];
	}
	return o;
}

/* volume 0..100, 50 is unity (the vendor's default) */
static inline short au68_volume(short v, int vol)
{
	int x = v * vol / 50;

	return x > 32767 ? 32767 : x < -32768 ? -32768 : x;
}

#endif /* _AU68_LOGIC_H_ */
