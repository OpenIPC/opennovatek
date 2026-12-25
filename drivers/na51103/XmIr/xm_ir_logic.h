/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmIr's hardware-independent parts (built in the kernel and on the
 * host, tests/xm_ir_test.c): the IR receiver's registers and the values
 * NEC reception takes, the /dev/Hi_IR key queue and its record.
 *
 * The register map is Novatek's nvt_ir_fr (GPL-2.0, NS02501 SDK kernel,
 * drivers/media/rc/novatek_ir/nvt_ir_fr.h), the block at 0xF0130000. The
 * NEC set-up and the queue are what Xiongmai's 4.19 kernel for these
 * boards does (its nvt_ir_fr "3.0.3" with the xm_ir front end, read from
 * the NBD80N32RA-KL-V3 kernel image; see README.md).
 */
#ifndef _XM_IR_LOGIC_H_
#define _XM_IR_LOGIC_H_

/* ---- registers ---- */
#define IR_CTRL			0x00
#define  IR_CTRL_EN		(1u << 0)
#define  IR_CTRL_TH_PULSE	(1u << 4)	/* bits by pulse length (else by space) */
#define  IR_CTRL_INV		(1u << 5)	/* input inverted */
#define  IR_CTRL_MSB		(1u << 6)	/* MSB first (else LSB) */
#define  IR_CTRL_REP_EN		(1u << 7)	/* NEC repeat code detection */
#define  IR_CTRL_HEADER_SHIFT	8		/* [9:8] 0 none, 1 forced, 2 optional */
#define  IR_CTRL_BIPHASE	(1u << 12)
#define  IR_CTRL_LEN_SHIFT	16		/* [22:16] data bits */
/* the fields the NEC set-up writes (the vendor writes each by itself) */
#define  IR_CTRL_NEC_FIELDS	(IR_CTRL_TH_PULSE | IR_CTRL_INV | IR_CTRL_MSB | IR_CTRL_REP_EN | \
				 3u << IR_CTRL_HEADER_SHIFT | IR_CTRL_BIPHASE | 0x7fu << IR_CTRL_LEN_SHIFT)
#define IR_INT_EN		0x08
#define IR_STS			0x0C		/* write 1 to clear */
#define  IR_RD			(1u << 0)	/* a frame received */
#define  IR_ERR			(1u << 1)	/* error time-out */
#define  IR_MATCH		(1u << 2)
#define  IR_REP			(1u << 3)	/* a NEC repeat code */
#define  IR_OVERRUN		(1u << 4)
#define IR_DATA_LO		0x10
#define IR_DATA_HI		0x14
#define IR_TH0			0x20		/* header [15:0], repeat [31:16], in clocks */
#define IR_TH1			0x24		/* logic [10:0], glitch [23:16] */
#define IR_TH2			0x28		/* error [15:0] */
#define IR_WINDOW		0x40

/*
 * NEC as the vendor sets it up (nvt_ir_protocol_config for "nec", which
 * the stock rcS selects): the 32 kHz oscillator, bits by space length,
 * header forced, repeat codes detected, thresholds logic 1100 us, error
 * 20000 us, header 6000 us, glitch 62 us, repeat 3000 us, 32 bits, input
 * inverted, no bi-phase; data order from ir_data_order (0, LSB first, in
 * the vendor's build). Interrupts: data ready, error, repeat (0x0B).
 */
#define XM_IR_CLK_HZ		32000
#define XM_IR_NEC_INT		(IR_RD | IR_ERR | IR_REP)

struct xm_ir_regs {
	u32 ctrl;			/* without IR_CTRL_EN */
	u32 th0, th1, th2;
};

/* microseconds to clocks of rate_hz, as nvt_ir_config() (truncated) */
static inline u32 xm_ir_clocks(u32 us, u32 rate_hz)
{
	return (u32)(((u64)us * rate_hz) / 1000000u);
}

static inline void xm_ir_nec_regs(struct xm_ir_regs *r, u32 rate_hz, int msb_first)
{
	u32 gsr = xm_ir_clocks(62, rate_hz);

	r->ctrl = 1u << IR_CTRL_HEADER_SHIFT | IR_CTRL_REP_EN | IR_CTRL_INV |
		  (msb_first ? IR_CTRL_MSB : 0) | 32u << IR_CTRL_LEN_SHIFT;
	r->th0 = (xm_ir_clocks(6000, rate_hz) & 0xffff) |
		 (xm_ir_clocks(3000, rate_hz) & 0xffff) << 16;
	r->th1 = (xm_ir_clocks(1100, rate_hz) & 0x7ff) | (gsr > 0xff ? 0xff : gsr) << 16;
	r->th2 = xm_ir_clocks(20000, rate_hz) & 0xffff;
}

/* ---- /dev/Hi_IR ---- */

/*
 * A key record, 12 bytes: the vendor's NEC decoder queues { 0, the
 * received frame (DATA_LO, LSB first: address, ~address, command,
 * ~command), 0 }; the App takes byte 6 (the command) as the key.
 */
struct xm_ir_rec {
	u32 w[3];
};

#define XM_IR_REC_SIZE	12
#define XM_IR_QLEN	30

/*
 * The vendor's ring (g_stXmIrKeyMgr): rd is the last slot read, wr the
 * next to write; empty when rd + 1 == wr, full when wr == rd (29 records).
 */
struct xm_ir_queue {
	u32 rd, wr;
	struct xm_ir_rec e[XM_IR_QLEN];
};

static inline void xm_ir_q_reset(struct xm_ir_queue *q)
{
	memset(q, 0, sizeof(*q));
	q->rd = XM_IR_QLEN - 1;
}

static inline int xm_ir_q_has(const struct xm_ir_queue *q)
{
	return (q->rd + 1) % XM_IR_QLEN != q->wr;
}

/* 0, or -1 when full (the record is dropped, as the vendor's) */
static inline int xm_ir_q_put(struct xm_ir_queue *q, const struct xm_ir_rec *r)
{
	if (q->rd == q->wr)
		return -1;
	q->e[q->wr] = *r;
	q->wr = (q->wr + 1) % XM_IR_QLEN;
	return 0;
}

/* 0, or -1 when empty */
static inline int xm_ir_q_get(struct xm_ir_queue *q, struct xm_ir_rec *r)
{
	u32 n = (q->rd + 1) % XM_IR_QLEN;

	if (n == q->wr)
		return -1;
	*r = q->e[n];
	q->rd = n;
	return 0;
}

static inline void xm_ir_nec_record(struct xm_ir_rec *r, u32 data_lo)
{
	r->w[0] = 0;
	r->w[1] = data_lo;
	r->w[2] = 0;
}

#endif /* _XM_IR_LOGIC_H_ */
