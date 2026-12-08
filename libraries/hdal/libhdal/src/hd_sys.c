// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: the system calls the library makes, in one place.
 *
 * Everything that talks to the kernel (open, ioctl, mmap, ...) goes through
 * these wrappers, so the host unit tests can replace this file with a fake
 * kernel (tests/fake_sys.c), and so every call can be traced:
 * LIBHDAL_TRACE=/path (or "stderr") logs each ioctl with its argument
 * bytes before and after, in the same format as the scratch tracer used to
 * compare this library with the vendor's.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "hdal_int.h"

static FILE *trace;
static int trace_checked;
static pthread_mutex_t trace_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long trace_seq;
static char fd_names[256][24];

static void trace_init(void)
{
	const char *p;

	if (trace_checked)
		return;
	trace_checked = 1;
	p = getenv("LIBHDAL_TRACE");
	if (!p || !*p)
		return;
	trace = strcmp(p, "stderr") ? fopen(p, "w") : stderr;
	if (trace)
		setvbuf(trace, NULL, _IOLBF, 0);
}

static void trace_hex(const char *tag, const void *p, size_t n)
{
	const unsigned char *b = p;
	size_t i, j, k;

	if (n > 65536)
		n = 65536;
	for (i = 0; i < n; i += 32) {
		fprintf(trace, "  %s %04zx:", tag, i);
		for (j = i; j < i + 32 && j < n; j += 4) {
			unsigned int v = 0;

			for (k = 0; k < 4 && j + k < n; k++)
				v |= (unsigned int)b[j + k] << (8 * k);
			fprintf(trace, " %08x", v);
		}
		fputc('\n', trace);
	}
}

int hd_sys_open(const char *path, int flags)
{
	int fd = open(path, flags | O_CLOEXEC);

	pthread_mutex_lock(&trace_lock);
	trace_init();
	if (fd >= 0 && fd < 256)
		snprintf(fd_names[fd], sizeof(fd_names[fd]), "%s", path);
	if (trace)
		fprintf(trace, "T%lu [%ld] open %s flags=%x -> %d\n", trace_seq++,
			(long)syscall(SYS_gettid), path, flags, fd);
	pthread_mutex_unlock(&trace_lock);
	return fd;
}

int hd_sys_close(int fd)
{
	if (fd < 0)
		return 0;
	pthread_mutex_lock(&trace_lock);
	if (trace)
		fprintf(trace, "T%lu [%ld] close %d (%s)\n", trace_seq++, (long)syscall(SYS_gettid),
			fd, fd < 256 ? fd_names[fd] : "?");
	if (fd < 256)
		fd_names[fd][0] = 0;
	pthread_mutex_unlock(&trace_lock);
	return close(fd);
}

int hd_sys_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len)
{
	unsigned int size = (cmd >> 16) & 0x3fff, dir = (cmd >> 30) & 3;
	unsigned long seq = 0;
	int ret, err;

	if (dump_len < size)
		dump_len = size;
	if (trace) {
		pthread_mutex_lock(&trace_lock);
		seq = trace_seq++;
		fprintf(trace, "T%lu [%ld] ioctl %d(%s) cmd=%08lx '%c' nr=%lu sz=%u arg=%p\n", seq,
			(long)syscall(SYS_gettid), fd, fd >= 0 && fd < 256 ? fd_names[fd] : "?", cmd,
			(int)((cmd >> 8) & 0xff), cmd & 0xff, size, arg);
		if (arg && dump_len)
			trace_hex("in ", arg, dump_len);
		pthread_mutex_unlock(&trace_lock);
	}
	/*
	 * Interrupted calls are made again, but for vpd ('V'), usr_proc ('U')
	 * and kflow_gfx ('G'): vpd answers a VPD_PULL_OUT_BUFFER / VPD_POLL
	 * that timed out with -4 and kflow_gfx a failed job, which read as
	 * EINTR (made again, a pull that never gets a bitstream never
	 * returned).
	 */
	do {
		ret = ioctl(fd, cmd, arg);
	} while (ret < 0 && errno == EINTR && (cmd & 0xff00) != ('V' << 8) &&
		 (cmd & 0xff00) != ('U' << 8) && (cmd & 0xff00) != ('G' << 8));
	err = errno;
	if (trace) {
		pthread_mutex_lock(&trace_lock);
		fprintf(trace, "T%lu ret=%d%s%s\n", seq, ret, ret < 0 ? " " : "", ret < 0 ? strerror(err) : "");
		if (ret >= 0 && arg && size && (dir & _IOC_READ))
			trace_hex("out", arg, size);
		pthread_mutex_unlock(&trace_lock);
	}
	errno = err;
	return ret;
}

/* an ioctl whose argument is a value, not a structure (traced without its bytes) */
int hd_sys_ioctl_val(int fd, unsigned long cmd, unsigned long val)
{
	unsigned long seq = 0;
	int ret, err;

	if (trace) {
		pthread_mutex_lock(&trace_lock);
		seq = trace_seq++;
		fprintf(trace, "T%lu [%ld] ioctl %d(%s) cmd=%08lx '%c' nr=%lu val=%#lx\n", seq,
			(long)syscall(SYS_gettid), fd, fd >= 0 && fd < 256 ? fd_names[fd] : "?", cmd,
			(int)((cmd >> 8) & 0xff), cmd & 0xff, val);
		pthread_mutex_unlock(&trace_lock);
	}
	ret = ioctl(fd, cmd, val);
	err = errno;
	if (trace) {
		pthread_mutex_lock(&trace_lock);
		fprintf(trace, "T%lu ret=%d%s%s\n", seq, ret, ret < 0 ? " " : "", ret < 0 ? strerror(err) : "");
		pthread_mutex_unlock(&trace_lock);
	}
	errno = err;
	return ret;
}

void *hd_sys_mmap(size_t len, int fd, uint64_t off)
{
	void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)off);

	if (trace) {
		pthread_mutex_lock(&trace_lock);
		fprintf(trace, "T%lu [%ld] mmap %s len=%zx off=%llx -> %p\n", trace_seq++,
			(long)syscall(SYS_gettid), fd >= 0 && fd < 256 ? fd_names[fd] : "?", len,
			(unsigned long long)off, p);
		pthread_mutex_unlock(&trace_lock);
	}
	return p == MAP_FAILED ? NULL : p;
}

int hd_sys_munmap(void *p, size_t len)
{
	return munmap(p, len);
}

ssize_t hd_sys_read(int fd, void *buf, size_t len)
{
	return read(fd, buf, len);
}

int hd_sys_poll_in(int fd, int timeout_ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };

	return poll(&p, 1, timeout_ms) > 0 && (p.revents & POLLIN);
}

int hd_sys_access(const char *path)
{
	return access(path, F_OK);
}
