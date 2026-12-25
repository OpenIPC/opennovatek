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

/*
 * Channels a playing slot puts on the wire per sample: the HDMI SSP (6)
 * runs master stereo (CR0 OPM 0xC), the same sample left and right, so a
 * TV's two speakers sound (in mono mode the sample goes in one half of the
 * I2S frame); the others as they are. The SSP's CR1 data length is a frame
 * half either way.
 */
static inline int au68_tx_wire_ch(int ssp_id, int rec)
{
	return ssp_id == 6 && !rec ? 2 : 1;
}

/*
 * CR3: sample length, channel expand, and bit 16 one TX sample a frame (the
 * vendor's on every port); a stereo playing port (och 2) clears it, so
 * each frame takes two samples, left then right.
 */
static inline unsigned int au68_ssp_cr3(int size, int och)
{
	return ((size - 1) & 0x7F) << 8 | 0x8000 | (och > 1 ? 0 : 0x10000);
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

/*
 * au68_upsample() with each output sample put och times (1 mono, 2 the
 * same left and right): n input samples, n * r * och written.
 */
static inline int au68_expand(const short *in, int n, int r, int och, short *prev, short *out)
{
	int i, j, k, o = 0;

	for (i = 0; i < n; i++) {
		int a = *prev, b = in[i];

		for (j = 1; j <= r; j++) {
			short v = r > 1 ? (short)(a + (b - a) * j / r) : (short)b;

			for (k = 0; k < och; k++)
				out[o++] = v;
		}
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

/* ---- a playback device's ring and live sound (the poll's work, docs/audio68.md) ---- */

/*
 * Periods between the one the DMA counter says is playing and the first a
 * writer may fill: the counter is read every poll, so the DMA may already
 * be into the next period.
 */
#define AU68_TX_LEAD		2
/* an owner without data (PB_OWNER 1) holds the device this many periods: the vendor's N / 4 */
#define AU68_OWN_HOLD		(AU68_PERIODS / 4)
/*
 * Live sound, the vendor's dsp_playback_timer_fn: at a (re)sync the first
 * playback period filled is the one playing + 3, from the record period
 * 4 before the one being recorded; then every poll fills up to the one
 * playing + 6 (its write index, playing + N / 4, + 2), a record period
 * for a playback period: about 7 periods (280 ms at 8 kHz) from the
 * microphone to the output.
 */
#define AU68_LV_FIRST		3
#define AU68_LV_END		6
#define AU68_LV_BACK		4

struct au68_live {
	int src;		/* the record channel synced to, -1: not live */
	u32 dst;		/* the next playback period to fill (absolute) */
	u32 rpos;		/* its source is record period rpos - AU68_LV_BACK (absolute) */
	short prev;		/* the up-sampler's last input (not the writers') */
	unsigned int periods;	/* periods copied */
	unsigned int resyncs;
	/*
	 * what the DMA played while the device was in live sound and the
	 * driver's: periods of live sound, and gaps (silence: a resync's
	 * first periods, the catch-up after missed polls or a writer)
	 */
	unsigned int played, gaps;
};

/*
 * How many periods live sound copies at this poll, from lv->dst and record
 * period lv->rpos - AU68_LV_BACK on. cons: the playback period in use;
 * rec_wr: the source's record period in use (the ones before are complete).
 *
 * A new source resyncs (the vendor's cache, here one a device). The open
 * engine's own rules: fallen behind (polls missed, a writer had the
 * device) both indexes skip ahead together to the writers' first period
 * (playing + AU68_TX_LEAD), keeping the delay; a source period not yet
 * recorded is waited for while the device has periods ahead (the two
 * DMA counters are read a poll apart from their period edges); one
 * already overwritten, or still missing when the device runs short,
 * resyncs.
 */
static inline int au68_live_plan(struct au68_live *lv, int src, u32 cons, u32 rec_wr)
{
	int n, avail;

	if (lv->src == src) {
		if ((int)(lv->dst - cons) < AU68_TX_LEAD) {
			u32 d = cons + AU68_TX_LEAD - lv->dst;

			lv->dst += d;
			lv->rpos += d;
		}
		n = (int)(cons + AU68_LV_END - lv->dst);
		if (n <= 0)
			return 0;
		/* source periods complete from rpos - AU68_LV_BACK on */
		avail = (int)(rec_wr - (lv->rpos - AU68_LV_BACK));
		if (avail >= n && avail <= AU68_PERIODS - 2)
			return n;
		/* not recorded yet: wait while the device has some ahead */
		if (avail < n && (avail > 0 || (int)(lv->dst - cons) > AU68_TX_LEAD))
			return avail > 0 ? avail : 0;
	}
	lv->src = src;
	lv->dst = cons + AU68_LV_FIRST;
	lv->rpos = rec_wr;
	lv->prev = 0;
	lv->resyncs++;
	return AU68_LV_END - AU68_LV_FIRST;
}

/* the playback periods from a record channel's to the device's play / delay (units of periods) */
static inline int au68_live_delay(const struct au68_live *lv, u32 cons, u32 rec_wr)
{
	return (int)(lv->dst - cons) + (int)(rec_wr - (lv->rpos - AU68_LV_BACK));
}

/*
 * Periods a DMA channel completed since the last poll: its descriptor
 * counter (CFG [19:16]) says how many modulo the ring's 16, the time since
 * the last poll (the kernel's clock, which follows the machine's) how many
 * rings went by -- a poll late by a ring or more (a guest starved by its
 * host) still counts every period.
 */
static inline unsigned int au68_dma_periods(unsigned int delta, u64 elapsed_ns, u64 period_ns)
{
	u64 est;

	if (!period_ns)
		return delta;
#ifdef __KERNEL__
	est = div64_u64(elapsed_ns + period_ns / 2, period_ns);
#else
	est = (elapsed_ns + period_ns / 2) / period_ns;
#endif
	if (est <= delta + AU68_PERIODS / 2)
		return delta;
	return delta + (unsigned int)(est - delta + AU68_PERIODS / 2) / AU68_PERIODS * AU68_PERIODS;
}

/* a live sound source: a record channel's ring */
struct au68_src {
	const short *ring;	/* AU68_PERIODS periods */
	unsigned int period;	/* bytes */
	u32 wr;			/* the period being recorded (absolute) */
};

/* a playback device's ring and its writer state (the engine's, the host test's) */
struct au68_pb {
	short *ring;		/* AU68_PERIODS periods */
	unsigned int period;	/* bytes, at the output rate */
	int ratio;		/* output rate / input rate */
	int och;		/* samples a frame on the wire: 1, or 2 (the same left and right) */
	u64 cons;		/* the period being played (absolute) */
	u64 filled;		/* a writer's data ends here (bytes, absolute), 0: none queued */
	u64 hold;		/* an owner without data keeps the device until this period */
	int owner;		/* the vendor's owner bit: an application writer has the device */
	unsigned int underrun;
	unsigned int live_slots;	/* bit k: ring period k holds live sound */
	unsigned int stall;		/* the most periods played between two polls */
	struct au68_live lv;
};

static inline void au68_pb_init(struct au68_pb *p, short *ring, unsigned int period, int ratio,
				int och)
{
	memset(p, 0, sizeof(*p));
	p->ring = ring;
	p->period = period;
	p->ratio = ratio;
	p->och = och > 1 ? och : 1;
	p->lv.src = -1;
}

static inline short *au68_pb_period(struct au68_pb *p, u64 n)
{
	return p->ring + (u32)n % AU68_PERIODS * (p->period / 2);
}

/* the ring zeroed but the period playing (a writer's tail may be in it) */
static inline void au68_pb_zero(struct au68_pb *p, int keep_playing)
{
	int k;

	for (k = 0; k < AU68_PERIODS; k++)
		if (!keep_playing || k)
			memset(au68_pb_period(p, p->cons + k), 0, p->period);
	p->live_slots = 0;
}

/* a source live sound can copy from: a period of it is one of the device's / (ratio x och) */
static inline int au68_live_src_ok(const struct au68_pb *p, const struct au68_src *s)
{
	return s && s->ring && s->period * (unsigned int)(p->ratio * p->och) == p->period;
}

/*
 * One poll of a playback device: n periods played since the last one.
 * mode: the device's dsp_playmode (0 live sound, else playback); src the
 * live source channel and s its ring (NULL: none, or out of range).
 *
 * - played periods are cleared: silence unless refilled;
 * - an owner whose data has run out (or that held the device without
 *   data for AU68_OWN_HOLD periods) gives it back: an underrun, the
 *   ring zeroed; live sound resumes at the next poll, as the vendor's;
 * - live sound, when the driver owns the device: record periods copied
 *   (up-sampled x ratio) into the ring, replacing what was there, no
 *   volume; the record channel's readers are not affected;
 * - playback mode (or no source) after live sound: the ring zeroed.
 */
static inline void au68_pb_tick(struct au68_pb *p, unsigned int n, int mode, int src,
				const struct au68_src *s)
{
	unsigned int k;
	int i;

	/*
	 * what was played in live sound mode: live sound, or a gap -- silence
	 * of the driver's, or past an owner's data (it ran out before this
	 * poll saw it); past a ring of periods (a poll more than that late)
	 * the DMA went round again over what was there
	 */
	if (mode == 0 && src >= 0)
		for (k = 0; k < n; k++) {
			u64 q = p->cons + k;

			if (p->owner && p->filled > q * p->period)
				continue;		/* the writer's */
			if (!p->owner && (p->live_slots >> ((u32)q % AU68_PERIODS) & 1))
				p->lv.played++;
			else
				p->lv.gaps++;
		}
	if (n > p->stall)
		p->stall = n;
	for (k = 0; k < n && k < AU68_PERIODS; k++) {
		memset(au68_pb_period(p, p->cons + k), 0, p->period);
		p->live_slots &= ~(1u << ((u32)(p->cons + k) % AU68_PERIODS));
	}
	p->cons += n;
	if (p->owner && (p->filled ? p->filled < (p->cons + 1) * p->period : p->cons >= p->hold)) {
		p->owner = 0;
		p->filled = 0;
		p->underrun++;
		au68_pb_zero(p, 1);
		return;
	}
	if (p->owner)
		return;
	if (mode == 0 && src >= 0 && au68_live_src_ok(p, s)) {
		i = au68_live_plan(&p->lv, src, (u32)p->cons, s->wr);
		for (; i > 0; i--) {
			short *d = au68_pb_period(p, p->lv.dst);
			const short *f = s->ring + (p->lv.rpos - AU68_LV_BACK) % AU68_PERIODS *
					 (s->period / 2);

			if (p->ratio > 1 || p->och > 1)
				au68_expand(f, s->period / 2, p->ratio, p->och, &p->lv.prev, d);
			else
				memcpy(d, f, p->period);
			p->live_slots |= 1u << (p->lv.dst % AU68_PERIODS);
			p->lv.dst++;
			p->lv.rpos++;
			p->lv.periods++;
		}
	} else if (p->lv.src >= 0) {
		p->lv.src = -1;
		au68_pb_zero(p, 0);
	}
}

/* PB_OWNER: 1 an application has the device (live sound stops), 0 the driver */
static inline void au68_pb_own(struct au68_pb *p, int own)
{
	if (own && !p->owner) {
		p->owner = 1;
		if (!p->filled)
			p->hold = p->cons + AU68_OWN_HOLD;
	} else if (!own) {
		p->owner = 0;
		p->filled = 0;
	}
}

/*
 * Where a writer's next byte goes (absolute): after its data so far, at
 * least AU68_TX_LEAD periods ahead. Writing makes it the owner; the first
 * write after live sound clears what live sound put ahead, so the
 * writer's data replaces it (nothing mixed).
 */
static inline u64 au68_pb_write_pos(struct au68_pb *p)
{
	u64 lead = (p->cons + AU68_TX_LEAD) * p->period;
	int k;

	if (!p->filled && p->lv.src >= 0)
		for (k = AU68_TX_LEAD; k < AU68_PERIODS; k++) {
			memset(au68_pb_period(p, p->cons + k), 0, p->period);
			p->live_slots &= ~(1u << ((u32)(p->cons + k) % AU68_PERIODS));
		}
	p->owner = 1;
	if (p->filled < lead)
		p->filled = lead;
	return p->filled;
}

/* bytes a writer can put in now (at the output rate) */
static inline u64 au68_pb_room(const struct au68_pb *p)
{
	u64 start = p->filled > (p->cons + AU68_TX_LEAD) * p->period ? p->filled :
		    (p->cons + AU68_TX_LEAD) * p->period;
	u64 limit = (p->cons + AU68_PERIODS) * p->period;

	return start < limit ? limit - start : 0;
}

#endif /* _AU68_LOGIC_H_ */
