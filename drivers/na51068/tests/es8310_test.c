// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_es8310's command decoding and the shared sequence. */
#include "host.h"
#include "../../na51103/XmEs8310/es8310_seq.c"
#include "../es8310/es8310_cmd.h"

int main(void)
{
	unsigned int i, n10 = 0, n11 = 0;

	CHECK_EQ(sizeof(struct es8310_reg), 12);
	/* the NA51068 numbers (size field 4) and NA51103's (12) */
	CHECK_EQ(es8310_cmd(0xc0044800), ES8310_CMD_READ);
	CHECK_EQ(es8310_cmd(0x40044801), ES8310_CMD_WRITE);
	CHECK_EQ(es8310_cmd(0x00004802), ES8310_CMD_INIT);
	CHECK_EQ(es8310_cmd(0xc00c4800), ES8310_CMD_READ);
	CHECK_EQ(es8310_cmd(0x400c4801), ES8310_CMD_WRITE);
	CHECK_EQ(es8310_cmd(0x4803), ES8310_CMD_NONE);
	CHECK_EQ(es8310_cmd(7), ES8310_CMD_NONE);

	/* es8310.ko's INIT: register 0 = 0x3f first, 0x36 bit 6 pulsed last */
	CHECK_EQ(es8310_init_seq[0].reg, 0x00);
	CHECK_EQ(es8310_init_seq[0].val, 0x3f);
	CHECK_EQ(es8310_init_seq[es8310_init_seq_len - 1].reg, 0x36);
	CHECK_EQ(es8310_init_seq[es8310_init_seq_len - 1].val, 0x00);
	for (i = 0; i < es8310_init_seq_len; i++) {
		n10 += es8310_step_applies(&es8310_init_seq[i], ES8310_AT_10);
		n11 += es8310_step_applies(&es8310_init_seq[i], ES8310_AT_11);
	}
	/* 0x2c=0x06 is written for the 0x10 strap only */
	CHECK_EQ(n10, n11 + 1);
	CHECK_EQ(ES8310_ADDR(ES8310_AT_10), 0x10);
	CHECK_EQ(ES8310_ADDR(ES8310_AT_11), 0x11);
	TEST_DONE();
}
