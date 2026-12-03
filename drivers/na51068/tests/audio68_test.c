// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_nvt_audio / open_kflow_audio (NA51068): command
 * numbers against the vendor handlers (nvt_audio.ko's dsp_miscdev_ioctl,
 * kflow_audio.ko's auflow_miscdev_ioctl), structure sizes, and the
 * configuration logic on AHB80N16T-LM-V2's audio_in_part/audio_out_part.
 */
#include "host.h"
#include "../nvt_audio/au68_logic.h"

int main(void)
{
	/* AHB80N16T-LM-V2 (and NBD80N32RA-KL): SSP1 records 16 TDM channels
	 * at 8 kHz as slave and plays; SSP6 (HDMI) plays at 6 x 8 kHz */
	static const unsigned int in[4][9] = {
		{ 1, 1, 16, 16, 8000, 12288000, 2048000, 0, 0xffffffff },
		{ 6, 0, 1, 16, 8000, 12288000, 3072000, 1, 0xffffffff },
		{ 0xffffffff, 0, 1, 16, 8000, 12288000, 512000, 1, 0xffffffff },
		{ 0xffffffff, 0, 1, 16, 8000, 12288000, 512000, 1, 0xffffffff },
	};
	static const unsigned int out[4][3] = {
		{ 1, 1, 0xffffffff }, { 1, 6, 0xffffffff }, { 0, 1, 0xffffffff }, { 0, 1, 0xffffffff },
	};
	struct au68_conf c;
	struct au68_layout l;
	int s, m;

	/* /dev/gm_audev ('d') and /dev/nvt_audev ('f') */
	for (m = 'd'; m <= 'f'; m += 2) {
		CHECK_EQ(AU68_GET_IS_PLAYBACK(m), 0x80046601 - (('f' - m) << 8));
		CHECK_EQ(AU68_SET_IS_PLAYBACK(m), 0xc0046602 - (('f' - m) << 8));
		CHECK_EQ(AU68_GET_IS_RECORD(m), 0x80046603 - (('f' - m) << 8));
		CHECK_EQ(AU68_SET_IS_RECORD(m), 0xc0046604 - (('f' - m) << 8));
		CHECK_EQ(AU68_GETBLKSIZE(m), 0x80046605 - (('f' - m) << 8));
		CHECK_EQ(AU68_SET_RECORD_CH(m), 0xc0046606 - (('f' - m) << 8));
		CHECK_EQ(AU68_GETMAXRECORD_CH(m), 0x80046607 - (('f' - m) << 8));
		CHECK_EQ(AU68_SET_RUNMODE(m), 0xc0046608 - (('f' - m) << 8));
		CHECK_EQ(AU68_GETMAXPLAYBACK_CH(m), 0xc0046609 - (('f' - m) << 8));
		CHECK_EQ(AU68_SET_PLAYBACK_CH(m), 0xc004660a - (('f' - m) << 8));
		CHECK_EQ(AU68_SET_LVSND_OUT_CH(m), 0xc004660b - (('f' - m) << 8));
		CHECK_EQ(AU68_GETMAXLIVE_CH(m), 0x8004660c - (('f' - m) << 8));
		CHECK_EQ(AU68_INIT_DSP(m), 0xc0d4660d - (('f' - m) << 8));
		CHECK_EQ(AU68_UNINIT_DSP(m), 0xc0d4660e - (('f' - m) << 8));
	}
	CHECK_EQ(AU68_INIT_DSP('d'), 0xc0d4640d);	/* dsp_miscdev_ioctl */
	CHECK_EQ(AU68_GET_HW_SPEC_INFO, 0xc008660f);
	CHECK_EQ(AU68_GET_DRV_CONFIG, 0xc0d46610);
	CHECK_EQ(AU68_SET_PLAYBACK_VOLUME, 0xc0106611);
	CHECK_EQ(AU68_GETUNDERRUN_CNT, 0x80046612);
	CHECK_EQ(sizeof(struct au68_init), 212);
	CHECK_EQ(sizeof(struct au68_xfer), 412);	/* dsp_gm_read/write copy 412 bytes */
	CHECK_EQ(offsetof(struct au68_xfer, kbuf_ptr), 404);

	/* the platform table */
	CHECK_EQ(au68_ssp_base(0), 0xFA300000);
	CHECK_EQ(au68_ssp_base(1), 0xFA320000);
	CHECK_EQ(au68_ssp_base(2), 0xFE500000);
	CHECK_EQ(au68_ssp_base(6), 0xFE4C0000);
	CHECK_EQ(au68_ssp_base(7), 0);
	CHECK(!strcmp(au68_ssp_clk(6), "fe4c0000.ssph"));
	/* periods: 640 bytes at 8 kHz, doubling per 16 kHz */
	CHECK_EQ(au68_period_bytes(8000), 640);
	CHECK_EQ(au68_period_bytes(16000), 1280);
	CHECK_EQ(au68_period_bytes(48000), 5120);
	/* SSP clocks on SSP 0..3 above 12.288 MHz: a divider of 250 MHz */
	CHECK_EQ(au68_ssp_clock(1, 12288000), 12288000);
	CHECK_EQ(au68_ssp_clock(1, 24576000), 25000000);
	CHECK_EQ(au68_ssp_clock(6, 24576000), 24576000);

	memset(&c, 0, sizeof(c));
	for (s = 0; s < 4; s++) {
		au68_dt_in_row(&c, s, in[s]);
		au68_dt_out_row(&c, s, out[s]);
	}
	CHECK_EQ(c.a[AU68_ARR_SSP_IDX][0], 1);
	CHECK_EQ(c.a[AU68_ARR_SSP_IDX][2], -1);
	CHECK_EQ(c.a[AU68_ARR_LV_SND_CH][0], -1);
	CHECK_EQ(c.a[AU68_ARR_RESAMPLE_RATIO][1], 6);
	CHECK_EQ(au68_layout(&c, 0, &l), 0);
	CHECK_EQ(l.ssp_used, 2);
	CHECK_EQ(l.rec_ch, 16);
	CHECK_EQ(l.rec_slot[15], 0);
	CHECK_EQ(l.rec_tdm[15], 15);
	CHECK_EQ(l.pb_dev, 2);
	CHECK_EQ(l.pb_slot[1], 1);
	CHECK_EQ(au68_out_rate(&c, 1), 48000);
	CHECK_EQ(l.dma_route, 1);		/* SSP 1 records */
	CHECK_EQ(l.adc_ch, -1);
	/* refusals: a bad sample size, stereo TDM record */
	c.a[AU68_ARR_SAMPLE_SZ][0] = 24;
	CHECK_EQ(au68_layout(&c, 0, &l), -1);
	c.a[AU68_ARR_SAMPLE_SZ][0] = 16;
	c.a[AU68_ARR_IS_STEREO][0] = 1;
	CHECK_EQ(au68_layout(&c, 0, &l), -4);
	c.a[AU68_ARR_IS_STEREO][0] = 0;
	c.a[AU68_ARR_SSP_CHAN][0] = 17;
	CHECK_EQ(au68_layout(&c, 0, &l), -3);
	c.a[AU68_ARR_SSP_CHAN][0] = 16;
	/* rates past 96 kHz, playback ones too (period shift, ring sizes) */
	c.a[AU68_ARR_SAMPLE_RATE][0] = 0x7fffffff;
	CHECK_EQ(au68_layout(&c, 0, &l), -2);
	CHECK_EQ(au68_period_bytes(0x7fffffff), 640);
	CHECK_EQ(au68_period_bytes(96000), 40960);
	c.a[AU68_ARR_SAMPLE_RATE][0] = 8000;
	CHECK_EQ(au68_layout(&c, 0, &l), 0);
	c.a[AU68_ARR_RESAMPLE_RATIO][1] = 13;		/* 8 kHz x 13 */
	CHECK_EQ(au68_layout(&c, 0, &l), -5);
	c.a[AU68_ARR_RESAMPLE_RATIO][1] = 0x7fffffff;
	CHECK_EQ(au68_layout(&c, 0, &l), -5);
	c.a[AU68_ARR_RESAMPLE_RATIO][1] = 12;
	CHECK_EQ(au68_layout(&c, 0, &l), 0);
	c.a[AU68_ARR_RESAMPLE_RATIO][1] = 6;

	/* the register values the vendor writes on AHB80N16T-LM-V2 (traced in
	 * qemu-bench): SSP1 16-slot slave record, SSP6 master mono at 48 kHz */
	CHECK_EQ(au68_ssp_cr0(0, 16), 0x3124);
	CHECK_EQ(au68_ssp_cr1(0, 16, 16, 8000, 2048000, 12288000), 0x007F0000);
	CHECK_EQ(au68_ssp_cr0(1, 1), 0x3128);
	CHECK_EQ(au68_ssp_cr1(1, 16, 1, 48000, 3072000, 12288000), 0x100F0001);
	CHECK_EQ(au68_ssp_cr3(16), 0x18F00);
	CHECK_EQ(au68_ssp_cr1(0, 16, 16, 8000, 1024000, 12288000), 0);	/* bclk too slow */
	CHECK_EQ(au68_d20_csr(2), 0x90010AC0);
	CHECK_EQ(au68_d30_ctrl(2), 0x32480000);
	CHECK_EQ(au68_d20_lld_ctrl(2), 0x12A00000);
	CHECK_EQ(au68_ssp_data(0), 0x18);
	CHECK_EQ(au68_ssp_data(1), 0x70);
	CHECK_EQ(au68_ssp_data(15), 0xA8);
	{
		int dmac, req;

		/* SSP1 channel 0 -> FTDMAC020 #1 request 8, 8 -> #0 request 8 */
		CHECK_EQ(au68_rx_route(1, 0, &dmac, &req), 0);
		CHECK_EQ(dmac * 100 + req, 108);
		CHECK_EQ(au68_rx_route(1, 8, &dmac, &req), 0);
		CHECK_EQ(dmac * 100 + req, 8);
		CHECK_EQ(au68_rx_route(0, 9, &dmac, &req), 0);
		CHECK_EQ(dmac * 100 + req, 101);
		CHECK_EQ(au68_rx_route(2, 0, &dmac, &req), -1);
		CHECK_EQ(au68_tx_req(1), 3);
		CHECK_EQ(au68_tx_req(6), 6);
	}
	{
		short in[2] = { 600, -600 }, out[12], prev = 0;

		CHECK_EQ(au68_upsample(in, 2, 6, &prev, out), 12);
		CHECK_EQ(out[0], 100);
		CHECK_EQ(out[5], 600);
		CHECK_EQ(out[6], 400);
		CHECK_EQ(out[11], -600);
		CHECK_EQ(prev, -600);
		CHECK_EQ(au68_volume(1000, 50), 1000);
		CHECK_EQ(au68_volume(1000, 25), 500);
		CHECK_EQ(au68_volume(30000, 100), 32767);
	}
	TEST_DONE();
}
