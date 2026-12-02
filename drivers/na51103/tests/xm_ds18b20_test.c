// SPDX-License-Identifier: GPL-2.0
/* Host tests for XmDs18b20's scratchpad handling (XmDs18b20/ds18b20_calc.c). */
#include "host.h"
#include <xm/gpio_group.h>
#include "../XmDs18b20/ds18b20_calc.c"

/* Fill in the CRC byte of a scratchpad. */
static void seal(u8 s[DS18B20_SCRATCH_LEN])
{
	s[8] = ds18b20_crc8(s, 8);
}

static void test_crc(void)
{
	/* ROM code example from Maxim AN27: family 0x02, CRC 0xA2 */
	static const u8 rom[8] = { 0x02, 0x1c, 0xb8, 0x01, 0x00, 0x00, 0x00, 0xa2 };
	/* power-on scratchpad: +85 degC, TH 0x4b, TL 0x46, 12 bits */
	u8 s[9] = { 0x50, 0x05, 0x4b, 0x46, 0x7f, 0xff, 0x0c, 0x10, 0x1c };

	CHECK_EQ(ds18b20_crc8(rom, 7), 0xa2);
	CHECK_EQ(ds18b20_crc8(rom, 8), 0);
	CHECK_EQ(ds18b20_crc8(s, 8), 0x1c);
	CHECK(ds18b20_scratch_ok(s));
	s[2] ^= 1;
	CHECK(!ds18b20_scratch_ok(s));
	memset(s, 0, sizeof(s));
	CHECK(!ds18b20_scratch_ok(s));		/* bus held low */
	memset(s, 0xff, sizeof(s));
	CHECK(!ds18b20_scratch_ok(s));		/* nobody answering */
}

static int celsius_of(u16 raw, u8 config)
{
	u8 s[9] = { (u8)raw, (u8)(raw >> 8), 0x4b, 0x46, config, 0xff, 0, 0x10, 0 };

	seal(s);
	return ds18b20_celsius(s);
}

static int milli_of(u16 raw, u8 config)
{
	u8 s[9] = { (u8)raw, (u8)(raw >> 8), 0x4b, 0x46, config, 0xff, 0, 0x10, 0 };

	return ds18b20_millicelsius(s);
}

static void test_conversion(void)
{
	/* the datasheet's temperature/data table */
	CHECK_EQ(milli_of(0x07d0, 0x7f), 125000);
	CHECK_EQ(milli_of(0x0550, 0x7f), 85000);
	CHECK_EQ(milli_of(0x0191, 0x7f), 25062);
	CHECK_EQ(milli_of(0x00a2, 0x7f), 10125);
	CHECK_EQ(milli_of(0x0008, 0x7f), 500);
	CHECK_EQ(milli_of(0x0000, 0x7f), 0);
	CHECK_EQ(milli_of(0xfff8, 0x7f), -500);
	CHECK_EQ(milli_of(0xff5e, 0x7f), -10125);
	CHECK_EQ(milli_of(0xfe6f, 0x7f), -25062);
	CHECK_EQ(milli_of(0xfc90, 0x7f), -55000);

	/* whole degrees, rounded toward zero like the vendor driver */
	CHECK_EQ(celsius_of(0x0191, 0x7f), 25);
	CHECK_EQ(celsius_of(0x00a2, 0x7f), 10);
	CHECK_EQ(celsius_of(0x0008, 0x7f), 0);
	CHECK_EQ(celsius_of(0xfff8, 0x7f), 0);
	CHECK_EQ(celsius_of(0xff5e, 0x7f), -10);
	CHECK_EQ(celsius_of(0xfc90, 0x7f), -55);

	/* undefined low bits are dropped at lower resolutions */
	CHECK_EQ(milli_of(0x0197, 0x1f), 25000);	/* 9 bits */
	CHECK_EQ(milli_of(0x0197, 0x3f), 25250);	/* 10 bits */
	CHECK_EQ(milli_of(0x0197, 0x5f), 25375);	/* 11 bits */
	CHECK_EQ(milli_of(0x0197, 0x7f), 25437);	/* 12 bits */
}

static void test_timing(void)
{
	CHECK_EQ(ds18b20_resolution(0x1f), 9);
	CHECK_EQ(ds18b20_resolution(0x7f), 12);
	CHECK_EQ(ds18b20_conv_ms(0x1f), 93);
	CHECK_EQ(ds18b20_conv_ms(0x3f), 187);
	CHECK_EQ(ds18b20_conv_ms(0x5f), 375);
	CHECK_EQ(ds18b20_conv_ms(0x7f), 750);
}

static void test_default_pin(void)
{
	CHECK_EQ(xm_gpio_group_pin(3, 13), 0x6d);	/* vendor's fixed GPIO */
	CHECK_EQ(xm_gpio_group_pin(3, 16), -1);
	CHECK_EQ(xm_gpio_group_pin(6, 0), -1);
}

int main(void)
{
	test_crc();
	test_conversion();
	test_timing();
	test_default_pin();
	TEST_DONE();
}
