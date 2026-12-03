// SPDX-License-Identifier: GPL-2.0
/*
 * di_selftest.ko: on-target test of open_dei321_drv and open_kflow_di
 * (it runs against the vendor's dei321_drv.ko / kflow_di.ko as well: the
 * interfaces are theirs, which is how the open ones were compared with
 * them, list command for list command, under qemu-bench's engine trace).
 *
 *  - kdrv: lists of dei321 jobs through kdrv_dei321_trigger(): one job
 *    with every field set, three jobs in one list, a burst of lists queued
 *    behind each other; every callback has to come, each config DONE.
 *  - kflow: em jobs through the "kflow_di" entity's putjob (looked up with
 *    em_get_entity_info_by_fd, as em_putjob would): D1 fields in two
 *    progressive and interleaved, 960H, a chain, a 4:2:0 destination,
 *    TMNR and GMM on through di_module_set() (references through em's
 *    buffer operations), bad properties and a source wider than
 *    max_h_size (fail, still call back), a minor out of range.
 *  - pixels (pixels=1, qemu-bench's DEI321 model weaves the fields): the
 *    destination of a kdrv job and of an em job holds the two fields'
 *    lines alternately.
 *
 * Buffers at 0x07000000.. (the boards' HDAL media area, past Linux's
 * mem=). Every check is logged; insmod fails (-EINVAL) if one does not
 * hold.
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <kflow_common/em.h>
#include <kdrv_videoprocess/dei321_drv.h>
#include <kflow_videoprocess/di_ioctl.h>

static int pixels;
module_param(pixels, int, 0444);
MODULE_PARM_DESC(pixels, "check the destination pixels (needs the engine model)");

static int vendor;
module_param(vendor, int, 0444);
MODULE_PARM_DESC(vendor, "running on the vendor modules: skip the failing job");

static int failures, checks;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("di_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("di_selftest: line %d: %s = %lld, expected %lld\n", \
		       __LINE__, #a, _a, _b); \
	} \
} while (0)

#define SRC_PA		0x07000000
#define BOT_PA		0x07400000
#define DST_PA		0x07800000
#define WORK_PA		0x07c00000	/* engine state buffers of the kdrv jobs */
#define AREA_SIZE	0x01000000

static u8 *area;		/* SRC_PA.. mapped */

#define VA(pa)		(area + ((pa) - SRC_PA))

static u8 pix(unsigned int x, unsigned int y, unsigned int field)
{
	return (u8)(x * 7 + y * 13 + field * 101);
}

/* a field of w x h 4:2:2 pixels, line stride w * 2 * step */
static void fill_field(u32 pa, unsigned int w, unsigned int h, unsigned int step,
		       unsigned int field)
{
	unsigned int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w * 2; x++)
			VA(pa)[y * w * 2 * step + x] = pix(x, y, field);
}

/* the woven frame: line r is field r & 1's line r / 2 */
static int check_woven(u32 pa, unsigned int w, unsigned int h)
{
	unsigned int x, y, bad = 0;

	for (y = 0; y < h; y++)
		for (x = 0; x < w * 2; x++)
			if (VA(pa)[y * w * 2 + x] != pix(x, y / 2, y & 1))
				bad++;
	if (bad)
		pr_err("di_selftest: %u of %u bytes differ\n", bad, w * h * 2);
	return bad;
}

/* ---- kdrv ---- */

struct st_list {
	struct dei321_job_list_s list;
	struct dei321_config_s cfg[3];
	struct completion done;
	int calls;
};

static void st_list_cb(void *param)
{
	struct st_list *s = container_of(param, struct st_list, list);

	s->calls++;
	complete(&s->done);
}

static void st_list_init(struct st_list *s, int n)
{
	int i;

	memset(s, 0, sizeof(*s));
	VOS_INIT_LIST_HEAD(&s->list.job_list);
	VOS_INIT_LIST_HEAD(&s->list.drv_job_list);
	s->list.callback = st_list_cb;
	s->list.job_num = n;
	init_completion(&s->done);
	for (i = 0; i < n; i++)
		vos_list_add_tail(&s->cfg[i].config_list, &s->list.job_list);
}

/* a plain D1 job: w x 2h frame from two w x h field planes */
static void st_cfg_plain(struct dei321_config_s *c, unsigned int w, unsigned int h)
{
	c->src_type = SRC_TYPE_YUV422_PRO;
	c->des_type = DES_TYPE_YUV422_PRO;
	c->glb_ctl.spdi_en = 1;
	c->glb_ctl.ch0_en = 1;
	c->roi_param.src_width = w;
	c->roi_param.src_height = h;
	c->roi_param.src_in_width = w;
	c->roi_param.src_in_height = h;
	c->roi_param.des_width = w;
	c->roi_param.des_height = 2 * h;
	c->roi_param.out_width = w;
	c->roi_param.out_height = 2 * h;
	c->dma_param.top_src_addr = SRC_PA;
	c->dma_param.bot_src_addr = BOT_PA;
	c->dma_param.des_ch0_res0_dp0_addr = DST_PA;
}

/* every field of the job a different value, to see where each one goes */
static void st_cfg_all(struct dei321_config_s *c, u8 seed)
{
	u8 *p = (u8 *)&c->glb_ctl;
	size_t i;

	c->src_type = SRC_TYPE_YUV422_INTER;
	c->des_type = DES_TYPE_YUV420_YC;
	c->ref_type = REF_TYPE_YUV422_INTER;
	for (i = 0; i < offsetof(struct dei321_config_s, job_status) -
		    offsetof(struct dei321_config_s, glb_ctl); i++)
		p[i] = (u8)(seed + i * 37);
	/* addresses inside the work area (a compressed destination: not drawn) */
	for (i = 0; i < sizeof(c->dma_param) / 4; i++)
		((u32 *)&c->dma_param)[i] = WORK_PA + i * 0x10000;
}

static void test_kdrv(void)
{
	struct st_list *s = kcalloc(4, sizeof(*s), GFP_KERNEL);
	int i, j;

	if (!s) {
		failures++;
		return;
	}
	/* one job, every field set */
	st_list_init(&s[0], 1);
	st_cfg_all(&s[0].cfg[0], 1);
	ST_EQ(kdrv_dei321_trigger(0, &s[0].list), 0);
	ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
	ST_EQ(s[0].calls, 1);
	ST_EQ(s[0].cfg[0].job_status, STATUS_DONE);

	/* three in one list, each des_type */
	st_list_init(&s[0], 3);
	for (i = 0; i < 3; i++) {
		st_cfg_plain(&s[0].cfg[i], 720, 288);
		s[0].cfg[i].des_type = i * 2;
		s[0].cfg[i].dma_param.des_ch0_res0_dp0_addr = DST_PA + i * 0x100000;
	}
	ST_EQ(kdrv_dei321_trigger(0, &s[0].list), 0);
	ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
	ST_EQ(s[0].calls, 1);
	for (i = 0; i < 3; i++)
		ST_EQ(s[0].cfg[i].job_status, STATUS_DONE);

	/* a burst: four lists queued at once, each called back once */
	for (i = 0; i < 4; i++) {
		st_list_init(&s[i], 1 + i % 3);
		for (j = 0; j < 1 + i % 3; j++)
			st_cfg_plain(&s[i].cfg[j], 704, 240);
	}
	for (i = 0; i < 4; i++)
		ST_EQ(kdrv_dei321_trigger(0, &s[i].list), 0);
	for (i = 0; i < 4; i++) {
		ST_CHECK(wait_for_completion_timeout(&s[i].done, 2 * HZ) > 0);
		ST_EQ(s[i].calls, 1);
		ST_EQ(s[i].cfg[0].job_status, STATUS_DONE);
	}

	/* pixels: 720x288 fields woven into 720x576 */
	if (pixels && area) {
		fill_field(SRC_PA, 720, 288, 1, 0);
		fill_field(BOT_PA, 720, 288, 1, 1);
		memset(VA(DST_PA), 0, 720 * 576 * 2);
		st_list_init(&s[0], 1);
		st_cfg_plain(&s[0].cfg[0], 720, 288);
		ST_EQ(kdrv_dei321_trigger(0, &s[0].list), 0);
		ST_CHECK(wait_for_completion_timeout(&s[0].done, 2 * HZ) > 0);
		ST_EQ(check_woven(DST_PA, 720, 576), 0);
	}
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

/*
 * A w x 2h picture: interlace 1 / 2 a frame of interleaved fields, 0 a
 * progressive one (the vendor checks that the destination window has the
 * source window's size: the engine does not scale).
 */
static void st_job_init(struct st_job *s, void *entity, unsigned int w, unsigned int h,
			unsigned int interlace, unsigned int dst_fmt, unsigned int didn)
{
	unsigned int bh = 2 * h;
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
	P(ID_SRC_BG_DIM, (w << 16) | bh);
	P(ID_SRC_XY, 0);
	P(ID_SRC_DIM, (w << 16) | bh);
	P(ID_DST_FMT, dst_fmt);
	P(ID_DST_XY, 0);
	P(ID_DST_BG_DIM, (w << 16) | (h * 2));
	P(ID_DST_DIM, (w << 16) | (h * 2));
	P(ID_FRAME_INTERLACE, interlace);
	P(0x703, didn);
#undef P
	s->job.in_buf.count = 1;
	s->job.in_buf.buf[0].addr_pa = SRC_PA;
	s->job.in_buf.buf[0].size = w * h * 4;
	s->job.out_buf.count = 1;
	s->job.out_buf.buf[0].addr_pa = DST_PA;
	s->job.out_buf.buf[0].size = w * h * 4;
}

static void *container;

/* em's buffer operations, which TMNR's references go through */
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

/*
 * The vendor's em and kflow_di use the SDK's job layout: struct
 * video_bufinfo_t without the word at 0x08 that the stock NA51103 build has
 * (em.h), so in_buf.buf[] starts at 0x4c and everything from out_buf on
 * sits 4 bytes (8 after out_buf) lower. vendor=1 hands them copies in that
 * layout.
 */
#define SDK_JOB_SIZE	(sizeof(struct video_entity_job_t) - 8)

static void to_sdk(u8 *d, const struct video_entity_job_t *j)
{
	const u8 *p = (const u8 *)j;
	size_t in = offsetof(struct video_entity_job_t, in_buf);
	size_t out = offsetof(struct video_entity_job_t, out_buf);

	memcpy(d, p, in + 8);
	memcpy(d + in + 8, p + in + 12, out - in - 12 + 8);
	memcpy(d + out - 4 + 8, p + out + 12, sizeof(*j) - out - 12);
}

static void run(struct video_entity_t *e, struct st_job *s, int status)
{
	u8 *sdk[2] = { NULL, NULL };
	struct st_job *j;
	int n = 0, i;

	for (j = s; j; j = j->job.next_job ? container_of(j->job.next_job, struct st_job, job) : NULL)
		j->job.container = container;
	root_calls = 0;
	reinit_completion(&root_done);
	if (!vendor) {
		ST_EQ(e->ops->putjob(&s->job), 0);
	} else {
		for (j = s; j && n < 2; n++, j = j->job.next_job ?
		     container_of(j->job.next_job, struct st_job, job) : NULL) {
			sdk[n] = kzalloc(SDK_JOB_SIZE, GFP_KERNEL);
			if (!sdk[n])
				goto out;
			to_sdk(sdk[n], &j->job);
		}
		for (i = 0; i + 1 < n; i++)
			((struct video_entity_job_t *)sdk[i])->next_job = (void *)sdk[i + 1];
		ST_EQ(e->ops->putjob(sdk[0]), 0);
	}
	ST_CHECK(wait_for_completion_timeout(&root_done, 2 * HZ) > 0);
	ST_EQ(root_calls, 1);
	for (i = 0, j = s; i < n; i++, j = container_of(j->job.next_job, struct st_job, job))
		j->job.status = ((struct video_entity_job_t *)sdk[i])->status;
	ST_EQ(s->job.status, status);
out:
	kfree(sdk[0]);
	kfree(sdk[1]);
}

static void test_kflow(void)
{
	struct st_job *s = kcalloc(2, sizeof(*s), GFP_KERNEL);
	unsigned int fd = em_alloc_fd(TYPE_DI, 0, 0, 0);	/* what gs does */
	fd_di_en_info_t en = { (int)fd, 1 };
	struct video_entity_t *e = NULL;
	char name[32] = "";
	int i;

	em_get_entity_info_by_fd(EM_FD(TYPE_DI, 0, 0, 0), (void **)&e, &container);
	ST_CHECK(e != NULL);
	if (!e || !s) {
		kfree(s);
		em_free_fd(fd);
		return;
	}
	ST_EQ(e->type, TYPE_DI);
	ST_EQ(em_query_entity_name(EM_FD(TYPE_DI, 0, 0, 0), name, sizeof(name)), 0);
	pr_info("di_selftest: entity %s\n", name);

	/* D1, fields in two planes; then interleaved; spatial + temporal */
	st_job_init(&s[0], e, 720, 288, 0, 0x20, 0x30);
	run(e, &s[0], JOB_STATUS_FINISH);
	st_job_init(&s[0], e, 720, 288, 1, 0x20, 0x30);
	run(e, &s[0], JOB_STATUS_FINISH);
	/* 960H NTSC, 4:2:0 out, spatial only */
	st_job_init(&s[0], e, 960, 240, 2, 0x10, 0x20);
	run(e, &s[0], JOB_STATUS_FINISH);
	/* a chain: one callback, on the root, after both */
	st_job_init(&s[0], e, 720, 288, 1, 0x20, 0x20);
	st_job_init(&s[1], e, 720, 240, 1, 0x20, 0x20);
	s[0].job.next_job = &s[1].job;
	run(e, &s[0], JOB_STATUS_FINISH);
	ST_EQ(s[1].job.status, JOB_STATUS_FINISH);

	/* TMNR and GMM on for the channel: references through em */
	em_register_buffer_ops(&st_buf_ops);
	ST_EQ(di_module_set(DI_IOC_SET_TMNR_ENABLE, (unsigned long)&en), 0);
	ST_EQ(di_module_set(DI_IOC_SET_GMM_ENABLE, (unsigned long)&en), 0);
	en.enable = 0;
	ST_EQ(di_module_get(DI_IOC_GET_GMM_ENABLE, (unsigned long)&en), 0);
	ST_EQ(en.enable, 1);
	for (i = 0; i < 3; i++) {
		st_job_init(&s[0], e, 720, 288, 1, 0x20, 0x31);
		s[0].job.internal_flags = FLAGS_PUTJOB;
		s[0].job.in_buf.buf[0].addr_pa = SRC_PA + i * 0x100000;
		run(e, &s[0], JOB_STATUS_FINISH);
	}
	en.enable = 0;
	ST_EQ(di_module_set(DI_IOC_SET_TMNR_ENABLE, (unsigned long)&en), 0);
	ST_EQ(di_module_set(DI_IOC_SET_GMM_ENABLE, (unsigned long)&en), 0);
	pr_info("di_selftest: references reserved %d, freed %d\n", reserves, frees);

	/* pixels: interleaved 720x576 frame to 720x576, woven back */
	if (pixels && area) {
		fill_field(SRC_PA, 720, 288, 2, 0);
		fill_field(SRC_PA + 720 * 2, 720, 288, 2, 1);
		memset(VA(DST_PA), 0, 720 * 576 * 2);
		st_job_init(&s[0], e, 720, 288, 1, 0x20, 0x20);
		run(e, &s[0], JOB_STATUS_FINISH);
		ST_EQ(check_woven(DST_PA, 720, 576), 0);
	}

	/*
	 * bad properties: the job fails, the callback still comes (last: the
	 * vendor's kdrv then runs on the freed list and oopses, vendor=1
	 * skips it)
	 */
	if (!vendor) {
		st_job_init(&s[0], e, 720, 288, 1, 0x20, 0x20);
		s[0].in[0].value = 0x10;	/* a 4:2:0 source */
		run(e, &s[0], JOB_STATUS_FAIL);
		/* wider than max_h_size (960 on every board): refused */
		st_job_init(&s[0], e, 1920, 272, 1, 0x20, 0x20);
		run(e, &s[0], JOB_STATUS_FAIL);
	}

	/* a job for a minor the entity does not have is rejected */
	st_job_init(&s[0], e, 720, 288, 1, 0x20, 0);
	s[0].job.fd = EM_FD(TYPE_DI, 0, 0, 4000);
	ST_EQ(e->ops->putjob(&s[0].job), -1);
	ST_EQ(e->ops->stop(EM_FD(TYPE_DI, 0, 0, 0)), 0);
	pr_info("di_selftest: after stop: references reserved %d, freed %d\n", reserves, frees);
	if (!vendor)	/* the vendor's em oopses on NULL */
		em_register_buffer_ops(NULL);
	em_free_fd(fd);
	kfree(s);
}

static int __init di_selftest_init(void)
{
	area = memremap(SRC_PA, AREA_SIZE, MEMREMAP_WB);
	ST_CHECK(area != NULL);
	test_kdrv();
	test_kflow();
	if (area)
		memunmap(area);
	pr_info("di_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit di_selftest_exit(void)
{
}

module_init(di_selftest_init);
module_exit(di_selftest_exit);
MODULE_DESCRIPTION("open_dei321_drv / open_kflow_di self test");
MODULE_LICENSE("GPL");
