// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_XmGpioI2c's bit-banging: the master runs against a
 * simulated open-drain bus with a register-addressed slave (an EEPROM-like
 * device) that decodes START/STOP and bits from the line edges.
 */
#include "host.h"
#include <errno.h>

#include "../XmGpioI2c/xm_gpioi2c_bus.c"

enum slave_state { S_IDLE, S_RX, S_TX, S_IGNORE };

struct sim {
	/* lines: 1 = released, 0 = pulled low */
	int m_scl, m_sda, s_sda;
	int scl, sda;		/* resulting bus levels */

	/* slave */
	u8 dev;			/* 8-bit address */
	int reg_bytes;
	int busy;		/* NACK this many address bytes */
	enum slave_state state;
	int bit, ack_phase, to_tx, master_ack;
	int idx;		/* bytes received since START */
	u8 shift, tx;
	u16 ptr;
	u8 mem[65536];

	/* bookkeeping */
	int starts, stops, writes;
	unsigned long us;
	int irq_depth, irq_max, sda_while_scl_high_in_byte;
};

static struct sim sim;

static int slave_rx(struct sim *s, u8 byte)
{
	if (s->idx == 0) {
		if ((byte & 0xfe) != s->dev) {
			s->state = S_IGNORE;
			return 0;
		}
		if (s->busy > 0) {
			s->busy--;
			s->state = S_IGNORE;
			return 0;
		}
		s->to_tx = byte & 1;
		s->idx++;
		return 1;
	}
	if (s->idx <= s->reg_bytes) {
		s->ptr = s->idx == 1 ? byte : (u16)(s->ptr << 8 | byte);
		s->idx++;
		return 1;
	}
	s->mem[s->ptr++] = byte;
	s->writes++;
	return 1;
}

static void slave_drive_tx_bit(struct sim *s)
{
	s->s_sda = (s->tx >> (7 - s->bit)) & 1;
}

static void slave_rise(struct sim *s, int sda)
{
	if (s->state == S_RX) {
		if (!s->ack_phase && s->bit < 8) {
			s->shift = (u8)(s->shift << 1 | sda);
			s->bit++;
		}
	} else if (s->state == S_TX) {
		if (s->bit < 8) {
			s->bit++;
		} else if (s->bit == 8) {
			s->master_ack = !sda;
			s->bit = 9;
		}
	}
}

static void slave_fall(struct sim *s)
{
	if (s->state == S_RX) {
		if (s->ack_phase) {
			s->s_sda = 1;
			s->ack_phase = 0;
			s->bit = 0;
			s->shift = 0;
			if (s->to_tx) {
				s->to_tx = 0;
				s->state = S_TX;
				s->tx = s->mem[s->ptr++];
				slave_drive_tx_bit(s);
			}
		} else if (s->bit == 8) {
			s->s_sda = slave_rx(s, s->shift) ? 0 : 1;
			s->ack_phase = 1;
		}
	} else if (s->state == S_TX) {
		if (s->bit < 8) {
			slave_drive_tx_bit(s);
		} else if (s->bit == 8) {
			s->s_sda = 1;
		} else if (s->master_ack) {
			s->tx = s->mem[s->ptr++];
			s->bit = 0;
			slave_drive_tx_bit(s);
		} else {
			s->s_sda = 1;
			s->state = S_IGNORE;
		}
	}
}

static void sim_eval(struct sim *s)
{
	int scl = s->m_scl;			/* no clock stretching */
	int sda = s->m_sda & s->s_sda;

	if (scl && s->scl && s->sda != sda) {
		if (s->irq_depth)
			s->sda_while_scl_high_in_byte++;
		s->scl = scl;
		s->sda = sda;
		if (!sda) {			/* START */
			s->starts++;
			s->state = S_RX;
			s->bit = s->ack_phase = s->to_tx = s->idx = 0;
			s->shift = 0;
		} else {			/* STOP */
			s->stops++;
			s->state = S_IDLE;
		}
		s->s_sda = 1;
		return;
	}
	if (scl && !s->scl) {
		s->scl = 1;
		s->sda = sda;
		slave_rise(s, sda);
	} else if (!scl && s->scl) {
		s->scl = 0;
		slave_fall(s);
	}
	s->sda = s->m_sda & s->s_sda;
}

static void op_scl(void *ctx, int high)
{
	struct sim *s = ctx;

	s->m_scl = !!high;
	sim_eval(s);
}

static void op_sda(void *ctx, int high)
{
	struct sim *s = ctx;

	s->m_sda = !!high;
	sim_eval(s);
}

static int op_sda_get(void *ctx)
{
	struct sim *s = ctx;

	return s->m_sda & s->s_sda;
}

static void op_delay(void *ctx, unsigned int us)
{
	struct sim *s = ctx;

	s->us += us;
}

static unsigned long op_begin(void *ctx)
{
	struct sim *s = ctx;

	if (++s->irq_depth > s->irq_max)
		s->irq_max = s->irq_depth;
	return 0x5a;
}

static void op_end(void *ctx, unsigned long flags)
{
	struct sim *s = ctx;

	CHECK_EQ(flags, 0x5a);
	s->irq_depth--;
}

static u64 op_now(void *ctx)
{
	struct sim *s = ctx;

	return s->us / 1000;
}

static void op_yield(void *ctx)
{
	(void)ctx;
}

static const struct xm_i2c_bus_ops sim_ops = {
	.scl = op_scl, .sda = op_sda, .sda_get = op_sda_get,
	.delay_us = op_delay, .byte_begin = op_begin, .byte_end = op_end,
	.now_ms = op_now, .yield = op_yield,
};

static void sim_reset(u8 dev, int reg_bytes)
{
	memset(&sim, 0, sizeof(sim));
	sim.m_scl = sim.m_sda = sim.s_sda = 1;
	sim.scl = sim.sda = 1;
	sim.dev = dev;
	sim.reg_bytes = reg_bytes;
}

static struct xm_i2c_msg msg(u8 dev, int reg_bytes, u32 reg, u8 *data, u32 len)
{
	struct xm_i2c_msg m;

	memset(&m, 0, sizeof(m));
	m.addr_bytes = 1;
	m.dev_addr = dev;
	m.reg_addr_bytes = reg_bytes;
	m.reg_addr = reg;
	m.data = data;
	m.len = len;
	return m;
}

static void test_eeprom_16bit(int fast)
{
	struct xm_i2c_bus bus = { &sim_ops, &sim, fast };
	u8 out[3] = { 0x11, 0x22, 0x33 }, in[3] = { 0 };
	struct xm_i2c_msg m;

	sim_reset(0xa0, 2);
	m = msg(0xa0, 2, 0x1234, out, 3);
	CHECK_EQ(xm_i2c_bus_write_msg(&bus, &m), 0);
	CHECK_EQ(sim.mem[0x1234], 0x11);
	CHECK_EQ(sim.mem[0x1235], 0x22);
	CHECK_EQ(sim.mem[0x1236], 0x33);
	CHECK_EQ(sim.writes, 3);
	CHECK_EQ(sim.starts, 1);
	CHECK_EQ(sim.stops, 1);
	CHECK_EQ(sim.scl, 1);
	CHECK_EQ(sim.sda, 1);
	/* START + 6 bytes + STOP */
	CHECK_EQ(sim.us, fast ? 2 + 6 * 27 + 4 : 9 + 6 * 81 + 10);
	CHECK_EQ(sim.irq_max, 1);
	CHECK_EQ(sim.irq_depth, 0);
	CHECK_EQ(sim.sda_while_scl_high_in_byte, 0);

	m = msg(0xa0, 2, 0x1234, in, 3);
	CHECK_EQ(xm_i2c_bus_read_msg(&bus, &m), 0);
	CHECK_EQ(in[0], 0x11);
	CHECK_EQ(in[1], 0x22);
	CHECK_EQ(in[2], 0x33);
	CHECK_EQ(sim.starts, 3);	/* START + repeated START */
	CHECK_EQ(sim.stops, 2);
	CHECK_EQ(sim.state, S_IDLE);
	CHECK_EQ(sim.sda_while_scl_high_in_byte, 0);
}

static void test_eeprom_8bit(void)
{
	struct xm_i2c_bus bus = { &sim_ops, &sim, 0 };
	u8 out[1] = { 0xa5 }, in[2] = { 0 };
	struct xm_i2c_msg m;

	sim_reset(0x60, 1);
	sim.mem[0x43] = 0x5a;
	m = msg(0x60, 1, 0x42, out, 1);
	CHECK_EQ(xm_i2c_bus_write_msg(&bus, &m), 0);
	CHECK_EQ(sim.mem[0x42], 0xa5);

	m = msg(0x60, 1, 0x42, in, 2);
	CHECK_EQ(xm_i2c_bus_read_msg(&bus, &m), 0);
	CHECK_EQ(in[0], 0xa5);
	CHECK_EQ(in[1], 0x5a);

	/* zero length: address + register only, then STOP */
	m = msg(0x60, 1, 0x10, NULL, 0);
	CHECK_EQ(xm_i2c_bus_write_msg(&bus, &m), 0);
	CHECK_EQ(sim.ptr, 0x10);
	CHECK_EQ(sim.state, S_IDLE);
	CHECK_EQ(xm_i2c_bus_read_msg(&bus, &m), 0);
	CHECK_EQ(sim.state, S_IDLE);
}

static void test_nack(void)
{
	struct xm_i2c_bus bus = { &sim_ops, &sim, 0 };
	u8 out[3] = { 1, 2, 3 };
	struct xm_i2c_msg m;

	sim_reset(0xa0, 2);
	m = msg(0xa2, 2, 0, out, 3);	/* nobody at 0xa2 */
	CHECK_EQ(xm_i2c_bus_write_msg(&bus, &m), 6);
	CHECK_EQ(sim.writes, 0);
	CHECK_EQ(sim.stops, 1);
}

static void test_delays(void)
{
	struct xm_i2c_bus bus = { &sim_ops, &sim, 1 };
	u8 b = 0;
	struct xm_i2c_msg m;
	unsigned long base;

	sim_reset(0x60, 1);
	m = msg(0x60, 1, 0, &b, 1);
	xm_i2c_bus_write_msg(&bus, &m);
	base = sim.us;

	sim.us = 0;
	m.delay_us = 100;
	xm_i2c_bus_write_msg(&bus, &m);
	CHECK_EQ(sim.us, base + 100);

	sim.us = 0;
	m.delay_us = 20000;		/* writes: honoured below 20000 */
	xm_i2c_bus_write_msg(&bus, &m);
	CHECK_EQ(sim.us, base);

	sim.us = 0;
	m.delay_us = 19999;
	xm_i2c_bus_write_msg(&bus, &m);
	CHECK_EQ(sim.us, base + 19999);

	m.delay_us = 10000;		/* reads: below 10000 */
	sim.us = 0;
	xm_i2c_bus_read_msg(&bus, &m);
	base = sim.us;
	m.delay_us = 9999;
	sim.us = 0;
	xm_i2c_bus_read_msg(&bus, &m);
	CHECK_EQ(sim.us, base + 9999);
}

static void test_poll_ack(void)
{
	struct xm_i2c_bus bus = { &sim_ops, &sim, 0 };

	sim_reset(0xa0, 2);
	sim.busy = 3;
	CHECK_EQ(xm_i2c_bus_poll_ack(&bus, 0xa0, 10), 0);
	CHECK_EQ(sim.starts, 4);
	CHECK_EQ(sim.stops, 1);
	CHECK_EQ(sim.state, S_IDLE);

	sim_reset(0xa0, 2);
	sim.busy = 1000000;
	CHECK_EQ(xm_i2c_bus_poll_ack(&bus, 0xa0, 2), -ETIMEDOUT);
	/* "now > start + timeout" in whole milliseconds: gives up in the
	 * attempt after the clock passes 3 ms (each attempt is ~100 us) */
	CHECK(sim.us >= 3000);
	CHECK(sim.us < 3200);
	CHECK_EQ(sim.stops, 1);
}

int main(void)
{
	test_eeprom_16bit(0);
	test_eeprom_16bit(1);
	test_eeprom_8bit();
	test_nack();
	test_delays();
	test_poll_ack();
	TEST_DONE();
}
