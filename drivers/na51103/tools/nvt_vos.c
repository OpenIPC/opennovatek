// SPDX-License-Identifier: GPL-2.0
/*
 * nvt_vos: exercise /dev/nvt_vos (open_kwrap).
 *
 *	nvt_vos [all]		sem, flag and perf tests
 *	nvt_vos sem|flag|perf	one group
 *	nvt_vos pa [hexaddr]	physical address of a user address (default: a heap buffer)
 *	nvt_vos sync		cache maintenance on a heap buffer
 *
 * Exits non-zero if a check fails.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <kwrap/consts.h>
#include <kwrap/error_no.h>
#include <kwrap/vos_ioctl.h>

static int fd = -1;
static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s (errno %d %s)\n", __func__, __LINE__, \
			#cond, errno, strerror(errno)); \
		failures++; \
	} \
} while (0)

static long ms_since(const struct timespec *t0)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (t.tv_sec - t0->tv_sec) * 1000 + (t.tv_nsec - t0->tv_nsec) / 1000000;
}

static int sem_ioctl(unsigned long cmd, VOS_SEM_IOARG *a)
{
	return ioctl(fd, cmd, a);
}

static void test_sem(void)
{
	VOS_SEM_IOARG a;
	struct timespec t0;
	int id, ret;

	memset(&a, 0, sizeof(a));
	strcpy(a.name, "nvt_vos_tool");
	a.init_cnt = 0;
	CHECK(sem_ioctl(VOS_SEM_IOCMD_CREATE, &a) == 0);
	id = a.semid;
	CHECK(id > 0);
	printf("sem: created id %d\n", id);

	/* count 0: a 100 ms wait times out with errno = -E_TMOUT */
	a.timeout_tick = 100;
	a.interruptible = 0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	ret = sem_ioctl(VOS_SEM_IOCMD_WAIT, &a);
	CHECK(ret == -1 && errno == -E_TMOUT);
	CHECK(ms_since(&t0) >= 90);

	CHECK(sem_ioctl(VOS_SEM_IOCMD_SIG, &a) == 0);
	a.timeout_tick = -1;
	CHECK(sem_ioctl(VOS_SEM_IOCMD_WAIT, &a) == 0);

	/* another process releases us */
	if (fork() == 0) {
		usleep(50000);
		sem_ioctl(VOS_SEM_IOCMD_SIG, &a);
		_exit(0);
	}
	a.timeout_tick = 2000;
	CHECK(sem_ioctl(VOS_SEM_IOCMD_WAIT, &a) == 0);
	wait(NULL);

	CHECK(sem_ioctl(VOS_SEM_IOCMD_DESTROY, &a) == 0);
	a.timeout_tick = 0;
	CHECK(sem_ioctl(VOS_SEM_IOCMD_WAIT, &a) == -1);
	printf("sem: done\n");
}

static int flag_ioctl(unsigned long cmd, VOS_FLAG_IOARG *a)
{
	return ioctl(fd, cmd, a);
}

static void test_flag(void)
{
	VOS_FLAG_IOARG a, w;
	unsigned long id;

	memset(&a, 0, sizeof(a));
	strcpy(a.name, "nvt_vos_tool");
	a.init_pattern.iflgptn = 0x100;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_CREATE, &a) == 0);
	id = a.id;
	CHECK(id > 0);
	printf("flag: created id %lu\n", id);

	a.bits = 0xffffffff;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_CHK, &a) == 0);
	CHECK(a.bits == 0x100);

	a.bits = 0x5;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_SET, &a) == 0);

	/* AND wait, satisfied at once, clears the waited bits */
	w = a;
	w.bits = 0x5;
	w.mode = TWF_ANDW | TWF_CLR;
	w.timeout_tick = 0;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_WAIT, &w) == 0);
	CHECK(w.bits == 0x5);
	a.bits = 0xffffffff;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_CHK, &a) == 0);
	CHECK(a.bits == 0x100);

	/* nothing set: times out */
	w.bits = 0x2;
	w.mode = TWF_ORW;
	w.timeout_tick = 50;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_WAIT, &w) == -1 && errno == -E_TMOUT);

	/* set from another process while we sleep */
	if (fork() == 0) {
		VOS_FLAG_IOARG s = a;

		usleep(50000);
		s.bits = 0x2;
		flag_ioctl(VOS_FLAG_IOCMD_SET, &s);
		_exit(0);
	}
	w.bits = 0x6;
	w.mode = TWF_ORW;
	w.timeout_tick = 2000;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_WAIT, &w) == 0);
	CHECK(w.bits == 0x2);
	wait(NULL);

	a.bits = 0x102;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_CLR, &a) == 0);
	a.bits = 0xffffffff;
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_CHK, &a) == 0);
	CHECK(a.bits == 0);

	CHECK(flag_ioctl(VOS_FLAG_IOCMD_DESTROY, &a) == 0);
	CHECK(flag_ioctl(VOS_FLAG_IOCMD_SET, &a) == -1);
	printf("flag: done\n");
}

static void test_perf(void)
{
	VOS_PERF_IOARG p1, p2;

	memset(&p1, 0, sizeof(p1));
	memset(&p2, 0, sizeof(p2));
	CHECK(ioctl(fd, VOS_PERF_IOCMD_MARK, &p1) == 0);
	usleep(10000);
	CHECK(ioctl(fd, VOS_PERF_IOCMD_MARK, &p2) == 0);
	printf("perf: ticks %lu -> %lu (%lu us for a 10 ms sleep)\n",
	       p1.tick, p2.tick, p2.tick - p1.tick);
	CHECK(p2.tick - p1.tick >= 9000);

	CHECK(ioctl(fd, VOS_PERF_IOCMD_LIST_RESET, &p1) == 0);
	strcpy(p1.name, "nvt_vos_tool");
	p1.line_no = __LINE__;
	CHECK(ioctl(fd, VOS_PERF_IOCMD_LIST_MARK, &p1) == 0);
	p1.line_no = __LINE__;
	p1.cus_val = 1;
	CHECK(ioctl(fd, VOS_PERF_IOCMD_LIST_MARK, &p1) == 0);
	CHECK(ioctl(fd, VOS_PERF_IOCMD_LIST_DUMP, &p1) == 0);
	printf("perf: list dumped to the kernel log\n");
}

static void test_pa(const char *arg)
{
	VOS_CPU_IOARG_VA_PA a;
	void *buf = NULL;

	if (arg) {
		a.vaddr = strtoul(arg, NULL, 16);
	} else {
		buf = malloc(4096);
		memset(buf, 0x5a, 4096);
		a.vaddr = (unsigned long)buf;
	}
	CHECK(ioctl(fd, VOS_CPU_IOCMD_GET_PHY_ADDR, &a) == 0);
	printf("pa: 0x%08lx -> 0x%08lx\n", a.vaddr, a.paddr);
	free(buf);
}

static void test_sync(void)
{
	VOS_CPU_IOARG a;
	VOS_CPU_IOARG_SYNC_CPU c;
	char *buf = aligned_alloc(64, 4096);

	memset(buf, 0xa5, 4096);
	a.vaddr = (unsigned long)buf;
	a.len = 4096;
	a.dir = 1;	/* VOS_DMA_TO_DEVICE */
	a.is_vb = 0;
	CHECK(ioctl(fd, VOS_CPU_IOCMD_DCACHE_SYNC, &a) == 0);
	c.vaddr = a.vaddr;
	c.len = a.len;
	c.dir = 0;
	c.cpu_id = 0;
	CHECK(ioctl(fd, VOS_CPU_IOCMD_SYNC_CPU, &c) == 0);
	free(buf);
	printf("sync: done\n");
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "all";

	fd = open("/dev/" VOS_IOCTL_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" VOS_IOCTL_DEV_NAME);
		return 2;
	}
	if (!strcmp(what, "all") || !strcmp(what, "sem"))
		test_sem();
	if (!strcmp(what, "all") || !strcmp(what, "flag"))
		test_flag();
	if (!strcmp(what, "all") || !strcmp(what, "perf"))
		test_perf();
	if (!strcmp(what, "pa"))
		test_pa(argc > 2 ? argv[2] : NULL);
	if (!strcmp(what, "sync"))
		test_sync();
	close(fd);
	printf("%s: %d failure(s)\n", what, failures);
	return failures ? 1 : 0;
}
