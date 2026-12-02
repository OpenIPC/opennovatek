// SPDX-License-Identifier: GPL-2.0
/*
 * log_vg: exercise /dev/log_vg and the /proc files of open_log.
 *
 *	log_vg [all]		ioctls, mmap rings, /proc round trips
 *	log_vg printm <text>	one line into the printm log
 *	log_vg dump <dir>	write the log to <dir>/log.txt and show its tail
 *
 * Exits non-zero if a check fails. Does not call IOCTL_PRINTM_WITH_PANIC
 * (that runs the crash_notify script).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <comm/log.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s (errno %d %s)\n", __func__, __LINE__, \
			#cond, errno, strerror(errno)); \
		failures++; \
	} \
} while (0)

static int put(const char *path, const char *s)
{
	int f = open(path, O_WRONLY);
	int n;

	if (f < 0)
		return -1;
	n = write(f, s, strlen(s));
	close(f);
	return n == (int)strlen(s) ? 0 : -1;
}

/* read a whole file into buf (NUL terminated); length or -1 */
static int get(const char *path, char *buf, int size)
{
	int f = open(path, O_RDONLY), n, t = 0;

	if (f < 0)
		return -1;
	while (t < size - 1 && (n = read(f, buf + t, size - 1 - t)) > 0)
		t += n;
	close(f);
	buf[t] = '\0';
	return t;
}

static void test_ioctl(int fd)
{
	char msg[4096] = "log_vg tool: hello from user space\n";
	uint32_t v;

	CHECK(ioctl(fd, IOCTL_PRINTM, msg) == 0);
	v = 0x00104003;	/* v1.04.003 */
	CHECK(ioctl(fd, IOCTL_SET_HDAL_VERSION, &v) == 0);
	v = 0x00200001;
	CHECK(ioctl(fd, IOCTL_SET_IMPL_VERSION, &v) == 0);
	v = 0xffffffff;
	CHECK(ioctl(fd, IOCTL_GET_HDAL_DBGMODE, &v) == 0);
	printf("hdal flow mask 0x%08x\n", v);
	CHECK(ioctl(fd, 0x1234, &v) < 0);
}

static void test_proc_version(void)
{
	char buf[256];

	CHECK(get("/proc/hdal/version", buf, sizeof(buf)) > 0);
	CHECK(strstr(buf, "HDAL: Version: v1.04.003") != NULL);
	CHECK(strstr(buf, "HDAL: IMPL Version: v2.00.001") != NULL);
}

static void test_flow(int fd)
{
	uint32_t before, after;
	char buf[8192];

	CHECK(ioctl(fd, IOCTL_GET_HDAL_DBGMODE, &before) == 0);
	CHECK(put("/proc/hdal/flow", "videocap\n") == 0);
	CHECK(ioctl(fd, IOCTL_GET_HDAL_DBGMODE, &after) == 0);
	CHECK(after == (before ^ FLOW_CAP_FLAG) || after == ((before ^ FLOW_CAP_FLAG) & ~1u));
	CHECK(get("/proc/hdal/flow", buf, sizeof(buf)) > 0);
	CHECK(strstr(buf, "hdal flow enable=") != NULL);
	CHECK(put("/proc/hdal/flow", "videocap\n") == 0);	/* toggle back */
}

static void test_mmap(int fd)
{
	char *m = mmap(NULL, LOG_SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	uint32_t *h;
	char buf[1024];

	CHECK(m != MAP_FAILED);
	if (m == MAP_FAILED)
		return;
	/* a gmlib_err ring with a wrapped message */
	h = (uint32_t *)(m + LOG_SHM_GMLIB_ERR);
	memcpy(m + LOG_SHM_GMLIB_ERR + 16, "rld\nhello wo", 12);
	h[0] = 12;
	h[2] = 4;
	CHECK(get("/proc/videograph/gmlib_err", buf, sizeof(buf)) == 12);
	CHECK(!strcmp(buf, "hello world\n"));
	h[0] = 0;
	h[2] = 0;
	strcpy(m + LOG_SHM_GMLIB_SETTING, "gmlib setting text\n");
	CHECK(get("/proc/videograph/gmlib_setting", buf, sizeof(buf)) > 0);
	CHECK(!strcmp(buf, "gmlib setting text\n"));
	m[LOG_SHM_GMLIB_SETTING] = '\0';
	munmap(m, LOG_SHM_SIZE);
	CHECK(mmap(NULL, LOG_SHM_SIZE + 4096, PROT_READ, MAP_SHARED, fd, 0) == MAP_FAILED);
}

static void test_mode(void)
{
	char buf[256], old[256];

	CHECK(get("/proc/videograph/mode", old, sizeof(old)) > 0);
	CHECK(put("/proc/videograph/mode", "3\n") == 0);
	CHECK(get("/proc/videograph/mode", buf, sizeof(buf)) > 0);
	CHECK(strstr(buf, "Debug Mode 3") != NULL);
	CHECK(put("/proc/videograph/mode", strstr(old, "Mode 1") ? "1\n" :
		  strstr(old, "Mode 2") ? "2\n" : strstr(old, "Mode 3") ? "3\n" : "0\n") == 0);
}

static int dump(const char *dir)
{
	char path[256], buf[65536];
	int n;

	if (put("/proc/videograph/dumplog", dir)) {
		perror("dumplog dir");
		return -1;
	}
	CHECK(get("/proc/videograph/dumplog", buf, sizeof(buf)) >= 0);
	snprintf(path, sizeof(path), "%s/log.txt", dir);
	n = get(path, buf, sizeof(buf));
	CHECK(n > 0);
	if (n > 0)
		printf("%s: %d bytes, last lines:\n%s\n", path, n,
		       n > 400 ? buf + n - 400 : buf);
	return n > 0 ? 0 : -1;
}

int main(int argc, char **argv)
{
	int fd = open("/dev/log_vg", O_RDWR);

	if (fd < 0) {
		perror("/dev/log_vg");
		return 1;
	}
	if (argc == 3 && !strcmp(argv[1], "printm")) {
		char msg[4096];

		snprintf(msg, sizeof(msg), "%s\n", argv[2]);
		CHECK(ioctl(fd, IOCTL_PRINTM, msg) == 0);
	} else if (argc == 3 && !strcmp(argv[1], "dump")) {
		dump(argv[2]);
	} else if (argc == 1 || (argc == 2 && !strcmp(argv[1], "all"))) {
		test_ioctl(fd);
		test_proc_version();
		test_flow(fd);
		test_mmap(fd);
		test_mode();
	} else {
		fprintf(stderr, "usage: %s [all] | printm <text> | dump <dir>\n", argv[0]);
		close(fd);
		return 2;
	}
	close(fd);
	if (failures)
		fprintf(stderr, "%d failure(s)\n", failures);
	else
		printf("OK\n");
	return failures ? 1 : 0;
}
