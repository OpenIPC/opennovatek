// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_vpd's datain/dataout copies (vpd_data.c) in a
 * simulated address space (vpd_host/linux/uaccess.h: only an arena is user
 * memory, and no address limit can be raised): VPD_GET_COPY_MULTI_DOUT,
 * VPD_PUT_COPY_MULTI_DIN and VPD_POLL from a user caller and from a front's
 * converted structure (vpd_arg_t, as vpd_compat.c and NA51068's
 * vpd_abi68.c call them). A bitstream or extra buffer that is a kernel
 * address fails with -EFAULT, nothing is read from or written to it, and
 * the job it was for stays; a user buffer still works. A front's array
 * comes alongside: the pointer in its structure is not followed.
 */
#include "host.h"
#include "vpd_host/vpd_host.h"

/* kernel-only declarations (comm/log.h, em.h under __KERNEL__) */
void printm(char *module, const char *fmt, ...);
unsigned int em_get_entity_fail_count(int fd);

/* the kernel builds these without -Wextra */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../vpd/vpd_lib.c"
#include "../vpd/vpd_data.c"
#pragma GCC diagnostic pop

/* ---- the services vpd_data.c uses ---- */

struct mutex vpd_lock;
static wait_queue_head_t dtq_wq;

/* nothing arrives while a test waits (vpd_host.h): one queue, no arrivals */
int vpd_dtq_fd(unsigned int fd)
{
	(void)fd;
	return VPD_DTQ_FD0;
}

unsigned int vpd_dtq_gen(int q)
{
	(void)q;
	return 0;
}

wait_queue_head_t *vpd_dtq_wq(int q)
{
	(void)q;
	return &dtq_wq;
}
unsigned int vpd_dbglevel;

void printm(char *module, const char *fmt, ...)
{
	(void)module;
	(void)fmt;
}

UINT64 get_nvt_jiffies_u64(void)
{
	return jiffies;
}

void vos_cpu_dcache_sync(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir)
{
	(void)vaddr;
	(void)len;
	(void)dir;
}

unsigned int em_get_entity_fail_count(int fd)
{
	(void)fd;
	return 7;
}

int vpd_dt_free_by_time(unsigned int fd, unsigned long long ts)
{
	(void)fd;
	(void)ts;
	return 0;
}

/* ---- a fake graph: one datain and one dataout on graph GID, line 2 ---- */

#define GID		0x10001
#define LINE		2
#define DOUT_FD		0x7a000101u
#define DIN_FD		0x79000101u
#define LINE_BUSY	3		/* a datain that never has a job */
#define DIN_BUSY_FD	0x79000102u
#define JOB_SIZE	256

static unsigned char dout_job[JOB_SIZE];	/* kernel: the queued bitstream */
static unsigned int dout_len, dout_taken;	/* queued (0: none), taken */
static unsigned char din_job[JOB_SIZE];	/* kernel: the datain job's buffer */
static unsigned int din_put, din_used, din_failed;

unsigned int vpd_channel_fd(int id, int line_idx, int which)
{
	if (id == GID && line_idx == LINE_BUSY)
		return which == 1 ? DIN_BUSY_FD : 0;
	if (id != GID || line_idx != LINE)
		return 0;
	return which == 0 ? DOUT_FD : which == 1 ? DIN_FD : 0;
}

unsigned int dt_acquire(unsigned int fd)
{
	return fd == DOUT_FD ? (dout_len ? fd : 0) : fd == DIN_FD ? fd : 0;
}

unsigned int dt_next_win_size(unsigned int fd, int *bs, int *extra, int *key)
{
	if (fd != DOUT_FD || !dout_len)
		return (unsigned int)-1;
	*bs = dout_len;
	*extra = 0;
	*key = 1;
	return 0;
}

int dt_get(unsigned int fd, void *binfo)
{
	if (fd == DOUT_FD) {
		vpd_dout_bs_t *b = binfo;

		if (!dout_len)
			return -1;
		memset(b, 0, sizeof(*b));
		b->bs_va = (unsigned long)dout_job;
		b->bs_len = dout_len;
		return 0;
	}
	if (fd == DIN_FD) {
		vpd_din_buf_t *b = binfo;

		memset(b, 0, sizeof(*b));
		b->va = (unsigned long)din_job;
		b->size = JOB_SIZE;
		b->total = JOB_SIZE;
		return 0;
	}
	return -1;
}

int dt_put(unsigned int fd, void *binfo, int status)
{
	if (fd == DOUT_FD && status == 1) {
		dout_len = 0;
		dout_taken++;
	} else if (fd == DIN_FD && status == 0) {
		din_put++;
		din_used = ((vpd_din_buf_t *)binfo)->used_size;
	} else if (fd == DIN_FD) {
		din_failed++;
	}
	return 0;
}

/* ---- memory: the user arena, and kernel data a bad pointer names ---- */

static unsigned char arena[64 * 1024];
static unsigned char kernel_data[JOB_SIZE];	/* outside the arena: the kernel's */

static void reset(void)
{
	unsigned int i;

	host_user_base = arena;
	host_user_size = sizeof(arena);
	memset(arena, 0, sizeof(arena));
	for (i = 0; i < JOB_SIZE; i++) {
		dout_job[i] = (unsigned char)(i * 7 + 1);
		kernel_data[i] = 0x5a;
	}
	memset(din_job, 0, sizeof(din_job));
	dout_len = 100;
	dout_taken = din_put = din_used = din_failed = 0;
	host_user_refused = 0;
	vpd_build = VPD_BUILD_V2133;
}

static int kernel_data_intact(void)
{
	unsigned int i;

	for (i = 0; i < JOB_SIZE; i++)
		if (kernel_data[i] != 0x5a)
			return 0;
	return 1;
}

/* ---- dataout ---- */

static void dout_entry(vpd_multi_dout_t *m, unsigned long buf, unsigned int len,
		       unsigned long extra, unsigned int extra_len)
{
	memset(m, 0, sizeof(*m));
	m->dout.channel_fd.id = GID;
	m->dout.channel_fd.line_idx = LINE;
	m->dout.bs_buf = buf;
	m->dout.bs_buf_len = len;
	m->dout.extra_buf = extra;
	m->dout.extra_buf_len = extra_len;
}

/* one entry through VPD_GET_COPY_MULTI_DOUT, from a user caller (kernel 0) or a front */
static long getcp(int kernel, vpd_multi_dout_t *e, unsigned long field)
{
	vpd_get_copy_multi_bs_t *g = (void *)arena;
	vpd_multi_dout_t *u = (void *)(arena + 64);

	if (kernel) {
		vpd_get_copy_multi_bs_t k = { 1, field };

		return vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_karg(&k, e));
	}
	g->nr_bs = 1;
	g->multi_bs = field ? field : (unsigned long)u;
	*u = *e;
	{
		long r = vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_uarg(g));

		*e = *u;
		return r;
	}
}

static void test_dout(int kernel)
{
	unsigned char *ubuf = arena + 4096;
	vpd_multi_dout_t e;
	unsigned int i;
	int ok = 1;

	/* a kernel address for the bitstream: refused, the bitstream stays */
	reset();
	dout_entry(&e, (unsigned long)kernel_data, sizeof(kernel_data), 0, 0);
	CHECK_EQ(getcp(kernel, &e, 0), -EFAULT);
	CHECK_EQ(e.dout.retval, -EFAULT);
	CHECK(kernel_data_intact());
	CHECK_EQ(dout_taken, 0);
	CHECK_EQ(dout_len, 100);

	/* a buffer that runs from user memory into the kernel's: refused */
	dout_entry(&e, (unsigned long)(arena + sizeof(arena) - 16), 64, 0, 0);
	CHECK_EQ(getcp(kernel, &e, 0), -EFAULT);
	CHECK_EQ(dout_taken, 0);

	/* a kernel address for the extra data, the bitstream's buffer good: refused too */
	dout_entry(&e, (unsigned long)ubuf, 128, (unsigned long)kernel_data, 64);
	CHECK_EQ(getcp(kernel, &e, 0), -EFAULT);
	CHECK(kernel_data_intact());
	CHECK_EQ(dout_taken, 0);

	/* the caller's own buffer: copied */
	dout_entry(&e, (unsigned long)ubuf, 128, 0, 0);
	CHECK_EQ(getcp(kernel, &e, 0), 1);
	CHECK_EQ(e.dout.retval, 0);
	CHECK_EQ(e.dout.bs.bs_len, 100);
	CHECK_EQ(e.dout.bs.bs_va, 0);		/* no kernel address goes back */
	CHECK_EQ(dout_taken, 1);
	for (i = 0; i < 100; i++)
		ok &= ubuf[i] == dout_job[i];
	CHECK(ok);
	CHECK(kernel_data_intact());
}

/* a front's array comes alongside; the structure's own pointer is not followed */
static void test_dout_front_array(void)
{
	vpd_get_copy_multi_bs_t k = { 1, 0 };
	vpd_multi_dout_t e;

	reset();
	dout_entry(&e, (unsigned long)(arena + 4096), 128, 0, 0);
	CHECK_EQ(getcp(1, &e, (unsigned long)kernel_data), 1);
	CHECK(kernel_data_intact());
	/* no array: refused, nothing followed */
	reset();
	CHECK_EQ(vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_karg(&k, NULL)), -1);
	k.multi_bs = (unsigned long)kernel_data;
	CHECK_EQ(vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_karg(&k, NULL)), -1);
	CHECK(kernel_data_intact());
	CHECK_EQ(dout_taken, 0);
	/* a user caller's list in kernel memory: refused by the copy */
	{
		vpd_get_copy_multi_bs_t *g = (void *)arena;

		g->nr_bs = 1;
		g->multi_bs = (unsigned long)kernel_data;
		CHECK_EQ(vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_uarg(g)), -1);
		CHECK(host_user_refused > 0);
		CHECK(kernel_data_intact());
	}
}

/* ---- datain ---- */

/* one entry of the layout vendor_build names (vpd_din_entry_size()) */
static void din_entry(void *entry, unsigned long buf, unsigned int len)
{
	vpd_put_copy_din_t d;

	memset(&d, 0, sizeof(d));
	d.channel_fd.id = GID;
	d.channel_fd.line_idx = LINE;
	d.bs_len = len;
	d.bs_buf = buf;
	if (vpd_din_entry_size() == sizeof(vpd_multi_din_v2132_t)) {
		vpd_multi_din_v2132_t *m = entry;

		memset(m, 0, sizeof(*m));
		m->din.channel_fd = d.channel_fd;
		m->din.bs_len = len;
		m->din.bs_buf = buf;
	} else {
		vpd_multi_din_t *m = entry;

		memset(m, 0, sizeof(*m));
		m->din = d;
	}
}

static long putcp(int kernel, void *entry)
{
	unsigned int es = vpd_din_entry_size();

	if (kernel) {
		vpd_put_copy_multi_bs_t k = { 1, 0, 0 };

		return vpd_ioctl_data(VPD_PUT_COPY_MULTI_DIN, vpd_karg(&k, entry));
	}
	{
		vpd_put_copy_multi_bs_t *p = (void *)arena;
		unsigned char *u = arena + 64;
		long r;

		p->nr_bs = 1;
		p->timeout_ms = 0;
		p->multi_bs = (unsigned long)u;
		memcpy(u, entry, es);
		r = vpd_ioctl_data(VPD_PUT_COPY_MULTI_DIN, vpd_uarg(p));
		memcpy(entry, u, es);
		return r;
	}
}

static void test_din(int kernel, int build)
{
	unsigned char entry[sizeof(vpd_multi_din_t) + sizeof(vpd_multi_din_v2132_t)];
	unsigned char *ubuf = arena + 8192;
	unsigned int i;
	int ok = 1;

	/* a kernel address for the bitstream: not read, not put */
	reset();
	vpd_build = build;
	din_entry(entry, (unsigned long)kernel_data, 64);
	CHECK_EQ(putcp(kernel, entry), -EFAULT);
	CHECK_EQ(din_put, 0);
	CHECK_EQ(din_failed, 0);
	for (i = 0; i < JOB_SIZE; i++)
		ok &= din_job[i] == 0;
	CHECK(ok);

	/* the caller's bitstream: put */
	for (i = 0; i < 64; i++)
		ubuf[i] = (unsigned char)(0xa0 + i);
	din_entry(entry, (unsigned long)ubuf, 64);
	CHECK_EQ(putcp(kernel, entry), 0);
	CHECK_EQ(din_put, 1);
	CHECK_EQ(din_used, 64);
	ok = 1;
	for (i = 0; i < 64; i++)
		ok &= din_job[i] == (unsigned char)(0xa0 + i);
	CHECK(ok);
	{
		unsigned int off_fail, off_tofs, v;

		vpd_din_out_offsets(&off_fail, &off_tofs);
		memcpy(&v, entry + off_fail, 4);
		CHECK_EQ(v, 7);		/* written back where the layout has it */
	}
}

/* ---- batches: a bad entry beside good ones ---- */

/* a copied bitstream is reported (the count) beside an entry refused for its buffer */
static void test_dout_mixed(int kernel)
{
	vpd_multi_dout_t *u = (void *)(arena + 64), e[2];
	unsigned char *ubuf = arena + 4096;
	long r;

	reset();
	dout_entry(&e[0], (unsigned long)ubuf, 128, 0, 0);
	dout_entry(&e[1], (unsigned long)kernel_data, 128, 0, 0);
	if (kernel) {
		vpd_get_copy_multi_bs_t k = { 2, 0 };

		r = vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_karg(&k, e));
	} else {
		vpd_get_copy_multi_bs_t *g = (void *)arena;

		g->nr_bs = 2;
		g->multi_bs = (unsigned long)u;
		memcpy(u, e, sizeof(e));
		r = vpd_ioctl_data(VPD_GET_COPY_MULTI_DOUT, vpd_uarg(g));
		memcpy(e, u, sizeof(e));
	}
	CHECK_EQ(r, 1);
	CHECK_EQ(e[0].dout.retval, 0);
	CHECK_EQ(e[0].dout.bs.bs_len, 100);
	CHECK_EQ(e[1].dout.retval, -EFAULT);
	CHECK_EQ(dout_taken, 1);
	CHECK(kernel_data_intact());
}

/* a refused bitstream is reported before another entry's timeout */
static void test_din_mixed(int kernel)
{
	unsigned int es;
	unsigned char *e;
	long r;

	reset();
	es = vpd_din_entry_size();
	e = calloc(2, es);
	din_entry(e, (unsigned long)kernel_data, 64);
	din_entry(e + es, (unsigned long)(arena + 8192), 64);
	if (es == sizeof(vpd_multi_din_v2132_t))
		((vpd_multi_din_v2132_t *)(e + es))->din.channel_fd.line_idx = LINE_BUSY;
	else
		((vpd_multi_din_t *)(e + es))->din.channel_fd.line_idx = LINE_BUSY;
	if (kernel) {
		vpd_put_copy_multi_bs_t k = { 2, 20, 0 };

		r = vpd_ioctl_data(VPD_PUT_COPY_MULTI_DIN, vpd_karg(&k, e));
	} else {
		vpd_put_copy_multi_bs_t *p = (void *)arena;

		p->nr_bs = 2;
		p->timeout_ms = 20;
		p->multi_bs = (unsigned long)(arena + 64);
		memcpy(arena + 64, e, 2 * es);
		r = vpd_ioctl_data(VPD_PUT_COPY_MULTI_DIN, vpd_uarg(p));
	}
	CHECK_EQ(r, -EFAULT);	/* not the busy one's -4 */
	CHECK_EQ(din_put, 0);
	free(e);
}

/* ---- poll ---- */

static void test_poll(void)
{
	vpd_poll_obj_t o;
	vpd_poll_t k = { 0, 1, 0 };

	reset();
	memset(&o, 0, sizeof(o));
	o.channel_fd.id = GID;
	o.channel_fd.line_idx = LINE;
	o.event = VPD_POLL_READ;
	k.poll_objs = (unsigned long)kernel_data;	/* not followed */
	CHECK_EQ(vpd_ioctl_data(VPD_POLL, vpd_karg(&k, &o)), 0);
	CHECK_EQ(o.revent.bs_len, 100);
	CHECK_EQ(o.channel_fd.gs_ver_id, (int)DOUT_FD);
	CHECK(kernel_data_intact());
	CHECK_EQ(vpd_ioctl_data(VPD_POLL, vpd_karg(&k, NULL)), -1);
}

int main(void)
{
	test_dout(0);
	test_dout(1);
	test_dout_front_array();
	test_din(0, VPD_BUILD_V2133);
	test_din(1, VPD_BUILD_V2133);
	test_din(0, VPD_BUILD_V2132);
	test_din(1, VPD_BUILD_V2132);
	test_dout_mixed(0);
	test_dout_mixed(1);
	test_din_mixed(0);
	test_din_mixed(1);
	test_poll();
	CHECK_EQ(vpd_lock.held, 0);
	CHECK_EQ(host_live_allocs, 0);
	TEST_DONE();
}
