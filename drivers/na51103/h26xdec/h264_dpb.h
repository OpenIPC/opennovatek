/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.264 decoded picture buffer of open_h26xdec: picture order count
 * (8.2.1), reference lists (8.2.4) and reference marking (8.2.5), for
 * frame pictures, and the output (bumping) order. A slot holds a picture
 * while it is a reference or still waits to be output; its buffer is the
 * output buffer of the job that decoded it (owner), kept by
 * kflow_videodec between reserve_buf and free_buf. Hardware
 * independent; built on the host by tests/h26xdec_test.c.
 */
#ifndef _H26XDEC_H264_DPB_H_
#define _H26XDEC_H264_DPB_H_

#include "h264_ps.h"

#define H264_DPB_SIZE	17		/* 16 references and the current picture */

struct h264_pic {
	u8 used;
	u8 ref;				/* H264_REF_* */
	u32 frame_num;
	s32 frame_num_wrap;
	u32 long_term_frame_idx;
	s32 top_poc, bottom_poc, poc;
	u32 y, uv, col;			/* buffer bus addresses */
	u32 frame_id;			/* the job that decoded it */
	u32 dec_num;			/* decode order */
	u8 output_pending;		/* decoded, not output yet */
	void *owner;			/* the driver's job */
};

enum { H264_REF_NONE = 0, H264_REF_SHORT = 1, H264_REF_LONG = 2 };

struct h264_dpb {
	struct h264_pic pic[H264_DPB_SIZE];
	u32 max_frame_num;
	u32 max_refs;
	s32 max_long_term_frame_idx;	/* -1: no long-term frame indices */
	/* POC state of the previous reference picture */
	s32 prev_poc_msb;
	u32 prev_poc_lsb;
	u32 prev_frame_num;
	s32 prev_frame_num_offset;
	u8 prev_has_mmco5;
	u8 started;
	u32 dec_count;
};

void h264_dpb_init(struct h264_dpb *dpb);

/* (8.2.1) picture order counts of the picture whose first slice is sh */
void h264_dpb_poc(struct h264_dpb *dpb, const struct h264_sps *sps,
		  const struct h264_slice *sh, s32 *top, s32 *bottom);

/*
 * The initial reference lists of a picture (8.2.4.2), before any slice's
 * modification, as DPB indices: lists 0 and 1 of its B slices (cur_poc:
 * the picture's POC) and list 0 of its P slices (lp). Returns their
 * length, every reference there is: 0 for none.
 */
int h264_dpb_init_lists(const struct h264_dpb *dpb, const struct h264_slice *sh, s32 cur_poc,
			int l0[32], int l1[32], int lp[32]);

/*
 * Reference lists after modification, as DPB indices (8.2.4): list 0 for
 * P slices, lists 0 and 1 for B slices (cur_poc: the current picture's
 * POC). Returns 0 and the lengths (num_ref_idx_lX + 1), or -1 if a
 * reference is missing.
 */
int h264_dpb_lists(const struct h264_dpb *dpb, const struct h264_slice *sh, s32 cur_poc,
		   int l0[32], int *n0, int l1[32], int *n1);
/* list 0 of a P slice: its length, or -1 */
int h264_dpb_list0(const struct h264_dpb *dpb, const struct h264_slice *sh,
		   int list[32]);

/*
 * Output (C.4.5.3 "bumping"): while more than max_pending pictures wait
 * for output, the one with the smallest POC is output. Fills out[] with
 * their slots in output order and returns the count; an output picture
 * that is not a reference frees its slot.
 */
int h264_dpb_bump(struct h264_dpb *dpb, u32 max_pending, int out[H264_DPB_SIZE]);

/* a free slot for the picture being decoded, -1 if none */
int h264_dpb_free_slot(const struct h264_dpb *dpb);

/*
 * After the picture in slot cur is decoded: reference marking. Fills
 * released[] with the slots that stopped being references (their buffers
 * can go back to kflow) and returns their count. A non-reference picture's
 * slot is released too (but not reported: it was never reserved).
 */
int h264_dpb_mark(struct h264_dpb *dpb, const struct h264_sps *sps,
		  const struct h264_slice *sh, int cur, int released[H264_DPB_SIZE]);

/* drop every reference (flush, close); fills released[] like h264_dpb_mark */
int h264_dpb_flush(struct h264_dpb *dpb, int released[H264_DPB_SIZE]);

#endif
