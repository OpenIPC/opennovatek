// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_nvt_audio: engine ids, configuration checks and
 * register values, the device-tree tuple, the buffer queue's double
 * buffering, the TX loopback's and TX2's registers and rules.
 */
#include "host.h"
#include "../nvt_audio/dai_logic.h"

static void test_engines(void)
{
	CHECK_EQ(dai_engine_handle(0x6000), KDRV_AUDIO_HANDLE(0, KDRV_AUDIO_PATH_RX));
	CHECK_EQ(dai_engine_handle(0x7001), KDRV_AUDIO_HANDLE(1, KDRV_AUDIO_PATH_TX));
	CHECK_EQ(dai_engine_handle(0x6013), KDRV_AUDIO_HANDLE(3, KDRV_AUDIO_PATH_TXLB));
	CHECK_EQ(dai_engine_handle(0x7004), 0x11);	/* the vendor's HDMI handle */
	CHECK_EQ(dai_engine_handle(0x6005), -1);
	CHECK_EQ(dai_engine_handle(0x5000), -1);
	CHECK_EQ(KDRV_AUDIO_HANDLE_DAI(0x11), 4);
	CHECK_EQ(KDRV_AUDIO_HANDLE_PATH(0x11), 1);
	/* the loopback: DAI 0..3, not the HDMI port */
	CHECK_EQ(dai_engine_handle(0x6010), KDRV_AUDIO_HANDLE(0, KDRV_AUDIO_PATH_TXLB));
	CHECK_EQ(dai_engine_handle(0x6011), 6);
	CHECK_EQ(dai_engine_handle(0x6014), -1);
	/* TX2, ours: 0x7010 + DAI, the handle's fourth path */
	CHECK_EQ(dai_engine_handle(KDRV_AUDIO_ENG_TX2(1)), KDRV_AUDIO_HANDLE(1, KDRV_AUDIO_PATH_TX2));
	CHECK_EQ(dai_engine_handle(0x7014), 0x13);
	CHECK_EQ(KDRV_AUDIO_HANDLE_PATH(0x13), KDRV_AUDIO_PATH_TX2);
	CHECK_EQ(KDRV_AUDIO_HANDLE_DAI(0x13), 4);
	CHECK_EQ(dai_engine_handle(0x7015), -1);
	CHECK_EQ(dai_engine_handle(0x7020), -1);
}

/* what each path programs and how it is told apart */
static void test_paths(void)
{
	struct dai_cfg c = { .tdm_chan = 16, .width = 16, .rate = 8000 };

	CHECK(dai_path_is_tx(KDRV_AUDIO_PATH_TX));
	CHECK(dai_path_is_tx(KDRV_AUDIO_PATH_TX2));
	CHECK(!dai_path_is_tx(KDRV_AUDIO_PATH_RX));
	CHECK(!dai_path_is_tx(KDRV_AUDIO_PATH_TXLB));
	/* the vendor's: record slot 0 on multi-channel 1, DAI0/1 TX1 on multi-channel 0 */
	CHECK_EQ(dai_path_dma(0, KDRV_AUDIO_PATH_RX), 0x220);
	CHECK_EQ(dai_path_dma(0, KDRV_AUDIO_PATH_TX), 0x200);
	CHECK_EQ(dai_path_dma(1, KDRV_AUDIO_PATH_TX), 0x200);
	CHECK_EQ(dai_path_dma(2, KDRV_AUDIO_PATH_TX), 0x100);
	CHECK_EQ(dai_path_dma(4, KDRV_AUDIO_PATH_TX), 0x100);
	CHECK_EQ(dai_path_dma(0, KDRV_AUDIO_PATH_TX2), 0x120);
	CHECK_EQ(dai_path_dma(0, KDRV_AUDIO_PATH_TXLB), 0x180);
	CHECK_EQ(DAI_RXM_ADDR(DAI_RX_SLOT_CH(15)), 0x400);
	CHECK_EQ(dai_path_ctrl(KDRV_AUDIO_PATH_RX), 0x4040);
	CHECK_EQ(dai_path_ctrl(KDRV_AUDIO_PATH_TX), 0x1010);
	CHECK_EQ(dai_path_ctrl(KDRV_AUDIO_PATH_TX2), 0x2020);
	CHECK_EQ(dai_path_ctrl(KDRV_AUDIO_PATH_TXLB), 0x8080);
	/* record buffers split in 16 planes; the loopback's is plain */
	CHECK_EQ(dai_path_unit(KDRV_AUDIO_PATH_RX, &c), 64);
	CHECK_EQ(dai_path_unit(KDRV_AUDIO_PATH_TXLB, &c), 4);
	CHECK_EQ(dai_path_unit(KDRV_AUDIO_PATH_TX2, &c), 4);
	/* the loopback records once two buffers are queued */
	CHECK_EQ(dai_path_start_depth(KDRV_AUDIO_PATH_TXLB), 2);
	CHECK_EQ(dai_path_start_depth(KDRV_AUDIO_PATH_RX), 1);
	CHECK_EQ(dai_path_start_depth(KDRV_AUDIO_PATH_TX2), 1);
	/* FMTCFG2 as the vendor writes it */
	CHECK_EQ(dai_txlb_fmt(&c), 0x0902);
	c.stereo = 1;
	CHECK_EQ(dai_txlb_fmt(&c), 0x0101);
	/* "I2S CKRatio Not Match": I2S pins, slave, no ratio match */
	CHECK(dai_txlb_ratio_mismatch(CONFIG_I2S_EN, I2S_SLAVE));
	CHECK(!dai_txlb_ratio_mismatch(CONFIG_I2S_EN, I2S_SLAVE | I2S_RATIO_MATCH));
	CHECK(!dai_txlb_ratio_mismatch(CONFIG_I2S_EN, 0));
	CHECK(!dai_txlb_ratio_mismatch(0, I2S_SLAVE));
	CHECK_EQ(STS1_LB_ALL, STS1_LB_DONE | STS1_LB_LOAD | STS1_LB_STOP | (1u << 12));
}

/* the AHB80N04R-MH-V3 tree: DAI1 16-slot TDM slave at 8 kHz, DAI4 HDMI 48 kHz */
static const unsigned int ahb_i2s[] = {
	0, 0, 16, 0, 16, 8000, 2048000, 1,
	1, 1, 16, 0, 16, 8000, 2048000, 0,
	2, 0, 16, 0, 16, 8000, 2048000, 1,
	3, 0, 16, 0, 16, 8000, 2048000, 1,
	6, 1, 1, 0, 16, 48000, 3072000, 1,
};

static void test_cfg(void)
{
	struct dai_cfg c[5];
	int n;

	memset(c, 0, sizeof(c));
	for (n = 0; n < 5; n++)
		dai_cfg_from_tuple(&c[n], ahb_i2s + n * 8, 8);
	CHECK_EQ(c[1].enable, 1);
	CHECK_EQ(c[1].tdm_chan, 16);
	CHECK_EQ(c[1].master, 0);
	CHECK_EQ(dai_cfg_ratio(&c[1]), 256);
	CHECK_EQ(dai_cfg_check(1, &c[1]), 0);
	CHECK_EQ(dai_rx_planes(&c[1]), 16);
	/* slave, ratio 256 -> code 3, 16-bit slots */
	CHECK_EQ(dai_i2s_reg(0xf0000000, &c[1]), 0xf0000000 | I2S_SLAVE | 3 << 4);
	/* mono, 16 slots (code 7), 16-bit */
	CHECK_EQ(dai_fmt_field(&c[1]), 2 | 7 << 4 | 1 << 8);

	CHECK_EQ(c[4].i2s_num, 6);
	CHECK_EQ(dai_cfg_ratio(&c[4]), 64);
	CHECK_EQ(dai_cfg_check(4, &c[4]), 0);
	CHECK_EQ(dai_rx_planes(&c[4]), 2);
	CHECK_EQ(dai_i2s_reg(0, &c[4]), 1 << 4);
	CHECK_EQ(dai_fmt_field(&c[4]), 2 | 0 << 4 | 1 << 8 | FMT_DRAM_MONO);
	/* stereo (what open_kflow_audio runs the HDMI port at): 0x0101, the ratio kept */
	c[4].stereo = 1;
	CHECK_EQ(dai_fmt_field(&c[4]), 0x0101);
	CHECK_EQ(dai_cfg_ratio(&c[4]), 64);
	CHECK_EQ(dai_cfg_check(4, &c[4]), 0);
	c[4].stereo = 0;
	c[4].rate = 8000;	/* the HDMI port only runs at 48 kHz */
	CHECK(dai_cfg_check(4, &c[4]) < 0);
	CHECK_EQ(dai_cfg_check(1, &c[4]), 0);

	/* no bit clock given: slots x width */
	c[0].bit_clock = 0;
	c[0].tdm_chan = 8;
	c[0].width = 32;
	CHECK_EQ(dai_cfg_ratio(&c[0]), 256);
	CHECK_EQ(dai_i2s_reg(0, &c[0]), 3 << 4 | I2S_CHLEN32);
	c[0].tdm_chan = 3;
	CHECK(dai_cfg_check(0, &c[0]) < 0);
	c[0].tdm_chan = 20;
	c[0].width = 16;
	CHECK_EQ(dai_cfg_ratio(&c[0]), 320);
	CHECK_EQ(dai_cfg_check(0, &c[0]), 0);
	c[0].stereo = 1;
	CHECK_EQ(dai_fmt_field(&c[0]), 1 | 9 << 4 | 1 << 8);

	/* nine cells: the data order follows */
	{
		const unsigned int t9[] = { 1, 1, 4, 1, 32, 16000, 2048000, 1, 2 };

		dai_cfg_from_tuple(&c[2], t9, 9);
		CHECK_EQ(c[2].data_order, 2);
		CHECK_EQ(dai_cfg_ratio(&c[2]), 128);
	}
	for (n = 0; n < 12; n++)
		if (dai_tdm_code(n) >= 0)
			CHECK_EQ(dai_tdm_from_code(dai_tdm_code(n)), n < 2 ? 2 : n);
}

/* the queue against a model of the hardware's two slots */
static void test_queue(void)
{
	struct dai_queue dq;
	struct kdrv_audio_trigger t = { }, out;
	int i;

	memset(&dq, 0, sizeof(dq));
	for (i = 0; i < DAI_QUEUE_LEN; i++) {
		t.buf.addr_pa = 0x1000 * (i + 1);
		CHECK_EQ(dq_push(&dq, &t), 0);
	}
	t.buf.addr_pa = 0xdead0000;
	CHECK_EQ(dq_push(&dq, &t), -1);

	/* start: the first is programmed */
	CHECK_EQ(dq_next_to_program(&dq)->buf.addr_pa, 0x1000);
	dq.nxt_valid = 1;
	CHECK(dq_next_to_program(&dq) == NULL);
	/* load: it is latched, the second goes into the registers */
	dq.nxt_valid = 0;
	dq.cur_valid = 1;
	CHECK_EQ(dq_next_to_program(&dq)->buf.addr_pa, 0x2000);
	dq.nxt_valid = 1;
	/* done: the first completes */
	dq.cur_valid = 0;
	dq_pop(&dq, &out);
	CHECK_EQ(out.buf.addr_pa, 0x1000);
	CHECK_EQ(dq.count, DAI_QUEUE_LEN - 1);
	/* load: the second is latched, the third programmed */
	dq.nxt_valid = 0;
	dq.cur_valid = 1;
	CHECK_EQ(dq_next_to_program(&dq)->buf.addr_pa, 0x3000);
	/* wrap around */
	for (i = 0; i < DAI_QUEUE_LEN - 1; i++)
		dq_pop(&dq, &out);
	CHECK_EQ(dq.count, 0);
	t.buf.addr_pa = 0x42;
	CHECK_EQ(dq_push(&dq, &t), 0);
	dq.cur_valid = 0;
	dq.nxt_valid = 0;
	CHECK_EQ(dq_next_to_program(&dq)->buf.addr_pa, 0x42);

	/*
	 * A start that fails (the loopback's two buffers, the head past the
	 * wrap): the one pushed last goes back to the caller, the one queued
	 * before it is completed with an error, and the queue is empty.
	 */
	t.buf.addr_pa = 0x43;
	CHECK_EQ(dq_push(&dq, &t), 0);
	CHECK_EQ(dq.count, 2);
	dq_unpush(&dq);
	CHECK_EQ(dq.count, 1);
	dq_pop(&dq, &out);
	CHECK_EQ(out.buf.addr_pa, 0x42);
	CHECK_EQ(dq.count, 0);
	dq_unpush(&dq);			/* nothing to take back */
	CHECK_EQ(dq.count, 0);
	t.buf.addr_pa = 0x44;
	CHECK_EQ(dq_push(&dq, &t), 0);
	CHECK_EQ(dq_next_to_program(&dq)->buf.addr_pa, 0x44);
}

int main(void)
{
	test_engines();
	test_paths();
	test_cfg();
	test_queue();
	TEST_DONE();
}
