/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_em, the part without kernel services: property lists, the property
 * name table, the fd slot search, turning a user (trigger) work into job
 * properties and buffers and the job's results back into user output
 * parameters, and the capture entity's property mapping. Built into the
 * module and, through tests/em_test.c, on the host.
 */
#ifndef EM_PROP_H
#define EM_PROP_H

#include <kflow_common/em.h>

/* ---- property lists (a list ends at max_p_num or at the first id 0) ---- */

int em_props_count(const struct video_properties_t *props);
/* the first entry with this id (and this pch, unless pch <= 0), or NULL */
struct video_property_t *em_props_find(const struct video_properties_t *props, int id, int pch);
/* its value, or EM_PROPERTY_NULL_VALUE */
unsigned int em_props_value(const struct video_properties_t *props, int id, int pch);
/*
 * Writes entry idx and returns idx + 1; a value of EM_PROPERTY_NULL_VALUE
 * is not written (idx returned). -1 when idx is out of the list.
 */
int em_props_add(struct video_properties_t *props, int idx, int pch, int id, unsigned int value);
/* ends the list at idx (if there is room) */
void em_props_end(struct video_properties_t *props, int idx);
/* copies src into dst and ends it; the count, or -1 if dst is too small */
int em_props_copy(struct video_properties_t *dst, const struct video_properties_t *src);

/* ---- names ---- */

/* the id of a property name (short or long form), 0 if unknown */
unsigned int em_prop_id(const char *name);
/* copies the short name of id (at most 21 bytes with its NUL) into name; 1, or -1 if unknown */
int em_prop_name(int id, char *name);
/* the name of an entity type for /proc, "unknown" */
const char *em_type_name(int type);

/* ---- fds ---- */

/*
 * Picks a free channel of an entity with the given geometry from used[]
 * (chips * engines * minors bytes, index (chip * engines + engine) *
 * minors + minor) as em_alloc_fd() does: engine and minor -1 take the
 * first free one among the last EM_AUTO_MINORS minors of any engine, minor
 * -1 the same within the engine; otherwise exactly that one. Returns the
 * index, -1 if taken or out of range, -2 for a fixed minor with an
 * automatic engine (not supported). Does not mark it.
 */
int em_fd_slot(const char *used, int chips, int engines, int minors, int chip, int engine,
	       int minor);

/* ---- user (trigger) jobs ---- */

/*
 * Fills the job's input properties from the work's named parameters (in
 * order, up to the empty name; unknown names are skipped and counted in
 * *unknown) and its buffers from the work's addresses, as the vendor
 * em_prepare_job() does. in_prop and out_buf.buf[0].buf_prop must point
 * at room for MAX_PROCESS_PROPERTIES entries; extra, if not NULL, is where
 * the work's extra input data was copied and becomes the value of
 * "h26x_param_addr". Also writes the resolved ids back into the work.
 * Returns the number of properties, -1 if there are none.
 */
int em_user_build_job(struct video_user_work_t *w, struct video_entity_job_t *job,
		      void *extra, int *unknown);
/*
 * Fills w->out_param from a finished job: the encoder output properties
 * by their names, the decoder's format/size/poc/sub-yuv results, the audio
 * grab buffer offsets/lengths per channel; ends the list with a "null"
 * entry of value EM_PROPERTY_NULL_VALUE. -1 if it does not fit.
 */
int em_user_fill_out(struct video_user_work_t *w, const struct video_entity_job_t *job);

/* ---- capture (TYPE_CAPTURE) ---- */

/* struct video_data_cap_t, the em_set_param() data of a capture fd (0x4c bytes) */
struct video_data_cap_t {
	unsigned int pool_dim;
	unsigned int pch;
	unsigned int dst_fmt;
	unsigned int dst_bg_dim;
	unsigned int dst_xy;
	unsigned int dst_dim;
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int src_xy;
	unsigned int src_dim;
	unsigned int src_bg_dim;
	unsigned int target_frame_rate;
	unsigned int fps_ratio;
	unsigned int cap_feature;
	unsigned int ext_manual_h;
	unsigned int ext_manual_v;
	unsigned int flip_rotate;
	unsigned int dummy_skip;
	unsigned int md_offset;
};

/* the capture job properties for this data; the count, -1 if props is too small */
int em_cap_build_property(const struct video_data_cap_t *d, int pch,
			  struct video_properties_t *props);
/*
 * The properties a finished capture job passes downstream in
 * out_buf.buf[0].buf_prop: dst_dim, cap_feature and src_type from its
 * input, frame_interlace, flip_status, buf_clean and yuv_range from its
 * output. The count, -1 if buf_prop is too small.
 */
int em_cap_merge_buf_out(const struct video_properties_t *in, const struct video_properties_t *out,
			 struct video_properties_t *buf_prop);

/* ---- pre/postprocess hooks ---- */

/*
 * Order in which queued hooks run: by high_priority, highest first, in
 * queueing order among equals. Sorts n priorities' indices into order[].
 */
void em_process_order(const int *high_priority, int n, int *order);

#endif
