/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_em, the per-entity-type property handling that needs no kernel
 * services (em_type_prop.c, also built on the host by tests/em_test.c):
 *
 *  - build:   em_set_param() data -> the version's properties
 *  - data:    em_set_property() properties -> the data (osg, ivs)
 *  - prepare: a job's input properties from its version's properties, the
 *             version's data and what the upstream entity passed in
 *             in_buf.buf[0].buf_prop (prepare_job_in)
 *  - merge:   what a finished job passes downstream in
 *             out_buf.buf[0].buf_prop (merge_buf_out)
 *  - the vpe crop/ratio/alignment math, the gs buffer layout query, the
 *    spec and alignment tables.
 *
 * All of it was worked out from the vendor em.ko (see docs/em-ms.md).
 */
#ifndef EM_TYPE_H
#define EM_TYPE_H

#include <kflow_common/em.h>

/* which per-type steps a type has (the vendor table's non-NULL entries) */
#define EM_T_BUILD	(1 << 0)
#define EM_T_DATA	(1 << 1)
#define EM_T_PREPARE	(1 << 2)
#define EM_T_MERGE	(1 << 3)
#define EM_T_PRE	(1 << 4)
#define EM_T_POST	(1 << 5)
#define EM_T_SIGNAL	(1 << 6)
#define EM_T_SPEC	(1 << 7)

/* the steps of a type (0 for an unknown type) */
unsigned int em_type_steps(int type);

/*
 * em_set_param(): writes the properties of the type's data into props
 * (ended with id 0). ver is the em_set_param() version (h26x stores it in
 * its parameter set). Returns the count, -1 if props is too small or the
 * data is inconsistent (audio grab channels of different buffer lengths),
 * -2 if the type has no builder.
 */
int em_build_property(int type, void *drv, int ver, int pch, struct video_properties_t *props);

/* em_set_property(): the data fields the properties carry (osg, ivs; others nothing) */
void em_build_data(int type, void *drv, const struct video_properties_t *props);

/* ---- prepare_job_in ---- */

/* em_prepare.warn bits: things the vendor logs (or crashed on) */
#define EM_W_UNEXPECTED		(1 << 0)	/* an upstream property the type does not expect */
#define EM_W_ALIGN		(1 << 1)	/* jpeg: upstream dst_dim not aligned */
#define EM_W_COLLISION		(1 << 2)	/* dataout: upstream and version both set a property */
#define EM_W_CROP		(1 << 3)	/* vpe: crop window with a zero background */
#define EM_W_SMALL		(1 << 4)	/* vpe: computed source below the minimum */
#define EM_W_FMT		(1 << 5)	/* vpe: no alignment entry for the format */
#define EM_W_SUB_RATIO		(1 << 6)	/* vpe: zero sub_ratio_thld, default used */

struct em_prepare {
	struct video_properties_t *in;		/* the job's in_prop (written) */
	const struct video_properties_t *ver;	/* the version's properties */
	const struct video_properties_t *up;	/* in_buf.buf[0].buf_prop, p may be NULL */
	const void *drv;			/* the version's data (em_set_param()) */
	unsigned int in_buf_size;		/* in_buf.buf[0].size (dataout) */
	unsigned int warn;			/* out: EM_W_* */
	unsigned int first_bad_id;		/* out: the first unexpected property */
};

/* the job's input properties; the count, or -1 (list too small, a property di refuses) */
int em_prepare_job_in(int type, struct em_prepare *ctx);

/* ---- merge_buf_out ---- */

#define EM_MERGE_CB_NOT_PUT_NEXT	(1 << 0)	/* decode: flow_control says so */

/*
 * The properties a finished job passes downstream; some types append to
 * what bp already holds (jpeg, vpe, audio grab, ivs), the others replace
 * it. *flags gets EM_MERGE_*. The count, -1 if bp is too small.
 */
int em_merge_buf_out(int type, const struct video_properties_t *in,
		     const struct video_properties_t *out, struct video_properties_t *bp,
		     unsigned int *flags);

/* ---- vpe helpers ---- */

/*
 * Scales a window (xy, dim, both x << 16 | y / w << 16 | h) given in the
 * coordinates of background bg to target (bg itself if target is 0 in
 * either part). -1 if bg is zero.
 */
int em_vpe_ratio(unsigned int xy, unsigned int dim, unsigned int bg, unsigned int target,
		 unsigned int *out_xy, unsigned int *out_dim);
/*
 * Aligns w << 16 | h down to multiples of aw/ah (1, or any value other
 * than 2..64: no alignment); a dimension (is_dim) is raised to 64x64 at
 * least; both parts are capped at 8192.
 */
unsigned int em_vpe_align(unsigned int v, unsigned int aw, unsigned int ah, int is_dim);

/* sub-yuv: does the job use the decoder's sub picture for this target width */
int em_vpe_use_sub_yuv(unsigned int target_dim, unsigned int up_bg_dim, unsigned int num,
		       unsigned int den);

/* ---- h26x / audio render preprocess parameters ---- */

/* the h26x preprocess parameter: force_intra, src_out_buf_pa, end */
void em_h26x_pre_param(struct video_property_t *p, int force_key, unsigned int source_out);
/* the audio render preprocess parameter: au_video_latency, end */
void em_adec_pre_param(struct video_property_t *p, unsigned int latency);
/* the encoders' used buffer sizes for gs: buf[0], what overflows into buf[1] */
void em_used_size(unsigned int bs_len, unsigned int buf0_size, unsigned int used[2]);

/* ---- gs: em_get_entity_buffer_info() ---- */

/*
 * Fills info with the layout of the job's input (dir 0) or output (dir 1)
 * buffer: one plane, or (vpe input, capture output, with buf_offset
 * properties) one per channel. ver is the version's property list. 1 if
 * filled, 0 if a format or size is missing.
 */
int em_buffer_info(int type, int dir, const struct video_properties_t *in,
		   const struct video_properties_t *out, const struct video_properties_t *ver,
		   struct entity_buffer_info_t *info);

/* ---- spec and alignment tables ---- */

/* fills the type's struct em_spec_info_*: 0, -1 (spec NULL), -2 (type has none) */
int em_type_spec(int type, void *spec);
extern const struct em_spec_buf_align_level em_align_levels[];
#define EM_ALIGN_LEVEL_COUNT	9

#endif
