// SPDX-License-Identifier: GPL-2.0
/*
 * gs: exercise /dev/gs (open_gs), the graph service's ioctls.
 *
 *	gs left <fd> [path_fd]		frames left/done/head of an entity fd
 *	gs nostop <fd> [0|1]		get or set "no em_stopjob" for an fd
 *	gs tick				tick time of the display 0 clock
 *	gs initframe <pa> <w> <h>	set the preset frame
 *	gs selftest			what works without a running graph
 *
 * fds are em entity fds in hex (type << 24 | chip << 20 | engine << 12 |
 * minor). Exits non-zero on failure.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_common/gs_ioctl.h>

static int fd = -1;

static unsigned int num(const char *s)
{
	return (unsigned int)strtoul(s, NULL, 16);
}

static int left(unsigned int efd, unsigned int path)
{
	gs_left_frames_t lf = { .entity_fd = efd, .path_fd = path };
	int r = ioctl(fd, GS_IOC_GET_LEFT_FRAMES, &lf);

	printf("fd %#x: rc %d left %u done %u head %u\n", efd, r, lf.left_frames, lf.done_frames,
	       lf.head_buf_cnt);
	return r;
}

static int nostop(unsigned int efd, int set, unsigned int en)
{
	gs_no_stop_t ns = { .entity_fd = efd, .enable = en };
	int r = ioctl(fd, set ? GS_IOC_SET_NOT_CALL_EM_STOP : GS_IOC_GET_NOT_CALL_EM_STOP, &ns);

	printf("fd %#x: %s rc %d enable %u\n", efd, set ? "set" : "get", r, ns.enable);
	return r;
}

static int tick(void)
{
	gs_tick_time_t tt = { 0 };
	int r = ioctl(fd, GS_IOC_QUERY_TICK_TIME, &tt);

	printf("tick time %u ms (rc %d)\n", tt.tick_time, r);
	return r;
}

static int initframe(unsigned int pa, unsigned int w, unsigned int h)
{
	gs_preset_frame_t pf = { .is_ready = 1, .addr_pa = pa, .size = w * h * 2 };

	pf.dim.width = pf.bg_dim.width = w;
	pf.dim.height = pf.bg_dim.height = h;
	return ioctl(fd, GS_IOC_USR_INIT_FRAME, &pf);
}

static int selftest(void)
{
	gs_no_stop_t ns = { .entity_fd = 0x30000001, .enable = 1 };
	gs_left_frames_t lf = { .entity_fd = 0x10000001 };
	int fails = 0;

	/* no graph: the frame counts fail as the vendor's (-EFAULT) */
	if (ioctl(fd, GS_IOC_GET_LEFT_FRAMES, &lf) != -1 || errno != EFAULT)
		fails++, printf("GET_LEFT_FRAMES without a graph should fail\n");
	/* all three counts skipped (0xffffffff): nothing to fail */
	lf.left_frames = lf.done_frames = lf.head_buf_cnt = 0xffffffff;
	if (ioctl(fd, GS_IOC_GET_LEFT_FRAMES, &lf))
		fails++, printf("GET_LEFT_FRAMES with nothing asked failed\n");
	if (ioctl(fd, GS_IOC_SET_NOT_CALL_EM_STOP, &ns))
		fails++, printf("SET_NOT_CALL_EM_STOP failed\n");
	ns.enable = 7;
	if (ioctl(fd, GS_IOC_GET_NOT_CALL_EM_STOP, &ns) || ns.enable != 1)
		fails++, printf("GET_NOT_CALL_EM_STOP: %u\n", ns.enable);
	ns.enable = 0;
	ioctl(fd, GS_IOC_SET_NOT_CALL_EM_STOP, &ns);
	if (tick())
		fails++;
	if (initframe(0x1000000, 64, 32))
		fails++, printf("USR_INIT_FRAME failed\n");
	if (ioctl(fd, 0xC0044799, &ns) != -1)
		fails++, printf("an unknown ioctl should fail\n");
	printf("gs selftest: %s\n", fails ? "FAILED" : "ok");
	return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
	fd = open("/dev/gs", O_RDWR);
	if (fd < 0) {
		perror("/dev/gs");
		return 1;
	}
	if (argc >= 3 && !strcmp(argv[1], "left"))
		return left(num(argv[2]), argc > 3 ? num(argv[3]) : 0) ? 1 : 0;
	if (argc >= 3 && !strcmp(argv[1], "nostop"))
		return nostop(num(argv[2]), argc > 3, argc > 3 ? (unsigned int)atoi(argv[3]) : 0) ? 1 : 0;
	if (argc >= 2 && !strcmp(argv[1], "tick"))
		return tick() ? 1 : 0;
	if (argc >= 5 && !strcmp(argv[1], "initframe"))
		return initframe(num(argv[2]), (unsigned int)atoi(argv[3]),
				 (unsigned int)atoi(argv[4])) ? 1 : 0;
	if (argc >= 2 && !strcmp(argv[1], "selftest"))
		return selftest();
	fprintf(stderr, "usage: gs left <fd> [path] | nostop <fd> [0|1] | tick | initframe <pa> <w> <h> | selftest\n");
	return 2;
}
