// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/xm_gpioi2c (open_XmGpioI2c or the vendor module).
 *
 *   xm_gpioi2c_test <sclG> <sclN> <sdaG> <sdaN> [-f] [-2] read  <dev> <reg> <len>
 *   xm_gpioi2c_test <sclG> <sclN> <sdaG> <sdaN> [-f] [-2] write <dev> <reg> <byte>...
 *
 * <dev> is the 8-bit bus address (e.g. 0xa0), -2 selects 16-bit register
 * addresses, -f fast timing. The bus and both pins are released at the end.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_gpioi2c.h>

static void usage(void)
{
	fprintf(stderr,
		"usage: xm_gpioi2c_test <sclG> <sclN> <sdaG> <sdaN> [-f] [-2] read <dev> <reg> <len>\n"
		"       xm_gpioi2c_test <sclG> <sclN> <sdaG> <sdaN> [-f] [-2] write <dev> <reg> <byte>...\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct xm_gpioi2c_request req;
	struct xm_i2c_msg msg;
	struct xm_i2c_rw rw;
	unsigned char buf[256];
	int fd, i, arg = 5, reg_bytes = 1, fast = 0, is_read, ret = 0;
	unsigned int len;

	if (argc < 8)
		usage();
	memset(&req, 0, sizeof(req));
	req.scl.group = strtol(argv[1], NULL, 0);
	req.scl.num = strtol(argv[2], NULL, 0);
	req.sda.group = strtol(argv[3], NULL, 0);
	req.sda.num = strtol(argv[4], NULL, 0);
	strcpy(req.scl.owner, "i2c_test_scl");
	strcpy(req.sda.owner, "i2c_test_sda");
	for (; arg < argc && argv[arg][0] == '-'; arg++) {
		if (!strcmp(argv[arg], "-f"))
			fast = 1;
		else if (!strcmp(argv[arg], "-2"))
			reg_bytes = 2;
		else
			usage();
	}
	if (argc - arg < 4)
		usage();
	is_read = !strcmp(argv[arg], "read");
	if (!is_read && strcmp(argv[arg], "write"))
		usage();
	req.speed = fast ? XM_GPIOI2C_SPEED_FAST : XM_GPIOI2C_SPEED_STANDARD;

	memset(&msg, 0, sizeof(msg));
	msg.addr_bytes = 1;
	msg.dev_addr = strtoul(argv[arg + 1], NULL, 0);
	msg.reg_addr_bytes = reg_bytes;
	msg.reg_addr = strtoul(argv[arg + 2], NULL, 0);
	if (is_read) {
		len = strtoul(argv[arg + 3], NULL, 0);
		if (len > sizeof(buf))
			len = sizeof(buf);
	} else {
		for (len = 0; arg + 3 + (int)len < argc && len < sizeof(buf); len++)
			buf[len] = strtoul(argv[arg + 3 + len], NULL, 0);
	}
	msg.len = len;
	msg.data = buf;

	fd = open("/dev/" XM_GPIOI2C_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" XM_GPIOI2C_DEV_NAME);
		return 1;
	}
	if (ioctl(fd, XM_GPIOI2C_REQUEST, &req) < 0) {
		perror("XM_GPIOI2C_REQUEST");
		return 1;
	}
	printf("bus handle 0x%lx (SCL 0x%lx, SDA 0x%lx)\n",
	       req.handle, req.scl.handle, req.sda.handle);

	rw.handle = req.handle;
	rw.count = 1;
	rw.msgs = &msg;
	if (ioctl(fd, is_read ? XM_GPIOI2C_READ : XM_GPIOI2C_WRITE, &rw) < 0) {
		perror(is_read ? "XM_GPIOI2C_READ" : "XM_GPIOI2C_WRITE");
		ret = 1;
	} else if (is_read) {
		for (i = 0; i < (int)len; i++)
			printf("%02x%c", buf[i], (i % 16 == 15 || i + 1 == (int)len) ? '\n' : ' ');
	}

	if (ioctl(fd, XM_GPIOI2C_CANCEL_REQUEST, &req.handle) < 0) {
		perror("XM_GPIOI2C_CANCEL_REQUEST");
		ret = 1;
	}
	return ret;
}
