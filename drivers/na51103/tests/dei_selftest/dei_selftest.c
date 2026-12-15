// SPDX-License-Identifier: GPL-2.0
/*
 * dei_selftest.ko: on-target test of open_kdrv_dei and open_kflow_dei.
 *
 *  - kdrv: heads of engine jobs through dei_drv_ctl_put_job(): one job,
 *    several jobs chained in one list, a refused job next to a good one,
 *    a burst of heads queued behind each other; every callback has to come
 *    with the right status.
 *  - kflow: em jobs through the "kflow_dei" entity's putjob (looked up
 *    with em_get_entity_info_by_fd, as em_putjob would call it): a D1
 *    frame, a two-stripe 1920-wide job, a chain of two jobs, a job
 *    with bad properties (fails, still calls back).
 *  - pixels (pixels=1, qemu-bench's DEI model deinterlaces): a
 *    progressive picture whose bottom field has a block the top one has
 *    not comes back whole through motion-adaptive deinterlacing (kdrv
 *    4:2:2, and an em job with kflow's defaults into 4:2:0); all static
 *    keeps the block (a weave), all motion (bob) loses the last odd row
 *    to its neighbour; without detectors the fields are woven.
 *
 * The buffers are at 0x09600000..0x09c00000 (past Linux and the HDAL area on the AHB
 * board's layout). Every check is logged; insmod fails (-EINVAL) if one
 * does not hold.
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <kflow_common/em.h>
#include <kdrv_videoprocess/kdrv_dei.h>
#include <kflow_videoprocess/di_ioctl.h>

static int failures, checks;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("dei_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("dei_selftest: line %d: %s = %lld, expected %lld\n", \
		       __LINE__, #a, _a, _b); \
	} \
} while (0)

#define SRC_PA	0x09600000
#define DST_PA	0x09a00000	/* 4 MiB past SRC_PA: no job here reads further */
#define AREA	0x00600000	/* SRC_PA.. mapped for the pixel checks */

static int pixels;
module_param(pixels, int, 0444);
MODULE_PARM_DESC(pixels, "check the destination pixels (needs the engine model)");

static u8 *area;
#define VA(pa)	(area + ((pa) - SRC_PA))

/*
 * A progressive 64 x 2h picture (a ramp without wraps, Cb by the line) as
 * an interleaved frame at SRC_PA (line stride 64 * 2); its bottom field
 * has a 16x6 block (Y 0xeb) at x 16, field rows 4..9, the top one not.
 */
static u8 prog_px(unsigned int x, unsigned int y, unsigned int c)
{
	switch (c) {
	case 0: return 0x50 + y;		/* Cb */
	case 2: return 0x90;			/* Cr */
	default: return x + (c == 3) + 2 * y;	/* Y0, Y1 */
	}
}

static void fill_prog(unsigned int h2)
{
	unsigned int x, y;

	for (y = 0; y < h2; y++)
		for (x = 0; x < 64 * 2; x++) {
			u8 v = prog_px(x / 4 * 2, y, x % 4);

			if ((y & 1) && y / 2 >= 4 && y / 2 < 10 && x / 2 >= 16 && x / 2 < 32 && (x & 1))
				v = 0xeb;
			VA(SRC_PA)[y * 128 + x] = v;
		}
}

/* 4:2:2 destination rows (64 wide) that differ from the picture */
static unsigned int check_prog(unsigned int h2)
{
	unsigned int x, y, bad = 0;

	for (y = 0; y < h2; y++)
		for (x = 0; x < 64 * 2; x++)
			if (VA(DST_PA)[y * 128 + x] != prog_px(x / 4 * 2, y, x % 4)) {
				bad++;
				break;
			}
	return bad;
}

/* ---- kdrv ---- */

struct st_head {
	struct dei_drv_job_head head;
	struct dei_drv_job jobs[4];
	struct completion done;
	int calls;
};

static void st_head_cb(struct dei_drv_job_head *h)
{
	struct st_head *s = container_of(h, struct st_head, head);

	s->calls++;
	complete(&s->done);
}

static void st_cfg(struct dei_drv_job_cfg *c, unsigned int x)
{
	memset(c, 0, sizeof(*c));
	c->src.fmt = DEI_DRV_SRC_YUV422_INTER;
	c->src.addr[0] = SRC_PA;
	c->src.addr[1] = SRC_PA + 1920 * 2;
	c->src.bg_w = 1920;
	c->src.bg_h = 576;	/* source heights: the frame's (two fields) */
	c->src.x = x;
	c->src.w = 720;
	c->src.h = 576;
	c->dst.fmt = DEI_DRV_DST_YUV420;
	c->dst.addr[0] = DST_PA;
	c->dst.bg_w = 1920;
	c->dst.bg_h = 576;
	c->dst.x = x;
	c->dst.w = 720;
	c->dst.h = 576;
	c->ch_en[0] = 1;
	c->di.spdi_en = 1;
	c->di.top_motion_en = 1;
	c->di.bot_motion_en = 1;
}

static void st_head_init(struct st_head *s, int n)
{
	int i;

	memset(s, 0, sizeof(*s));
	init_completion(&s->done);
	INIT_LIST_HEAD(&s->head.job_list);
	for (i = 0; i < n; i++) {
		st_cfg(&s->jobs[i].cfg, i * 480);
		list_add_tail(&s->jobs[i].list, &s->head.job_list);
	}
	s->head.job_num = n;
	s->head.callback = st_head_cb;
}

#define BURST 12

static void test_kdrv(void)
{
	struct st_head *s = kcalloc(BURST, sizeof(*s), GFP_KERNEL);
	int i;

	if (!s) {
		failures++;
		return;
	}
	ST_EQ(dei_drv_eng_get_chip_num(), 1);
	ST_EQ(dei_drv_eng_get_eng_num(), 1);

	st_head_init(&s[0], 1);
	ST_EQ(dei_drv_ctl_put_job(&s[0].head), DEI_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
	ST_EQ(s[0].calls, 1);
	ST_EQ(s[0].head.status, DEI_DRV_STS_DONE);
	ST_EQ(s[0].jobs[0].status, DEI_DRV_STS_DONE);

	/* two jobs in one list */
	st_head_init(&s[0], 2);
	ST_EQ(dei_drv_ctl_put_job(&s[0].head), DEI_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
	ST_EQ(s[0].head.status, DEI_DRV_STS_DONE);
	ST_EQ(s[0].jobs[1].status, DEI_DRV_STS_DONE);

	/* a refused job (misaligned window) next to a good one */
	st_head_init(&s[0], 2);
	s[0].jobs[1].cfg.src.x = 2;
	ST_EQ(dei_drv_ctl_put_job(&s[0].head), DEI_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
	ST_EQ(s[0].jobs[0].status, DEI_DRV_STS_DONE);
	ST_EQ(s[0].jobs[1].status, DEI_DRV_STS_ERROR);
	ST_EQ(s[0].head.status, DEI_DRV_STS_ERROR);

	/* only refused jobs: failed without the engine */
	st_head_init(&s[0], 1);
	s[0].jobs[0].cfg.dst.fmt = 9;
	ST_EQ(dei_drv_ctl_put_job(&s[0].head), DEI_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
	ST_EQ(s[0].head.status, DEI_DRV_STS_ERROR);

	/* a head that lies about its job count is refused at once */
	st_head_init(&s[0], 2);
	s[0].head.job_num = 3;
	ST_EQ(dei_drv_ctl_put_job(&s[0].head), DEI_DRV_STS_ERROR);
	ST_EQ(s[0].calls, 1);
	ST_EQ(dei_drv_ctl_put_job(NULL), DEI_DRV_STS_ERROR);

	/* a burst: queued behind each other, completed in order */
	for (i = 0; i < BURST; i++) {
		st_head_init(&s[i], 1 + i % 3);
		ST_EQ(dei_drv_ctl_put_job(&s[i].head), DEI_DRV_STS_OK);
	}
	for (i = 0; i < BURST; i++) {
		ST_CHECK(wait_for_completion_timeout(&s[i].done, 3 * HZ) > 0);
		ST_EQ(s[i].head.status, DEI_DRV_STS_DONE);
		ST_EQ(s[i].calls, 1);
	}

	/* pixels: a 64x64 interleaved frame (32-line fields) into a 64x64 4:2:2 frame */
	for (i = 0; pixels && area && i < 4; i++) {
		struct dei_drv_job_cfg *c = &s[0].jobs[0].cfg;

		fill_prog(64);
		memset(VA(DST_PA), 0, 64 * 64 * 2);
		st_head_init(&s[0], 1);
		c->src.addr[1] = SRC_PA + 64 * 2;
		c->src.bg_w = c->src.w = 64;
		c->src.bg_h = c->src.h = 64;
		c->src.x = c->dst.x = 0;
		c->dst.fmt = DEI_DRV_DST_YUV422;
		c->dst.bg_w = c->dst.w = 64;
		c->dst.bg_h = c->dst.h = 64;
		c->di.md_th = 10;
		c->di.ela_l_th = 20;
		c->di.all_static = i == 1;
		c->di.all_motion = i == 2;
		if (i == 3)
			c->di.top_motion_en = c->di.bot_motion_en = 0;
		ST_EQ(dei_drv_ctl_put_job(&s[0].head), DEI_DRV_STS_OK);
		ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
		ST_EQ(s[0].jobs[0].status, DEI_DRV_STS_DONE);
		if (i == 0) {			/* motion-adaptive: the picture */
			ST_EQ(check_prog(64), 0);
		} else if (i == 2) {		/* bob: the last row is the one above */
			ST_EQ(check_prog(63), 0);
			ST_EQ(VA(DST_PA)[63 * 128 + 1], prog_px(0, 62, 1));
		} else {			/* a weave: the block in its 6 rows */
			ST_EQ(check_prog(64), 6);
			ST_EQ(VA(DST_PA)[9 * 128 + 16 * 2 + 1], 0xeb);
		}
	}
	if (pixels && area)
		pr_info("dei_selftest: kdrv pixels: motion-adaptive, all static, all motion, no detectors\n");
	kfree(s);
}

/* ---- kflow through the em entity ---- */

struct st_job {
	struct video_entity_job_t job;
	struct video_property_t in[16], out[4];
};

static DECLARE_COMPLETION(root_done);
static int root_calls;

static int st_root_cb(void *job)
{
	root_calls++;
	complete(&root_done);
	return 0;
}

static void st_job_init(struct st_job *s, void *entity, unsigned int w, unsigned int h,
			unsigned int didn)
{
	int n = 0;

	memset(s, 0, sizeof(*s));
	s->job.fd = EM_FD(TYPE_DI, 0, 0, 0);
	s->job.entity = entity;
	s->job.callback = st_root_cb;
	s->job.in_prop.max_p_num = 16;
	s->job.in_prop.p = s->in;
	s->job.out_prop.max_p_num = 4;
	s->job.out_prop.p = s->out;
#define P(i, v) do { s->in[n].id = (i); s->in[n].value = (v); n++; } while (0)
	P(ID_SRC_FMT, 0x20);
	P(ID_SRC_BG_DIM, (w << 16) | h);
	P(ID_SRC_DIM, (w << 16) | h);
	P(ID_DST_FMT, 0x10);
	P(ID_DST_BG_DIM, (w << 16) | h);
	P(ID_DST_DIM, (w << 16) | h);
	P(ID_FRAME_INTERLACE, 1);
	P(0x703, didn);
#undef P
	s->job.in_buf.count = 1;
	s->job.in_buf.buf[0].addr_pa = SRC_PA;
	s->job.in_buf.buf[0].size = w * h * 2;	/* one 4:2:2 frame */
	s->job.out_buf.count = 1;
	s->job.out_buf.buf[0].addr_pa = DST_PA;
	s->job.out_buf.buf[0].size = w * h * 3 / 2;
}

static void test_kflow(void)
{
	struct st_job *s = kcalloc(2, sizeof(*s), GFP_KERNEL);
	struct video_entity_t *e = NULL;
	void *container = NULL;
	char name[32] = "";
	unsigned int fd;

	if (!s) {
		failures++;
		return;
	}
	fd = em_alloc_fd(TYPE_DI, 0, 0, 0);	/* what gs does before a job */
	ST_EQ(fd, EM_FD(TYPE_DI, 0, 0, 0));
	em_get_entity_info_by_fd(EM_FD(TYPE_DI, 0, 0, 0), (void **)&e, &container);
	ST_CHECK(e != NULL);
	if (!e) {
		kfree(s);
		em_free_fd(fd);
		return;
	}
	ST_EQ(e->type, TYPE_DI);
	ST_EQ(em_query_entity_name(EM_FD(TYPE_DI, 0, 0, 0), name, sizeof(name)), 0);
	ST_CHECK(!strcmp(name, "kflow_dei_0_0_0"));

	/* D1: a 720x576 frame of two 288-line fields, spatial + temporal deinterlace */
	st_job_init(&s[0], e, 720, 576, 0x30);
	root_calls = 0;
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(root_calls, 1);
	ST_EQ(s[0].job.status, JOB_STATUS_FINISH);

	/* 960H NTSC (960x480), the widest interlaced norm of vcap316 */
	st_job_init(&s[0], e, 960, 480, 0x30);
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(s[0].job.status, JOB_STATUS_FINISH);

	/* 1920 wide: two stripes, one callback */
	st_job_init(&s[0], e, 1920, 576, 0x20);
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(s[0].job.status, JOB_STATUS_FINISH);

	/* a chain: one callback, on the root, after both */
	st_job_init(&s[0], e, 720, 576, 0x20);
	st_job_init(&s[1], e, 720, 480, 0x20);
	s[0].job.next_job = &s[1].job;
	root_calls = 0;
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(root_calls, 1);
	ST_EQ(s[0].job.status, JOB_STATUS_FINISH);
	ST_EQ(s[1].job.status, JOB_STATUS_FINISH);

	/* pixels: kflow's DIE defaults (every detector on, threshold 10), 4:2:0 */
	if (pixels && area) {
		unsigned int i, bad = 0;

		fill_prog(64);
		memset(VA(DST_PA), 0, 64 * 64 * 2);
		st_job_init(&s[0], e, 64, 64, 0x20);
		reinit_completion(&root_done);
		ST_EQ(e->ops->putjob(&s[0].job), 0);
		ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
		ST_EQ(s[0].job.status, JOB_STATUS_FINISH);
		for (i = 0; i < 64 * 64; i++)
			bad += VA(DST_PA)[i] != prog_px((i % 64) & ~1u, i / 64, 1 + 2 * (i & 1));
		/* the chroma pairs Cr first: NA51103 / NA51068 YUV420 is NV21 */
		for (i = 0; i < 64 * 32; i++)
			bad += VA(DST_PA)[64 * 64 + i] != prog_px(0, i / 64 * 2, !(i & 1) * 2);
		ST_EQ(bad, 0);
		pr_info("dei_selftest: kflow pixels: the interleaved frame deinterlaced into 4:2:0\n");
	}

	/* a field-height source into a frame: refused, not half written */
	st_job_init(&s[0], e, 720, 576, 0x20);
	s[0].in[1].value = (720 << 16) | 288;
	s[0].in[2].value = (720 << 16) | 288;
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(s[0].job.status, JOB_STATUS_FAIL);

	/* bad properties: the job fails, the callback still comes */
	st_job_init(&s[0], e, 720, 576, 0x20);
	s[0].in[0].value = 0x10;	/* a YUV420 source */
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(s[0].job.status, JOB_STATUS_FAIL);

	/* a 1080i frame (1080 lines) is not 16-aligned: the engine refuses it */
	st_job_init(&s[0], e, 1920, 1080, 0x20);
	reinit_completion(&root_done);
	ST_EQ(e->ops->putjob(&s[0].job), 0);
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(s[0].job.status, JOB_STATUS_FAIL);

	/* a job for a minor the entity does not have is rejected */
	st_job_init(&s[0], e, 720, 576, 0);
	s[0].job.fd = EM_FD(TYPE_DI, 0, 0, 4000);
	ST_EQ(e->ops->putjob(&s[0].job), -1);
	ST_EQ(e->ops->stop(EM_FD(TYPE_DI, 0, 0, 0)), 0);
	em_free_fd(fd);
	kfree(s);
}

/* ---- TMNR references: reserved through em's buffer operations ---- */

static int reserves, frees;

static int st_reserve(void *job, int index, int dir, unsigned int bitmap)
{
	reserves++;
	return 0;
}

static int st_free(void *binfo, int index, unsigned int bitmap)
{
	frees++;
	return 0;
}

static struct buffer_operations st_buf_ops = {
	.buffer_reserve_func = st_reserve,
	.buffer_free_func = st_free,
};

static void test_refs(void)
{
	unsigned int fd = em_alloc_fd(TYPE_DI, 0, 0, 1);
	fd_di_en_info_t en = { (int)fd, 1 };
	fd_di_gmm_param_t gp = { .fd = (int)fd };
	struct video_entity_t *e = NULL;
	void *container = NULL;
	struct st_job *s;
	int i;

	ST_EQ(fd, EM_FD(TYPE_DI, 0, 0, 1));
	em_get_entity_info_by_fd(fd, (void **)&e, &container);
	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!e || !container || !s) {
		failures++;
		kfree(s);
		em_free_fd(fd);
		return;
	}
	/* through the exported module interface */
	ST_EQ(dei_module_set(DI_IOC_SET_TMNR_ENABLE, (unsigned long)&en), 0);
	en.enable = 0;
	ST_EQ(dei_module_get(DI_IOC_GET_TMNR_ENABLE, (unsigned long)&en), 0);
	ST_EQ(en.enable, 1);
	ST_EQ(dei_module_get(DI_IOC_GET_GMM_INFO, (unsigned long)&gp), 0);
	ST_EQ(gp.param.gmm_alpha, 32);
	ST_EQ(dei_module_set(DI_IOC_GET_GMM_INFO, (unsigned long)&gp), -1);	/* not a set */

	em_register_buffer_ops(&st_buf_ops);
	for (i = 0; i < 3; i++) {
		st_job_init(s, e, 720, 576, 0x31);
		s->job.fd = fd;
		s->job.container = container;
		s->job.internal_flags = FLAGS_PUTJOB;
		s->job.in_buf.buf[0].addr_pa = SRC_PA + i * 0x100000;
		reinit_completion(&root_done);
		ST_EQ(e->ops->putjob(&s->job), 0);
		ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
		ST_EQ(s->job.status, JOB_STATUS_FINISH);
	}
	ST_EQ(reserves, 3);	/* every source kept as a reference */
	ST_EQ(frees, 1);	/* only the two newest stay */
	ST_EQ(e->ops->stop(fd), 0);
	ST_EQ(frees, 3);	/* stop drops them */
	em_register_buffer_ops(NULL);
	em_free_fd(fd);
	kfree(s);
}

static int __init dei_selftest_init(void)
{
	if (pixels) {
		area = memremap(SRC_PA, AREA, MEMREMAP_WB);
		ST_CHECK(area != NULL);
	}
	test_kdrv();
	test_kflow();
	test_refs();
	if (area)
		memunmap(area);
	pr_info("dei_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit dei_selftest_exit(void)
{
}

module_init(dei_selftest_init);
module_exit(dei_selftest_exit);
MODULE_DESCRIPTION("open_kdrv_dei / open_kflow_dei self test");
MODULE_LICENSE("GPL");
