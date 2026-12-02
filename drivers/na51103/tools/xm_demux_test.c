// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/xm_demux (open_XmDemux or the vendor XmDemux.ko),
 * using the ioctls the way libXmDvr.so does.
 *
 *   xm_demux_test supported
 *   xm_demux_test request <func> [owner] [ctrl]   e.g. GPIO3_15 me 0x1300,
 *                                                 UART:0x1
 *   xm_demux_test cancel <func> [owner]
 *   xm_demux_test info <pattern> [max]            e.g. 'GPIO3_*', UART
 *   xm_demux_test print | clear
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_demux.h>

static int fd = -1;

static int xioctl(unsigned long cmd, void *arg, const char *what)
{
	int ret = ioctl(fd, cmd, arg);

	if (ret < 0)
		fprintf(stderr, "%s (0x%08lx): %s\n", what, cmd, strerror(errno));
	return ret;
}

static void fill(struct xm_demux_request *req, const char *func,
		 const char *owner, unsigned int ctrl)
{
	memset(req, 0, sizeof(*req));
	strncpy(req->func_name, func, sizeof(req->func_name) - 1);
	strncpy(req->owner, owner ? owner : "xm_demux_test", sizeof(req->owner) - 1);
	req->ctrl_mask = ctrl;
}

static int info(const char *pattern, int max)
{
	struct xm_demux_info_mgr mgr;
	struct xm_demux_info *infos;
	int i;

	infos = calloc(max, sizeof(*infos));
	if (!infos)
		return 1;
	memset(&mgr, 0, sizeof(mgr));
	strncpy(mgr.pattern, pattern, sizeof(mgr.pattern) - 1);
	mgr.entries = max;
	mgr.infos = infos;
	if (xioctl(XM_DEMUX_GET_INFO, &mgr, "XM_DEMUX_GET_INFO") < 0) {
		free(infos);
		return 1;
	}
	printf("%d entr%s\n", mgr.entries, mgr.entries == 1 ? "y" : "ies");
	for (i = 0; i < mgr.entries && i < max; i++) {
		const struct xm_demux_info *e = &infos[i];
		unsigned int s = e->info.state;

		if (!strncmp(e->func_name, "GPIO", 4))
			printf("%-10s owner=%-15s %-9s gpio=%u drive=%u pull=%s (state 0x%x)\n",
			       e->func_name, e->owner, e->info.desc,
			       s & XM_DEMUX_STATE_GPIO,
			       (s & XM_DEMUX_STATE_DRIVE_MASK) >> XM_DEMUX_STATE_DRIVE_SHIFT,
			       s & XM_DEMUX_STATE_PULLUP ? "up" :
			       s & XM_DEMUX_STATE_PULLDOWN ? "down" : "-", s);
		else
			printf("%-10s owner=%-15s config=0x%x\n",
			       e->func_name, e->owner, s);
	}
	free(infos);
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: xm_demux_test supported|print|clear\n"
		"       xm_demux_test request <func> [owner] [ctrl]\n"
		"       xm_demux_test cancel <func> [owner]\n"
		"       xm_demux_test info <pattern> [max]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct xm_demux_request req;
	int dummy = 0, ret;

	if (argc < 2)
		usage();
	fd = open("/dev/" XM_DEMUX_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" XM_DEMUX_DEV_NAME);
		return 1;
	}

	if (!strcmp(argv[1], "supported")) {
		ret = xioctl(XM_DEMUX_IS_SUPPORTED, &dummy, "XM_DEMUX_IS_SUPPORTED");
		printf("is_supported: %d\n", ret);
		return ret != 1;
	}
	if (!strcmp(argv[1], "print"))
		return xioctl(XM_DEMUX_PRINT, &dummy, "XM_DEMUX_PRINT") < 0;
	if (!strcmp(argv[1], "clear"))
		return xioctl(XM_DEMUX_CLEAR, &dummy, "XM_DEMUX_CLEAR") < 0;
	if (argc < 3)
		usage();
	if (!strcmp(argv[1], "request")) {
		fill(&req, argv[2], argc > 3 ? argv[3] : NULL,
		     argc > 4 ? strtoul(argv[4], NULL, 0) : 0);
		return xioctl(XM_DEMUX_REQUEST, &req, "XM_DEMUX_REQUEST") < 0;
	}
	if (!strcmp(argv[1], "cancel")) {
		fill(&req, argv[2], argc > 3 ? argv[3] : NULL, 0);
		return xioctl(XM_DEMUX_CANCEL_REQUEST, &req, "XM_DEMUX_CANCEL_REQUEST") < 0;
	}
	if (!strcmp(argv[1], "info"))
		return info(argv[2], argc > 3 ? atoi(argv[3]) : 64);
	usage();
	return 2;
}
