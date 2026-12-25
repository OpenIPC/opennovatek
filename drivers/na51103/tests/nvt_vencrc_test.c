// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_nvt_vencrc's rate control: the quantiser model, then
 * whole streams against a simulated encoder whose pictures take
 * complexity / Qstep(QP) bits, with noise and scene changes.
 */
#include "host.h"
#include "../nvt_vencrc/vencrc_core.c"

/* ---- a simulated encoder ---- */

static unsigned int lcg = 12345;

static int noise_pct(int range)		/* -range..range */
{
	lcg = lcg * 1103515245u + 12345u;
	return (int)((lcg >> 16) % (2 * range + 1)) - range;
}

struct sim {
	H26XEncRC rc;
	long long cplx[RC_LEVELS];	/* true complexity: bits * Qstep (Q8) */
	int noise;			/* % */
	unsigned int motion;		/* motion ratio reported */
	unsigned int kp_period;
	unsigned int frame;
	/* results */
	long long bits[RC_LEVELS];
	unsigned int n[RC_LEVELS];
	int min_qp[RC_LEVELS], max_qp[RC_LEVELS];
	int last_qp;
	unsigned int last_level;
	long long last_bits;
	unsigned int buf_room;		/* bytes, for uiMaxFrameByte */
};

static void sim_init(struct sim *s, const H26XEncRCParam *p, long long cp)
{
	int i;

	memset(s, 0, sizeof(*s));
	CHECK_EQ(vencrc_init(&s->rc, p), 0);
	s->cplx[RC_LEVEL_P] = cp;
	s->cplx[RC_LEVEL_KP] = cp * 2;
	s->cplx[RC_LEVEL_I] = cp * 5;
	s->noise = 10;
	s->motion = 50;
	s->kp_period = p->uiKeyPPeriod;
	for (i = 0; i < RC_LEVELS; i++) {
		s->min_qp[i] = 99;
		s->max_qp[i] = -1;
	}
}

/* one picture; returns its bits */
static long long sim_frame(struct sim *s)
{
	H26XEncRCPreparePic pic;
	H26XEncRCUpdatePic up;
	unsigned int gop = s->rc.param.uiGOP, pos = s->frame % gop;
	int qp, level;
	long long bits;

	memset(&pic, 0, sizeof(pic));
	memset(&up, 0, sizeof(up));
	pic.ucPicType = pos ? RC_P_SLICE : RC_IDR_SLICE;
	pic.uiLTRFrame = pos && s->kp_period && pos % s->kp_period == 0;
	pic.uiMaxFrameByte = s->buf_room;
	qp = vencrc_prepare(&s->rc, &pic);
	level = pic.uiFrameLevel;
	CHECK(qp >= 0 && qp <= 51);
	bits = s->cplx[level] / vencrc_qstep(qp);
	bits += bits * noise_pct(s->noise) / 100;
	if (bits < 64)
		bits = 64;
	up.ucPicType = pic.ucPicType;
	up.uiFrameSize = (unsigned int)((bits + 7) / 8);
	up.uiMotionRatio = s->motion;
	CHECK_EQ(vencrc_update(&s->rc, &up), 0);

	s->bits[level] += bits;
	s->n[level]++;
	if (qp < s->min_qp[level])
		s->min_qp[level] = qp;
	if (qp > s->max_qp[level])
		s->max_qp[level] = qp;
	s->last_qp = qp;
	s->last_level = level;
	s->last_bits = bits;
	s->frame++;
	return bits;
}

/* bits a second over the next 'seconds' seconds */
static long long sim_rate(struct sim *s, unsigned int fps, unsigned int seconds)
{
	long long sum = 0;
	unsigned int i;

	for (i = 0; i < fps * seconds; i++)
		sum += sim_frame(s);
	return sum / seconds;
}

static void sim_reset_stats(struct sim *s)
{
	int i;

	for (i = 0; i < RC_LEVELS; i++) {
		s->bits[i] = 0;
		s->n[i] = 0;
		s->min_qp[i] = 99;
		s->max_qp[i] = -1;
	}
}

static H26XEncRCParam base_param(unsigned int mode)
{
	H26XEncRCParam p;

	memset(&p, 0, sizeof(p));
	p.uiEncId = 3;
	p.uiCodecType = H26X_RC_CODEC_H264;
	p.uiRCMode = mode;
	p.uiPicSize = 1920 * 1080;
	p.uiInitIQp = 26;
	p.uiMinIQp = 10;
	p.uiMaxIQp = 51;
	p.uiInitPQp = 26;
	p.uiMinPQp = 10;
	p.uiMaxPQp = 51;
	p.uiBitRate = 2000000;
	p.uiFrameRateBase = 25;
	p.uiFrameRateIncr = 1;
	p.uiGOP = 50;
	p.uiStaticTime = 2;
	return p;
}

/*
 * A busy scene: a P picture takes 8 kbit at QP 30 (Qstep 20.0, 5120 in
 * Q8); the 75 kbit a P picture gets of 2 Mbit/s at 25 fps, GOP 50, at
 * about QP 11.
 */
#define CPLX_MEDIUM	(16000LL * 2560)

static int within(long long v, long long ref, int pct)
{
	long long d = v - ref;

	if (d < 0)
		d = -d;
	return d * 100 <= ref * pct;
}

/* ---- tests ---- */

static void test_qstep(void)
{
	int qp;

	CHECK_EQ(vencrc_qstep(4), 256);		/* 1.0 */
	CHECK_EQ(vencrc_qstep(10), 512);	/* 2.0 */
	CHECK_EQ(vencrc_qstep(0), 160);		/* 0.625 */
	CHECK_EQ(vencrc_qstep(51), 224 << 8);	/* 224.0 */
	CHECK_EQ(vencrc_qstep(-3), 160);
	CHECK_EQ(vencrc_qstep(60), 224 << 8);
	for (qp = 1; qp <= 51; qp++)
		CHECK(vencrc_qstep(qp) > vencrc_qstep(qp - 1));
	for (qp = 6; qp <= 51; qp++)
		CHECK_EQ(vencrc_qstep(qp), 2 * vencrc_qstep(qp - 6));
}

static void test_qp_for_bits(void)
{
	long long c = CPLX_MEDIUM * 7;
	int qp;

	/* every QP's own prediction maps back to it */
	for (qp = 0; qp <= 51; qp++)
		CHECK_EQ(vencrc_qp_for_bits(c, c / vencrc_qstep(qp)), qp);
	/* more bits, lower QP; nothing, the top */
	CHECK(vencrc_qp_for_bits(c, 100000) < vencrc_qp_for_bits(c, 10000));
	CHECK_EQ(vencrc_qp_for_bits(c, 0), 51);
	CHECK_EQ(vencrc_qp_for_bits(c, -5), 51);
	CHECK_EQ(vencrc_qp_for_bits(c, 1LL << 40), 0);
	CHECK_EQ(vencrc_qp_for_bits(1, 1), 0);
}

static void test_init_checks(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	H26XEncRC rc;

	p.uiRCMode = 0;
	CHECK(vencrc_init(&rc, &p) < 0);
	p.uiRCMode = H26X_RC_NOT_SUPPORT;
	CHECK(vencrc_init(&rc, &p) < 0);
	CHECK(vencrc_init(NULL, &p) < 0);

	/* what the vendor forces: 30 fps, GOP = frame rate, 2 Mbit/s, QP 15..51 */
	p = base_param(H26X_RC_CBR);
	p.uiFrameRateBase = 0;
	p.uiGOP = 0;
	p.uiBitRate = 0;
	p.uiMinPQp = 40;
	p.uiMaxPQp = 20;
	CHECK_EQ(vencrc_init(&rc, &p), 0);
	CHECK_EQ(rc.param.uiFrameRateBase, 30);
	CHECK_EQ(rc.param.uiFrameRateIncr, 1);
	CHECK_EQ(rc.param.uiGOP, 30);
	CHECK_EQ(rc.param.uiBitRate, 2 * 1024 * 1024);
	CHECK_EQ(rc.param.uiMinPQp, 15);
	CHECK_EQ(rc.param.uiMaxPQp, 51);
	/* max 0 is "no limit"; init QP inside the range */
	p = base_param(H26X_RC_CBR);
	p.uiMaxIQp = 0;
	p.uiMinIQp = 20;
	p.uiInitIQp = 5;
	CHECK_EQ(vencrc_init(&rc, &p), 0);
	CHECK_EQ(rc.param.uiMaxIQp, 51);
	CHECK_EQ(rc.param.uiInitIQp, 20);
	/* 30000/1001 fps */
	p = base_param(H26X_RC_CBR);
	p.uiFrameRateBase = 30000;
	p.uiFrameRateIncr = 1001;
	p.uiGOP = 0;
	CHECK_EQ(vencrc_init(&rc, &p), 0);
	CHECK_EQ(rc.param.uiGOP, 30);
	CHECK(within(rc.frame_bits >> 8, 2000000LL * 1001 / 30000, 1));
	/* the state is invalid until init: prepare gives a sane QP */
	memset(&rc, 0, sizeof(rc));
	{
		H26XEncRCPreparePic pic;
		H26XEncRCUpdatePic up;

		memset(&pic, 0, sizeof(pic));
		memset(&up, 0, sizeof(up));
		CHECK_EQ(vencrc_prepare(&rc, &pic), 26);
		CHECK(vencrc_update(&rc, &up) < 0);
	}
}

static void test_cbr_converges(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	struct sim s;
	long long rate;
	int i;

	sim_init(&s, &p, CPLX_MEDIUM);
	/* the first picture is I at the initial QP */
	sim_frame(&s);
	CHECK_EQ(s.last_level, RC_LEVEL_I);
	CHECK_EQ(s.last_qp, 26);
	sim_rate(&s, 25, 9);	/* warm up */
	sim_reset_stats(&s);
	rate = sim_rate(&s, 25, 20);
	CHECK(within(rate, 2000000, 5));
	/* each further second stays near the rate */
	for (i = 0; i < 10; i++)
		CHECK(within(sim_rate(&s, 25, 2), 2000000, 15));
	/* the module's own measurement agrees */
	CHECK(within(s.rc.measured_rate, 2000000, 25));
	/* I pictures are bigger than P, QPs within range */
	CHECK(s.bits[RC_LEVEL_I] / s.n[RC_LEVEL_I] > 2 * s.bits[RC_LEVEL_P] / s.n[RC_LEVEL_P]);
	CHECK(s.min_qp[RC_LEVEL_P] >= 10 && s.max_qp[RC_LEVEL_P] <= 51);
	CHECK(s.max_qp[RC_LEVEL_P] - s.min_qp[RC_LEVEL_P] <= 8);	/* steady scene, steady QP */
	CHECK_EQ(s.n[RC_LEVEL_KP], 0);
}

static void test_cbr_rates(void)
{
	static const unsigned int rates[] = { 128000, 512000, 1000000, 4000000, 8000000 };
	H26XEncRCParam p;
	struct sim s;
	unsigned int i;

	for (i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		p = base_param(H26X_RC_CBR);
		p.uiBitRate = rates[i];
		p.uiMinIQp = p.uiMinPQp = 1;
		sim_init(&s, &p, CPLX_MEDIUM * 4);
		sim_rate(&s, 25, 10);
		CHECK(within(sim_rate(&s, 25, 20), rates[i], 6));
	}
}

static void test_cbr_scene_change(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	struct sim s;
	int before, i;

	p.uiMinIQp = p.uiMinPQp = 1;
	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 10);
	before = s.last_qp;
	/* the scene gets four times as busy */
	for (i = 0; i < RC_LEVELS; i++)
		s.cplx[i] *= 4;
	sim_rate(&s, 25, 3);
	CHECK(s.last_qp >= before + 9);		/* 4x bits is 12 QP; most of it within 3 s */
	CHECK(within(sim_rate(&s, 25, 20), 2000000, 6));
	/* and calm again */
	for (i = 0; i < RC_LEVELS; i++)
		s.cplx[i] /= 8;
	sim_rate(&s, 25, 4);
	CHECK(within(sim_rate(&s, 25, 20), 2000000, 6));
}

static void test_cbr_qp_limits(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	struct sim s;

	/* too few bits for the scene with QP at most 30: QP stays at 30 */
	p.uiMaxPQp = 30;
	p.uiMaxIQp = 30;
	p.uiBitRate = 200000;
	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 5);
	sim_reset_stats(&s);
	sim_rate(&s, 25, 10);
	CHECK_EQ(s.max_qp[RC_LEVEL_P], 30);
	CHECK_EQ(s.max_qp[RC_LEVEL_I], 30);
	/* plenty of bits with QP at least 35 */
	p = base_param(H26X_RC_CBR);
	p.uiMinPQp = 35;
	p.uiMinIQp = 35;
	p.uiBitRate = 50000000;
	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 5);
	sim_reset_stats(&s);
	sim_rate(&s, 25, 5);
	CHECK_EQ(s.min_qp[RC_LEVEL_P], 35);
	CHECK_EQ(s.min_qp[RC_LEVEL_I], 35);
}

static void test_qp_step(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	struct sim s;
	int prev, i;

	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 4);
	for (i = 0; i < RC_LEVELS; i++)
		s.cplx[i] *= 64;		/* a huge jump */
	prev = s.rc.last_qp[RC_LEVEL_P];
	sim_frame(&s);
	if (s.last_level == RC_LEVEL_P)
		CHECK(s.last_qp - prev <= vencrc_tune.qp_step_p);
	for (i = 0; i < 200; i++) {
		prev = s.rc.last_qp[RC_LEVEL_P];
		sim_frame(&s);
		if (s.last_level == RC_LEVEL_P && s.rc.coded[RC_LEVEL_P] > 1)
			CHECK(s.last_qp - prev <= vencrc_tune.qp_step_p &&
			      prev - s.last_qp <= vencrc_tune.qp_step_p);
	}
}

static void test_vbr(void)
{
	H26XEncRCParam p = base_param(H26X_RC_VBR);
	struct sim s;
	long long rate;

	/* an easy scene: VBR stays at its initial QP, below the rate */
	p.uiInitPQp = 30;
	p.uiInitIQp = 28;
	sim_init(&s, &p, CPLX_MEDIUM / 8);
	sim_rate(&s, 25, 5);
	sim_reset_stats(&s);
	rate = sim_rate(&s, 25, 10);
	CHECK(rate < 2000000 * 80 / 100);
	CHECK_EQ(s.min_qp[RC_LEVEL_P], 30);
	CHECK_EQ(s.max_qp[RC_LEVEL_P], 30);
	CHECK_EQ(s.min_qp[RC_LEVEL_I], 28);
	/* a hard one: it holds the rate */
	sim_init(&s, &p, CPLX_MEDIUM * 32);
	sim_rate(&s, 25, 10);
	sim_reset_stats(&s);
	rate = sim_rate(&s, 25, 20);
	CHECK(rate <= 2000000 * 105 / 100);
	CHECK(rate >= 2000000 * 85 / 100);
	CHECK(s.min_qp[RC_LEVEL_P] > 30);
	/* saved bits are not banked: after the easy part it does not overshoot */
	sim_init(&s, &p, CPLX_MEDIUM / 8);
	sim_rate(&s, 25, 20);
	s.cplx[RC_LEVEL_P] *= 64;
	s.cplx[RC_LEVEL_I] *= 64;
	sim_rate(&s, 25, 3);
	CHECK(sim_rate(&s, 25, 10) <= 2000000 * 106 / 100);
	/* change_pos: it keeps to that share of the rate */
	p.uiChangePos = 50;
	sim_init(&s, &p, CPLX_MEDIUM * 32);
	sim_rate(&s, 25, 10);
	CHECK(within(sim_rate(&s, 25, 20), 1000000, 8));
}

static void test_fixqp(void)
{
	H26XEncRCParam p = base_param(H26X_RC_FixQp);
	struct sim s;

	p.uiFixIQp = 22;
	p.uiFixPQp = 33;
	p.uiBitRate = 0;
	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 4);
	CHECK_EQ(s.min_qp[RC_LEVEL_I], 22);
	CHECK_EQ(s.max_qp[RC_LEVEL_I], 22);
	CHECK_EQ(s.min_qp[RC_LEVEL_P], 33);
	CHECK_EQ(s.max_qp[RC_LEVEL_P], 33);
	CHECK_EQ(s.rc.buffer, 0);
	p.uiFixPQp = 70;
	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 1);
	CHECK_EQ(s.max_qp[RC_LEVEL_P], 51);
}

static void test_evbr(void)
{
	H26XEncRCParam p = base_param(H26X_RC_EVBR);
	H26XEncRCPreparePic pic;
	H26XEncRCInitInfo info;
	struct sim s;
	int i;

	p.uiKeyPPeriod = 10;
	p.uiStillFrameCnd = 20;
	p.uiMotionRatioThd = 30;
	p.uiIPsnrCnd = 28;
	p.uiPPsnrCnd = 36;
	p.uiKeyPPsnrCnd = 30;
	p.iMotionAQStrength = -6;
	sim_init(&s, &p, CPLX_MEDIUM);
	sim_rate(&s, 25, 4);
	CHECK(s.n[RC_LEVEL_KP] > 0);
	CHECK_EQ(s.rc.still, 0);
	/* the scene goes still */
	s.motion = 5;
	for (i = 0; i < 19; i++)
		sim_frame(&s);
	CHECK_EQ(s.rc.still, 0);
	sim_frame(&s);
	CHECK_EQ(s.rc.still, 1);
	sim_reset_stats(&s);
	sim_rate(&s, 25, 4);
	CHECK_EQ(s.min_qp[RC_LEVEL_P], 36);
	CHECK_EQ(s.max_qp[RC_LEVEL_P], 36);
	CHECK_EQ(s.max_qp[RC_LEVEL_KP], 30);
	CHECK_EQ(s.max_qp[RC_LEVEL_I], 28);
	memset(&pic, 0, sizeof(pic));
	pic.ucPicType = RC_P_SLICE;
	vencrc_prepare(&s.rc, &pic);
	CHECK_EQ((int)pic.uiMotionAQStr, -6);
	vencrc_info(&s.rc, &info);
	CHECK_EQ(info.evbr_state_char, 's');
	CHECK_EQ(info.kp_period, 10);
	/* one moving picture brings motion back */
	s.motion = 60;
	sim_frame(&s);
	CHECK_EQ(s.rc.still, 0);
	vencrc_info(&s.rc, &info);
	CHECK_EQ(info.evbr_state_char, 'm');
	/* starting in still state */
	p.uiEVBRState = 1;
	sim_init(&s, &p, CPLX_MEDIUM);
	s.motion = 5;
	sim_frame(&s);
	CHECK_EQ(s.last_qp, 28);
	/* in motion it holds the rate like VBR */
	p.uiEVBRState = 0;
	sim_init(&s, &p, CPLX_MEDIUM * 8);
	sim_rate(&s, 25, 10);
	CHECK(sim_rate(&s, 25, 20) <= 2000000 * 106 / 100);
}

static void test_max_frame(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	struct sim s;
	int i;
	long long worst = 0;

	/* I pictures would want ~200 kbit; cap them at 12 kbyte */
	p.uiMaxFrameSize = 12000;
	p.uiBitRate = 4000000;
	sim_init(&s, &p, CPLX_MEDIUM);
	s.noise = 0;
	sim_rate(&s, 25, 3);
	for (i = 0; i < 25 * 6; i++) {
		sim_frame(&s);
		if (s.last_level == RC_LEVEL_I && s.last_bits > worst)
			worst = s.last_bits;
	}
	CHECK(worst > 0 && worst <= 12000 * 8);
	/* the bitstream buffer room counts the same way, with 1/8 spare */
	p.uiMaxFrameSize = 0;
	sim_init(&s, &p, CPLX_MEDIUM);
	s.noise = 0;
	s.buf_room = 8000;
	sim_rate(&s, 25, 3);
	worst = 0;
	for (i = 0; i < 25 * 6; i++) {
		sim_frame(&s);
		if (s.last_bits > worst)
			worst = s.last_bits;
	}
	CHECK(worst <= 8000 * 7);
}

static void test_ip_weight(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	struct sim a, b;

	p.iIPWeight = -50;
	sim_init(&a, &p, CPLX_MEDIUM);
	p.iIPWeight = 100;
	sim_init(&b, &p, CPLX_MEDIUM);
	sim_rate(&a, 25, 10);
	sim_rate(&b, 25, 10);
	sim_reset_stats(&a);
	sim_reset_stats(&b);
	sim_rate(&a, 25, 20);
	sim_rate(&b, 25, 20);
	/* a heavier I weight gives I pictures more of the budget */
	CHECK(b.bits[RC_LEVEL_I] / b.n[RC_LEVEL_I] > a.bits[RC_LEVEL_I] / a.n[RC_LEVEL_I]);
	CHECK(b.rc.weight[RC_LEVEL_I] == 2 * vencrc_tune.i_ratio);
	CHECK(a.rc.weight[RC_LEVEL_I] == vencrc_tune.i_ratio / 2);
}

static void test_log_and_info(void)
{
	H26XEncRCParam p = base_param(H26X_RC_CBR);
	H26XEncRCInitInfo info;
	H26XEncRCLog *log;
	uintptr_t addr = 0;
	struct sim s;

	sim_init(&s, &p, CPLX_MEDIUM);
	sim_frame(&s);
	sim_frame(&s);
	CHECK_EQ(vencrc_get_log(&s.rc, &addr), sizeof(H26XEncRCLog));
	log = (H26XEncRCLog *)addr;
	CHECK_EQ(log->frame, 2);
	CHECK_EQ(log->level, RC_LEVEL_P);
	CHECK_EQ(log->qp, s.last_qp);
	CHECK_EQ(log->actual_bits, (s.last_bits + 7) / 8 * 8);
	vencrc_info(&s.rc, &info);
	CHECK_EQ(info.rc_mode, H26X_RC_CBR);
	CHECK_EQ(info.gop, 50);
	CHECK_EQ(info.gop_bitrate, 4000000);
	CHECK_EQ(info.smooth_win_size, 50);
	CHECK_EQ(info.active_qp, s.last_qp);
	CHECK(!strcmp(vencrc_mode_name(H26X_RC_EVBR), "EVBR"));
	CHECK(!strcmp(vencrc_mode_name(99), "?"));
}

static void test_tune(void)
{
	int old = vencrc_tune.qp_step_p;

	CHECK_EQ(vencrc_set_tune("qp_step_p", 5), 0);
	CHECK_EQ(vencrc_tune.qp_step_p, 5);
	CHECK_EQ(vencrc_set_tune("qp_step_p", 0), -2);
	CHECK_EQ(vencrc_set_tune("nothing", 1), -1);
	CHECK_EQ(vencrc_set_tune("dbg_chn", -1), 0);
	vencrc_tune.qp_step_p = old;
}

int main(void)
{
	test_qstep();
	test_qp_for_bits();
	test_init_checks();
	test_cbr_converges();
	test_cbr_rates();
	test_cbr_scene_change();
	test_cbr_qp_limits();
	test_qp_step();
	test_vbr();
	test_fixqp();
	test_evbr();
	test_max_frame();
	test_ip_weight();
	test_log_and_info();
	test_tune();
	TEST_DONE();
}
