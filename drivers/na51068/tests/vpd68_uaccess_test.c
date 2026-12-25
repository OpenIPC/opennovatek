// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_vpd's NA51068 front (vpd/vpd_abi68.c) on the shared
 * datain/dataout copies (NA51103's vpd/vpd_data.c), in a simulated address
 * space (NA51103's tests/vpd_host: only an arena is user memory, and no
 * address limit can be raised): VPD_GET_COPY_MULTI_DOUT,
 * VPD_PUT_COPY_MULTI_DIN and VPD_POLL in the SDK's layout. A bitstream or
 * extra buffer that names kernel memory fails with -EFAULT and nothing is
 * read from or written to it (the dataout keeps its bitstream, no datain
 * job is put); the caller's own buffers still work, and the converted
 * entries come back in the SDK's layout. The SDK layout's pointers are 32
 * bits: on a 64-bit host both memories are mapped below 4 GiB.
 */
#include "host.h"
#include "vpd_host.h"
#include <sys/mman.h>

/* kernel-only declarations (comm/log.h, em.h under __KERNEL__) */
void printm(char *module, const char *fmt, ...);
unsigned int em_get_entity_fail_count(int fd);

/* the kernel builds these without -Wextra */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"	/* 32-bit addresses on a 64-bit host */
#include "../../na51103/vpd/vpd_lib.c"
#include "../vpd/vpd68_conv.c"
#include "../../na51103/vpd/vpd_data.c"
#include "../vpd/vpd_abi68.c"
#pragma GCC diagnostic pop

/* ---- the services the front and vpd_data.c use ---- */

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
static int kcalls, ucalls;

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

unsigned int vpd_sn_em_fd(unsigned int sn)
{
	(void)sn;
	return 0;
}

/* the shared handler: the data commands are vpd_data.c's, the rest are not under test */
long vpd_kernel_ioctl(struct file *file, unsigned int cmd, void *k, void *array)
{
	(void)file;
	kcalls++;
	return vpd_ioctl_data(cmd, vpd_karg(k, array));
}

long vpd103_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	(void)file;
	ucalls++;
	return vpd_ioctl_data(cmd, vpd_uarg((void __user *)arg));
}

/* ---- a fake graph: one datain and one dataout on graph GID, line 2 ---- */

#define GID		0x10001
#define LINE		2
#define DOUT_FD		0x7a000101u
#define DIN_FD		0x79000101u
#define JOB_SIZE	256

static unsigned char dout_job[JOB_SIZE];
static unsigned int dout_len, dout_taken;
static unsigned char din_job[JOB_SIZE];
static unsigned int din_put, din_used;

unsigned int vpd_channel_fd(int id, int line_idx, int which)
{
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
	if (fd == DOUT_FD && dout_len) {
		vpd_dout_bs_t *b = binfo;

		memset(b, 0, sizeof(*b));
		b->bs_va = (unsigned long)dout_job;
		b->bs_len = dout_len;
		return 0;
	}
	if (fd == DIN_FD) {
		vpd_din_buf_t *b = binfo;

		memset(b, 0, sizeof(*b));
		b->va = (unsigned long)din_job;
		b->size = b->total = JOB_SIZE;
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
	}
	return 0;
}

/* ---- the two memories, below 4 GiB ---- */

#define ARENA	(64 * 1024)
static unsigned char *arena, *kernel_data;	/* user memory; the kernel's */
static struct file f;

static int below4g(const void *p, size_t n)
{
	return (unsigned long long)(unsigned long)p + n <= 0x100000000ull;
}

/*
 * n bytes below 4 GiB: MAP_32BIT where there is one, else address hints
 * (never MAP_FIXED: nothing mapped is replaced); NULL if none is had
 */
static void *low_map(size_t n)
{
	int flags = MAP_PRIVATE | MAP_ANONYMOUS;
	unsigned long hint;
	void *p;

#ifdef MAP_32BIT
	p = mmap(NULL, n, PROT_READ | PROT_WRITE, flags | MAP_32BIT, -1, 0);
	if (p != MAP_FAILED && below4g(p, n))
		return p;
	if (p != MAP_FAILED)
		munmap(p, n);
#endif
	for (hint = 0x10000000; hint < 0xf0000000; hint += 0x10000000) {
		p = mmap((void *)hint, n, PROT_READ | PROT_WRITE, flags, -1, 0);
		if (p != MAP_FAILED && below4g(p, n))
			return p;
		if (p != MAP_FAILED)
			munmap(p, n);
	}
	return NULL;
}

static void reset(void)
{
	unsigned int i;

	host_user_base = arena;
	host_user_size = ARENA;
	memset(arena, 0, ARENA);
	for (i = 0; i < JOB_SIZE; i++) {
		dout_job[i] = (unsigned char)(i * 7 + 1);
		kernel_data[i] = 0x5a;
	}
	memset(din_job, 0, sizeof(din_job));
	dout_len = 100;
	dout_taken = din_put = din_used = 0;
	host_user_refused = 0;
	kcalls = ucalls = 0;
	vpd_build = VPD_BUILD_V2133;	/* NA51068's: the 192-byte NA51103 entries */
}

static int kernel_data_intact(void)
{
	unsigned int i;

	for (i = 0; i < JOB_SIZE; i++)
		if (kernel_data[i] != 0x5a)
			return 0;
	return 1;
}

static unsigned int addr32(const void *p)
{
	return (unsigned int)(unsigned long)p;
}

/* ---- VPD_GET_COPY_MULTI_DOUT in the SDK layout ---- */

static long getcp68(unsigned int buf, unsigned int len, unsigned int extra, unsigned int extra_len,
		    vpd68_multi_dout_t *out)
{
	vpd_get_copy_multi_bs_t *g = (void *)arena;	/* the same 8 bytes in NA51068 */
	vpd68_multi_dout_t *m = (void *)(arena + 64);
	long r;

	memset(m, 0, sizeof(*m));
	m->dout.channel_fd.id = GID;
	m->dout.channel_fd.line_idx = LINE;
	m->dout.bs_buf = buf;
	m->dout.bs_buf_len = len;
	m->dout.extra_buf = extra;
	m->dout.extra_buf_len = extra_len;
	g->nr_bs = 1;
	g->multi_bs = addr32(m);
	r = vpd68_ioctl(&f, VPD_GET_COPY_MULTI_DOUT, (unsigned long)g);
	*out = *m;
	return r;
}

static void test_dout(void)
{
	unsigned char *ubuf = arena + 4096;
	vpd68_multi_dout_t m;
	unsigned int i;
	int ok = 1;

	reset();
	CHECK_EQ(getcp68(addr32(kernel_data), JOB_SIZE, 0, 0, &m), -EFAULT);
	CHECK_EQ(m.dout.priv[0], -EFAULT);	/* NA51103's retval */
	CHECK(kernel_data_intact());
	CHECK_EQ(dout_taken, 0);
	CHECK_EQ(dout_len, 100);
	CHECK_EQ(kcalls, 1);
	CHECK_EQ(ucalls, 0);

	CHECK_EQ(getcp68(addr32(ubuf), 128, addr32(kernel_data), 64, &m), -EFAULT);
	CHECK(kernel_data_intact());
	CHECK_EQ(dout_taken, 0);

	CHECK_EQ(getcp68(addr32(ubuf), 128, 0, 0, &m), 1);
	CHECK_EQ(m.dout.priv[0], 0);
	CHECK_EQ(m.dout.dout_buf.bs.bs_len, 100);
	CHECK_EQ(m.dout.dout_buf.bs.bs_va, 0);
	CHECK_EQ(dout_taken, 1);
	for (i = 0; i < 100; i++)
		ok &= ubuf[i] == dout_job[i];
	CHECK(ok);
	CHECK(kernel_data_intact());
	CHECK_EQ(host_user_refused, 0);	/* the bad ones were refused before any copy */

	/* the entries themselves in kernel memory: refused by the front's copy */
	{
		vpd_get_copy_multi_bs_t *g = (void *)arena;

		reset();
		g->nr_bs = 1;
		g->multi_bs = addr32(kernel_data);
		CHECK_EQ(vpd68_ioctl(&f, VPD_GET_COPY_MULTI_DOUT, (unsigned long)g), -1);
		CHECK(kernel_data_intact());
		CHECK_EQ(kcalls, 0);
	}
}

/* ---- VPD_PUT_COPY_MULTI_DIN in the SDK layout ---- */

static long putcp68(unsigned int buf, unsigned int len, vpd68_multi_din_t *out)
{
	vpd_put_copy_multi_bs_t *p = (void *)arena;
	vpd68_multi_din_t *m = (void *)(arena + 64);
	long r;

	memset(m, 0, sizeof(*m));
	m->din.channel_fd.id = GID;
	m->din.channel_fd.line_idx = LINE;
	m->din.bs_buf = buf;
	m->din.bs_len = len;
	p->nr_bs = 1;
	p->timeout_ms = 0;
	p->multi_bs = addr32(m);
	r = vpd68_ioctl(&f, VPD_PUT_COPY_MULTI_DIN, (unsigned long)p);
	*out = *m;
	return r;
}

static void test_din(void)
{
	unsigned char *ubuf = arena + 8192;
	vpd68_multi_din_t m;
	unsigned int i;
	int ok = 1;

	reset();
	CHECK_EQ(putcp68(addr32(kernel_data), 64, &m), -EFAULT);
	CHECK_EQ(din_put, 0);
	for (i = 0; i < JOB_SIZE; i++)
		ok &= din_job[i] == 0;
	CHECK(ok);		/* nothing of the kernel's went into the job */

	for (i = 0; i < 64; i++)
		ubuf[i] = (unsigned char)(0xa0 + i);
	CHECK_EQ(putcp68(addr32(ubuf), 64, &m), 0);
	CHECK_EQ(din_put, 1);
	CHECK_EQ(din_used, 64);
	ok = 1;
	for (i = 0; i < 64; i++)
		ok &= din_job[i] == (unsigned char)(0xa0 + i);
	CHECK(ok);
	CHECK_EQ(m.din.din_buf.bs.fail_job_count, 7);	/* back in the SDK layout */
	CHECK(kernel_data_intact());
}

/* ---- VPD_POLL in the SDK layout ---- */

static void test_poll(void)
{
	vpd_poll_t *p = (void *)arena;
	vpd68_poll_obj_t *o = (void *)(arena + 64);

	reset();
	memset(o, 0, sizeof(*o));
	o->channel_fd.id = GID;
	o->channel_fd.line_idx = LINE;
	o->event = VPD_POLL_READ;
	p->timeout_ms = 0;
	p->nr_poll = 1;
	p->poll_objs = addr32(o);
	CHECK_EQ(vpd68_ioctl(&f, VPD_POLL, (unsigned long)p), 0);
	CHECK_EQ(o->revent.bs_len, 100);
	p->poll_objs = addr32(kernel_data);
	CHECK_EQ(vpd68_ioctl(&f, VPD_POLL, (unsigned long)p), -1);
	CHECK(kernel_data_intact());
}

int main(void)
{
	arena = low_map(ARENA);
	kernel_data = low_map(JOB_SIZE);
	if (!arena || !kernel_data) {
		/* the SDK layout's 32-bit pointers need memory below 4 GiB: not to be had here */
		printf("vpd68_uaccess_test: skipped, no memory below 4 GiB\n");
		return 0;
	}
	test_dout();
	test_din();
	test_poll();
	CHECK_EQ(vpd_lock.held, 0);
	CHECK_EQ(host_live_allocs, 0);
	TEST_DONE();
}
