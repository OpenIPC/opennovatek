// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_audio: the ioctl layouts and numbers, record job
 * filling and its output properties, playback properties, volume, live
 * sound's channel copy and rate conversion, the device numbering.
 */
#include "host.h"
#include <stddef.h>
#include <audioio/kflow_audioio.h>
#include "../kflow_audio/kflow_logic.h"

/* sizes and numbers of the NA51103 kflow_audio.ko's ioctl switch */
_Static_assert(sizeof(struct kflow_audioio_fd) == 4, "fd");
_Static_assert(sizeof(struct kflow_audioio_hw_spec) == 8, "hw spec");
_Static_assert(sizeof(struct kflow_audioio_dev_param) == 32, "dev param");
_Static_assert(sizeof(struct kflow_audioio_dev_status) == 24, "dev status");
_Static_assert(sizeof(struct kflow_audioio_volume) == 16, "volume");
_Static_assert(sizeof(struct kflow_audioio_livesound) == 24, "livesound");
_Static_assert(sizeof(struct kflow_audioio_basic_param) == 32, "basic");
_Static_assert(sizeof(struct kflow_audioio_one_param) == 20, "one param");
_Static_assert(sizeof(struct kflow_audioio_kdrv_status) == 16, "kdrv status");

static void test_ioctl_numbers(void)
{
	CHECK_EQ(KFLOW_AUDIOIO_IOC_FD_OPEN, 0xc0046101);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_FD_CLOSE, 0xc0046102);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_HW_SPEC_INFO, 0xc0086103);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_GET_DEV_PARAM, 0xc0206104);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_SET_DEV_PARAM, 0xc0206105);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_DEV_STATUS, 0xc0186106);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_VOLUME, 0xc0106114);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_LIVESOUND, 0xc0186115);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_GET_BASIC, 0xc0206116);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_SET_BASIC, 0xc0206117);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_GET_ONE_PARAM, 0xc0146118);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_SET_ONE_PARAM, 0xc0146119);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_GET_INIT_PARAM, 0xc014611a);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_SET_INIT_PARAM, 0xc014611b);
	CHECK_EQ(KFLOW_AUDIOIO_IOC_KDRV_STATUS, 0xc010611c);
	CHECK_EQ(offsetof(struct kflow_audioio_basic_param, target_rate), 28);
	CHECK_EQ(offsetof(struct kflow_audioio_one_param, value), 16);
	/* the DAIs' own devices keep their numbers; loopback and TX2 follow */
	CHECK_EQ(KFLOW_AUDIOIO_LB_DEV0, KFLOW_AUDIOIO_RX_DEVS);
	CHECK_EQ(KFLOW_AUDIOIO_TX2_DEV0, KFLOW_AUDIOIO_TX_DEVS);
	CHECK_EQ(KFLOW_AUDIOIO_LB_DEV0 + KFLOW_AUDIOIO_LB_DEVS, 8);
	CHECK_EQ(KFLOW_AUDIOIO_TX2_DEV0 + KFLOW_AUDIOIO_TX2_DEVS, 10);
}

static void test_props(void)
{
	struct video_property_t in[4] = { { 0, 0xc02, 320 }, { 0, 0xc03, 0x5 }, { 0, 0, 0 } };
	struct video_property_t out[8];
	unsigned int v = 0;

	CHECK_EQ(au_prop_find(in, 4, AU_PROP_FRAME_SAMPLES, &v), 1);
	CHECK_EQ(v, 320);
	CHECK_EQ(au_prop_find(in, 4, AU_PROP_CH_BMP, &v), 1);
	CHECK_EQ(v, 5);
	CHECK_EQ(au_prop_find(in, 4, 0x700, &v), 0);
	CHECK_EQ(au_prop_word(0xc05, 0), 0xc0500);	/* the vendor's literal */
	CHECK_EQ(au_prop_word(0xc06, 3), 0xc0603);

	CHECK_EQ(au_tx_out_props(out, 8, 4096), 2);
	CHECK_EQ(out[0].id, 0x700);
	CHECK_EQ(out[0].value, 4096);
	CHECK_EQ(out[1].id, 0x701);
	CHECK_EQ(out[2].id, 0);
}

static void test_fill(void)
{
	/* 2 planes of 8 bytes a block; a job of 2 channels x 6 samples (12 bytes) */
	unsigned char job[64], blk[16];
	struct video_property_t out[8];
	struct au_rx_fill f;
	unsigned int pos, i;

	memset(job, 0xee, sizeof(job));
	CHECK_EQ(au_rx_fill_init(&f, job, 32, 2, 0, NULL, 0, 6, 2), 0);
	CHECK_EQ(f.stride, 16);
	CHECK_EQ(f.len, 12);
	CHECK_EQ(f.mask, 3);
	for (i = 0; i < 16; i++)
		blk[i] = i;			/* plane 0: 0..7, plane 1: 8..15 */
	pos = 0;
	CHECK_EQ(au_rx_fill_from(&f, blk, 2, 8, &pos), 0);
	CHECK_EQ(pos, 8);
	CHECK_EQ(f.filled, 8);
	pos = 0;
	CHECK_EQ(au_rx_fill_from(&f, blk, 2, 8, &pos), 1);
	CHECK_EQ(pos, 4);			/* 4 bytes left for the next job */
	CHECK_EQ(job[0], 0);
	CHECK_EQ(job[7], 7);
	CHECK_EQ(job[8], 0);
	CHECK_EQ(job[11], 3);
	CHECK_EQ(job[12], 0xee);		/* past len: untouched */
	CHECK_EQ(job[16], 8);			/* plane 1 */
	CHECK_EQ(job[16 + 11], 11);
	/* the vendor's properties: plane distance, then each channel's length */
	CHECK_EQ(au_rx_out_props(out, 8, &f), 3);
	CHECK_EQ(out[0].id, 0xc05);
	CHECK_EQ(out[0].pch, 0);
	CHECK_EQ(out[0].value, 16);
	CHECK_EQ(out[1].id, 0xc06);
	CHECK_EQ(out[1].pch, 0);
	CHECK_EQ(out[1].value, 12);
	CHECK_EQ(out[2].pch, 1);
	CHECK_EQ(out[3].id, 0);
	CHECK_EQ(au_rx_out_props(out, 2, &f), -1);

	/* more channels in the job than planes: silence */
	memset(job, 0xee, sizeof(job));
	CHECK_EQ(au_rx_fill_init(&f, job, 48, 3, 0, NULL, 0, 4, 2), 0);
	pos = 0;
	CHECK_EQ(au_rx_fill_from(&f, blk, 2, 8, &pos), 1);
	CHECK_EQ(job[32], 0);
	CHECK_EQ(job[39], 0);
	/* channel bitmap: only channel 1, channels past nch dropped */
	CHECK_EQ(au_rx_fill_init(&f, job, 48, 3, 0x12, NULL, 0, 4, 2), 0);
	CHECK_EQ(f.mask, 0x2);
	/*
	 * channel 0 of a two-slot DAI (the stock 64-bit App: 160 samples in a
	 * 320-byte job): one plane, the whole job, a job per 160 samples
	 */
	CHECK_EQ(au_rx_job_planes(2, 0x1), 1);
	CHECK_EQ(au_rx_job_planes(2, 0x2), 2);
	CHECK_EQ(au_rx_job_planes(2, 0x3), 2);
	CHECK_EQ(au_rx_job_planes(2, 0), 2);
	CHECK_EQ(au_rx_job_planes(4, 0x5), 3);
	CHECK_EQ(au_rx_job_planes(3, 0x12), 3);	/* bits past the slots: all */
	memset(job, 0xee, sizeof(job));
	CHECK_EQ(au_rx_fill_init(&f, job, 32, au_rx_job_planes(2, 0x1), 0x1, NULL, 0, 16, 2), 0);
	CHECK_EQ(f.nch, 1);
	CHECK_EQ(f.stride, 32);
	CHECK_EQ(f.len, 32);
	CHECK_EQ(f.mask, 0x1);
	pos = 0;
	CHECK_EQ(au_rx_fill_from(&f, blk, 2, 8, &pos), 0);	/* 4 samples of 16 */
	CHECK_EQ(job[0], 0);
	CHECK_EQ(job[7], 7);
	CHECK_EQ(job[8], 0xee);
	CHECK_EQ(au_rx_out_props(out, 8, &f), 2);
	CHECK_EQ(out[0].value, 32);
	CHECK_EQ(out[1].value, 32);
	/* frame bigger than the plane: clipped to the stride */
	CHECK_EQ(au_rx_fill_init(&f, job, 32, 2, 0, NULL, 0, 1000, 2), 0);
	CHECK_EQ(f.len, 16);
	CHECK_EQ(au_rx_fill_init(&f, NULL, 32, 2, 0, NULL, 0, 4, 2), -1);
	CHECK_EQ(au_rx_fill_init(&f, job, 32, 0, 0, NULL, 0, 4, 2), -1);

	/* open_usr_proc's layout: offsets per channel of the bitmap, packed */
	{
		struct video_property_t in[] = {
			{ 1, 0xc05, 0 }, { 1, 0xc06, 8 }, { 3, 0xc05, 8 }, { 3, 0xc06, 8 },
			{ 0, 0xc02, 4 }, { 0, 0xc03, 0xa }, { 0, 0, 0 },
		};

		memset(job, 0xee, sizeof(job));
		CHECK_EQ(au_rx_fill_init(&f, job, 16, 4, 0xa, in, 8, 4, 2), 0);
		CHECK_EQ(f.explicit_off, 1);
		CHECK_EQ(f.len, 8);
		pos = 0;
		CHECK_EQ(au_rx_fill_from(&f, blk, 4, 4, &pos), 0);
		pos = 0;
		CHECK_EQ(au_rx_fill_from(&f, blk, 4, 4, &pos), 1);
		CHECK_EQ(job[0], 4);		/* channel 1 = plane 1 of the 4-byte planes */
		CHECK_EQ(job[8], 12);		/* channel 3 */
		CHECK_EQ(au_rx_out_props(out, 8, &f), 4);
		CHECK_EQ(out[0].id, 0xc05);
		CHECK_EQ(out[0].pch, 1);
		CHECK_EQ(out[0].value, 0);
		CHECK_EQ(out[2].id, 0xc05);
		CHECK_EQ(out[2].pch, 3);
		CHECK_EQ(out[2].value, 8);
		CHECK_EQ(out[3].id, 0xc06);
		CHECK_EQ(out[3].value, 8);
		/* an offset past the buffer is refused */
		in[2].value = 12;
		CHECK_EQ(au_rx_fill_init(&f, job, 16, 4, 0xa, in, 8, 4, 2), -1);
	}
}

static void test_pcm(void)
{
	short s[4] = { 1000, -1000, 30000, -30000 }, m[3] = { 1, 2, 3 }, o[6];

	au_volume_s16(s, 4, 50);
	CHECK_EQ(s[0], 1000);
	au_volume_s16(s, 4, 100);
	CHECK_EQ(s[0], 2000);
	CHECK_EQ(s[1], -2000);
	CHECK_EQ(s[2], 32767);
	CHECK_EQ(s[3], -32768);
	au_volume_s16(s, 4, 0);
	CHECK_EQ(s[0], 0);
	au_mono_to_out(o, m, 3, 1);
	CHECK_EQ(o[0], 1);
	CHECK_EQ(o[1], 1);
	CHECK_EQ(o[5], 3);
	au_mono_to_out(o, m, 3, 0);
	CHECK_EQ(o[2], 3);
	CHECK_EQ(au_frame_bytes(16, 1), 4);
	/* the HDMI port (TX1 4, TX2 9): stereo on the wire, a mono player's frames */
	CHECK(au_tx_dev_hdmi(4) && au_tx_dev_hdmi(9));
	CHECK(!au_tx_dev_hdmi(0) && !au_tx_dev_hdmi(5) && !au_tx_dev_hdmi(3));
	CHECK_EQ(au_tx_in_frame_bytes(16, 1, 1), 2);
	CHECK_EQ(au_tx_in_frame_bytes(16, 1, 0), 4);
	CHECK_EQ(au_tx_in_frame_bytes(16, 0, 0), 2);
	/* what an HDMI device reports: the application's channels, not the wire's */
	CHECK_EQ(au_tx_report_ch(4, 1, 1), 1);
	CHECK_EQ(au_tx_report_ch(9, 1, 2), 2);
	CHECK_EQ(au_tx_report_ch(4, 1, 0), 2);	/* not said yet: the wire */
	CHECK_EQ(au_tx_report_ch(0, 0, 2), 1);	/* not HDMI: the wire */
	{
		/* widening keeps whole samples: 16-bit and 32-bit */
		short m16[3] = { 1, -2, 0x1234 }, s16[6];
		int m32[2] = { 0x11223344, -5 }, s32[4];

		au_widen(s16, m16, sizeof(m16), 16);
		CHECK(s16[0] == 1 && s16[1] == 1 && s16[2] == -2 && s16[3] == -2);
		CHECK(s16[4] == 0x1234 && s16[5] == 0x1234);
		au_widen(s32, m32, sizeof(m32), 32);
		CHECK(s32[0] == 0x11223344 && s32[1] == 0x11223344);
		CHECK(s32[2] == -5 && s32[3] == -5);
	}
	CHECK_EQ(au_bytes_to_ms(16000, 8000, 2), 1000);
	CHECK_EQ(au_bytes_to_ms(1280, 8000, 2), 80);
	CHECK_EQ(au_bytes_to_ms(100, 0, 2), 0);
}

static void test_resample(void)
{
	short in[4] = { 0, 600, -600, 1200 }, out[32], st[8] = { 1, -1, 2, -2, 3, -3, 4, -4 };
	struct au_rs r;
	unsigned int i;

	/* same rate: a copy */
	CHECK_EQ(au_rs_init(&r, 8000, 8000), 0);
	CHECK_EQ(au_rs_out_len(&r, 4), 4);
	CHECK_EQ(au_rs_run(&r, out, in, 4), 4);
	CHECK_EQ(out[1], 600);
	CHECK_EQ(out[3], 1200);
	/* 8 -> 48 kHz: 6 a sample, a line from the one before */
	CHECK_EQ(au_rs_init(&r, 8000, 48000), 0);
	CHECK_EQ(r.up, 6);
	CHECK_EQ(au_rs_out_len(&r, 4), 24);
	CHECK_EQ(au_rs_run(&r, out, in, 4), 24);
	for (i = 0; i < 6; i++)
		CHECK_EQ(out[i], 0);		/* from 0 (no sample before) to 0 */
	CHECK_EQ(out[6], 100);
	CHECK_EQ(out[11], 600);
	CHECK_EQ(out[12], 400);
	CHECK_EQ(out[17], -600);
	CHECK_EQ(out[23], 1200);
	/* the next block goes on from the last sample */
	in[0] = 1800;
	CHECK_EQ(au_rs_run(&r, out, in, 1), 6);
	CHECK_EQ(out[0], 1300);
	CHECK_EQ(out[5], 1800);
	/* 48 -> 16 kHz: the mean of each 3 */
	CHECK_EQ(au_rs_init(&r, 48000, 16000), 0);
	CHECK_EQ(r.down, 3);
	{
		short d[7] = { 3, 6, 9, -3, -6, -9, 100 };

		CHECK_EQ(au_rs_out_len(&r, 6), 2);
		CHECK_EQ(au_rs_run(&r, out, d, 7), 2);	/* the 7th is not a whole group */
		CHECK_EQ(out[0], 6);
		CHECK_EQ(out[1], -6);
	}
	/* not integer ratios */
	CHECK_EQ(au_rs_init(&r, 16000, 24000), -1);
	CHECK_EQ(au_rs_init(&r, 48000, 32000), -1);
	CHECK_EQ(au_rs_init(&r, 0, 8000), -1);
	/* one channel of interleaved stereo (a stereo loopback) */
	au_ch_extract(out, st, 4, 2);
	CHECK_EQ(out[0], 1);
	CHECK_EQ(out[3], 4);
	au_ch_extract(out, st + 1, 4, 2);
	CHECK_EQ(out[2], -3);
}

int main(void)
{
	test_ioctl_numbers();
	test_props();
	test_fill();
	test_pcm();
	test_resample();
	TEST_DONE();
}
