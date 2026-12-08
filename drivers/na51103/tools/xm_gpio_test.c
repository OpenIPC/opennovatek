// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/xm_gpio (open_XmGpio or the vendor XmGpio.ko), using
 * the ioctls the way libXmDvr.so does.
 *
 *   xm_gpio_test request <group> <num> [owner] [ctrl]  request, print handle
 *   xm_gpio_test cancel <handle>
 *   xm_gpio_test read <group> <num>       request, input, read, cancel
 *   xm_gpio_test sethigh|setlow <group> <num> [ctrl]
 *                                         request, output, write, cancel
 *   xm_gpio_test dir <group> <num>        print the direction
 *   xm_gpio_test print | clear
 *   xm_gpio_test selftest <group> <num>   exercise every ioctl on a free pin
 *                                         (drives the pin: use a spare one)
 *
 * <group> is the XM group index: 0=C 1=J 2=P 3=E 4=D 5=S; Linux GPIO is
 * 0x00/0x20/0x40/0x60/0x80/0xa0 + num.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_gpio.h>

static int fd = -1;
static int failures;

static int xioctl(unsigned long cmd, void *arg, const char *what)
{
	int ret = ioctl(fd, cmd, arg);

	if (ret < 0)
		fprintf(stderr, "%s (0x%08lx): %s\n", what, cmd, strerror(errno));
	return ret;
}

static int request(int group, int num, const char *owner, unsigned int ctrl,
		   unsigned int *handle)
{
	struct xm_gpio_request req;

	memset(&req, 0, sizeof(req));
	req.group = group;
	req.num = num;
	strncpy(req.owner, owner ? owner : "xm_gpio_test", sizeof(req.owner) - 1);
	req.demux_ctrl = ctrl;
	if (xioctl(XM_GPIO_REQUEST, &req, "XM_GPIO_REQUEST") < 0)
		return -1;
	*handle = req.handle;
	return 0;
}

static int cancel(unsigned int handle)
{
	unsigned long h = handle;	/* the argument is pointer-sized */

	return xioctl(XM_GPIO_CANCEL_REQUEST, &h, "XM_GPIO_CANCEL_REQUEST");
}

static int value_op(unsigned long cmd, unsigned int handle, unsigned int in,
		    unsigned int *out, const char *what)
{
	struct xm_gpio_value v = { .handle = handle, .value = in };
	int ret = xioctl(cmd, &v, what);

	if (ret >= 0 && out)
		*out = v.value;
	return ret;
}

static int set_dir(unsigned int handle, int output, int level)
{
	return value_op(XM_GPIO_DIRECTION_SET, handle,
			(output ? XM_GPIO_DIR_OUT : XM_GPIO_DIR_IN) | (level << 8),
			NULL, "XM_GPIO_DIRECTION_SET");
}

#define EXPECT(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int selftest(int group, int num)
{
	unsigned int h, h2, h3, v, dir;
	struct xm_gpio_value gv;
	struct xm_gpio_request req;

	EXPECT(request(group, num, "selftest", 0, &h) == 0);
	EXPECT(h != 0);
	/* same owner: same handle */
	EXPECT(request(group, num, "SELFTEST", 0, &h2) == 0 && h2 == h);
	/* other owner: busy */
	memset(&req, 0, sizeof(req));
	req.group = group;
	req.num = num;
	strcpy(req.owner, "intruder");
	EXPECT(ioctl(fd, XM_GPIO_REQUEST, &req) < 0 && errno == EBUSY);

	EXPECT(set_dir(h, 1, 1) == 0);
	EXPECT(value_op(XM_GPIO_DIRECTION_GET, h, 0, &dir, "DIRECTION_GET") == 0 && dir == 1);
	EXPECT(value_op(XM_GPIO_READ, h, 0, &v, "READ") == 0 && v == 1);
	EXPECT(value_op(XM_GPIO_WRITE, h, 0, NULL, "WRITE") == 0);
	EXPECT(value_op(XM_GPIO_READ, h, 0, &v, "READ") == 0 && v == 0);
	EXPECT(set_dir(h, 1, 1) == 0);
	EXPECT(value_op(XM_GPIO_READ, h, 0, &v, "READ") == 0 && v == 1);
	EXPECT(set_dir(h, 0, 0) == 0);
	EXPECT(value_op(XM_GPIO_DIRECTION_GET, h, 0, &dir, "DIRECTION_GET") == 0 && dir == 0);
	/* writing an input is refused */
	gv.handle = h;
	gv.value = 1;
	EXPECT(ioctl(fd, XM_GPIO_WRITE, &gv) < 0);
	/* group access is not supported */
	EXPECT(ioctl(fd, XM_GPIO_GROUP_READ, &gv) < 0);

	EXPECT(xioctl(XM_GPIO_PRINT, &v, "XM_GPIO_PRINT") == 0);
	EXPECT(cancel(h) == 0);
	{
		unsigned long stale = h;	/* the argument is pointer-sized */

		EXPECT(ioctl(fd, XM_GPIO_CANCEL_REQUEST, &stale) < 0 && errno == ENOENT);
	}
	gv.handle = h;
	EXPECT(ioctl(fd, XM_GPIO_READ, &gv) < 0 && errno == ENOENT);

	/* out of range */
	memset(&req, 0, sizeof(req));
	req.group = 6;
	EXPECT(ioctl(fd, XM_GPIO_REQUEST, &req) < 0 && errno == EINVAL);
	req.group = 0;
	req.num = 8;
	EXPECT(ioctl(fd, XM_GPIO_REQUEST, &req) < 0 && errno == EINVAL);

	/* CLEAR drops user requests */
	EXPECT(request(group, num, "selftest", 0, &h3) == 0);
	EXPECT(xioctl(XM_GPIO_CLEAR, &v, "XM_GPIO_CLEAR") == 0);
	gv.handle = h3;
	EXPECT(ioctl(fd, XM_GPIO_READ, &gv) < 0);

	printf("selftest: %s\n", failures ? "FAILED" : "ok");
	return failures ? 1 : 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: xm_gpio_test request <group> <num> [owner] [ctrl]\n"
		"       xm_gpio_test cancel <handle>\n"
		"       xm_gpio_test read|dir <group> <num>\n"
		"       xm_gpio_test sethigh|setlow <group> <num> [ctrl]\n"
		"       xm_gpio_test print|clear\n"
		"       xm_gpio_test selftest <group> <num>\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *cmd;
	unsigned int h, v;
	int group = 0, num = 0, dummy = 0;

	if (argc < 2)
		usage();
	cmd = argv[1];
	fd = open("/dev/" XM_GPIO_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" XM_GPIO_DEV_NAME);
		return 1;
	}
	if (argc >= 4) {
		group = strtol(argv[2], NULL, 0);
		num = strtol(argv[3], NULL, 0);
	}

	if (!strcmp(cmd, "print"))
		return xioctl(XM_GPIO_PRINT, &dummy, "XM_GPIO_PRINT") < 0;
	if (!strcmp(cmd, "clear"))
		return xioctl(XM_GPIO_CLEAR, &dummy, "XM_GPIO_CLEAR") < 0;
	if (!strcmp(cmd, "cancel") && argc == 3)
		return cancel(strtoul(argv[2], NULL, 0)) < 0;
	if (argc < 4)
		usage();

	if (!strcmp(cmd, "selftest"))
		return selftest(group, num);

	if (!strcmp(cmd, "request")) {
		if (request(group, num, argc > 4 ? argv[4] : NULL,
			    argc > 5 ? strtoul(argv[5], NULL, 0) : 0, &h))
			return 1;
		printf("GPIO%d_%d handle 0x%x\n", group, num, h);
		return 0;
	}
	if (!strcmp(cmd, "read")) {
		if (request(group, num, NULL, 0, &h))
			return 1;
		set_dir(h, 0, 0);
		if (value_op(XM_GPIO_READ, h, 0, &v, "XM_GPIO_READ") == 0)
			printf("GPIO%d_%d = %u\n", group, num, v);
		cancel(h);
		return 0;
	}
	if (!strcmp(cmd, "dir")) {
		if (request(group, num, NULL, 0, &h))
			return 1;
		if (value_op(XM_GPIO_DIRECTION_GET, h, 0, &v, "XM_GPIO_DIRECTION_GET") == 0)
			printf("GPIO%d_%d %s\n", group, num, v ? "out" : "in");
		cancel(h);
		return 0;
	}
	if (!strcmp(cmd, "sethigh") || !strcmp(cmd, "setlow")) {
		int level = !strcmp(cmd, "sethigh");

		if (request(group, num, NULL,
			    argc > 4 ? strtoul(argv[4], NULL, 0) : 0, &h))
			return 1;
		set_dir(h, 1, level);
		value_op(XM_GPIO_WRITE, h, level, NULL, "XM_GPIO_WRITE");
		cancel(h);
		return 0;
	}
	usage();
	return 2;
}
