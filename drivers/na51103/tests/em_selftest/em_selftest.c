// SPDX-License-Identifier: GPL-2.0
/*
 * em_selftest.ko: on-target test of open_em, open_ms and open_usr_proc.
 *
 * The vendor flow modules that sit on em (vcap316, kflow_videoenc, ...)
 * are 4.19 builds that cannot load on 5.10, so this module plays two
 * entities instead and drives em the way they and their callers do:
 *
 *  - "st_jpeg" (TYPE_JPEG_ENC): user (trigger) jobs from usr_proc's
 *    usr_trigger_video_jpeg_encode(), synchronous and with a callback; the
 *    entity completes them from a work item and reports a bitstream size
 *    and slice type, which have to come back through em and usr_proc.
 *  - "st_cap" (TYPE_CAPTURE): graph-service style jobs: em_alloc_fd(),
 *    em_set_param() (capture data -> job properties), em_putjob() with
 *    queued pre/postprocess hooks, buffer reservation through registered
 *    buffer operations, video_pre/postprocess(), the downstream buffer
 *    properties (merge_buf_out), src_callback, failure counting,
 *    notifications to registered vpd operations, em_stopjob(); the gs
 *    buffer layout query, the spec/alignment tables, em_signal() and
 *    em_set_param() of a type other than capture.
 *
 * Every check is logged; insmod fails (-EINVAL) if one does not hold. The
 * entities stay registered until rmmod, for /proc/videograph/em.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <linux/completion.h>
#include <linux/string.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <kflow_common/em.h>
#include <kflow_common/gs.h>
#include <kflow_common/usr.h>

static int failures, checks;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("em_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("em_selftest: line %d: %s = %lld (%#llx), expected %lld (%#llx)\n", \
		       __LINE__, #a, _a, _a, _b, _b); \
	} \
} while (0)

/* ---- the entities: complete every job from a work item ---- */

#define ST_BS_LEN	0x1234
#define ST_SLICE	2

struct st_pending {
	struct work_struct work;
	struct video_entity_job_t *job;
	int status;
	void *handle;			/* graph jobs: buffer reserved at putjob */
};

/* the gs graph test (test_graph) */
static int graph_mode;
static unsigned int g_cap_fd, g_enc_fd, g_pool_pa, g_pool_size;
static atomic_t g_cap_jobs, g_enc_jobs, g_bad_in, g_bad_ver, g_resv_fail;

static struct workqueue_struct *wq;
static int jpeg_putjobs, cap_putjobs, stops;
static unsigned int jpeg_in_pa, jpeg_src_bg, jpeg_props, cap_src_dim, cap_type, cap_pre_ok;
static int cap_fail_next;
static void *cap_handle;
static void *jpeg_handle;		/* user jobs: buffer reserved without a reserve_buf */
static int jpeg_handle_ok, jpeg_seen;
static unsigned int jpeg_bg[4];		/* src_bg_dim of the jobs of one chain */

static void st_add_out(struct video_entity_job_t *j, int i, int id, unsigned int v)
{
	j->out_prop.p[i].pch = 0;
	j->out_prop.p[i].id = id;
	j->out_prop.p[i].value = v;
}

static void complete_fn(struct work_struct *w)
{
	struct st_pending *p = container_of(w, struct st_pending, work);
	struct video_entity_job_t *j = p->job;

	if (p->handle && video_free_buffer(p->handle))
		atomic_inc(&g_resv_fail);
	if (EM_FD_TYPE(j->fd) == TYPE_JPEG_ENC) {
		if (jpeg_handle) {
			jpeg_handle_ok = video_free_buffer(jpeg_handle) == 0;
			jpeg_handle = NULL;
		}
		st_add_out(j, 0, 0x700, ST_BS_LEN);	/* bitstream_size */
		st_add_out(j, 1, 0x809, ST_SLICE);	/* slice_type */
		st_add_out(j, 2, 0, 0);
	} else {
		st_add_out(j, 0, 0x008, 25);		/* src_frame_rate */
		st_add_out(j, 1, 0x400, 1);		/* frame_interlace */
		st_add_out(j, 2, 0x406, 0);		/* buf_clean */
		st_add_out(j, 3, 0, 0);
	}
	j->status = p->status;
	j->root_time = 0x100000000ULL + j->id;
	ST_EQ(video_postprocess(j, NULL), 0);
	j->callback(j);
	kfree(p);
}

static int queue_completion_h(struct video_entity_job_t *j, int status, void *handle)
{
	struct st_pending *p = kzalloc(sizeof(*p), GFP_ATOMIC);

	if (!p)
		return -1;
	INIT_WORK(&p->work, complete_fn);
	p->job = j;
	p->status = status;
	p->handle = handle;
	queue_work(wq, &p->work);
	return 0;
}

static int queue_completion(struct video_entity_job_t *j, int status)
{
	return queue_completion_h(j, status, NULL);
}

/* a job of the gs graph: check what gs handed over, hold its buffer while "working" */
static int graph_putjob(struct video_entity_job_t *j, int dir)
{
	struct video_buf_t *b = dir ? &j->out_buf.buf[0] : &j->in_buf.buf[0];
	void *h;

	if (j->ver != 1)
		atomic_inc(&g_bad_ver);
	if (b->addr_pa < g_pool_pa || b->addr_pa >= g_pool_pa + g_pool_size || !b->addr_va)
		atomic_inc(&g_bad_in);
	h = video_reserve_buffer(j, dir);
	if (!h)
		atomic_inc(&g_resv_fail);
	atomic_inc(dir ? &g_cap_jobs : &g_enc_jobs);
	return queue_completion_h(j, JOB_STATUS_FINISH, h);
}

/* em calls putjob with a spinlock held: nothing here sleeps */
static int jpeg_putjob(void *data)
{
	struct video_entity_job_t *j = data;

	struct video_entity_job_t *k;

	if (graph_mode && (unsigned int)j->fd == g_enc_fd)
		return graph_putjob(j, 0);
	jpeg_putjobs++;
	jpeg_seen = 0;
	for (k = j; k && jpeg_seen < 4; k = k->next_job)
		jpeg_bg[jpeg_seen++] = em_get_property_value(&k->in_prop, 0x004, 0);
	/* user jobs only: a graph's encoder node may have no output buffer */
	if (!jpeg_handle && j->is_trigger_mode)
		jpeg_handle = video_reserve_buffer(j, 1);
	jpeg_in_pa = j->in_buf.buf[0].addr_pa;
	jpeg_src_bg = em_get_property_value(&j->in_prop, 0x004, 0);
	jpeg_props = 0;
	while (jpeg_props < j->in_prop.max_p_num && j->in_prop.p[jpeg_props].id)
		jpeg_props++;
	return queue_completion(j, JOB_STATUS_FINISH);
}

static int cap_putjob(void *data)
{
	struct video_entity_job_t *j = data;

	if (graph_mode && (unsigned int)j->fd == g_cap_fd)
		return graph_putjob(j, 1);
	cap_putjobs++;
	cap_src_dim = em_get_property_value(&j->in_prop, 0x003, 0);
	cap_type = em_get_property_value(&j->in_prop, 0x007, 0);
	cap_pre_ok = video_preprocess(j, NULL) == 0;
	cap_handle = video_reserve_buffer(j, 1);
	return queue_completion(j, cap_fail_next ? JOB_STATUS_FAIL : JOB_STATUS_FINISH);
}

static int st_stop(unsigned int fd)
{
	stops++;
	return 0;
}

static struct video_entity_ops_t jpeg_ops = { .putjob = jpeg_putjob, .stop = st_stop };
static struct video_entity_ops_t cap_ops = { .putjob = cap_putjob, .stop = st_stop };
static struct video_entity_t jpeg_ent = {
	.type = TYPE_JPEG_ENC, .name = "st_jpeg", .chips = 1, .engines = 1, .minors = 8,
	.ops = &jpeg_ops,
};
static struct video_entity_t cap_ent = {
	.type = TYPE_CAPTURE, .name = "st_cap", .chips = 1, .engines = 16, .minors = 4,
	.ops = &cap_ops,
};

/* ---- user (trigger) jobs through usr_proc ---- */

static DECLARE_COMPLETION(enc_done);
static usr_enc_cb_info enc_info;
static void *enc_priv;

static int enc_cb(void *cb_info, void *user_data)
{
	enc_info = *(usr_enc_cb_info *)cb_info;
	enc_priv = user_data;
	complete(&enc_done);
	return 0;
}

/* two works of one group on the same fd keep their own inputs (Qodo #2) */
static void test_user_chain(unsigned int fd)
{
	struct video_user_work_t *w = kcalloc(2, sizeof(*w), GFP_KERNEL);
	int i;

	if (!w) {
		failures++;
		return;
	}
	for (i = 0; i < 2; i++) {
		w[i].type = TYPE_JPEG_ENC;
		w[i].fd = fd;
		w[i].engine = ALLOC_AUTO;
		w[i].minor = ALLOC_AUTO;
		strcpy(w[i].in_param[0].name, "src_bg_dim");
		w[i].in_param[0].value = 100 + i;
	}
	w[0].next = &w[1];
	ST_EQ(em_user_putjob(w), 0);
	ST_EQ(jpeg_seen, 2);
	ST_EQ(jpeg_bg[0], 100);
	ST_EQ(jpeg_bg[1], 101);
	kfree(w);
}

static DECLARE_COMPLETION(auto_done);
static int auto_cb(int status, void *user_work)
{
	complete(&auto_done);
	return 0;
}

/* an fd em allocates for a job with a callback is freed when it is done (Qodo #14) */
static void test_user_auto_fd(void)
{
	struct video_user_work_t *w = kzalloc(sizeof(*w), GFP_KERNEL);
	unsigned int auto_fd = EM_FD(TYPE_JPEG_ENC, 0, 0, 7);

	if (!w) {
		failures++;
		return;
	}
	w->type = TYPE_JPEG_ENC;
	w->engine = 0;
	w->minor = ALLOC_AUTO;
	strcpy(w->in_param[0].name, "src_fmt");
	w->em_cb_func.callback_job = auto_cb;
	ST_EQ(em_user_putjob(w), 0);
	ST_EQ(w->fd, auto_fd);
	ST_CHECK(wait_for_completion_timeout(&auto_done, HZ) > 0);
	/* free again: the same automatic channel comes back */
	ST_EQ(em_alloc_fd(TYPE_JPEG_ENC, 0, 0, ALLOC_AUTO), auto_fd);
	em_free_fd(auto_fd);
	kfree(w);
}

static void test_user_jobs(void)
{
	usr_buffer_info_t in = { .ddr_id = 0, .addr_pa = 0x9600000, .size = 0x10000 };
	usr_buffer_info_t out = { .ddr_id = 0, .addr_pa = 0x9700000, .size = 0x10000 };
	usr_buffer_info_t ref = { 0 };
	usr_video_jpeg_encode_param_t prm;
	usr_callback_func_t cb = { .callback = enc_cb };
	usr_rc_enc_out rc = { 0 };
	unsigned int fd;
	int ret;

	memset(&prm, 0, sizeof(prm));
	prm.in_frame_info.type = 0x10;	/* yuv420 */
	prm.in_frame_info.dim.w = 640;
	prm.in_frame_info.dim.h = 480;
	prm.jpeg.src_dim.w = 640;
	prm.jpeg.src_dim.h = 480;
	prm.jpeg.image_quality = 70;

	fd = usr_alloc_fd(USR_ENTITY_TYPE_JPEG_ENC, 0, 0, 0);
	ST_EQ(fd, EM_FD(TYPE_JPEG_ENC, 0, 0, 0));

	/* synchronous: usr_proc waits in em and reads the results */
	ret = usr_trigger_video_jpeg_encode(fd, &in, &out, &ref, &prm, &rc, NULL, NULL);
	ST_EQ(ret, 0);
	ST_EQ(jpeg_putjobs, 1);
	ST_EQ(jpeg_in_pa, 0x9600000);
	ST_EQ(jpeg_src_bg, (640 << 16) | 480);
	ST_CHECK(jpeg_props >= 10);
	ST_EQ(rc.out_bs_length, ST_BS_LEN);
	ST_EQ(rc.slice_type, ST_SLICE);

	/* with a callback: returns at once, the result comes later */
	ret = usr_trigger_video_jpeg_encode(fd, &in, &out, &ref, &prm, &rc, &cb, &enc_info);
	ST_EQ(ret, 0);
	ST_CHECK(wait_for_completion_timeout(&enc_done, HZ) > 0);
	ST_EQ(enc_info.fd, fd);
	ST_EQ(enc_info.status, JOB_STATUS_FINISH);
	ST_EQ(enc_info.bs_len, ST_BS_LEN);
	ST_EQ(enc_info.bs_addr_pa, 0x9700000);
	ST_CHECK(enc_priv == &enc_info);
	ST_EQ(jpeg_putjobs, 2);

	/* the entity reserved the output without a reserve_buf: listed nowhere (Qodo #6) */
	ST_CHECK(jpeg_handle_ok);
	ST_EQ(em_query_buffer(fd), 0);

	test_user_chain(fd);
	test_user_auto_fd();

	/* stop goes to the entity */
	ST_EQ(usr_stop_fd(fd), 0);
	ST_EQ(stops, 1);
	ST_EQ(usr_free_fd(fd), 0);
	/* the fd can be had again once freed */
	ST_EQ(usr_alloc_fd(USR_ENTITY_TYPE_JPEG_ENC, 0, 0, 0), fd);
	usr_free_fd(fd);
}

/* ---- graph-service style jobs ---- */

static DECLARE_COMPLETION(cap_done);
static int pre_runs, post_runs, src_cbs, reserves, frees, notifies, last_notify_fd;
static unsigned int reserve_bitmap;
static int last_notify;
static struct video_entity_job_t *cb_job;

static int pre_fn(int fd, int ver, void *in_prop, void *out_prop, void *in_buf0, void *out_buf0,
		  void *in_buf1, void *out_buf1, unsigned int root_time, void *priv)
{
	pre_runs++;
	ST_CHECK(priv == &pre_runs);
	return 0;
}

static int post_fn(int fd, int ver, void *in_prop, void *out_prop, void *in_buf0, void *out_buf0,
		   void *in_buf1, void *out_buf1, unsigned int root_time, void *priv)
{
	post_runs++;
	ST_CHECK(em_get_property_value(out_prop, 0x400, 0) == 1);
	return 0;
}

static int src_cb(void *job)
{
	src_cbs++;
	cb_job = job;
	complete(&cap_done);
	return 0;
}

static int gs_reserve_fail;

static int gs_reserve(void *job, int index, int dir, unsigned int bitmap)
{
	if (gs_reserve_fail)
		return -1;
	reserves++;
	reserve_bitmap = bitmap;
	return 0;
}

static int gs_free(void *binfo, int index, unsigned int bitmap)
{
	frees++;
	return 0;
}

static int vpd_notify(enum notify_type type, int fd)
{
	notifies++;
	last_notify = type;
	last_notify_fd = fd;
	return 0;
}

static struct buffer_operations gs_ops = {
	.buffer_reserve_func = gs_reserve,
	.buffer_free_func = gs_free,
};
static struct vpd_operations vpd_ops = { .entity_notify_handler = vpd_notify };

struct st_job {
	struct video_entity_job_t job;
	struct video_property_t in[32], out[32], bp[32];
};

static struct st_job *new_job(unsigned int fd, int ver, int id)
{
	struct st_job *s = kzalloc(sizeof(*s), GFP_KERNEL);

	if (!s)
		return NULL;
	s->job.fd = fd;
	s->job.ver = ver;
	s->job.id = id;
	s->job.priority = PRIORITY_NORMAL;
	s->job.src_callback = src_cb;
	s->job.in_prop.max_p_num = 32;
	s->job.in_prop.p = s->in;
	s->job.out_prop.max_p_num = 32;
	s->job.out_prop.p = s->out;
	s->job.in_buf.count = 1;
	s->job.out_buf.count = 1;
	s->job.out_buf.buf[0].addr_pa = 0x9800000;
	s->job.out_buf.buf[0].buf_prop.max_p_num = 32;
	s->job.out_buf.buf[0].buf_prop.p = s->bp;
	return s;
}

/* struct video_data_cap_t (0x4c bytes), the capture em_set_param() data */
static unsigned int cap_data[19];

static void test_gs_jobs(void)
{
	struct st_job *s;
	unsigned int fd;
	int i;

	em_register_buffer_ops(&gs_ops);
	em_register_vpd_ops(&vpd_ops);

	fd = em_alloc_fd(TYPE_CAPTURE, 0, 5, 2);
	ST_EQ(fd, 0x10005002);
	ST_EQ(em_alloc_fd(TYPE_CAPTURE, 0, 5, 2), 0);	/* taken */
	ST_CHECK(em_fd_exist(fd));
	ST_EQ(em_query_fd(TYPE_CAPTURE, 0, 5, 2), fd);

	for (i = 0; i < 19; i++)
		cap_data[i] = 0xfefefefe;	/* "not set" */
	cap_data[9] = (1280 << 16) | 720;	/* src_dim */
	cap_data[2] = 0x20;			/* dst_fmt */
	cap_data[5] = (640 << 16) | 360;	/* dst_dim */
	cap_data[13] = 0;			/* cap_feature */
	ST_EQ(em_set_param(fd, 7, cap_data), 0);
	ST_EQ(em_set_param(EM_FD(TYPE_VPE, 0, 0, 0), 7, cap_data), -1);	/* no such entity */

	ST_EQ(em_check_preprocess(fd), 0);
	ST_EQ(em_queue_preprocess(fd, 0, pre_fn, &pre_runs), 0);
	ST_EQ(em_queue_postprocess(fd, 1, post_fn, NULL), 0);
	ST_EQ(em_check_preprocess(fd), 1);
	ST_EQ(em_check_postprocess(fd), 1);

	s = new_job(fd, 7, 1001);
	if (!s) {
		failures++;
		return;
	}
	ST_EQ(em_putjob(&s->job), 0);
	ST_CHECK(wait_for_completion_timeout(&cap_done, HZ) > 0);
	ST_EQ(cap_putjobs, 1);
	ST_EQ(pre_runs, 1);			/* run by the putjob thread before the entity */
	ST_EQ(post_runs, 1);			/* and after it, by the callback thread */
	ST_EQ(em_check_preprocess(fd), 0);	/* one-shot */
	ST_EQ(cap_src_dim, (1280 << 16) | 720);	/* em_set_param() data reached the job */
	ST_EQ(cap_type, 2);			/* src_type the capture builder adds */
	ST_CHECK(cap_pre_ok);
	ST_CHECK(cb_job == &s->job);
	ST_EQ(s->job.status, JOB_STATUS_FINISH);
	/* what goes downstream: dst_dim (in), frame_interlace and buf_clean (out) */
	ST_EQ(em_get_property_value((struct video_properties_t *)&s->job.out_buf.buf[0].buf_prop,
				    0x102, 0), (640 << 16) | 360);
	ST_EQ(em_get_property_value((struct video_properties_t *)&s->job.out_buf.buf[0].buf_prop,
				    0x400, 0), 1);
	ST_CHECK(cap_handle != NULL);
	/* gs: the output buffer layout from the job and its version */
	{
		static struct entity_buffer_info_t info;
		struct em_spec_info_cap spec;
		int n = 0;

		ST_EQ(em_get_entity_buffer_info(&s->job, 1, fd, 7, &info), 1);
		ST_EQ(info.width[0], 640);
		ST_EQ(info.height[0], 360);
		ST_EQ(info.fmt[0], 0x20);
		ST_EQ(em_get_entity_buffer_info(&s->job, 1, fd, 99, &info), -1);
		ST_EQ(em_get_entity_spec(TYPE_CAPTURE, &spec), 0);
		ST_EQ(spec.max_scale_down_ratio.w, 16);
		ST_EQ(em_get_entity_spec(TYPE_DATAIN, &spec), -1);
		ST_CHECK(em_get_align_level_table(&n) != NULL);
		ST_EQ(n, 9);
		ST_EQ(em_signal(fd, SIG_FORCE_KEYFRAME, NULL), 0);	/* capture: no signals */
	}
	ST_EQ(reserves, 1);
	ST_EQ(reserve_bitmap, 0x80);		/* MS_EM << capture's index 0 */
	ST_EQ(em_query_buffer(fd), 1);
	ST_EQ(video_free_buffer(cap_handle), 0);
	ST_EQ(video_free_buffer(cap_handle), -1);	/* double free refused */
	ST_EQ(frees, 1);
	ST_EQ(em_query_buffer(fd), 0);
	ST_EQ(em_get_entity_fail_count(fd), 0);

	/* a failed job: counted, no downstream properties */
	reinit_completion(&cap_done);
	cap_fail_next = 1;
	memset(s->bp, 0, sizeof(s->bp));
	s->job.priority = PRIORITY_FORCE;	/* straight to the entity */
	ST_EQ(em_putjob(&s->job), 0);
	ST_CHECK(wait_for_completion_timeout(&cap_done, HZ) > 0);
	ST_EQ(s->job.status, JOB_STATUS_FAIL);
	ST_EQ(s->bp[0].id, 0);
	ST_EQ(em_get_entity_fail_count(fd), 1);
	ST_EQ(em_get_entity_fail_count(fd), 0);	/* read and reset */
	if (cap_handle)
		video_free_buffer(cap_handle);

	/* a job for a version without parameters is refused */
	s->job.ver = 8;
	ST_EQ(em_putjob(&s->job), -1);
	ST_EQ(cap_putjobs, 2);

	/* ... and, when queued behind a hook, completed as failed (Qodo #11) */
	reinit_completion(&cap_done);
	s->job.priority = PRIORITY_NORMAL;
	ST_EQ(em_queue_preprocess(fd, 0, pre_fn, &pre_runs), 0);
	ST_EQ(em_putjob(&s->job), 0);
	ST_CHECK(wait_for_completion_timeout(&cap_done, HZ) > 0);
	ST_EQ(s->job.status, JOB_STATUS_FAIL);
	ST_EQ(cap_putjobs, 2);
	ST_EQ(em_get_entity_fail_count(fd), 1);
	em_dequeue_preprocess(fd, pre_fn);

	/* a reservation gs refuses gives no handle and no free (Qodo #1) */
	reinit_completion(&cap_done);
	s->job.ver = 7;
	s->job.priority = PRIORITY_FORCE;
	cap_fail_next = 0;
	gs_reserve_fail = 1;
	ST_EQ(em_putjob(&s->job), 0);
	ST_CHECK(wait_for_completion_timeout(&cap_done, HZ) > 0);
	ST_CHECK(cap_handle == NULL);
	ST_EQ(frees, 2);
	ST_EQ(em_query_buffer(fd), 0);
	gs_reserve_fail = 0;

	/* notifications: counted and passed to vpd from signal loss on */
	ST_EQ(video_entity_notify(&cap_ent, fd, VG_SIGNAL_LOSS, 1), 0);
	ST_EQ(notifies, 1);
	ST_EQ(last_notify, VG_SIGNAL_LOSS);
	ST_EQ(last_notify_fd, fd);
	ST_EQ(video_entity_notify(&cap_ent, fd, VG_HW_DELAYED, 1), -3);
	ST_EQ(video_entity_notify(&cap_ent, fd, VG_NOTIFY_TYPE_COUNT, 1), -2);
	ST_EQ(video_entity_notify(&cap_ent, 0, VG_SIGNAL_LOSS, 1), -1);

	ST_EQ(em_stopjob(fd), 0);
	ST_EQ(em_destroy_param(fd, 7), 0);
	ST_EQ(em_destroy_param(fd, 7), -1);
	/* a freed fd does not pass its parameters and hooks on (Qodo #4) */
	ST_EQ(em_set_param(fd, 9, cap_data), 0);
	ST_EQ(em_queue_postprocess(fd, 0, post_fn, NULL), 0);
	em_free_fd(fd);
	ST_EQ(em_alloc_fd(TYPE_CAPTURE, 0, 5, 2), fd);
	ST_EQ(em_check_postprocess(fd), 0);
	s->job.ver = 9;
	ST_EQ(em_putjob(&s->job), -1);		/* version 9 is gone */
	em_free_fd(fd);
	em_register_vpd_ops(NULL);
	/* give em's buffer operations back to open_gs (gs_init re-attaches them) */
	em_register_buffer_ops(NULL);
	gs_init();
	kfree(s);
}

/* em_set_param() of the jpeg encoder: its data in this build's layout */
static void test_jpeg_param(void)
{
	static struct video_data_jpeg_e_t d;
	unsigned int fd = em_alloc_fd(TYPE_JPEG_ENC, 0, 0, 1);
	unsigned int *w = (unsigned int *)&d;
	int i;

	for (i = 0; i < sizeof(d) / 4; i++)
		w[i] = 0xfefefefe;
	d.pch = 0;
	d.src_dim = (1280 << 16) | 720;
	d.qp_value = 70;
	ST_EQ(em_set_param(fd, 3, &d), 0);
	ST_EQ(em_destroy_param(fd, 3), 0);
	ST_EQ(em_set_param(EM_FD(TYPE_JPEG_ENC, 0, 0, 1), 3, NULL), -1);
	em_free_fd(fd);
}

/* ---- a gs graph: capture -> jpeg over one fixed pool ---- */

static DECLARE_COMPLETION(graph_idle);
static int graph_idle_ver;

static int graph_notify(int status, int graph_ver_id, void *priv)
{
	if (status == GRAPH_VER_IDLE && graph_ver_id == graph_idle_ver)
		complete(&graph_idle);
	return 0;
}

#define G_POOL_ORDER	9		/* 2 MiB, the largest block this kernel gives */
#define G_BUF_SIZE	0x40000

static void test_graph(void)
{
	struct video_data_jpeg_e_t jd;
	BUFFER_POOL_HDL pools[GS_MAX_HYBRID_POOL_MEMBERS] = { NULL };
	struct video_bufinfo_t bi;
	mspool_info_t m;
	POOL_LAYOUT_HDL lay;
	APPLY_LIST_HDL al;
	GRAPH_HDL g;
	struct page *pg;
	unsigned int cap[19];
	int ver1, ver2, i, retries = 0;
	unsigned long t;

	pg = alloc_pages(GFP_KERNEL | __GFP_ZERO, G_POOL_ORDER);
	ST_CHECK(pg != NULL);
	if (!pg)
		return;
	g_pool_pa = page_to_phys(pg);
	g_pool_size = PAGE_SIZE << G_POOL_ORDER;

	g_cap_fd = em_alloc_fd(TYPE_CAPTURE, 0, 6, 0);
	g_enc_fd = em_alloc_fd(TYPE_JPEG_ENC, 0, 0, 1);
	ST_EQ(g_cap_fd, EM_FD(TYPE_CAPTURE, 0, 6, 0));
	ST_EQ(g_enc_fd, EM_FD(TYPE_JPEG_ENC, 0, 0, 1));
	for (i = 0; i < 19; i++)
		cap[i] = EM_PROPERTY_NULL_VALUE;
	cap[2] = 0x10;				/* dst_fmt yuv420 */
	cap[3] = (640 << 16) | 360;		/* dst_bg_dim */
	cap[5] = (640 << 16) | 360;		/* dst_dim */
	ST_EQ(em_set_param(g_cap_fd, 1, cap), 0);
	memset(&jd, 0xfe, sizeof(jd));
	jd.pch = 0;
	jd.src_fmt = 0x10;
	jd.src_bg_dim = (640 << 16) | 360;
	jd.qp_value = 70;
	ST_EQ(em_set_param(g_enc_fd, 1, &jd), 0);

	memset(&m, 0, sizeof(m));
	m.name = "st_pool";
	m.size = g_pool_size;
	m.type = POOL_FIXED_SIZE;
	ST_EQ(gs_create_hybrid_buffer_pool(&m, 1, g_pool_pa), 0);
	ST_CHECK(m.pool != NULL);
	if (!m.pool)
		goto out_fds;
	pools[0] = m.pool;
	lay = gs_new_pool_layout(m.pool);
	ST_CHECK(lay != NULL);
	ST_EQ(gs_change_fix_pool_layout_count(lay, G_BUF_SIZE, 4, 0, 0), 0);

	g = gs_create_graph(graph_notify, NULL, "st_graph");
	ST_CHECK(g != NULL);
	if (!g)
		goto out_pool;
	ver1 = gs_new_graph_version(g, 1);
	ST_CHECK(ver1 > 0);
	memset(&bi, 0, sizeof(bi));
	bi.count = 1;
	bi.buf[0].mtype = TYPE_FIX_MEM;
	bi.buf[0].btype = 0x10;
	bi.buf[0].size = G_BUF_SIZE;
	bi.buf[0].width = 640;
	bi.buf[0].height = 360;
	ST_EQ(gs_add_link(ver1, g_cap_fd, g_enc_fd, pools, &bi, "st_cap_out", NULL), 0);
	ST_EQ(gs_set_buffer_count(ver1, "st_cap_out", 3, MAX_BUF_COUNT), 0);

	graph_mode = 1;
	al = gs_create_apply_list();
	ST_CHECK(al != NULL);
	ST_EQ(gs_add_graph_to_apply_list(al, ver1), 0);
	ST_EQ(gs_apply(al), 0);
	gs_destroy_apply_list(al);

	/* frames flow: the capture fills buffers, the encoder takes each of them */
	t = jiffies + 2 * HZ;
	while (atomic_read(&g_enc_jobs) < 8 && time_before(jiffies, t))
		msleep(10);
	ST_CHECK(atomic_read(&g_enc_jobs) >= 8);
	ST_CHECK(atomic_read(&g_cap_jobs) >= atomic_read(&g_enc_jobs));
	ST_EQ(atomic_read(&g_bad_in), 0);
	ST_EQ(atomic_read(&g_bad_ver), 0);
	ST_EQ(atomic_read(&g_resv_fail), 0);

	/* stop: an empty version 2; version 1 goes idle once its jobs are back */
	graph_idle_ver = ver1;
	ver2 = gs_new_graph_version(g, 2);
	ST_CHECK(ver2 > 0);
	al = gs_create_apply_list();
	ST_EQ(gs_add_graph_to_apply_list(al, ver2), 0);
	ST_EQ(gs_apply(al), 0);
	gs_destroy_apply_list(al);
	ST_CHECK(wait_for_completion_timeout(&graph_idle, 5 * HZ) > 0);
	flush_workqueue(wq);
	graph_mode = 0;
	ST_EQ(em_query_buffer(g_cap_fd), 0);
	ST_EQ(em_query_buffer(g_enc_fd), 0);
	/*
	 * gs may report a version idle on its apply timeout while jobs are still
	 * coming back (as the vendor does); vpd retries the delete, so does this
	 */
	t = jiffies + 2 * HZ;
	while ((i = gs_del_graph_version(ver1)) == GS_OLD_VERSION_NOT_FINISH &&
	       time_before(jiffies, t)) {
		retries++;
		msleep(10);
	}
	ST_EQ(i, 0);
	ST_EQ(gs_destroy_graph(g), 0);
	pr_info("em_selftest: graph ran %d capture and %d encoder jobs (delete retried %d times)\n",
		atomic_read(&g_cap_jobs), atomic_read(&g_enc_jobs), retries);
out_pool:
	ST_EQ(gs_destroy_buffer_pool(m.pool), 0);
out_fds:
	em_free_fd(g_cap_fd);
	em_free_fd(g_enc_fd);
	__free_pages(pg, G_POOL_ORDER);
}

static void test_names(void)
{
	char name[EM_QUERY_NAME_LEN];
	unsigned int fd = em_alloc_fd(TYPE_JPEG_ENC, 0, ALLOC_AUTO, ALLOC_AUTO);

	ST_EQ(fd, EM_FD(TYPE_JPEG_ENC, 0, 0, 7));	/* automatic: the last minor */
	ST_EQ(em_query_entity_name(fd, name, sizeof(name)), 0);
	ST_CHECK(!strcmp(name, "st_jpeg_0_0_7"));
	ST_EQ(em_query_entity_fd(name), fd);
	ST_EQ(em_query_propertyid(TYPE_JPEG_ENC, "image_quality"), 0x802);
	ST_EQ(em_query_propertystr(TYPE_JPEG_ENC, 0x802, name), 1);
	ST_CHECK(!strcmp(name, "image_quality"));
	em_free_fd(fd);
	ST_EQ(em_alloc_fd(0x55, 0, 0, 0), 0);		/* no such entity */
}

static int __init st_init(void)
{
	wq = alloc_ordered_workqueue("em_selftest", 0);
	if (!wq)
		return -ENOMEM;
	if (video_entity_register(&jpeg_ent) || video_entity_register(&cap_ent)) {
		pr_err("em_selftest: register failed\n");
		video_entity_deregister(&jpeg_ent);
		destroy_workqueue(wq);
		return -EINVAL;
	}
	ST_EQ(video_entity_register(&jpeg_ent), -1);	/* one entity per type */
	test_names();
	test_jpeg_param();
	test_user_jobs();
	test_graph();		/* before test_gs_jobs: that one replaces gs's buffer ops */
	test_gs_jobs();
	flush_workqueue(wq);
	pr_info("em_selftest: %d checks, %d failed\n", checks, failures);
	if (failures) {
		video_entity_deregister(&cap_ent);
		video_entity_deregister(&jpeg_ent);
		destroy_workqueue(wq);
		return -EINVAL;
	}
	return 0;
}

static void __exit st_exit(void)
{
	video_entity_deregister(&cap_ent);
	video_entity_deregister(&jpeg_ent);
	destroy_workqueue(wq);
}

module_init(st_init);
module_exit(st_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("open_em/open_ms/open_usr_proc on-target self test (test only)");
