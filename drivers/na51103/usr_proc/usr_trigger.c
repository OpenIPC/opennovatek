// SPDX-License-Identifier: GPL-2.0
/*
 * open_usr_proc: the exported usr_* API. Each trigger builds one em job
 * (usr_build.c), hands it to em and either waits for it (no callback:
 * em_user_putjob() returns when the job is done) or returns at once and
 * reports through the caller's usr_callback_func_t from em's completion.
 *
 * Ownership of the job object follows the vendor module: without a
 * callback it is freed here after em_user_putjob(); with one, the
 * completion handler frees it. If em refuses a job that has a callback,
 * the object is left to em (the vendor does the same; whether em then
 * completes it is not known).
 */
#include <linux/kernel.h>
#include <linux/export.h>
#include <linux/string.h>
#include "usr_int.h"

/* ---- fds ---- */

unsigned int usr_alloc_fd(usr_entity_type_t type, unsigned int chip,
			  unsigned int engine, unsigned int channel)
{
	unsigned int em_type = usr_alloc_type(type);

	if (!em_type) {
		usr_err("Error, don't support alloc user fd for type(%d)!\n", type);
		return 0;
	}
	return usr_em_alloc_fd(em_type, chip, engine, channel);
}
EXPORT_SYMBOL(usr_alloc_fd);

int usr_free_fd(unsigned int fd)
{
	usr_em_free_fd(fd);
	return 0;
}
EXPORT_SYMBOL(usr_free_fd);

int usr_stop_fd(unsigned int fd)
{
	if (usr_em_stopjob(fd) < 0)
		usr_err("usr_stop_fd failed. fd(%#x)\n", fd);
	return 0;
}
EXPORT_SYMBOL(usr_stop_fd);

/* ---- helpers ---- */

int usr_parse_buf_type(int type, vpd_buf_type_t *p_type)
{
	if (!p_type)
		return 0;
	if (!usr_buf_type_valid(type)) {
		usr_err("parse Wrong buf type(%#x).\n", type);
		*p_type = VPD_BUFTYPE_UNKNOWN;
		return -1;
	}
	*p_type = type;
	return 0;
}
EXPORT_SYMBOL(usr_parse_buf_type);

int usr_get_buf_type(vpd_buf_type_t type)
{
	if (usr_buf_type_valid(type))
		return type;
	pr_err("usr_proc: get Wrong buf type(%#x).\n", type);
	return 0;
}
EXPORT_SYMBOL(usr_get_buf_type);

void usr_get_info_from_property(void *p_properties, dim_t *p_src_bg_dim, rect_t *p_src_rect,
				vpd_buf_type_t *p_type, int *p_frame_rate)
{
	usr_info_from_property(p_properties, p_src_bg_dim, p_src_rect, p_type, p_frame_rate);
}
EXPORT_SYMBOL(usr_get_info_from_property);

/* ---- completion ---- */

static void deliver(struct video_user_work_t *w, void *cb_info, const char *what)
{
	if (w->user_cb_func)
		w->user_cb_func(cb_info, w->user_data);
	else
		usr_err("usr_callback_%s callback NULL\n", what);
}

/* also used without a callback to check the work pointer em gives back */
static struct video_user_work_t *done_work(void *user_work, const char *what)
{
	if (!user_work) {
		pr_err("usr_proc: %s: completion without a job\n", what);
		damnit("VG");
	}
	return user_work;
}

static int done_capture(int status, void *user_work)
{
	struct video_user_work_t *w = done_work(user_work, "capture");
	usr_cap_cb_info ci;

	if (!w)
		return -1;
	usr_result_capture(w, status, &ci);
	usr_flow("usr_callback_capture, fd(0x%x) st(%d) p_user_work(%p)\n", ci.fd, status, w);
	deliver(w, &ci, "capture");
	usr_work_free(w);
	return 0;
}

static int done_vpe(int status, void *user_work)
{
	struct video_user_work_t *w = done_work(user_work, "vpe"), *next;
	usr_vpe_cb_info ci;
	int n = 0;

	if (!w)
		return -1;
	usr_result_vpe(w, status, &ci);
	deliver(w, &ci, "vpe");
	for (; w; w = next, n++) {
		next = w->next;
		usr_work_free(w);
	}
	usr_flow("cbk_vpe grp_cnt(%d)\n", n);
	return 0;
}

#define DONE_SIMPLE(name, type)						\
static int done_##name(int status, void *user_work)			\
{									\
	struct video_user_work_t *w = done_work(user_work, #name);	\
	type ci;							\
									\
	if (!w)								\
		return -1;						\
	usr_result_##name(w, status, &ci);				\
	usr_flow("cbk_" #name ",fd(0x%x) st(%d) p_work(%p)\n", w->fd, status, w); \
	deliver(w, &ci, #name);						\
	usr_work_free(w);						\
	return 0;							\
}

DONE_SIMPLE(osg, usr_osg_cb_info)
DONE_SIMPLE(lcd, usr_lcd_cb_info)
DONE_SIMPLE(ivs, usr_ivs_cb_info)
DONE_SIMPLE(au_render, usr_au_render_cb_info)
DONE_SIMPLE(au_grab, usr_au_grab_cb_info)
DONE_SIMPLE(enc, usr_enc_cb_info)

static int done_dec(int status, void *user_work)
{
	struct video_user_work_t *w = done_work(user_work, "decode");
	usr_dec_cb_info ci;

	if (!w)
		return -1;
	usr_result_dec(w, status, &ci);
	usr_detail("usr_cb_dec: fd(0x%x) dim(%ux%u) dim2(%ux%u) bg_dim(%ux%u) bg_dim2(%ux%u) poc_info(%u)\n",
		   ci.fd, ci.dim.w, ci.dim.h, ci.dim2.w, ci.dim2.h, ci.bg_dim.w, ci.bg_dim.h,
		   ci.bg_dim2.w, ci.bg_dim2.h, ci.poc_info);
	usr_flow("cbk_dec: fd(0x%x) st(%d) p_work(%p)\n", ci.fd, status, w);
	deliver(w, &ci, "decode");
	usr_work_free(w);
	return 0;
}

/* ---- submitting ---- */

static void set_callback(struct video_user_work_t *w, const usr_callback_func_t *cb, void *priv,
			 int (*done)(int status, void *user_work))
{
	if (!cb)
		return;
	w->em_cb_func.callback_job = done;
	w->em_cb_func.reserve_buf = cb->reserve_buf;
	w->em_cb_func.free_buf = cb->free_buf;
	w->user_cb_func = cb->callback;
	w->user_data = priv;
}

/* a job (group) with no em to run it */
static int no_em(const char *what, unsigned int fd)
{
	usr_flow("%s: fd(%#x): no em\n", what, fd);
	return -2;
}

static struct video_user_work_t *new_work(void)
{
	struct video_user_work_t *w = usr_work_alloc();

	if (!w)
		usr_err("cache_alloc p_user_work fail\n");
	return w;
}

static int putjob(struct video_user_work_t *w, const char *what)
{
	int ret = usr_em_putjob(w);

	if (ret < 0) {
		usr_err("Error %s putjob! ret(%d)\n", what, ret);
		return -2;
	}
	return 0;
}

/*
 * submit one job; without a callback, wait for it and free it. With one,
 * the job may be done and w freed (done_*) before putjob() returns: w is
 * not read after.
 */
static int submit(struct video_user_work_t *w, const usr_callback_func_t *cb, void *priv,
		  int (*done)(int status, void *user_work), const char *what)
{
	unsigned int fd = w->fd;
	int ret;

	set_callback(w, cb, priv, done);
	ret = putjob(w, what);
	usr_flow("tri_%s,fd(%#x) ret(%d) p_work(%p)\n", what, fd, ret, w);
	if (!cb)
		usr_work_free(w);
	return ret;
}

static void props_check(struct video_user_work_t *w, const char *what)
{
	int i = 0;

	while (i < MAX_PROCESS_PROPERTIES && w->in_param[i].name[0])
		i++;
	/* the builders drop what does not fit; they never fill all 32 */
	if (i == MAX_PROCESS_PROPERTIES)
		usr_err("%s: exceed max usr_proc properties = %d\n", what, MAX_PROCESS_PROPERTIES);
}

/* ---- triggers ---- */

int usr_trigger_capture(unsigned int fd, usr_buffer_info_t *p_out_frame_buffer,
			usr_param_cap_src_t *p_src_param, usr_param_cap_dst_t *p_dst_param,
			usr_param_cap_t *p_cap_param, usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;

	if (!p_out_frame_buffer || !p_src_param || !p_dst_param) {
		usr_err("Wrong %s arguments. p_out_frame_buffer(%p) p_src_param(%p) p_dst_param(%p)\n",
			__func__, p_out_frame_buffer, p_src_param, p_dst_param);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	usr_build_capture(w, fd, p_out_frame_buffer, p_src_param, p_dst_param);
	props_check(w, __func__);
	return submit(w, p_cb_func, private, done_capture, "cap");
}
EXPORT_SYMBOL(usr_trigger_capture);

static void log_clamp(unsigned int flags, const rect_t *r)
{
	if (flags & USR_CLAMP_BAD_BG)
		usr_err("check_vpe_param: input dim is zero!\n");
	if (flags & (USR_CLAMP_MIN_W | USR_CLAMP_MIN_H))
		usr_err("Warnning, src_crop resized to the minimum %d\n", USR_MIN_CROP);
	if (flags & (USR_CLAMP_OVER_W | USR_CLAMP_OVER_H))
		usr_err("Warnning, src_crop over the source, now (%u,%u %ux%u)\n",
			r->x, r->y, r->w, r->h);
}

static bool vpe_args_ok(const usr_param_vpe_t *p)
{
	return p->p_in_frame_buffer && p->p_out_frame_buffer &&
	       p->p_in_frame_info && p->p_out_frame_info;
}

/* builds a group of n jobs, from p[i] or the ->next chain; frees on error */
static struct video_user_work_t *vpe_group(unsigned int *fds, unsigned int fd,
					   usr_param_vpe_t *p, unsigned int n)
{
	struct video_user_work_t *head = NULL, **tail = &head, *w;
	unsigned int i;

	for (i = 0; p && (fds ? i < n : true); i++) {
		usr_param_vpe_t *cur = fds ? &p[i] : p;

		if (!vpe_args_ok(cur)) {
			usr_err("Wrong usr_trigger_vpe arguments. in_frame(%p,%p) out_frame(%p,%p)\n",
				cur->p_in_frame_buffer, cur->p_in_frame_info,
				cur->p_out_frame_buffer, cur->p_out_frame_info);
			goto err;
		}
		w = new_work();
		if (!w)
			goto err;
		log_clamp(usr_build_vpe(w, fds ? fds[i] : fd, cur), &cur->src_rect);
		props_check(w, "usr_trigger_vpe");
		set_callback(w, cur->p_cb_func, cur->private, done_vpe);
		*tail = w;
		tail = &w->next;
		if (!fds)
			p = p->next;
	}
	return head;
err:
	while (head) {
		w = head->next;
		usr_work_free(head);
		head = w;
	}
	return NULL;
}

/* async: done_vpe may free the group before putjob() returns (see submit()) */
static int vpe_submit(struct video_user_work_t *head, bool async)
{
	struct video_user_work_t *w;
	unsigned int fd = head->fd;
	int ret = putjob(head, "em_user_putjob");

	usr_flow("tri_vpe fd(%#x) ret(%d) p_work(%p)\n", fd, ret, head);
	if (!async) {
		while (head) {
			w = head->next;
			usr_work_free(head);
			head = w;
		}
	}
	return ret;
}

int usr_trigger_vpe(unsigned int fd, usr_param_vpe_t *p_vpe_param)
{
	struct video_user_work_t *head;

	if (!p_vpe_param) {
		usr_err("Wrong %s arguments.  p_vpe_param(%p)\n", __func__, p_vpe_param);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	head = vpe_group(NULL, fd, p_vpe_param, 0);
	if (!head)
		return -1;
	return vpe_submit(head, p_vpe_param->p_cb_func);
}
EXPORT_SYMBOL(usr_trigger_vpe);

int usr_push_list_vpe(unsigned int *p_fd, usr_param_vpe_t *p_vpe_param, unsigned int num)
{
	struct video_user_work_t *head;

	if (!p_vpe_param || !p_fd || !num) {
		usr_err("Wrong %s arguments.  p_vpe_param(%p)\n", __func__, p_vpe_param);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, p_fd[0]);
	head = vpe_group(p_fd, 0, p_vpe_param, num);
	if (!head)
		return -1;
	return vpe_submit(head, p_vpe_param->p_cb_func);
}
EXPORT_SYMBOL(usr_push_list_vpe);

/* synchronous encode: the bitstream length and slice type em returned */
static int enc_sync(const struct video_user_work_t *w, usr_rc_enc_out *out)
{
	switch (usr_result_enc_sync(w, out)) {
	case 0:
		return 0;
	case -1:
		usr_err("Can't find bitstream length info.\n");
		return -3;
	default:
		usr_err("Can't find slice type info.\n");
		return -3;
	}
}

int usr_trigger_video_jpeg_encode(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
				  usr_buffer_info_t *p_max_out_bs_buffer,
				  usr_buffer_info_t *p_ref_frame_buffer,
				  usr_video_jpeg_encode_param_t *p_jpeg_encode_param,
				  usr_rc_enc_out *out_bs_info,
				  usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;
	int ret;

	if (!p_in_frame_buffer || !p_max_out_bs_buffer || !p_ref_frame_buffer ||
	    !p_jpeg_encode_param || !out_bs_info) {
		usr_err("Wrong %s arguments. p_in_frame_buffer(%p) p_max_out_bs_buffer(%p) p_ref_frame_buffer(%p) p_rc_encode_param(%p) out_bs_info(%p)\n",
			__func__, p_in_frame_buffer, p_max_out_bs_buffer, p_ref_frame_buffer,
			p_jpeg_encode_param, out_bs_info);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	usr_build_jpeg_enc(w, fd, p_in_frame_buffer, p_max_out_bs_buffer, p_jpeg_encode_param);
	props_check(w, __func__);
	set_callback(w, p_cb_func, private, done_enc);
	ret = putjob(w, "usr_trigger_video_rc_encode");
	if (!ret && !p_cb_func) {
		ret = enc_sync(w, out_bs_info);
	}
	usr_flow("tri_jpge,fd(%#x) ret(%d) p_work(%p)\n", fd, ret, w);
	if (!p_cb_func)
		usr_work_free(w);
	return ret;
}
EXPORT_SYMBOL(usr_trigger_video_jpeg_encode);

int usr_trigger_video_adv_h26x_encode(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
				      usr_buffer_info_t *p_max_out_bs_buffer,
				      usr_buffer_info_t *p_ref_frame_buffer,
				      usr_video_adv_h26xenc_param_t *p_adv_h26xenc_param,
				      usr_rc_enc_out *out_bs_info,
				      usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;
	h26x_param_set *set;
	int ret;

	if (!p_in_frame_buffer || !p_max_out_bs_buffer || !p_ref_frame_buffer ||
	    !p_adv_h26xenc_param || !out_bs_info) {
		usr_err("Wrong %s arguments. p_in_frame_buffer(%p) p_max_out_bs_buffer(%p) p_ref_frame_buffer(%p) p_rc_encode_param(%p) out_bs_info(%p)\n",
			__func__, p_in_frame_buffer, p_max_out_bs_buffer, p_ref_frame_buffer,
			p_adv_h26xenc_param, out_bs_info);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	set = usr_h26x_alloc();
	if (!set) {
		usr_err("cache_alloc p_param_set fail\n");
		usr_work_free(w);
		return -1;
	}
	usr_build_h26x_enc(w, set, fd, p_in_frame_buffer, p_max_out_bs_buffer,
			   p_ref_frame_buffer, p_adv_h26xenc_param);
	props_check(w, __func__);
	if (p_adv_h26xenc_param->force_keyframe &&
	    usr_em_signal(fd, SIG_FORCE_KEYFRAME, NULL) < 0)
		usr_err("vplib trigger keyframe error. fd(0x%x)!\n", fd);
	set_callback(w, p_cb_func, private, done_enc);
	ret = putjob(w, "usr_trigger_video_rc_encode");
	/* em has copied the parameter set (extra data) by now */
	usr_h26x_free(set);
	if (!ret && !p_cb_func) {
		ret = enc_sync(w, out_bs_info);
	}
	usr_flow("tri_enc,fd(%#x) ret(%d) p_work(%p)\n", fd, ret, w);
	if (!p_cb_func)
		usr_work_free(w);
	return ret;
}
EXPORT_SYMBOL(usr_trigger_video_adv_h26x_encode);

int usr_trigger_video_decode(unsigned int fd, usr_buffer_info_t *p_in_bs_buffer,
			     usr_buffer_info_t *p_out_frame_buffer,
			     usr_buffer_info_t *p_ref_frame_buffer,
			     usr_buffer_info_t *p_vps_buffer,
			     usr_buffer_info_t *p_sps_buffer,
			     usr_buffer_info_t *p_pps_buffer,
			     usr_video_frame_info_t *p_decode_out_frame_info,
			     usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;
	unsigned int bad;
	int ret;

	if (!p_in_bs_buffer || !p_out_frame_buffer || !p_decode_out_frame_info) {
		usr_err("Wrong %s arguments. p_in_bs_buffer(%p) p_out_frame_buffer(%p)\n",
			__func__, p_in_bs_buffer, p_out_frame_buffer);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	bad = usr_build_decode(w, fd, p_in_bs_buffer, p_out_frame_buffer, p_ref_frame_buffer,
			       p_vps_buffer, p_sps_buffer, p_pps_buffer, p_decode_out_frame_info);
	props_check(w, __func__);
	if (bad) {
		/* the vendor asserts (damnit) on these; refuse the job instead */
		usr_err("%s: buffers not 32-byte aligned (mask %#x)\n", __func__, bad);
		usr_work_free(w);
		return -1;
	}
	set_callback(w, p_cb_func, private, done_dec);
	ret = putjob(w, "usr_callback_video_decode");
	if (!p_cb_func) {
		if (!ret)
			usr_result_dec_sync(w, p_decode_out_frame_info);
		usr_work_free(w);
	}
	usr_flow("%s, fd(%#x) ret(%d)\n", __func__, fd, ret);
	return ret;
}
EXPORT_SYMBOL(usr_trigger_video_decode);

int usr_trigger_osg(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
		    usr_video_frame_info_t *p_in_frame_info, usr_osg_param_t *p_osg_param,
		    usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;

	if (!p_in_frame_buffer || !p_in_frame_info || !p_osg_param) {
		usr_err("Wrong %s arguments. p_in_frame_buffer(%p, %p)\n",
			__func__, p_in_frame_buffer, p_in_frame_info);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	usr_build_osg(w, fd, p_in_frame_buffer, p_in_frame_info, p_osg_param);
	return submit(w, p_cb_func, private, done_osg, "osg");
}
EXPORT_SYMBOL(usr_trigger_osg);

int usr_trigger_lcd(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
		    usr_video_frame_info_t *p_in_frame_info, usr_lcd_param_t *p_lcd_param,
		    usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;

	if (!p_in_frame_buffer || !p_in_frame_info || !p_lcd_param) {
		usr_err("Wrong %s arguments. p_lcd_param(%p) p_in_frame_buffer(%p, %p)\n",
			__func__, p_lcd_param, p_in_frame_buffer, p_in_frame_info);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	usr_build_lcd(w, fd, p_in_frame_buffer, p_in_frame_info, p_lcd_param);
	return submit(w, p_cb_func, private, done_lcd, "lcd");
}
EXPORT_SYMBOL(usr_trigger_lcd);

int usr_trigger_ivs(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
		    usr_video_frame_info_t *p_in_frame_info,
		    usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;

	if (!p_in_frame_buffer || !p_in_frame_info) {
		usr_err("Wrong %s arguments. p_in_frame_buffer(%p, %p)\n",
			__func__, p_in_frame_buffer, p_in_frame_info);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	usr_build_ivs(w, fd, p_in_frame_buffer, p_in_frame_info);
	return submit(w, p_cb_func, private, done_ivs, "ivs");
}
EXPORT_SYMBOL(usr_trigger_ivs);

int usr_trigger_au_render(unsigned int fd, usr_buffer_info_t *p_in_frame_buffer,
			  usr_au_render_param_t *p_au_render_param,
			  usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;

	if (!p_in_frame_buffer || !p_au_render_param) {
		usr_err("Wrong %s arguments. p_in_frame_buffer(%p)\n", __func__, p_in_frame_buffer);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	usr_build_au_render(w, fd, p_in_frame_buffer, p_au_render_param);
	return submit(w, p_cb_func, private, done_au_render, "au_ren");
}
EXPORT_SYMBOL(usr_trigger_au_render);

int usr_trigger_au_grab(unsigned int fd, usr_buffer_info_t *p_out_frame_buffer,
			usr_au_grab_param_t *p_augrab_param,
			usr_callback_func_t *p_cb_func, void *private)
{
	struct video_user_work_t *w;
	int ret;

	if (!p_out_frame_buffer || !p_augrab_param) {
		usr_err("Wrong %s arguments. p_out_audio_buffer(%p)\n", __func__, p_out_frame_buffer);
		return -1;
	}
	if (!usr_em_ready())
		return no_em(__func__, fd);
	w = new_work();
	if (!w)
		return -1;
	ret = usr_build_au_grab(w, fd, p_out_frame_buffer, p_augrab_param);
	if (ret) {
		if (ret == -1)
			usr_err("Error, audio out-buffer is too small. ch_bmp(%#x) frm_smp(%d) bit(%d)\n",
				p_augrab_param->channel_bmp, p_augrab_param->frame_samples,
				p_augrab_param->bit_width);
		else
			usr_err("%s: exceed max usr_proc properties = %d (ch_bmp %#x)\n", __func__,
				MAX_PROCESS_PROPERTIES, p_augrab_param->channel_bmp);
		usr_work_free(w);
		return -1;
	}
	return submit(w, p_cb_func, private, done_au_grab, "au_grab");
}
EXPORT_SYMBOL(usr_trigger_au_grab);
