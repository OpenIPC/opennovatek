// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/xmlt8612c (open_XmLT8612C): issues the one command
 * Sofia uses, ioctl(fd, 1) with no argument, which checks the HDMI input,
 * sets up the BT.1120 output and starts the NVP6201. The result of the
 * input check is in the kernel log.
 *
 *   xm_lt8612c [init]
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_lt8612c.h>

int main(int argc, char **argv)
{
	int fd, ret;

	if (argc > 2 || (argc == 2 && strcmp(argv[1], "init"))) {
		fprintf(stderr, "usage: xm_lt8612c [init]\n");
		return 2;
	}
	fd = open(XM_LT8612C_DEVICE, O_RDWR);
	if (fd < 0) {
		perror(XM_LT8612C_DEVICE);
		return 1;
	}
	ret = ioctl(fd, XM_LT8612C_INIT);
	if (ret < 0)
		perror("ioctl 1");
	else
		printf("done, see dmesg\n");
	close(fd);
	return ret < 0;
}
