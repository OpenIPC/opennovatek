// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_nvt_audio / open_kflow_audio (NA51068): command
 * numbers against the vendor handlers (nvt_audio.ko's dsp_miscdev_ioctl,
 * kflow_audio.ko's auflow_miscdev_ioctl), structure sizes, the
 * configuration logic on AHB80N16T-LM-V2's audio_in_part/audio_out_part,
 * and live sound: the index arithmetic, and a record channel and a
 * playback device simulated in time through the engine's poll
 * (au68_pb_tick), with a writer, PB_OWNER, a source change, playback mode.
 */
#include "host.h"
#include "../nvt_audio/au68_logic.h"

/* ---- live sound in time ---- */

#define PER	320		/* samples in a record period (8 kHz, 40 ms) */
#define WMARK	0x7000		/* a writer's samples */

/*
 * Two record channels (period k of channel c holds c * 0x1000 + k + 1 in
 * every sample, written when the DMA enters it) and a playback device of
 * ratio r, their DMA phases phr / php (samples), polled every 80 samples
 * (10 ms) plus jitter; the time base is the input rate's samples.
 */
struct sim {
	short rec[2][AU68_PERIODS * PER];
	short *play;
	struct au68_pb pb;
	u32 rec_wr, rec_seen;
	long long t, phr, php;
	int ratio, mode, src;
	/* what was played */
	int live, silent, writer, mixed, late, early, minp, maxp;
	unsigned int seed;
};

static int sim_rand(struct sim *s, int n)
{
	s->seed = s->seed * 1103515245u + 12345u;
	return (s->seed >> 16) % n;
}

static void sim_init(struct sim *s, int ratio, long long phr, long long php, unsigned int seed)
{
	memset(s, 0, sizeof(*s));
	s->play = calloc(AU68_PERIODS * PER * ratio, sizeof(short));
	au68_pb_init(&s->pb, s->play, PER * 2 * ratio, ratio, 1);
	s->ratio = ratio;
	s->phr = phr;
	s->php = php;
	s->t = 1000;
	s->seed = seed;
	s->mode = 1;
	s->minp = 1 << 30;
}

static void sim_stats(struct sim *s)
{
	s->live = s->silent = s->writer = s->mixed = s->late = s->early = 0;
	s->minp = 1 << 30;
	s->maxp = -1;
}

/* one poll at s->t; the periods played since the last are classified */
static void sim_poll(struct sim *s)
{
	u32 wr = (u32)((s->t - s->phr) / PER);
	u64 cons = (u64)((s->t - s->php) / PER), p;
	struct au68_src src;
	int c, i;

	for (; s->rec_seen <= wr; s->rec_seen++)	/* the DMA enters period rec_seen */
		for (c = 0; c < 2; c++)
			for (i = 0; i < PER; i++)
				s->rec[c][s->rec_seen % AU68_PERIODS * PER + i] =
					(short)(c * 0x1000 + (s->rec_seen & 0xFFF) + 1);
	s->rec_wr = wr;
	for (p = s->pb.cons; p < cons; p++) {
		short *d = au68_pb_period(&s->pb, p);
		int n = PER * s->ratio, first = d[0], last = d[n - 1];

		if (!first && !last) {
			for (i = 0; i < n && !d[i]; i++)
				;
			if (i == n)
				s->silent++;
			else
				s->mixed++;
		} else if (first == WMARK && last == WMARK) {
			s->writer++;
		} else if (last == WMARK || first == WMARK) {
			s->mixed++;
		} else {
			/* live: the period recorded (last & 0xFFF) - 1 + its channel's */
			long long k = (last & 0xFFF) - 1, at = s->php + (long long)p * PER;
			long long rk = (s->rec_wr & ~0xFFFLL) + k;
			long long dl;

			if (rk > s->rec_wr)
				rk -= 0x1000;
			dl = at - (s->phr + rk * PER);
			if (s->ratio == 1)
				for (i = 1; i < n; i++)
					if (d[0] != d[i]) {
						s->mixed++;
						break;
					}
			s->live++;
			if (dl < s->minp)
				s->minp = dl;
			if (dl > s->maxp)
				s->maxp = dl;
			if (dl <= 6 * PER)
				s->early++;
			if (dl >= 8 * PER)
				s->late++;
		}
	}
	src.ring = s->rec[s->src > 0 ? 1 : 0];
	src.period = PER * 2;
	src.wr = wr;
	au68_pb_tick(&s->pb, (unsigned int)(cons - s->pb.cons), s->mode, s->src, s->src >= 0 ? &src : NULL);
}

/* ms of polls, each 10 ms + up to jit samples late */
static void sim_run(struct sim *s, int ms, int jit)
{
	long long end = s->t + ms * 8;

	while (s->t < end) {
		s->t += 80 + (jit ? sim_rand(s, jit) : 0);
		sim_poll(s);
	}
}

/* a writer: periods of WMARK queued (the engine's au68_engine_write) */
static void sim_write(struct sim *s, int periods)
{
	u64 at = au68_pb_write_pos(&s->pb);
	int i, n = periods * PER * s->ratio;

	for (i = 0; i < n; i++)
		s->play[(at / 2 + i) % (AU68_PERIODS * PER * s->ratio)] = WMARK;
	s->pb.filled += n * 2;
}

static void test_live_plan(void)
{
	struct au68_live lv = { .src = -1 };

	/* a sync: the first period filled is cons + 3, from record period wr - 4 */
	CHECK_EQ(au68_live_plan(&lv, 5, 100, 200), 3);
	CHECK_EQ(lv.dst, 103);
	CHECK_EQ(lv.rpos, 200);
	CHECK_EQ(lv.resyncs, 1);
	CHECK_EQ(au68_live_delay(&lv, 100, 200), 7);
	lv.dst += 3;
	lv.rpos += 3;
	/* filled up to cons + 6: nothing more until cons moves */
	CHECK_EQ(au68_live_plan(&lv, 5, 100, 200), 0);
	CHECK_EQ(au68_live_plan(&lv, 5, 101, 201), 1);
	CHECK_EQ(au68_live_delay(&lv, 101, 201), 7);
	lv.dst++;
	lv.rpos++;
	/* behind the playing period (missed polls, a writer): both skip, same delay */
	CHECK_EQ(au68_live_plan(&lv, 5, 120, 220), 4);
	CHECK_EQ(lv.dst, 122);
	CHECK_EQ(lv.rpos, 219);
	CHECK_EQ(au68_live_delay(&lv, 120, 220), 7);
	CHECK_EQ(lv.resyncs, 1);
	/* the counters wrap */
	lv.src = 5;
	lv.dst = 0xFFFFFFFE;
	lv.rpos = 0xFFFFFFF6;
	CHECK_EQ(au68_live_plan(&lv, 5, 0xFFFFFFFB, 0xFFFFFFF6), 3);
	CHECK_EQ(lv.dst, 0xFFFFFFFE);
	CHECK_EQ(au68_live_delay(&lv, 0xFFFFFFFB, 0xFFFFFFF6), 7);
	lv.dst += 3;
	lv.rpos += 3;
	CHECK_EQ(lv.dst, 1);
	CHECK_EQ(au68_live_plan(&lv, 5, 0xFFFFFFFC, 0xFFFFFFF7), 1);
	CHECK_EQ(au68_live_delay(&lv, 0xFFFFFFFC, 0xFFFFFFF7), 7);
	CHECK_EQ(lv.resyncs, 1);
	/* a source period not recorded yet: resync */
	lv.dst = 106;
	lv.rpos = 210;
	CHECK_EQ(au68_live_plan(&lv, 5, 101, 207), 1);	/* record period 206 is complete */
	CHECK_EQ(au68_live_plan(&lv, 5, 101, 206), 0);	/* not yet: wait, 5 periods are ahead */
	CHECK_EQ(lv.resyncs, 1);
	lv.dst = 105;
	lv.rpos = 210;
	CHECK_EQ(au68_live_plan(&lv, 5, 101, 207), 1);	/* 1 of 2 there */
	CHECK_EQ(lv.resyncs, 1);
	lv.dst = 106;
	lv.rpos = 211;
	CHECK_EQ(au68_live_plan(&lv, 5, 103, 207), 0);	/* 3 ahead, still waiting */
	CHECK_EQ(au68_live_plan(&lv, 5, 104, 206), 3);	/* still missing when short: resync */
	CHECK_EQ(lv.resyncs, 2);
	CHECK_EQ(lv.dst, 107);
	CHECK_EQ(lv.rpos, 206);
	/* overwritten already (the record side ran 16 periods ahead): resync */
	lv.dst = 106;
	lv.rpos = 110;
	CHECK_EQ(au68_live_plan(&lv, 5, 101, 130), 3);
	CHECK_EQ(lv.resyncs, 3);
	/* another source: resync */
	lv.dst = 107;
	lv.rpos = 133;
	CHECK_EQ(au68_live_plan(&lv, 6, 101, 130), 3);
	CHECK_EQ(lv.src, 6);
	CHECK_EQ(lv.resyncs, 4);
}

/* the engine's count of what was played in live sound agrees with what the sim heard */
static void sim_counted(struct sim *s, unsigned int *pl, unsigned int *gp)
{
	CHECK_EQ(s->pb.lv.played - *pl, s->live);
	CHECK_EQ(s->pb.lv.gaps - *gp, s->silent);
	*pl = s->pb.lv.played;
	*gp = s->pb.lv.gaps;
}

static void test_dma_periods(void)
{
	const u64 per = 40000000;	/* 40 ms */

	CHECK_EQ(au68_dma_periods(1, per + per / 3, per), 1);	/* a poll on time */
	CHECK_EQ(au68_dma_periods(0, per / 4, per), 0);
	CHECK_EQ(au68_dma_periods(3, 0, per), 3);		/* no clock: the counter */
	CHECK_EQ(au68_dma_periods(5, 0, 0), 5);
	CHECK_EQ(au68_dma_periods(5, 21 * per, per), 21);	/* a ring and 5 */
	CHECK_EQ(au68_dma_periods(5, 23 * per, per), 21);	/* the clock a little off */
	CHECK_EQ(au68_dma_periods(0, 32 * per, per), 32);	/* two rings */
	CHECK_EQ(au68_dma_periods(15, 14 * per, per), 15);	/* within a ring: the counter */
	CHECK_EQ(au68_dma_periods(2, 50 * per + per / 2, per), 50);
}

static void test_live_time(int ratio)
{
	static struct sim s;
	unsigned int pl, gp;
	int seed;

	for (seed = 1; seed <= 20; seed++) {
		sim_init(&s, ratio, sim_rand(&s, PER) + 7 * seed, 13 * seed % PER, seed);
		/* playback mode: silence */
		sim_run(&s, 400, 0);
		CHECK(s.silent >= 9);
		CHECK_EQ(s.live + s.mixed, 0);
		/* live sound from channel 0: every period one record period, 6..8 periods late */
		s.mode = 0;
		s.src = 0;
		sim_stats(&s);
		pl = gp = 0;
		sim_run(&s, 320, 40);
		sim_counted(&s, &pl, &gp);
		CHECK(s.silent >= 3);			/* the resync's first periods */
		sim_stats(&s);
		sim_run(&s, 2000, 40);
		sim_counted(&s, &pl, &gp);
		CHECK(s.live >= 49);
		CHECK_EQ(s.silent + s.mixed + s.early + s.late, 0);
		CHECK_EQ(s.pb.lv.resyncs, 1);
		CHECK_EQ(s.pb.underrun, 0);
		if (s.early + s.late || s.mixed)
			fprintf(stderr, "ratio %d seed %d: delay %d..%d samples\n", ratio, seed, s.minp, s.maxp);
		/* a poll 100 ms late: a period or so of silence, the delay kept */
		s.t += 800;
		sim_stats(&s);
		sim_run(&s, 1000, 40);
		sim_counted(&s, &pl, &gp);
		CHECK(s.silent <= 2);
		CHECK_EQ(s.mixed + s.early + s.late, 0);
		CHECK_EQ(s.pb.lv.resyncs, 1);
		/*
		 * a guest starved 1.3 s (33 periods, past a ring): the DMA went
		 * round twice over what the ring held, which the counts say;
		 * then live sound goes on, as late as before
		 */
		sim_stats(&s);
		s.t += 33 * PER;
		sim_poll(&s);
		sim_counted(&s, &pl, &gp);
		CHECK(s.pb.stall >= 33);
		CHECK(s.live > 0 && s.silent > 0);
		sim_run(&s, 200, 40);		/* settling: not counted here */
		pl = s.pb.lv.played;
		gp = s.pb.lv.gaps;
		sim_stats(&s);
		sim_run(&s, 1000, 40);
		sim_counted(&s, &pl, &gp);
		CHECK_EQ(s.silent + s.mixed + s.early + s.late, 0);
		/* a writer: its 8 periods replace live sound (nothing mixed), then
		 * it runs dry (an underrun) and live sound resumes, as late as before */
		sim_stats(&s);
		sim_write(&s, 8);
		CHECK_EQ(s.pb.owner, 1);
		sim_run(&s, 200, 40);
		CHECK_EQ(s.pb.owner, 1);
		sim_run(&s, 1000, 40);
		CHECK_EQ(s.pb.owner, 0);
		CHECK_EQ(s.pb.underrun, 1);
		CHECK_EQ(s.writer, 8);
		CHECK_EQ(s.mixed + s.early + s.late, 0);
		CHECK(s.live >= 15);
		CHECK(s.silent <= 2);
		/* the writer's periods not counted, nor the live ones it kept ahead of it */
		CHECK(s.live - (int)(s.pb.lv.played - pl) >= 0 &&
		      s.live - (int)(s.pb.lv.played - pl) <= AU68_TX_LEAD);
		CHECK_EQ(s.pb.lv.gaps - gp, s.silent);
		pl = s.pb.lv.played;
		gp = s.pb.lv.gaps;
		CHECK_EQ(s.pb.lv.resyncs, 1);
		/* PB_OWNER 1 without data: live sound stops, back after N / 4 periods */
		sim_stats(&s);
		au68_pb_own(&s.pb, 1);
		sim_run(&s, 120, 0);
		CHECK_EQ(s.pb.owner, 1);
		sim_run(&s, 200, 0);
		CHECK_EQ(s.pb.owner, 0);
		CHECK_EQ(s.pb.underrun, 2);
		/* another source: a resync, channel 1's periods, the same delay */
		s.src = 1;
		sim_run(&s, 320, 40);
		sim_stats(&s);
		sim_run(&s, 1000, 40);
		CHECK_EQ(s.pb.lv.resyncs, 2);
		CHECK(s.live >= 24);
		CHECK_EQ(s.silent + s.mixed + s.early + s.late, 0);
		/* playback mode again: the ring zeroed at the next poll */
		s.mode = 1;
		sim_run(&s, 10, 0);
		CHECK_EQ(s.pb.lv.src, -1);
		sim_stats(&s);
		sim_run(&s, 1000, 40);
		CHECK_EQ(s.live + s.mixed + s.writer, 0);
		CHECK(s.silent >= 24);
		/* a source that does not fit the device (another period size): silence */
		s.mode = 0;
		s.pb.ratio = ratio + 1;
		sim_run(&s, 400, 0);
		CHECK_EQ(s.pb.lv.src, -1);
		CHECK_EQ(s.pb.lv.resyncs, 2);
		s.pb.ratio = ratio;
		free(s.play);
	}
}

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
	CHECK_EQ(au68_ssp_cr3(16, 1), 0x18F00);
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
	{
		/* the HDMI SSP: stereo on the wire, each sample left and right */
		short in[2] = { 600, -600 }, out[24], prev = 0;
		struct au68_pb p;
		struct au68_src src = { NULL, 640, 0 };
		static short ring[AU68_PERIODS * 640 * 6 * 2 / 2];
		int i;

		CHECK_EQ(au68_tx_wire_ch(6, 0), 2);
		CHECK_EQ(au68_tx_wire_ch(6, 1), 1);
		CHECK_EQ(au68_tx_wire_ch(1, 0), 1);
		CHECK_EQ(au68_ssp_cr0(1, 2), 0x312C);	/* master stereo */
		CHECK_EQ(au68_ssp_cr0(1, 1), 0x3128);	/* master mono (the vendor's) */
		CHECK_EQ(au68_ssp_cr3(16, 1), 0x18F00);	/* one TX sample a frame */
		CHECK_EQ(au68_ssp_cr3(16, 2), 0x08F00);	/* two: left, right */
		/* CR1 for SSP6 (16-bit, 48 kHz, BCLK 3.072 MHz, SSPCLK 12.288 MHz): unchanged */
		CHECK_EQ(au68_ssp_cr1(1, 16, 2, 48000, 3072000, 12288000),
			 au68_ssp_cr1(1, 16, 1, 48000, 3072000, 12288000));
		CHECK_EQ(au68_ssp_cr1(1, 16, 2, 48000, 3072000, 12288000), 0x100F0001);
		CHECK_EQ(au68_expand(in, 2, 6, 2, &prev, out), 24);
		for (i = 0; i < 12; i++)
			CHECK_EQ(out[2 * i], out[2 * i + 1]);
		CHECK_EQ(out[0], 100);
		CHECK_EQ(out[10], 600);
		CHECK_EQ(out[23], -600);
		prev = 0;
		CHECK_EQ(au68_expand(in, 2, 1, 2, &prev, out), 4);
		CHECK(out[0] == 600 && out[1] == 600 && out[2] == -600 && out[3] == -600);
		/* a mono x1 expand is a copy; x6 mono is au68_upsample() */
		prev = 0;
		CHECK_EQ(au68_expand(in, 2, 1, 1, &prev, out), 2);
		CHECK(out[0] == 600 && out[1] == -600);
		/* live sound: an 8 kHz period feeds a stereo x6 device's period */
		au68_pb_init(&p, ring, 640 * 6 * 2, 6, 2);
		src.ring = ring;
		CHECK(au68_live_src_ok(&p, &src));
		au68_pb_init(&p, ring, 640 * 6, 6, 1);
		CHECK(au68_live_src_ok(&p, &src));
		au68_pb_init(&p, ring, 640 * 6 * 2, 6, 1);
		CHECK(!au68_live_src_ok(&p, &src));
	}
	test_live_plan();
	test_dma_periods();
	test_live_time(1);		/* SSP1 at 8 kHz */
	test_live_time(6);		/* SSP6 (HDMI), x6 */
	TEST_DONE();
}
