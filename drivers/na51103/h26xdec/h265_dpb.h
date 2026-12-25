/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.265 decoding process for open_h26xdec: picture order count (8.3.1),
 * reference picture set (8.3.2) and reference lists (8.3.4). The pictures
 * live in the same slot array as H.264's (struct h264_dpb: ref marks,
 * output_pending, owner) so output bumping is shared (h264_dpb_bump()).
 * Hardware independent; built on the host by tests/h26xdec_test.c.
 */
#ifndef _H26XDEC_H265_DPB_H_
#define _H26XDEC_H265_DPB_H_

#include "h265_ps.h"
#include "h264_dpb.h"

struct h265_state {
	s32 prev_tid0_poc;
	u8 first_pic;		/* nothing decoded yet, or after EOS: next IRAP has NoRaslOutputFlag */
	u8 skip_rasl;		/* RASL pictures of the current CRA are not decodable */
};

/* the RPS of the current picture, as DPB slots */
struct h265_rps {
	int st_before[16], st_after[16], lt_curr[16];
	int n_before, n_after, n_lt;
};

void h265_state_init(struct h265_state *st);

/* (8.3.1) PicOrderCntVal of the picture whose first slice is sh */
s32 h265_poc(struct h265_state *st, const struct h265_sps *sps, const struct h265_slice *sh);

/*
 * (8.3.2) Before decoding: mark the references of the current picture
 * (poc), drop the pictures outside its RPS (filled into released[], their
 * count returned in *n_rel), and return 0, or -1 when a picture the RPS
 * says is used by the current picture is missing.
 */
int h265_apply_rps(struct h264_dpb *dpb, const struct h265_sps *sps,
		   const struct h265_slice *sh, s32 poc, struct h265_rps *rps,
		   int released[H264_DPB_SIZE], int *n_rel);

/* (8.3.4) lists 0 and 1 as DPB slots; n1 is 0 for P slices. 0, or -1 */
int h265_lists(const struct h265_slice *sh, const struct h265_rps *rps,
	       int l0[16], int *n0, int l1[16], int *n1);

/* the picture is RASL / RADL / a sub-layer non-reference picture */
static inline int h265_is_rasl(int t) { return t == H265_NAL_RASL_N || t == H265_NAL_RASL_R; }
static inline int h265_is_slnr(int t) { return t <= 14 && !(t & 1); }

#endif
