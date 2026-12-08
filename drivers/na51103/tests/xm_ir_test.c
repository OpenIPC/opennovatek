// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_XmIr (XmIr/xm_ir_logic.h): the NEC register values,
 * the /dev/Hi_IR queue and record, and NEC pulse trains through a model of
 * the receiver as the set-up configures it (bits by space length against
 * the logic threshold, LSB first, header forced, repeat codes by the
 * header's space against the repeat threshold, glitches under the glitch
 * threshold ignored). The trains are generated with jitter, not recorded
 * from a remote; the model is this test's reading of the thresholds'
 * descriptions in Novatek's nvt_ir_fr.h, not the silicon.
 */
#include "host.h"
#include "../XmIr/xm_ir_logic.h"

/* ---- the receiver model, in clocks of XM_IR_CLK_HZ ---- */

struct seg { int mark; u32 us; };	/* mark: carrier present (after the input inversion) */

enum { RX_NONE, RX_FRAME, RX_REPEAT, RX_ERROR };

static int rx(const struct xm_ir_regs *r, const struct seg *s, int n, u32 *data)
{
	u32 header = r->th0 & 0xffff, repeat = r->th0 >> 16, logic = r->th1 & 0x7ff;
	u32 gsr = (r->th1 >> 16) & 0xff, err = r->th2 & 0xffff;
	u32 len = (r->ctrl >> IR_CTRL_LEN_SHIFT) & 0x7f, bits = 0, i = 0, c;
	u32 seq[200];
	int m = 0, k;

	/* glitch suppression: a pulse of gsr clocks or less is not seen (it and the level after it merge into the level before) */
	for (k = 0; k < n; k++) {
		c = xm_ir_clocks(s[k].us, XM_IR_CLK_HZ);
		if (m && c <= gsr) {
			seq[m - 1] += c;
			if (k + 1 < n)
				seq[m - 1] += xm_ir_clocks(s[++k].us, XM_IR_CLK_HZ);
			continue;
		}
		seq[m++] = c;
	}
	*data = 0;
	if (m < 2 || seq[0] < header / 2 || seq[0] + seq[1] < header)
		return RX_NONE;			/* header: 9 + 4.5 ms (or 9 + 2.25) */
	if (seq[1] < repeat)
		return RX_REPEAT;
	for (i = 2; i + 1 < (u32)m && bits < len; i += 2, bits++) {
		if (seq[i + 1] > err)
			return RX_ERROR;
		if (seq[i + 1] > logic)
			*data |= (r->ctrl & IR_CTRL_MSB) ? 1u << (len - 1 - bits) : 1u << bits;
	}
	return bits == len ? RX_FRAME : RX_ERROR;
}

static u32 jit(u32 us, int pct)
{
	return us + (u32)((long)us * pct / 100);
}

/* a NEC frame for addr/cmd, with each segment off by jitter[k % 4] percent */
static int nec_train(struct seg *s, u8 addr, u8 cmd, const int *jitter)
{
	u32 frame = addr | (u32)(u8)~addr << 8 | (u32)cmd << 16 | (u32)(u8)~cmd << 24;
	int n = 0, b;

	s[n++] = (struct seg){ 1, jit(9000, jitter[0]) };
	s[n++] = (struct seg){ 0, jit(4500, jitter[1]) };
	for (b = 0; b < 32; b++) {
		s[n++] = (struct seg){ 1, jit(560, jitter[(b + 2) % 4]) };
		s[n++] = (struct seg){ 0, jit(frame >> b & 1 ? 1690 : 560, jitter[(b + 3) % 4]) };
	}
	s[n++] = (struct seg){ 1, jit(560, 0) };
	return n;
}

static void test_regs(void)
{
	struct xm_ir_regs r;

	xm_ir_nec_regs(&r, XM_IR_CLK_HZ, 0);
	/* header forced, repeat detect, inverted input, LSB, 32 bits */
	CHECK_EQ(r.ctrl, 0x002001a0);
	CHECK_EQ(r.th0 & 0xffff, 192);		/* 6000 us */
	CHECK_EQ(r.th0 >> 16, 96);		/* 3000 us */
	CHECK_EQ(r.th1 & 0x7ff, 35);		/* 1100 us */
	CHECK_EQ(r.th1 >> 16, 1);		/* 62 us */
	CHECK_EQ(r.th2, 640);			/* 20000 us */
	CHECK_EQ(r.ctrl & ~IR_CTRL_NEC_FIELDS, 0);
	xm_ir_nec_regs(&r, XM_IR_CLK_HZ, 1);
	CHECK(r.ctrl & IR_CTRL_MSB);
	CHECK_EQ(XM_IR_NEC_INT, 0x0b);
}

static void test_queue(void)
{
	struct xm_ir_queue q;
	struct xm_ir_rec r, o = { { 0, 0, 0 } };
	u32 i;

	xm_ir_q_reset(&q);
	CHECK(!xm_ir_q_has(&q));
	CHECK_EQ(xm_ir_q_get(&q, &o), -1);
	for (i = 0; i < XM_IR_QLEN - 1; i++) {
		xm_ir_nec_record(&r, i);
		CHECK_EQ(xm_ir_q_put(&q, &r), 0);
	}
	xm_ir_nec_record(&r, 99);
	CHECK_EQ(xm_ir_q_put(&q, &r), -1);	/* 29 records: full */
	for (i = 0; i < XM_IR_QLEN - 1; i++) {
		CHECK_EQ(xm_ir_q_get(&q, &o), 0);
		CHECK_EQ(o.w[1], i);
	}
	CHECK(!xm_ir_q_has(&q));
	/* wraps */
	for (i = 0; i < 100; i++) {
		xm_ir_nec_record(&r, i);
		CHECK_EQ(xm_ir_q_put(&q, &r), 0);
		CHECK(xm_ir_q_has(&q));
		CHECK_EQ(xm_ir_q_get(&q, &o), 0);
		CHECK_EQ(o.w[1], i);
	}
	CHECK_EQ(sizeof(struct xm_ir_rec), XM_IR_REC_SIZE);
}

static void test_nec(void)
{
	static const int jitters[][4] = {
		{ 0, 0, 0, 0 }, { 10, -10, 15, -15 }, { -8, 12, -20, 20 }, { 5, 5, 25, -25 },
	};
	static const u8 cmds[] = { 0x45, 0x00, 0xff, 0x1c, 0x5a };
	struct xm_ir_regs r;
	struct seg s[80], g[90];
	struct xm_ir_rec rec;
	u32 data;
	unsigned int j, c;
	int n, k;

	xm_ir_nec_regs(&r, XM_IR_CLK_HZ, 0);
	for (j = 0; j < sizeof(jitters) / sizeof(jitters[0]); j++)
		for (c = 0; c < sizeof(cmds); c++) {
			n = nec_train(s, 0x00, cmds[c], jitters[j]);
			CHECK_EQ(rx(&r, s, n, &data), RX_FRAME);
			CHECK_EQ(data, 0x0000ff00u | (u32)cmds[c] << 16 | (u32)(u8)~cmds[c] << 24);
			xm_ir_nec_record(&rec, data);
			/* the App's key: byte 6 of the record */
			CHECK_EQ(((const u8 *)rec.w)[6], cmds[c]);
			CHECK_EQ(((const u8 *)rec.w)[8], 0);
		}
	/* another address (extended NEC) */
	n = nec_train(s, 0x86, 0x07, jitters[0]);
	CHECK_EQ(rx(&r, s, n, &data), RX_FRAME);
	CHECK_EQ(data, 0xf8077986u);
	/* a 30 us glitch in a space does not split it */
	n = nec_train(s, 0x00, 0x45, jitters[0]);
	for (k = 0; k < 11; k++)
		g[k] = s[k];
	g[11] = (struct seg){ 0, 800 };		/* bit 4's space (0x45: a 0, 560 us)... */
	g[12] = (struct seg){ 1, 30 };
	g[13] = (struct seg){ 0, 900 };		/* ...made a 1 (1730 us) with a glitch in it */
	for (k = 12; k < n; k++)
		g[k + 2] = s[k];
	CHECK_EQ(rx(&r, g, n + 2, &data), RX_FRAME);
	CHECK_EQ(data, 0x0000ff00u | 0x45u << 16 | 0xbau << 24 | 1u << 4);
	/* a repeat code: 9 ms, 2.25 ms, 560 us */
	s[0] = (struct seg){ 1, 9000 };
	s[1] = (struct seg){ 0, 2250 };
	s[2] = (struct seg){ 1, 560 };
	CHECK_EQ(rx(&r, s, 3, &data), RX_REPEAT);
	/* no header: nothing */
	s[0] = (struct seg){ 1, 560 };
	s[1] = (struct seg){ 0, 560 };
	CHECK_EQ(rx(&r, s, 2, &data), RX_NONE);
	/* MSB first reverses the frame */
	xm_ir_nec_regs(&r, XM_IR_CLK_HZ, 1);
	n = nec_train(s, 0x00, 0x45, jitters[0]);
	CHECK_EQ(rx(&r, s, n, &data), RX_FRAME);
	CHECK_EQ(data, 0x00ffa25du);
}

int main(void)
{
	test_regs();
	test_queue();
	test_nec();
	TEST_DONE();
}
