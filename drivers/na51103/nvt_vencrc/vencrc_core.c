// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_vencrc: H.26x rate control (CBR, VBR, fixed QP, EVBR).
 *
 * This is not the vendor's algorithm (an HM-style R-lambda model in a
 * closed object in every Novatek SDK); it is a plain model-based rate
 * control written for this module, described in README.md:
 *
 * - each picture level (I, key P, P) has a complexity estimate C =
 *   bits * Qstep(QP), learnt from the pictures coded; a picture's QP is
 *   the one whose Qstep makes C / Qstep meet its target;
 * - the target splits the bit rate over the group of pictures by level
 *   weights (I and key P relative to P, from ip_weight / kp_weight), and
 *   a virtual buffer (bits spent minus budget) is paid back over the
 *   smoothing window (static_time seconds, at least one GOP);
 * - QP moves at most qp_step a picture within a level, stays inside the
 *   level's [min, max], and rises further while the prediction exceeds the
 *   largest frame size / the bitstream buffer.
 *
 * Integer arithmetic only: it runs in the encoder's interrupt path.
 */
#ifdef HOST_TEST
#define rc_div64(a, b)	((long long)(a) / (long long)(b))
#else
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/math64.h>
#define rc_div64(a, b)	div64_s64((a), (b))
#endif

#include "vencrc_core.h"

struct vencrc_tune vencrc_tune = {
	.qp_step_p = 3,
	.qp_step_i = 6,
	.i_ratio = 64,		/* an I picture is 4 P pictures */
	.kp_ratio = 32,		/* a key P picture is 2 */
	.min_target = 2,	/* 1/8 of the average */
	.dbg_chn = -1,
};

const struct vencrc_tune_desc vencrc_tune_desc[] = {
	{ "qp_step_p", &vencrc_tune.qp_step_p, 1, 51, "largest QP change between P pictures" },
	{ "qp_step_i", &vencrc_tune.qp_step_i, 1, 51, "largest QP change between I pictures" },
	{ "i_ratio", &vencrc_tune.i_ratio, 16, 1024, "I picture size against P, x16, at ip_weight 0" },
	{ "kp_ratio", &vencrc_tune.kp_ratio, 16, 1024, "key P picture size against P, x16, at kp_weight 0" },
	{ "min_target", &vencrc_tune.min_target, 1, 16, "smallest target, 1/16 of the average picture" },
	{ "dbg_chn", &vencrc_tune.dbg_chn, -1, 255, "channel whose pictures are logged (-1 none)" },
	{ NULL, NULL, 0, 0, NULL }
};

int vencrc_set_tune(const char *name, int val)
{
	const struct vencrc_tune_desc *d;

	for (d = vencrc_tune_desc; d->name; d++) {
		if (strcmp(d->name, name))
			continue;
		if (val < d->min || val > d->max)
			return -2;
		*d->val = val;
		return 0;
	}
	return -1;
}

static const char * const mode_names[] = {
	"NULL", "CBR", "VBR", "VBR2", "FixQP", "EVBR", "CVBR"
};

const char *vencrc_mode_name(unsigned int mode)
{
	return mode < H26X_RC_NOT_SUPPORT ? mode_names[mode] : "?";
}

/* H.264/H.265 quantiser step, Q8: 0.625 * 2^(qp / 6) */
unsigned int vencrc_qstep(int qp)
{
	static const unsigned int base[6] = { 160, 176, 208, 224, 256, 288 };

	if (qp < RC_QP_MIN)
		qp = RC_QP_MIN;
	if (qp > RC_QP_MAX)
		qp = RC_QP_MAX;
	return base[qp % 6] << (qp / 6);
}

/* the bits a picture of complexity c is predicted to take at qp */
static long long pred_bits(long long c, int qp)
{
	return rc_div64(c, vencrc_qstep(qp));
}

/*
 * The QP that brings a picture of complexity c (bits * Qstep, Q8) nearest
 * to bits: the first QP predicted not to exceed it, or the one below when
 * bits lies above the two predictions' geometric mean.
 */
int vencrc_qp_for_bits(long long c, long long bits)
{
	long long hi, lo;
	int qp;

	if (bits <= 0)
		return RC_QP_MAX;
	for (qp = RC_QP_MIN; qp <= RC_QP_MAX; qp++)
		if (pred_bits(c, qp) <= bits)
			break;
	if (qp > RC_QP_MAX)
		return RC_QP_MAX;
	if (qp == RC_QP_MIN)
		return RC_QP_MIN;
	hi = pred_bits(c, qp - 1);
	lo = pred_bits(c, qp);
	/* keep the products in range: bits of a picture are far below 2^31 */
	if (hi > 0x7fffffffLL || bits > 0x7fffffffLL)
		return qp;
	return bits * bits > hi * lo ? qp - 1 : qp;
}

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void fix_range(unsigned int *min, unsigned int *max)
{
	if (*max == 0 || *max > RC_QP_MAX)
		*max = RC_QP_MAX;
	if (*min > RC_QP_MAX)
		*min = RC_QP_MAX;
	if (*max < *min) {
		*min = 15;
		*max = RC_QP_MAX;
	}
}

static int weight(int ratio, int w)
{
	w = clampi(w, -100, 100);
	ratio = ratio * (100 + w) / 100;
	return ratio < 1 ? 1 : ratio;
}

int vencrc_init(H26XEncRC *rc, const H26XEncRCParam *param)
{
	H26XEncRCParam *p;
	unsigned int fps_round, win;
	int i;

	if (!rc || !param)
		return -1;
	memset(rc, 0, sizeof(*rc));
	rc->param = *param;
	p = &rc->param;
	rc->chn = p->uiEncId;

	if (p->uiRCMode < H26X_RC_CBR || p->uiRCMode >= H26X_RC_NOT_SUPPORT)
		return -1;
	if (!p->uiFrameRateBase || !p->uiFrameRateIncr ||
	    p->uiFrameRateBase / p->uiFrameRateIncr > 240) {
		p->uiFrameRateBase = 30;	/* as the vendor: force 30 fps */
		p->uiFrameRateIncr = 1;
	}
	rc->fps_base = p->uiFrameRateBase;
	rc->fps_incr = p->uiFrameRateIncr;
	fps_round = (p->uiFrameRateBase + p->uiFrameRateIncr / 2) / p->uiFrameRateIncr;
	if (!fps_round)
		fps_round = 1;
	if (!p->uiGOP)
		p->uiGOP = fps_round;		/* as the vendor: GOP = frame rate */
	fix_range(&p->uiMinIQp, &p->uiMaxIQp);
	fix_range(&p->uiMinPQp, &p->uiMaxPQp);
	p->uiInitIQp = clampi(p->uiInitIQp, p->uiMinIQp, p->uiMaxIQp);
	p->uiInitPQp = clampi(p->uiInitPQp, p->uiMinPQp, p->uiMaxPQp);
	if (p->uiRCMode == H26X_RC_FixQp) {
		p->uiFixIQp = clampi(p->uiFixIQp, RC_QP_MIN, RC_QP_MAX);
		p->uiFixPQp = clampi(p->uiFixPQp, RC_QP_MIN, RC_QP_MAX);
	} else if (!p->uiBitRate) {
		p->uiBitRate = 2 * 1024 * 1024;	/* as the vendor: 2 Mbit/s */
	}
	if (p->uiRCMode == H26X_RC_EVBR) {
		if (!p->uiStillFrameCnd)
			p->uiStillFrameCnd = 100;
		if (!p->uiMotionRatioThd)
			p->uiMotionRatioThd = 30;
		p->uiIPsnrCnd = clampi(p->uiIPsnrCnd, p->uiMinIQp, p->uiMaxIQp);
		p->uiPPsnrCnd = clampi(p->uiPPsnrCnd, p->uiMinPQp, p->uiMaxPQp);
		p->uiKeyPPsnrCnd = clampi(p->uiKeyPPsnrCnd, p->uiMinPQp, p->uiMaxPQp);
		rc->still = p->uiEVBRState == 1;
	}

	rc->bits_per_sec = p->uiBitRate;
	rc->frame_bits = rc_div64((long long)p->uiBitRate * 256 * p->uiFrameRateIncr,
				  p->uiFrameRateBase);
	/* VBR's change position: it keeps to that share of the bit rate */
	if (p->uiRCMode != H26X_RC_CBR && p->uiChangePos && p->uiChangePos < 100)
		rc->frame_bits = rc_div64(rc->frame_bits * p->uiChangePos, 100);
	rc->gop = p->uiGOP;
	rc->kp_period = p->uiKeyPPeriod;
	if (rc->kp_period >= rc->gop)
		rc->kp_period = 0;
	win = fps_round * (p->uiStaticTime ? p->uiStaticTime : 1);
	if (win < rc->gop)
		win = rc->gop;
	rc->buffer_size = rc->frame_bits * win;

	rc->weight[RC_LEVEL_P] = 16;
	rc->weight[RC_LEVEL_I] = weight(vencrc_tune.i_ratio, p->iIPWeight);
	rc->weight[RC_LEVEL_KP] = weight(vencrc_tune.kp_ratio, p->iKPWeight);
	for (i = 0; i < RC_LEVELS; i++)
		rc->last_qp[i] = i == RC_LEVEL_I ? p->uiInitIQp : p->uiInitPQp;
	rc->cur_level = RC_LEVEL_I;
	rc->cur_qp = p->uiInitIQp;
	rc->valid = 1;
	return 0;
}

/* the window the virtual buffer is paid back over, in pictures */
static long long window(const H26XEncRC *rc)
{
	return rc_div64(rc->buffer_size, rc->frame_bits ? rc->frame_bits : 1);
}

static long long target_bits(H26XEncRC *rc, int level)
{
	long long g = rc->gop, nkp = 0, avgw, t, min;

	if (rc->kp_period)
		nkp = rc_div64(g - 1, rc->kp_period);
	avgw = rc->weight[RC_LEVEL_I] + nkp * rc->weight[RC_LEVEL_KP] +
	       (g - 1 - nkp) * rc->weight[RC_LEVEL_P];
	/* Q8 bits: the level's share of the average picture */
	t = rc_div64(rc->frame_bits * rc->weight[level] * g, avgw);
	t -= rc_div64(rc->buffer, window(rc));
	min = rc_div64(rc->frame_bits * vencrc_tune.min_target, 16);
	if (t < min)
		t = min;
	return t >> 8;
}

int vencrc_prepare(H26XEncRC *rc, H26XEncRCPreparePic *pic)
{
	const H26XEncRCParam *p = &rc->param;
	int level, qp, min, max, step, init;
	long long t, limit = 0;

	if (!rc->valid)
		return 26;
	if (pic->ucPicType == RC_I_SLICE || pic->ucPicType == RC_IDR_SLICE)
		level = RC_LEVEL_I;
	else if (pic->uiLTRFrame)
		level = RC_LEVEL_KP;
	else
		level = RC_LEVEL_P;
	if (level == RC_LEVEL_I) {
		min = p->uiMinIQp;
		max = p->uiMaxIQp;
		init = p->uiInitIQp;
		step = vencrc_tune.qp_step_i;
	} else {
		min = p->uiMinPQp;
		max = p->uiMaxPQp;
		init = p->uiInitPQp;
		step = vencrc_tune.qp_step_p;
	}
	pic->uiFrameLevel = level;
	pic->uiMotionAQStr = 0;

	if (p->uiRCMode == H26X_RC_FixQp) {
		qp = level == RC_LEVEL_I ? p->uiFixIQp : p->uiFixPQp;
		t = rc->frame_bits >> 8;
		goto out;
	}
	t = target_bits(rc, level);
	if (p->uiRCMode == H26X_RC_EVBR && rc->still) {
		qp = level == RC_LEVEL_I ? p->uiIPsnrCnd :
		     level == RC_LEVEL_KP ? p->uiKeyPPsnrCnd : p->uiPPsnrCnd;
		pic->uiMotionAQStr = (unsigned int)p->iMotionAQStrength;
		goto out;
	}
	if (!rc->complexity[level]) {
		qp = rc->coded[level] ? rc->last_qp[level] : init;
	} else {
		qp = vencrc_qp_for_bits(rc->complexity[level], t);
		if (rc->coded[level])
			qp = clampi(qp, rc->last_qp[level] - step, rc->last_qp[level] + step);
	}
	/* VBR never codes better than its initial QP: below the rate it saves bits */
	if (p->uiRCMode != H26X_RC_CBR && qp < init)
		qp = init;
	qp = clampi(qp, min, max);

	/* the largest frame and the bitstream buffer */
	if (p->uiMaxFrameSize)
		limit = (long long)p->uiMaxFrameSize * 8;
	if (pic->uiMaxFrameByte && (!limit || (long long)pic->uiMaxFrameByte * 7 < limit))
		limit = (long long)pic->uiMaxFrameByte * 7;	/* 7/8 of its bits */
	if (limit && rc->complexity[level]) {
		while (qp < max && pred_bits(rc->complexity[level], qp) > limit)
			qp++;
		if (t > limit)
			t = limit;
	}
out:
	qp = clampi(qp, RC_QP_MIN, RC_QP_MAX);
	rc->cur_level = level;
	rc->cur_qp = qp;
	rc->cur_target = t > 0x7fffffffLL ? 0x7fffffffU : (unsigned int)t;
	pic->uiPredSize = rc->cur_target;
	return qp;
}

int vencrc_update(H26XEncRC *rc, H26XEncRCUpdatePic *upic)
{
	const H26XEncRCParam *p = &rc->param;
	long long bits, c, old;
	int level = rc->cur_level, qp;

	if (!rc->valid)
		return -1;
	bits = (long long)upic->uiFrameSize * 8;
	qp = upic->uiAvgQP ? (int)upic->uiAvgQP : rc->cur_qp;

	if (bits > 0 && !(p->uiRCMode == H26X_RC_EVBR && rc->still)) {
		c = bits * vencrc_qstep(qp);
		old = rc->complexity[level];
		/* follow a scene change at once, smooth otherwise */
		if (!old || c > 2 * old || 2 * c < old)
			rc->complexity[level] = c;
		else
			rc->complexity[level] = rc_div64(3 * old + c, 4);
	}
	rc->last_qp[level] = rc->cur_qp;
	rc->coded[level]++;

	if (p->uiRCMode != H26X_RC_FixQp) {
		rc->buffer += bits * 256 - rc->frame_bits;
		if (rc->buffer > 2 * rc->buffer_size)
			rc->buffer = 2 * rc->buffer_size;
		/*
		 * CBR makes up for saved bits later; VBR banks only an eighth of
		 * a window of them, so that a calm stretch does not buy a burst
		 */
		if (p->uiRCMode == H26X_RC_CBR) {
			if (rc->buffer < -rc->buffer_size)
				rc->buffer = -rc->buffer_size;
		} else if (rc->buffer < -rc->buffer_size / 8) {
			rc->buffer = -rc->buffer_size / 8;
		}
	}

	if (p->uiRCMode == H26X_RC_EVBR) {
		rc->motion_ratio = upic->uiMotionRatio;
		if (upic->uiMotionRatio < p->uiMotionRatioThd) {
			if (rc->still_cnt < p->uiStillFrameCnd)
				rc->still_cnt++;
			if (rc->still_cnt >= p->uiStillFrameCnd)
				rc->still = 1;
		} else {
			rc->still_cnt = 0;
			rc->still = 0;
		}
	}
	upic->bEVBRStillFlag = (unsigned char)rc->still;

	rc->frames++;
	rc->total_bits += bits;
	rc->win_bits += bits;
	rc->win_frames++;
	if ((unsigned long long)rc->win_frames * rc->fps_incr >= rc->fps_base) {
		rc->measured_rate = (unsigned int)rc_div64(rc->win_bits * rc->fps_base,
							   (long long)rc->win_frames * rc->fps_incr);
		rc->win_bits = 0;
		rc->win_frames = 0;
	}

	rc->log.frame = rc->frames;
	rc->log.level = level;
	rc->log.qp = rc->cur_qp;
	rc->log.target_bits = rc->cur_target;
	rc->log.actual_bits = bits > 0xffffffffLL ? 0xffffffffU : (unsigned int)bits;
	rc->log.buffer_bits = (int)(rc->buffer >> 8);
	return 0;
}

int vencrc_get_log(H26XEncRC *rc, uintptr_t *log_addr)
{
	if (log_addr)
		*log_addr = (uintptr_t)&rc->log;
	return sizeof(rc->log);
}

void vencrc_info(const H26XEncRC *rc, H26XEncRCInitInfo *info)
{
	const H26XEncRCParam *p = &rc->param;

	memset(info, 0, sizeof(*info));
	info->rc_mode = p->uiRCMode;
	info->gop = p->uiGOP;
	info->kp_period = rc->kp_period;
	info->framerate_base = p->uiFrameRateBase;
	info->framerate_incr = p->uiFrameRateIncr;
	info->gop_bitrate = rc_div64((long long)p->uiBitRate * p->uiGOP * p->uiFrameRateIncr,
				     p->uiFrameRateBase ? p->uiFrameRateBase : 1);
	if (p->uiRCMode == H26X_RC_FixQp) {
		info->init_i_qp = p->uiFixIQp;
		info->init_p_qp = p->uiFixPQp;
	} else {
		info->init_i_qp = p->uiInitIQp;
		info->init_p_qp = p->uiInitPQp;
	}
	info->min_i_qp = p->uiMinIQp;
	info->max_i_qp = p->uiMaxIQp;
	info->min_p_qp = p->uiMinPQp;
	info->max_p_qp = p->uiMaxPQp;
	info->smooth_win_size = (unsigned int)window(rc);
	info->ip_weight = p->iIPWeight;
	info->kp_weight = p->iKPWeight;
	info->still_i_qp = p->uiIPsnrCnd;
	info->still_kp_qp = p->uiKeyPPsnrCnd;
	info->still_p_qp = p->uiPPsnrCnd;
	info->motion_aq_str = p->iMotionAQStrength;
	info->change_pos = p->uiChangePos;
	info->br_tolerance = p->uiBRTolerance;
	info->active_qp = rc->cur_qp;
	info->max_frame_size = p->uiMaxFrameSize;
	info->evbr_state_char = rc->still ? 's' : 'm';
	info->motion_ratio = rc->motion_ratio;
}
