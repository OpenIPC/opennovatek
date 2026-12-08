/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 DAI (audio interface): register layout and the hardware-
 * independent parts of open_nvt_audio (configuration checks, register
 * values, engine ids, buffer planes). Builds in the kernel and on the host
 * (tests/nvt_audio_test.c). The register map is in docs/audio.md.
 */
#ifndef _NVT_AUDIO_DAI_LOGIC_H_
#define _NVT_AUDIO_DAI_LOGIC_H_

#include <audioio/kdrv_audioio.h>

/* ---- registers (one 0x500 window per DAI) ---- */
#define DAI_CTRL		0x000
#define  CTRL_DAI_EN		(1u << 0)
#define  CTRL_TX_DMA(n)		(1u << (4 + (n)))	/* n = 0, 1 */
#define  CTRL_RX_DMA		(1u << 6)
#define  CTRL_TXLB_DMA		(1u << 7)
#define  CTRL_TX_EN(n)		(1u << (12 + (n)))
#define  CTRL_RX_EN		(1u << 14)
#define  CTRL_TXLB_EN		(1u << 15)
#define DAI_CONFIG		0x004
#define  CONFIG_I2S_EN		(1u << 0)		/* the I2S pins, not an embedded codec */
#define  CONFIG_OPEN_BITS	((1u << 7) | (1u << 27))	/* set by the vendor at every open */
#define  CONFIG_TX_MIXER	(1u << 9)		/* TX1 + TX2 to the output (INFERRED) */
#define DAI_I2SCONFIG		0x008
#define  I2S_SLAVE		(1u << 0)
#define  I2S_CLKRATIO_SHIFT	4			/* [6:4] bit clock / frame sync */
#define  I2S_CLKRATIO_MASK	(7u << 4)
#define  I2S_CHLEN32		(1u << 8)		/* 32 bit clocks a slot (else 16) */
#define  I2S_RATIO_MATCH	(1u << 12)		/* the clock ratio matches CKRATIO */
#define DAI_TXFMT		0x010			/* TX1 [15:0], TX2 [31:16] */
#define DAI_RXFMT		0x014
#define DAI_TXLBFMT		0x018
#define  FMT_SOUND_SHIFT	0			/* [1:0] 0 dual mono, 1 stereo, 2 mono L, 3 mono R */
#define  FMT_TOTCH_SHIFT	4			/* [7:4] TDM channel code */
#define  FMT_PCMLEN_SHIFT	8			/* [9:8] 0 8-bit, 1 16-bit, 2 32-bit */
#define  FMT_DRAM_MONO		(1u << 11)		/* DRAM data is mono */
#define DAI_INT_EN0		0x020
#define DAI_INT_EN1		0x024
#define DAI_INT_STS0		0x028			/* write 1 to clear */
#define DAI_INT_STS1		0x02c			/* INTSTATUS2: the TXLB */
#define  STS1_LB_DONE		(1u << 0)
#define  STS1_LB_LOAD		(1u << 4)
#define  STS1_LB_STOP		(1u << 8)
#define  STS1_LB_ALL		0x1111u			/* done, load, stop, bandwidth error */
#define  STS0_TX_DONE(n)	(1u << (n))
#define  STS0_RX_DONE		(1u << 2)
#define  STS0_TX_LOAD(n)	(1u << (4 + (n)))
#define  STS0_RX_LOAD		(1u << 6)
#define DAI_CH_EN_DONE		0x030			/* bit 0 TX1, bit k + 1 RX channel k */
#define DAI_CH_EN_LOAD		0x034			/* the same bits */
#define  CH_TX1			(1u << 0)
#define  CH_RX_BITS		0x1ffffeu
#define  CH_RX_MASK(planes)	((((1u << (planes)) - 1) << 1) & CH_RX_BITS)
#define DAI_CH_EN_C8		0x038
#define DAI_CH_STS_DONE		0x0c0
#define DAI_CH_STS_LOAD		0x0c4
#define DAI_CH_STS_C8		0x0c8
#define DAI_SLOT_ORDER(i)	(0x0d0 + 4 * (i))	/* 5 words, one byte a TDM slot */
#define DAI_TX_ADDR(n)		(0x100 + 0x20 * (n))	/* +4 address bits 35:32, +8 in use, +0x10 size */
#define DAI_RX_ADDR(n)		(0x140 + 0x20 * (n))
#define DAI_TXLB_ADDR		0x180
#define DAI_RXM_ADDR(k)		(0x200 + 0x20 * (k))	/* multi-channel DMA k = 0..20 */
/*
 * The vendor's channel use (nvt_audio.ko aud_record_rx / dai_isr): record
 * slot k on multi-channel DMA k + 1 (done bit k + 1); TX1 of DAI0 / DAI1 on
 * multi-channel DMA 0 (done bit 0), never on 0x100; the other ports' TX1
 * on 0x100.
 */
#define DAI_RX_SLOT_CH(k)	((k) + 1)
#define DAI_TX1_MULTICH(id)	((id) <= 1)
#define  DMA_ADDR_HI		0x04
#define  DMA_CUR		0x08
#define  DMA_SIZE		0x10			/* in words, 19 bits */
#define DAI_DMA_SIZE_MAX	0x7ffff
#define DAI_RXM_CHANNELS	21
#define DAI_WINDOW		0x500

/* ---- configuration ---- */
struct dai_cfg {
	unsigned int enable;		/* audio_enable */
	unsigned int i2s_num;		/* audio_i2s_num (informative) */
	unsigned int tdm_chan;		/* audio_tdm_chan: 1, 2, 4, 6, 8, 10, 16, 20 */
	unsigned int stereo;		/* audio_is_stereo */
	unsigned int width;		/* audio_sample_size: 16 or 32 */
	unsigned int rate;		/* audio_sample_rate */
	unsigned int bit_clock;		/* audio_bit_clock, Hz */
	unsigned int master;		/* audio_i2s_master */
	unsigned int data_order;	/* audio_i2s_dataorder_type */
	unsigned int mclk;		/* audio_i2s_mclk, Hz, 0: leave the clock */
};

/* the TDM channel code of the FMT registers ([7:4]), or -1 */
static inline int dai_tdm_code(unsigned int ch)
{
	switch (ch) {
	case 1: case 2:	return 0;
	case 4:		return 1;
	case 6:		return 2;
	case 8:		return 3;
	case 10:	return 4;
	case 16:	return 7;
	case 20:	return 9;
	}
	return -1;
}

static inline unsigned int dai_tdm_from_code(unsigned int code)
{
	switch (code) {
	case 1: return 4;
	case 2: return 6;
	case 3: return 8;
	case 4: return 10;
	case 7: return 16;
	case 9: return 20;
	}
	return 2;
}

/* bit clock / frame sync ratio -> I2SCONFIG [6:4], or -1 */
static inline int dai_ratio_code(unsigned int ratio)
{
	switch (ratio) {
	case 32:	return 0;
	case 64:	return 1;
	case 128:	return 2;
	case 256:	return 3;
	case 320:	return 4;
	}
	return -1;
}

static inline int dai_rate_ok(unsigned int dai, unsigned int rate)
{
	if (dai == 4)			/* the HDMI port */
		return rate == 48000;
	return rate == 8000 || rate == 16000 || rate == 24000 || rate == 32000 ||
	       rate == 48000;
}

/* the ratio this configuration runs at: bit clock / rate, else slots * width */
static inline unsigned int dai_cfg_ratio(const struct dai_cfg *c)
{
	unsigned int slots = c->tdm_chan < 2 ? 2 : c->tdm_chan;

	if (c->rate && c->bit_clock && c->bit_clock % c->rate == 0 &&
	    dai_ratio_code(c->bit_clock / c->rate) >= 0)
		return c->bit_clock / c->rate;
	return slots * (c->width == 32 ? 32 : 16);
}

/* 0, or a negative errno-style value naming what is wrong */
static inline int dai_cfg_check(unsigned int dai, const struct dai_cfg *c)
{
	if (dai_tdm_code(c->tdm_chan) < 0)
		return -1;
	if (c->width != 16 && c->width != 32)
		return -2;
	if (!dai_rate_ok(dai, c->rate))
		return -3;
	if (dai_ratio_code(dai_cfg_ratio(c)) < 0)
		return -4;
	return 0;
}

/*
 * One "audio_i2s_part { i2s = <...>; }" entry: i2s_num, enable, tdm_chan,
 * is_stereo, sample_size, sample_rate, bit_clock, master[, data_order].
 * per is 8 or 9 (the vendor reads the ninth only when the property has
 * more than 44 cells: 5 entries of 9).
 */
static inline void dai_cfg_from_tuple(struct dai_cfg *c, const unsigned int *t,
				      unsigned int per)
{
	c->i2s_num = t[0];
	c->enable = t[1];
	c->tdm_chan = t[2];
	c->stereo = t[3];
	c->width = t[4];
	c->rate = t[5];
	c->bit_clock = t[6];
	c->master = t[7];
	if (per > 8)
		c->data_order = t[8];
}

static inline unsigned int dai_i2s_reg(unsigned int old, const struct dai_cfg *c)
{
	unsigned int v = old & ~(I2S_SLAVE | I2S_CLKRATIO_MASK | I2S_CHLEN32);

	if (!c->master)
		v |= I2S_SLAVE;
	v |= (unsigned int)dai_ratio_code(dai_cfg_ratio(c)) << I2S_CLKRATIO_SHIFT;
	if (c->width == 32)
		v |= I2S_CHLEN32;
	return v;
}

/* a 16-bit FMT field (TX1, RX, TXLB) for a configuration */
static inline unsigned int dai_fmt_field(const struct dai_cfg *c)
{
	unsigned int v = 0;

	v |= (c->stereo ? 1u : 2u) << FMT_SOUND_SHIFT;
	v |= (unsigned int)dai_tdm_code(c->tdm_chan) << FMT_TOTCH_SHIFT;
	v |= (c->width == 32 ? 2u : 1u) << FMT_PCMLEN_SHIFT;
	if (!c->stereo && c->tdm_chan <= 2)
		v |= FMT_DRAM_MONO;
	return v;
}

/*
 * Record buffers are split in planes, one per TDM channel, each taken by
 * its own multi-channel DMA (slot k on DMA k + 1, DAI_RXM_ADDR(DAI_RX_SLOT_CH(k)),
 * 0x200 + 0x20 (k + 1)): the buffer holds slot k at
 * k * (size / planes). Plain I2S (1 or 2 channels) is two planes, left and
 * right, as the vendor sets it up ((code + 1) * 2 DMA channels).
 */
static inline unsigned int dai_rx_planes(const struct dai_cfg *c)
{
	return c->tdm_chan > 2 ? c->tdm_chan : 2;
}

/*
 * FMTCFG2, the TXLB's format, as the vendor writes it once per DAI at the
 * first open of any path: 16-bit stereo (0x0101) when audio_is_stereo,
 * else 16-bit, two channels on the wire, mono left, DRAM mono (0x0902).
 */
static inline unsigned int dai_txlb_fmt(const struct dai_cfg *c)
{
	return c->stereo ? 0x0101 : 0x0902;
}

/* engine id -> handle, or -1 */
static inline int dai_engine_handle(unsigned int engine)
{
	unsigned int dai = engine & 0xf;

	if (dai >= KDRV_AUDIO_MAX_DAI)
		return -1;
	switch (engine & ~0xfu) {
	case 0x6000:	return KDRV_AUDIO_HANDLE(dai, KDRV_AUDIO_PATH_RX);
	case 0x6010:	return dai < KDRV_AUDIO_TXLB_DAIS ?
			       (int)KDRV_AUDIO_HANDLE(dai, KDRV_AUDIO_PATH_TXLB) : -1;
	case 0x7000:	return KDRV_AUDIO_HANDLE(dai, KDRV_AUDIO_PATH_TX);
	case 0x7010:	return KDRV_AUDIO_HANDLE(dai, KDRV_AUDIO_PATH_TX2);
	}
	return -1;
}

/* the playback paths (OUT ids) */
static inline int dai_path_is_tx(unsigned int path)
{
	return path == KDRV_AUDIO_PATH_TX || path == KDRV_AUDIO_PATH_TX2;
}

/* the DMA register set of DAI id's path (slot 0's for RX) */
static inline unsigned int dai_path_dma(unsigned int id, unsigned int path)
{
	switch (path) {
	case KDRV_AUDIO_PATH_TX:	return DAI_TX1_MULTICH(id) ? DAI_RXM_ADDR(0) : DAI_TX_ADDR(0);
	case KDRV_AUDIO_PATH_TX2:	return DAI_TX_ADDR(1);
	case KDRV_AUDIO_PATH_TXLB:	return DAI_TXLB_ADDR;
	}
	return DAI_RXM_ADDR(DAI_RX_SLOT_CH(0));
}

/* CTRL's DMA and enable bits of a path */
static inline unsigned int dai_path_ctrl(unsigned int path)
{
	switch (path) {
	case KDRV_AUDIO_PATH_TX:	return CTRL_TX_DMA(0) | CTRL_TX_EN(0);
	case KDRV_AUDIO_PATH_TX2:	return CTRL_TX_DMA(1) | CTRL_TX_EN(1);
	case KDRV_AUDIO_PATH_TXLB:	return CTRL_TXLB_DMA | CTRL_TXLB_EN;
	}
	return CTRL_RX_DMA | CTRL_RX_EN;
}

/* bytes a buffer of the path must be a multiple of */
static inline unsigned int dai_path_unit(unsigned int path, const struct dai_cfg *c)
{
	return path == KDRV_AUDIO_PATH_RX ? 4 * dai_rx_planes(c) : 4;
}

/* buffers queued before the path starts: the TXLB waits for two (the vendor's) */
static inline unsigned int dai_path_start_depth(unsigned int path)
{
	return path == KDRV_AUDIO_PATH_TXLB ? 2 : 1;
}

/*
 * The vendor's warning before a TXLB start: the I2S pins in use, slave,
 * and the clock ratio does not match ("I2S CKRatio Not Match").
 */
static inline int dai_txlb_ratio_mismatch(unsigned int config, unsigned int i2sconfig)
{
	return (config & CONFIG_I2S_EN) && (i2sconfig & I2S_SLAVE) && !(i2sconfig & I2S_RATIO_MATCH);
}

/* ---- the buffer queue of one path ---- */
#define DAI_QUEUE_LEN	16	/* buffers queued, including the two in the hardware */

struct dai_queue {
	struct kdrv_audio_trigger q[DAI_QUEUE_LEN];
	unsigned int head;	/* the oldest: in the hardware (cur) when cur_valid */
	unsigned int count;	/* all queued */
	unsigned int cur_valid;	/* q[head] is latched by the DMA */
	unsigned int nxt_valid;	/* the next one is programmed, not latched yet */
};

static inline struct kdrv_audio_trigger *dq_at(struct dai_queue *dq, unsigned int i)
{
	return &dq->q[(dq->head + i) % DAI_QUEUE_LEN];
}

static inline int dq_push(struct dai_queue *dq, const struct kdrv_audio_trigger *t)
{
	if (dq->count >= DAI_QUEUE_LEN)
		return -1;
	*dq_at(dq, dq->count) = *t;
	dq->count++;
	return 0;
}

/* drop the oldest (completed) */
static inline void dq_pop(struct dai_queue *dq, struct kdrv_audio_trigger *out)
{
	*out = dq->q[dq->head];
	dq->head = (dq->head + 1) % DAI_QUEUE_LEN;
	dq->count--;
}

/* take back the newest (just pushed, never programmed) */
static inline void dq_unpush(struct dai_queue *dq)
{
	if (dq->count)
		dq->count--;
}

/*
 * The buffer to program into the address registers next: the one after the
 * latched one (or the first, when nothing is latched), or NULL.
 */
static inline struct kdrv_audio_trigger *dq_next_to_program(struct dai_queue *dq)
{
	unsigned int i = dq->cur_valid ? 1 : 0;

	if (dq->nxt_valid || dq->count <= i)
		return NULL;
	return dq_at(dq, i);
}

/* ---- PCM helpers shared with kflow ---- */

/* bytes of one sample frame of one channel plane */
static inline unsigned int dai_frame_bytes(unsigned int width, unsigned int stereo)
{
	return (width / 8) * (stereo ? 2 : 1);
}

#endif /* _NVT_AUDIO_DAI_LOGIC_H_ */
