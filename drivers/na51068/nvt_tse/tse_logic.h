/* SPDX-License-Identifier: GPL-2.0 */
/*
 * TSE demuxer: registers and the hardware-independent checks (also built by
 * tests/tse_test.c). Register layout from the NT9832x SDK's tse_reg.h:
 *   0x000 OP_CTRL   bit 0 START, 1 LAST_BLOCK (the input block is the last),
 *                   4 INPUT_RELOAD (take the next input block)
 *   0x014 OUTRELOAD bit n: output n has its next block
 *   0x018 CFG       [7:0] sync byte, [15:8] adaptation flag
 *   0x040 IN_ADDR   0x050 IN_SIZE (physical, word aligned)
 *   0x080 INTEN0 / 0x088 INTSTS0  bit 0 complete, 1 input end
 *   0x084 INTEN1 / 0x08C INTSTS1  bit n output n full
 *   0x0A0..0x0AC INTEN2..5 / 0x0B0..0x0BC INTSTS2..5, 0x0C0 INTEN6 / 0x0D0
 *                   INTSTS6: per filter, continuity (2), transport error (3),
 *                   sync byte (4), adaptation field control (5) and length
 *                   (6) errors (the vendor ISR's CONT / TEI / SYNC / ADAP-ERR
 *                   / ADAP-LEN)
 *   0x100 + 4n FILTER  [12:0] PID, 16 enable, 17 continuity mode,
 *                      [27:24] continuity value, [31:28] last continuity value
 *   0x180 + 4n OUT_ADDR   0x200 + 4n OUT_SIZE (limit)   0x280 + 4n OUT_TOTAL_LEN
 */
#ifndef _TSE_LOGIC_H
#define _TSE_LOGIC_H

#define TSDE_OP_CTRL		0x000
#define TSDE_OP_START		(1u << 0)
#define TSDE_OP_LAST_BLOCK	(1u << 1)
#define TSDE_OP_INPUT_RELOAD	(1u << 4)
#define TSDE_OUTRELOAD		0x014
#define TSDE_CFG		0x018
#define TSDE_IN_ADDR		0x040
#define TSDE_IN_SIZE		0x050
#define TSDE_INTEN0		0x080
#define TSDE_INTEN1		0x084
#define TSDE_INTSTS0		0x088
#define TSDE_INTSTS1		0x08C
#define TSDE_INT_CMPL		(1u << 0)
#define TSDE_INT_INPUT_END	(1u << 1)
#define TSDE_FILTER(n)		(0x100 + 4 * (n))
#define TSDE_OUT_ADDR(n)	(0x180 + 4 * (n))
#define TSDE_OUT_SIZE(n)	(0x200 + 4 * (n))
#define TSDE_OUT_TOTAL(n)	(0x280 + 4 * (n))
#define TSDE_REG_SIZE		0x300

enum { TSDE_ERR_CONT, TSDE_ERR_TEI, TSDE_ERR_SYNC, TSDE_ERR_ADAP,
       TSDE_ERR_ADAP_LEN, TSDE_ERR_N };
static const u16 tsde_err_en[TSDE_ERR_N] = { 0x0A0, 0x0A4, 0x0A8, 0x0AC, 0x0C0 };
static const u16 tsde_err_sts[TSDE_ERR_N] = { 0x0B0, 0x0B4, 0x0B8, 0x0BC, 0x0D0 };
static const char *const tsde_err_name[TSDE_ERR_N] = {
	"CONT", "TEI", "SYNC", "ADAP", "ADAP-LEN"
};

struct tsde_filter {
	u16 pid;
	bool enable, cont_mode;
	u8 cont_value, cont_last;
};

static inline u32 tsde_filter_reg(const struct tsde_filter *f)
{
	return (f->pid & 0x1FFF) | (f->enable ? 1u << 16 : 0) |
	       (f->cont_mode ? 1u << 17 : 0) | ((u32)(f->cont_value & 0xF) << 24);
}

static inline u8 tsde_filter_last(u32 reg)
{
	return reg >> 28;
}

static inline u32 tsde_cfg_reg(u8 sync, u8 adapt)
{
	return sync | ((u32)adapt << 8);
}

/* the engine clock: 240, 300 or 320 MHz, rounding up (and capping at 320) */
static inline u32 tse_round_freq(u32 mhz)
{
	if (mhz <= 240)
		return 240;
	if (mhz <= 300)
		return 300;
	return 320;
}

/*
 * Check an input list: every block non-empty and word aligned, and the
 * total a whole number of 188-byte packets. Returns the block count, or a
 * negative errno.
 */
static inline int tsde_check_src(const TSDE_BUF_INFO *b, int max)
{
	u32 total = 0;
	int n = 0;

	for (; b; b = b->pnext) {
		if (!b->addr || !b->size || (b->addr & 3) || (b->size & 3) || n >= max ||
		    total + b->size < total)
			return -EINVAL;
		total += b->size;
		n++;
	}
	if (!n || total % TSE_TS_PACKET_SIZE)
		return -EINVAL;
	return n;
}

/* an output list: word-aligned blocks; only the last may have any size */
static inline int tsde_check_dst(const TSDE_BUF_INFO *b, int max)
{
	int n = 0;

	for (; b; b = b->pnext) {
		if (!b->addr || !b->size || (b->addr & 3) || n >= max)
			return -EINVAL;
		if (b->pnext && (b->size & 3))
			return -EINVAL;
		n++;
	}
	return n;
}

/*
 * The payload a filter takes from a packet: its offset, and its length
 * (0 for none: an adaptation field alone, or a packet the engine drops for
 * adaptation_field_control 0 or an adaptation field too long).
 */
static inline u32 tsde_payload(const u8 *pkt, u32 *off)
{
	u32 afc = (pkt[3] >> 4) & 3;

	*off = 4;
	if (!(afc & 1))
		return 0;
	if (afc & 2) {
		if (pkt[4] > 182)
			return 0;
		*off = 5 + pkt[4];
	}
	return TSE_TS_PACKET_SIZE - *off;
}

/*
 * A test packet: sync 0x47, the PID, adaptation_field_control afc (with
 * an aflen-byte adaptation field when afc & 2), the counter, the rest
 * bytes fill, fill + 1, ...
 */
static inline void tsde_make_packet(u8 *p, u16 pid, u8 cc, u8 afc, u8 aflen,
				    u8 fill)
{
	u32 i, off = 4;

	p[0] = 0x47;
	p[1] = (pid >> 8) & 0x1F;
	p[2] = pid & 0xFF;
	p[3] = (afc & 3) << 4 | (cc & 0xF);
	if (afc & 2) {
		p[4] = aflen;
		for (i = 5; i < 5u + aflen && i < TSE_TS_PACKET_SIZE; i++)
			p[i] = 0xFF;
		off = 5 + aflen;
	}
	for (i = off; i < TSE_TS_PACKET_SIZE; i++)
		p[i] = (u8)(fill + i - off);
}

#endif
