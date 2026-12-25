// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/Hi_IR (open_XmIr): open it as the App does
 * (O_RDONLY | O_NONBLOCK), check that a second open is refused and that an
 * empty queue neither selects nor reads, then print the key records that
 * come within SECONDS, until COUNT of them.
 *
 *   xm_ir [-n COUNT] [-t SECONDS]
 *
 * Each record: "key 0xCC frame 0xFFFFFFFF" (CC is record byte 6, the
 * App's key). Exit 0 when COUNT records came and the checks held.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

static double now(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return tv.tv_sec + tv.tv_usec / 1e6;
}

int main(int argc, char **argv)
{
	int count = 1, secs = 10, opt, fd, fd2, got = 0, bad = 0;
	unsigned char buf[12 * 8];
	struct timeval tv;
	double end;
	fd_set rf;
	ssize_t n;

	while ((opt = getopt(argc, argv, "n:t:")) != -1) {
		switch (opt) {
		case 'n':
			count = atoi(optarg);
			break;
		case 't':
			secs = atoi(optarg);
			break;
		default:
			fprintf(stderr, "usage: xm_ir [-n COUNT] [-t SECONDS]\n");
			return 2;
		}
	}
	fd = open("/dev/Hi_IR", O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		perror("/dev/Hi_IR");
		return 1;
	}
	fd2 = open("/dev/Hi_IR", O_RDONLY | O_NONBLOCK);
	if (fd2 >= 0 || errno != EBUSY) {
		printf("second open: %d (%s), expected EBUSY\n", fd2, strerror(errno));
		bad++;
		if (fd2 >= 0)
			close(fd2);
	}
	FD_ZERO(&rf);
	FD_SET(fd, &rf);
	tv.tv_sec = 0;
	tv.tv_usec = 100000;
	if (select(fd + 1, &rf, NULL, NULL, &tv) != 0) {
		printf("empty queue selects\n");
		bad++;
	}
	n = read(fd, buf, 12);
	if (n != 0) {
		printf("empty read: %zd, expected 0\n", n);
		bad++;
	}
	printf("xm_ir: ready\n");
	fflush(stdout);
	end = now() + secs;
	while (got < count && now() < end) {
		double left = end - now();

		FD_ZERO(&rf);
		FD_SET(fd, &rf);
		tv.tv_sec = (time_t)left;
		tv.tv_usec = (suseconds_t)((left - (double)tv.tv_sec) * 1e6);
		if (select(fd + 1, &rf, NULL, NULL, &tv) <= 0)
			continue;
		n = read(fd, buf, sizeof(buf));
		if (n <= 0 || n % 12) {
			printf("read after select: %zd\n", n);
			bad++;
			continue;
		}
		for (ssize_t o = 0; o < n; o += 12) {
			uint32_t w[3];

			memcpy(w, buf + o, 12);
			printf("key 0x%02x frame 0x%08x words %08x %08x %08x t=%.3f\n",
			       buf[o + 6], w[1], w[0], w[1], w[2], now());
			got++;
		}
		fflush(stdout);
	}
	close(fd);
	printf("xm_ir: %d record(s), %d check(s) failed\n", got, bad);
	return got >= count && !bad ? 0 : 1;
}
