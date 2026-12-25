// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_XmPse's hardware-independent part (XmPse/pse_calc.c):
 * unit conversions, port control/mode fields, the TME7628R port state
 * decoder against a fake register file, status classes, power, port map
 * checks and the /proc/pseinfo line as libXmDvr parses it.
 */
#include <errno.h>
#include "host.h"
#include "../XmPse/pse_calc.c"

struct fake {
	u8 reg[256];
	int fail;		/* register that fails to read, or -1 */
	int reads;
};

static int fake_rd(void *ctx, u8 reg, u8 *val)
{
	struct fake *f = ctx;

	f->reads++;
	if (f->fail == reg)
		return -EIO;
	*val = f->reg[reg];
	return 0;
}

static u32 state(struct fake *f, unsigned int p, u8 port_reg)
{
	f->reg[TME_REG_PORT(p)] = port_reg;
	return tme_port_state(p, TME_MODE_AUTO, fake_rd, f);
}

static void test_tme_state(void)
{
	struct fake f = { .fail = -1 };

	/* shut down: no register access */
	CHECK_EQ(tme_port_state(2, TME_MODE_SHUTDOWN, fake_rd, &f), 0);
	CHECK_EQ(f.reads, 0);

	/* detection results without classification */
	CHECK_EQ(state(&f, 0, 0x00), 1);
	CHECK_EQ(state(&f, 0, 0x05), 2);
	CHECK_EQ(state(&f, 0, 0x01), 3);
	CHECK_EQ(state(&f, 0, 0x02), 4);
	CHECK_EQ(state(&f, 0, 0x03), 5);
	CHECK_EQ(state(&f, 0, 0x06), 6);

	/* good detection (4), class 0 with classification enabled or not */
	f.reg[TME_REG_CLASS_EN] = 0x00;
	CHECK_EQ(state(&f, 3, 0x04), 9);
	f.reg[TME_REG_CLASS_EN] = 0x08;
	CHECK_EQ(state(&f, 3, 0x04), 10);
	CHECK_EQ(state(&f, 3, 0x74), 11);

	/* class 1..6/8..11: 13, then power-good bits */
	f.reg[TME_REG_CLASS_DONE] = 0;
	CHECK_EQ(state(&f, 1, 0x34), 13);
	f.reg[TME_REG_CLASS_DONE] = 0x02;
	f.reg[TME_REG_POWER_GOOD] = 0x00;
	CHECK_EQ(state(&f, 1, 0x34), 14);
	f.reg[TME_REG_POWER_GOOD] = 0x02;
	CHECK_EQ(state(&f, 1, 0x44), 15);
	CHECK_EQ(state(&f, 1, 0xb4), 15);
	f.fail = TME_REG_POWER_GOOD;
	CHECK_EQ(state(&f, 1, 0x44), 14);
	f.fail = -1;

	/* class 12..14 */
	CHECK_EQ(state(&f, 1, 0xc4), 12);
	/* class 15 or detection 7 + odd class: the I2C error state */
	f.reg[TME_REG_CLASS_DONE] = 0;
	CHECK_EQ(state(&f, 1, 0xf4), TME_STATUS_I2C_ERROR);
	CHECK_EQ(state(&f, 1, 0xc7), TME_STATUS_I2C_ERROR);
	/* a floating bus (all ones) with power-good bits set reads as 15 */
	memset(f.reg, 0xff, sizeof(f.reg));
	CHECK_EQ(state(&f, 5, 0xff), 15);

	/* read failure of the port register */
	f.fail = TME_REG_PORT(6);
	CHECK_EQ(tme_port_state(6, TME_MODE_AUTO, fake_rd, &f), 0);
}

static void test_conversions(void)
{
	/* IP808AR 12.4 volts: 0x300 = 48.000 V, 0x308 = 48.5 V */
	CHECK_EQ(ip808_mv(0x0300), 48000);
	CHECK_EQ(ip808_mv(0x0308), 48500);
	CHECK_EQ(ip808_mv(0x0301), 48063);	/* (1000 + 8) >> 4 = 63 */
	CHECK_EQ(ip808_mv(0xf300), 48000);	/* bits 15:12 ignored */
	/* 10.2 mA: 0x0191 = 100.25 mA */
	CHECK_EQ(ip808_ua(0x0191), 100250);
	/* 9.4 °C: 0x01a8 = 26.5 °C */
	CHECK_EQ(ip808_mc(0x01a8), 26500);

	CHECK_EQ(tme_mv(0x0c10), 193 * 1245 / 20);	/* 12013 mV */
	CHECK_EQ(tme_mv(0x3000), 47808);
	CHECK_EQ(tme_ua(0x0320), 100 * 978);
	CHECK_EQ(tme_ua(0x0327), 100 * 978);
	CHECK_EQ(tme_mc(280), 0);
	CHECK_EQ(tme_mc(100), 0);
	CHECK_EQ(tme_mc(281), 919);
	CHECK_EQ(tme_mc(280 + 1000), 919455);
}

static void test_fields(void)
{
	u8 out = 0;

	CHECK_EQ(ip808_port_ctl(0x81, 1, &out), 0);
	CHECK_EQ(ip808_port_ctl(0x01, 1, &out), 0);
	CHECK_EQ(ip808_port_ctl(0x00, 1, &out), 1);
	CHECK_EQ(out, 0x81);
	CHECK_EQ(ip808_port_ctl(0x7d, 0, &out), 1);
	CHECK_EQ(out, 0xfc);
	CHECK_EQ(ip808_port_ctl(0x03, 1, &out), 1);	/* 3 -> 1 */
	CHECK_EQ(out, 0x81);

	CHECK_EQ(tme_mode_set(0xffff, 0, 0), 0xfffc);
	CHECK_EQ(tme_mode_set(0xffff, 7, 0), 0x3fff);
	CHECK_EQ(tme_mode_set(0x0000, 3, 1), 0x00c0);
	CHECK_EQ(tme_mode_set(0x0040, 3, 1), 0x00c0);
	CHECK_EQ(tme_mode_get(0x00c0, 3), 3);
	CHECK_EQ(tme_mode_get(0x00c0, 2), 0);
}

static void test_classes(void)
{
	CHECK_EQ(ip808_status_class(0), 0);
	CHECK_EQ(ip808_status_class(1), 30);
	CHECK_EQ(ip808_status_class(4), 1);
	CHECK_EQ(ip808_status_class(13), 1);
	CHECK_EQ(ip808_status_class(14), 30);
	CHECK_EQ(ip808_status_class(15), 2);
	CHECK_EQ(ip808_status_class(16), 2);
	CHECK_EQ(ip808_status_class(19), 3);
	CHECK_EQ(ip808_status_class(20), 30);
	CHECK_EQ(ip808_status_class(31), 30);
	CHECK_EQ(tme_status_class(0), 0);
	CHECK_EQ(tme_status_class(1), 3);
	CHECK_EQ(tme_status_class(2), 1);
	CHECK_EQ(tme_status_class(8), 1);
	CHECK_EQ(tme_status_class(13), 1);
	CHECK_EQ(tme_status_class(14), 2);
	CHECK_EQ(tme_status_class(15), 2);
	CHECK_EQ(tme_status_class(16), 3);
	CHECK_EQ(tme_status_class(17), 30);
}

static void test_power_map(void)
{
	static const u32 def[8] = { 3, 1, 7, 5, 2, 0, 6, 4 };
	static const u32 dup[3] = { 1, 2, 1 };
	static const u32 big[2] = { 0, 8 };

	CHECK_EQ(pse_power_uw(48000, 100000), 4800000);	/* 4.8 W */
	CHECK_EQ(pse_power_uw(52000, 600000), 31200000);	/* 31.2 W */
	CHECK_EQ(pse_power_uw(0, 100000), 0);
	CHECK_EQ(pse_power_uw(-5, 100000), 0);
	CHECK_EQ(pse_power_uw(48000, 0), 0);

	CHECK_EQ(pse_check_port_map(def, 8), 0);
	CHECK_EQ(pse_check_port_map(def, 1), 0);
	CHECK_EQ(pse_check_port_map(def, 0), -EINVAL);
	CHECK_EQ(pse_check_port_map(def, 9), -EINVAL);
	CHECK_EQ(pse_check_port_map(dup, 3), -EINVAL);
	CHECK_EQ(pse_check_port_map(big, 2), -EINVAL);
}

static void test_proc_line(void)
{
	char line[96];
	unsigned int p, s, t;
	int raw;
	unsigned int v[2];
	unsigned long long w;
	int n;

	n = pse_format_line(line, sizeof(line), 3, 2, 15, 26500, 47650,
			    123250, 5872862ULL);
	CHECK_EQ(n, (int)strlen(line));
	CHECK(!strcmp(line, "P:3 S:2<15> T:26500mc V:47650mv I:123250uA W:5872862uW\n"));
	/* exactly how libXmDvr's Poe_Task reads it */
	CHECK_EQ(sscanf(line, "P:%d S:%d<%d> T:%dmc V:%dmv I:%duA W:%lluuW\n",
			&p, &s, &raw, &t, &v[0], &v[1], &w), 7);
	CHECK_EQ(p, 3);
	CHECK_EQ(s, 2);
	CHECK_EQ(raw, 15);
	CHECK_EQ(t, 26500);
	CHECK_EQ(v[0], 47650);
	CHECK_EQ(v[1], 123250);
	CHECK_EQ(w, 5872862ULL);

	/* negative voltage (IP808AR drop above supply) stays parseable */
	pse_format_line(line, sizeof(line), 1, 0, 0, 0, -12, 0, 0);
	CHECK(!strcmp(line, "P:1 S:0<0> T:0mc V:-12mv I:0uA W:0uW\n"));
}

int main(void)
{
	test_tme_state();
	test_conversions();
	test_fields();
	test_classes();
	test_power_map();
	test_proc_line();
	TEST_DONE();
}
