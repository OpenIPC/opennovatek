/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Hardware- and em-independent part of open_usr_proc: turning the vpd
 * trigger parameters into a struct video_user_work_t (properties and
 * buffers) and the job results back into the *_cb_info structures. Built
 * into the module and, through tests/usr_proc_test.c, on the host.
 */
#ifndef USR_BUILD_H
#define USR_BUILD_H

#include <kflow_common/usr.h>
#include <kflow_common/em.h>
#include <nvt_abi.h>

/* the ms cache object sizes (the vendor's in AArch32) */
#if NVT_ABI_64
#define USR_WORK_SIZE		sizeof(struct video_user_work_t)
#define USR_H26X_PARAM_SIZE	sizeof(h26x_param_set)
#else
#define USR_WORK_SIZE		0x898	/* sizeof(struct video_user_work_t) */
#define USR_H26X_PARAM_SIZE	0x1d4	/* sizeof(h26x_param_set) */
#endif
#define USR_MIN_CROP		64	/* smallest vpe source crop */

/* entity type of an em fd */
#define USR_FD_TYPE(fd)		((fd) >> 24)

/* em type for usr_alloc_fd(), 0 when the type is not supported */
unsigned int usr_alloc_type(unsigned int type);

/* 1 when usr_proc accepts the vpd buffer type */
int usr_buf_type_valid(int type);

/* usr_get_info_from_property() without the error log */
void usr_info_from_property(const struct usr_properties *props, dim_t *bg, rect_t *rect,
			    vpd_buf_type_t *type, int *frame_rate);

/* w << 16 | h, the packing of every dim/xy property */
static inline unsigned int usr_pack(unsigned int hi, unsigned int lo)
{
	return hi << 16 | (lo & 0xffff);
}

/* flip (bits 5:4) and rotate (bits 1:0); out-of-range values become 0 */
unsigned int usr_flip_rotate(unsigned int flip, unsigned int rotate);

/* writing the input property list of one job */
struct usr_props {
	struct video_user_param_t *p;
	int n;
	int overflow;		/* properties dropped: list full */
};

void usr_props_init(struct usr_props *b, struct video_user_work_t *w);
void usr_props_add(struct usr_props *b, const char *name, unsigned int value);
void usr_props_add_ch(struct usr_props *b, const char *name, unsigned int pch, unsigned int value);
/* the empty-name entry the vendor ends most lists with */
void usr_props_end(struct usr_props *b);

/* value of property id in a list em returned; 0 if found, -1 if not */
int usr_prop_find(const struct video_user_param_t *list, unsigned int id, unsigned int *value);
int usr_prop_find_ch(const struct video_user_param_t *list, unsigned int id,
		     unsigned int pch, unsigned int *value);

/* vpe source crop clamp (vendor check_vpe_param); flags of what changed */
#define USR_CLAMP_BAD_BG	0x01	/* background dim 0: rect untouched */
#define USR_CLAMP_MIN_W		0x02
#define USR_CLAMP_MIN_H		0x04
#define USR_CLAMP_OVER_W	0x08
#define USR_CLAMP_OVER_H	0x10
unsigned int usr_clamp_src_rect(rect_t *r, unsigned int bg_w, unsigned int bg_h);

/*
 * Job builders. work must be zeroed; they set type, fd, chip/engine/minor,
 * buffers and the input properties, not the callbacks. au_grab returns -1
 * when the buffer is too small and -2 when the channels do not fit in the
 * 32 properties (6 channels at most).
 */
void usr_build_capture(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *out,
		       const usr_param_cap_src_t *src, const usr_param_cap_dst_t *dst);
/* clamps p->src_rect in place, like the vendor; returns the clamp flags */
unsigned int usr_build_vpe(struct video_user_work_t *w, unsigned int fd, usr_param_vpe_t *p);
void usr_build_jpeg_enc(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
			const usr_buffer_info_t *out, const usr_video_jpeg_encode_param_t *p);
void usr_build_h26x_enc(struct video_user_work_t *w, h26x_param_set *set, unsigned int fd,
			const usr_buffer_info_t *in, const usr_buffer_info_t *out,
			const usr_buffer_info_t *ref, const usr_video_adv_h26xenc_param_t *p);
/* returns a bit mask of misaligned buffers: 1 bs, 2 out, 4 out2 */
unsigned int usr_build_decode(struct video_user_work_t *w, unsigned int fd,
			      const usr_buffer_info_t *in, const usr_buffer_info_t *out,
			      const usr_buffer_info_t *ref, const usr_buffer_info_t *vps,
			      const usr_buffer_info_t *sps, const usr_buffer_info_t *pps,
			      const usr_video_frame_info_t *info);
void usr_build_osg(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
		   const usr_video_frame_info_t *info, const usr_osg_param_t *p);
void usr_build_lcd(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
		   const usr_video_frame_info_t *info, const usr_lcd_param_t *p);
void usr_build_ivs(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
		   const usr_video_frame_info_t *info);
void usr_build_au_render(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *in,
			 const usr_au_render_param_t *p);
int usr_build_au_grab(struct video_user_work_t *w, unsigned int fd, const usr_buffer_info_t *out,
		      const usr_au_grab_param_t *p);

/* results */
void usr_result_capture(const struct video_user_work_t *w, int status, usr_cap_cb_info *ci);
void usr_result_vpe(const struct video_user_work_t *w, int status, usr_vpe_cb_info *ci);
void usr_result_osg(const struct video_user_work_t *w, int status, usr_osg_cb_info *ci);
void usr_result_lcd(const struct video_user_work_t *w, int status, usr_lcd_cb_info *ci);
void usr_result_ivs(const struct video_user_work_t *w, int status, usr_ivs_cb_info *ci);
void usr_result_au_render(const struct video_user_work_t *w, int status, usr_au_render_cb_info *ci);
void usr_result_au_grab(const struct video_user_work_t *w, int status, usr_au_grab_cb_info *ci);
void usr_result_enc(const struct video_user_work_t *w, int status, usr_enc_cb_info *ci);
void usr_result_dec(const struct video_user_work_t *w, int status, usr_dec_cb_info *ci);
/* synchronous encode result: 0, or -1 length missing, -2 slice type missing */
int usr_result_enc_sync(const struct video_user_work_t *w, usr_rc_enc_out *out);
/* synchronous decode result: format and size into info */
void usr_result_dec_sync(const struct video_user_work_t *w, usr_video_frame_info_t *info);

#endif /* USR_BUILD_H */
