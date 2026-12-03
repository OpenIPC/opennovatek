// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_kdrv_irdet: register fields, protocol presets, /proc/irdet/cmd. */
#include "host.h"
#include <comm/irdet_ioctl.h>
#include "../kdrv_irdet/irdet_logic.h"

static void test_config_fields(void)
{
	u32 r[IRDET_NREGS] = { 0 };

	CHECK_EQ(irdet_apply_config(r, IRDET_CONFIG_ID_HIGH_TH, 500), IRDET_REG_PARAM0);
	CHECK_EQ(r[1], 50);
	CHECK_EQ(irdet_apply_config(r, IRDET_CONFIG_ID_TIMEOUT_TH, 10240), IRDET_REG_PARAM0);
	CHECK_EQ(r[1], 50 | (1024u << 16));
	irdet_apply_config(r, IRDET_CONFIG_ID_HIGH_TH, 1000000);	/* clamps to 15 bits */
	CHECK_EQ(r[1] & 0xFFFF, 0x7FFF);
	irdet_apply_config(r, IRDET_CONFIG_ID_LOW_TH0, 4000);
	irdet_apply_config(r, IRDET_CONFIG_ID_LOW_TH1, 1120);
	CHECK_EQ(r[2], 400 | (112u << 16));
	irdet_apply_config(r, IRDET_CONFIG_ID_HEADER_DETECT, 1);
	irdet_apply_config(r, IRDET_CONFIG_ID_INPUT_INVERSE, 1);
	irdet_apply_config(r, IRDET_CONFIG_ID_BI_PHASE_SEL, 1);
	irdet_apply_config(r, IRDET_CONFIG_ID_DATA_ORDER, 1);
	CHECK_EQ(r[0], 0x1E);
	irdet_apply_config(r, IRDET_CONFIG_ID_INPUT_INVERSE, 0);
	CHECK_EQ(r[0], 0x1A);
	irdet_apply_config(r, IRDET_CONFIG_ID_CLK_DIV, 118);
	irdet_apply_config(r, IRDET_CONFIG_ID_DATA_LENGTH, 32);
	irdet_apply_config(r, IRDET_CONFIG_ID_INPUT_CH_SEL, 8);
	CHECK_EQ(r[3], 118 | (31u << 8) | (8u << 16));
	CHECK_EQ(irdet_apply_config(r, IRDET_CONFIG_ID_DATA_LENGTH, 0), -1);
	CHECK_EQ(irdet_apply_config(r, IRDET_CONFIG_ID_DATA_LENGTH, 65), -1);
	CHECK_EQ(irdet_apply_config(r, IRDET_CONFIG_ID_CLK_SRC_SEL, 1), -1);
	CHECK_EQ(irdet_apply_config(r, 99, 0), -1);
}

static void test_presets(void)
{
	u32 id[12], val[12], r[IRDET_NREGS] = { 0 };
	int n, i;

	n = irdet_preset_steps(IRDET_PROTOCOL_NEC, 6, id, val);
	CHECK_EQ(n, 11);
	for (i = 0; i < n; i++)
		CHECK(irdet_apply_config(r, id[i], val[i]) >= 0);
	CHECK_EQ(r[0], 0x04);			/* header detect, inverted input, LSB first */
	CHECK_EQ(r[1], 50 | (1024u << 16));
	CHECK_EQ(r[2], 400 | (112u << 16));
	CHECK_EQ(r[3], 118 | (31u << 8) | (6u << 16));

	memset(r, 0, sizeof(r));
	n = irdet_preset_steps(IRDET_PROTOCOL_RC5, 3, id, val);
	for (i = 0; i < n; i++)
		irdet_apply_config(r, id[i], val[i]);
	CHECK_EQ(r[0], 0x1A);			/* no header, bi-phase, MSB first */
	CHECK_EQ(r[3] >> 8 & 0x3F, 13);
	CHECK_EQ(irdet_preset_steps(IRDET_PROTOCOL_NUM, 0, id, val), -1);
}

static void test_pinmux(void)
{
	CHECK_EQ(irdet_ch_from_pinmux(0), -1);
	CHECK_EQ(irdet_ch_from_pinmux(0x100), 8);
	CHECK_EQ(irdet_ch_from_pinmux(0x041), 0);
	CHECK_EQ(irdet_ch_from_pinmux(0x800), -1);
}

static void test_cmd(void)
{
	char b[64];
	struct irdet_cmd c;

	strcpy(b, "w ch 8\n");
	c = irdet_parse_cmd(b);
	CHECK_EQ(c.op, IRDET_CMD_CHANNEL);
	CHECK_EQ(c.a, 8);
	strcpy(b, "r reg 0x1c");
	c = irdet_parse_cmd(b);
	CHECK_EQ(c.op, IRDET_CMD_READ_REG);
	CHECK_EQ(c.a, 0x1C);
	strcpy(b, "w reg 0x04 0x04000032");
	c = irdet_parse_cmd(b);
	CHECK_EQ(c.op, IRDET_CMD_WRITE_REG);
	CHECK_EQ(c.b, 0x04000032);
	strcpy(b, "w rt 5");
	c = irdet_parse_cmd(b);
	CHECK_EQ(c.op, IRDET_CMD_PROTOCOL);
	CHECK_EQ(c.a, 5);
	strcpy(b, "w rt 6");
	CHECK_EQ(irdet_parse_cmd(b).op, IRDET_CMD_BAD);
	strcpy(b, "w ch 11");
	CHECK_EQ(irdet_parse_cmd(b).op, IRDET_CMD_BAD);
	strcpy(b, "r reg 0x20");
	CHECK_EQ(irdet_parse_cmd(b).op, IRDET_CMD_BAD);
	strcpy(b, "r reg 0x02");
	CHECK_EQ(irdet_parse_cmd(b).op, IRDET_CMD_BAD);
	strcpy(b, "w ch 8x");
	CHECK_EQ(irdet_parse_cmd(b).op, IRDET_CMD_BAD);
	strcpy(b, "w");
	CHECK_EQ(irdet_parse_cmd(b).op, IRDET_CMD_BAD);
}

static void test_ioctl_numbers(void)
{
	CHECK_EQ(IRDET_IOC_SET_PROTOCOL, 0xC0044D0A);	/* the App's call */
	CHECK_EQ(IRDET_IOC_GET_DATA, 0x80044D0C);
	CHECK_EQ(IRDET_IOC_GET_DATA_WAIT, 0x80044D0D);
	CHECK_EQ(IRDET_IOC_GET_DATA_WAIT_BLOCK, 0x80044D0F);
	CHECK_EQ(IRDET_IOC_SET_REPEAT_IS_DATA, 0xC0044D10);
	CHECK_EQ(sizeof(struct irdet_reg_info_list), 84);
}

int main(void)
{
	test_config_fields();
	test_presets();
	test_pinmux();
	test_cmd();
	test_ioctl_numbers();
	TEST_DONE();
}
