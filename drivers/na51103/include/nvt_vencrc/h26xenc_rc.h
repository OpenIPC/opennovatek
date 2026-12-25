/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.26x rate control: the interface between the encoder driver
 * (open_kdrv_venc) and the rate control module (open_nvt_vencrc).
 *
 * As on the vendor's NA51103 build: kdrv_venc exports rc_cb_init(), which
 * returns its table of four rate control callbacks; nvt_vencrc fills the
 * table when it loads and clears it when it unloads.  Until it is filled
 * the encoder has no rate control (it codes with the initial QPs).
 *
 * The parameter, prepare and update structures and their field names are
 * those of the Novatek NS02501 HDAL SDK (GPL, nvt_vdocdc/vrc/inc/
 * h26xenc_rc.h and h26xenc_rc_param.h); the rate control state
 * (H26XEncRC) is this implementation's own: the encoder keeps one per
 * channel and only hands it to the callbacks.  Plain C types, so the
 * header also builds on the host for the tests.
 */
#ifndef _NVT_VENCRC_H26XENC_RC_H_
#define _NVT_VENCRC_H26XENC_RC_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

typedef enum {
	RC_P_SLICE = 0,
	RC_B_SLICE = 1,
	RC_I_SLICE = 2,
	RC_IDR_SLICE = 3,
	RC_UNSET_SLICE_TYPE = 0xff,
} RC_SLICE_TYPE;

typedef enum {
	H26X_RC_CBR = 1,
	H26X_RC_VBR,
	H26X_RC_VBR2,		/* treated as VBR */
	H26X_RC_FixQp,
	H26X_RC_EVBR,
	H26X_RC_CVBR,		/* treated as VBR */
	H26X_RC_NOT_SUPPORT,
} H26X_RC_MODE;

/* the codec, uiCodecType */
#define H26X_RC_CODEC_H265	0
#define H26X_RC_CODEC_H264	1

typedef struct _H26XEncRCParam {
	unsigned int uiEncId;		/* channel, for /proc/vencrc/info */
	unsigned int uiCodecType;	/* H26X_RC_CODEC_* */
	unsigned int uiRCMode;		/* H26X_RC_MODE */
	unsigned int uiPicSize;		/* width * height */
	unsigned int uiInitIQp;
	unsigned int uiMinIQp;
	unsigned int uiMaxIQp;
	unsigned int uiInitPQp;
	unsigned int uiMinPQp;
	unsigned int uiMaxPQp;
	unsigned int uiBitRate;		/* bits per second */
	unsigned int uiFrameRateBase;
	unsigned int uiFrameRateIncr;	/* frame rate = base / incr */
	unsigned int uiGOP;
	unsigned int uiRowLevelRCEnable;
	unsigned int uiStaticTime;	/* seconds the rate is measured over (0: 1) */
	unsigned int uiChangePos;	/* VBR: % of the budget where control starts (0: 100) */
	unsigned int uiFixIQp;
	unsigned int uiFixPQp;
	unsigned int uiKeyPPeriod;	/* EVBR: key P frame period, 0 none */
	int iIPWeight;			/* -100..100: I frame size against P */
	int iKPWeight;			/* -100..100: key P frame size against P */
	int iP2Weight;
	int iP3Weight;
	int HP_period;
	unsigned int uiSvcBAMode;
	int iLTWeight;
	int iMotionAQStrength;		/* EVBR: motion AQ strength in still state */
	unsigned int uiStillFrameCnd;	/* EVBR: still frames before still state */
	unsigned int uiMotionRatioThd;	/* EVBR: motion ratio (%) below which a frame is still */
	unsigned int uiIPsnrCnd;	/* EVBR still state: I QP */
	unsigned int uiPPsnrCnd;	/* EVBR still state: P QP */
	unsigned int uiKeyPPsnrCnd;	/* EVBR still state: key P QP */
	unsigned int uiLTRInterval;
	unsigned int uiSVCLayer;
	unsigned int uiMinStillPercent;
	unsigned int uiMinStillIQp;
	unsigned int uiMaxFrameSize;	/* bytes, 0 none */
	unsigned int uiBRTolerance;
	unsigned int uiEVBRState;	/* 0 motion, 1 still, 2 keep */
	unsigned int uiMaxSTBitrate;
	unsigned int uiMinLTBitrate;
	unsigned int uiLTMeasurePeriod;
} H26XEncRCParam;

typedef struct _H26XEncRCPreparePic {
	RC_SLICE_TYPE ucPicType;	/* in: RC_I_SLICE / RC_IDR_SLICE / RC_P_SLICE */
	unsigned int uiPredSize;	/* out: the picture's target size, bits */
	unsigned int uiLTRFrame;	/* in: 1 for a key P (long-term reference) frame */
	unsigned int uiEncodeRatio;
	unsigned int uiMotionAQStr;	/* out: motion AQ strength for this picture */
	unsigned int uiSVCLayer;	/* in */
	unsigned int uiMaxFrameByte;	/* in: bitstream buffer room */
	unsigned int uiFrameLevel;	/* out: 0 I, 1 key P, 2 P */
	unsigned int uiAslog2;
	unsigned int uiSkipFrameTrigger;
	unsigned int uiSkipFrame;
	unsigned int uiDynamicFREnable;
	unsigned int uiDynamicFRMinFps;
	unsigned int uiDynamicGOPTrigger;
	unsigned int uiDynamicGOPEnable;
	unsigned int uiDynamicGOPMaxGOP;
} H26XEncRCPreparePic;

typedef struct _H26XEncRCUpdatePic {
	RC_SLICE_TYPE ucPicType;	/* in */
	unsigned int uiFrameSize;	/* in: bytes coded */
	unsigned int uiAvgQP;		/* in: the picture's average QP (0: the prepared one) */
	unsigned int uiYMSE[2];
	unsigned int uiMotionRatio;	/* in: % of blocks with motion */
	unsigned int uiUpdate;
	unsigned int uiRowRCEnable;
	int iMotionAQStr;
	unsigned char bEVBRStillFlag;	/* out: EVBR is in still state */
	unsigned int uiSkipNum;
	unsigned int uiInterNum;
} H26XEncRCUpdatePic;

/* /proc/vencrc/info, one line a channel */
typedef struct _H26XEncRCInitInfo {
	unsigned int rc_mode;
	unsigned int gop;
	unsigned int kp_period;
	unsigned int framerate_base;
	unsigned int framerate_incr;
	long long gop_bitrate;
	unsigned int init_i_qp;
	unsigned int min_i_qp;
	unsigned int max_i_qp;
	unsigned int init_p_qp;
	unsigned int min_p_qp;
	unsigned int max_p_qp;
	unsigned int smooth_win_size;
	int ip_weight;
	int kp_weight;
	unsigned int still_i_qp;
	unsigned int still_kp_qp;
	unsigned int still_p_qp;
	int motion_aq_str;
	unsigned int change_pos;
	unsigned int br_tolerance;
	int active_qp;
	unsigned int max_frame_size;
	int still_dqp;
	char evbr_state_char;		/* 'm' motion, 's' still */
	unsigned int motion_ratio;
} H26XEncRCInitInfo;

/* frame levels (H26XEncRCPreparePic.uiFrameLevel) */
#define RC_LEVEL_I		0
#define RC_LEVEL_KP		1
#define RC_LEVEL_P		2
#define RC_LEVELS		3

/* one picture's log (h26xEnc_RcGetLog) */
typedef struct _H26XEncRCLog {
	unsigned int frame;		/* pictures coded */
	unsigned int level;		/* RC_LEVEL_* */
	unsigned int qp;
	unsigned int target_bits;
	unsigned int actual_bits;
	int buffer_bits;		/* virtual buffer: bits above the budget */
} H26XEncRCLog;

/*
 * Rate control state, one per channel, kept by the encoder and only
 * touched by the callbacks.  Zero it before h26xEnc_RcInit.
 */
typedef struct _H26XEncRC {
	H26XEncRCParam param;
	int valid;
	unsigned int chn;
	/* rate */
	long long bits_per_sec;
	unsigned int fps_base, fps_incr;
	long long frame_bits;		/* average budget a picture, bits << 8 */
	long long buffer;		/* bits spent minus budget, << 8 */
	long long buffer_size;		/* window budget, bits << 8 */
	/* the group of pictures */
	unsigned int gop;
	unsigned int gop_pos;		/* pictures since the last I */
	unsigned int kp_period;
	unsigned int kp_pos;
	int weight[RC_LEVELS];		/* relative picture sizes, P = 16 */
	/* per level: the last QP and bits, the complexity estimate */
	int last_qp[RC_LEVELS];
	long long complexity[RC_LEVELS];	/* bits * qstep (Q8), 0 unknown */
	unsigned int coded[RC_LEVELS];
	/* the picture in flight */
	int cur_level;
	int cur_qp;
	unsigned int cur_target;
	/* EVBR */
	int still;
	unsigned int still_cnt;
	unsigned int motion_ratio;
	/* statistics */
	unsigned int frames;
	unsigned long long total_bits;
	long long win_bits;		/* bits of the last second, for /proc */
	unsigned int win_frames;
	unsigned int measured_rate;	/* bits per second over the last full second */
	H26XEncRCLog log;
} H26XEncRC;

typedef struct _rc_cb_ {
	int (*h26xEnc_RcInit)(H26XEncRC *pRc, H26XEncRCParam *pRCParam);
	/* returns the picture's QP */
	int (*h26xEnc_RcPreparePicture)(H26XEncRC *pRc, H26XEncRCPreparePic *pPic);
	int (*h26xEnc_RcUpdatePicture)(H26XEncRC *pRc, H26XEncRCUpdatePic *pUPic);
	/* points *log_addr at the last picture's H26XEncRCLog, returns its size */
	int (*h26xEnc_RcGetLog)(H26XEncRC *pRc, uintptr_t *log_addr);
} rc_cb;

#ifdef __KERNEL__
/* exported by open_kdrv_venc */
rc_cb *rc_cb_init(void);
/*
 * Clears the table under the lock the encoder calls the callbacks with,
 * so that no call is running when it returns (open_nvt_vencrc calls it
 * when it unloads; the vendor cleared the four pointers unlocked).
 */
void rc_cb_release(void);
/*
 * The encoder's per-channel state, for /proc/vencrc/info: the state of
 * channel chn, or NULL.  Called with no lock held; the pointer stays
 * valid while the channel is open.
 */
H26XEncRC *rc_cb_get_state(unsigned int chn);
#endif

#endif /* _NVT_VENCRC_H26XENC_RC_H_ */
