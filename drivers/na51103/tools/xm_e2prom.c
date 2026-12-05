// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/at24c16 (open_XmE2prom).
 *
 *   xm_e2prom dump                 read 1 KiB at 0xa0 as libXMcrypto does
 *                                  (ioctl 13, falling back to 10), hex dump
 *   xm_e2prom rb ADDR              old-type byte read (ioctl 8)
 *   xm_e2prom wb ADDR VAL          old-type byte write (ioctl 7)
 *   xm_e2prom read SCL_G SCL_N SDA_G SDA_N ADDR LEN
 *                                  handle API: REQUEST, READ, CANCEL
 *   xm_e2prom write SCL_G SCL_N SDA_G SDA_N ADDR BYTE...
 *                                  handle API: REQUEST, WRITE, CANCEL
 *
 * The handle API uses a 1 KiB, 16-byte-page geometry. Writes change the
 * board's licence store: only on scratch hardware.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_e2prom.h>

#define DEV	"/dev/" XM_E2PROM_DEV_NAME

static unsigned long num(const char *s, unsigned long max)
{
	char *end;
	unsigned long v;

	errno = 0;
	v = strtoul(s, &end, 0);
	if (errno || *end || end == s || v > max) {
		fprintf(stderr, "bad number: %s\n", s);
		exit(2);
	}
	return v;
}

static void hexdump(const unsigned char *b, unsigned int len, unsigned int base)
{
	unsigned int i;

	for (i = 0; i < len; i++) {
		if (i % 16 == 0)
			printf("%03x: ", base + i);
		printf("%02x%c", b[i], i % 16 == 15 || i == len - 1 ? '\n' : ' ');
	}
}

static int dump(int fd)
{
	static const unsigned char magic[4] = { 0xaa, 0x55, 0xa5, 0x5a };
	static struct xm_e2prom_page page;
	unsigned char buf[1024];
	struct xm_e2prom_buf b = {
		.dev_addr = 0xa0, .reg = 0, .data = buf, .len = sizeof(buf),
	};

	memcpy(buf, magic, sizeof(magic));
	if (ioctl(fd, XM_E2PROM_OLD_READ_BUF, &b) == 0 &&
	    memcmp(buf, magic, sizeof(magic))) {
		hexdump(buf, sizeof(buf), 0);
		return 0;
	}
	fprintf(stderr, "ioctl 13 not usable, trying 10\n");
	page.dev_addr = 0xa0;
	page.reg = 0;
	page.len = sizeof(page.data);
	if (ioctl(fd, XM_E2PROM_OLD_READ_PAGE, &page) < 0) {
		perror("ioctl 10");
		return 1;
	}
	hexdump(page.data, page.len, 0);
	return 0;
}

static int with_handle(int fd, char **argv, int argc, int write)
{
	struct xm_e2prom_request req;
	unsigned char data[1024];
	struct xm_i2c_msg msg;
	struct xm_i2c_rw rw;
	unsigned int addr, len, i;
	int ret = 0;

	memset(&req, 0, sizeof(req));
	req.i2c.speed = XM_GPIOI2C_SPEED_FAST;
	req.i2c.scl.group = num(argv[0], 5);
	req.i2c.scl.num = num(argv[1], 35);
	req.i2c.sda.group = num(argv[2], 5);
	req.i2c.sda.num = num(argv[3], 35);
	req.i2c.scl.demux_ctrl = req.i2c.sda.demux_ctrl = 0x1a000;
	req.size = 1024;
	req.page_size = 16;
	req.timeout_ms = 20;
	addr = num(argv[4], 1023);
	if (write) {
		len = argc - 5;
		if (!len || len > sizeof(data))
			return 2;
		for (i = 0; i < len; i++)
			data[i] = num(argv[5 + i], 0xff);
	} else {
		len = num(argv[5], sizeof(data));
	}

	if (ioctl(fd, XM_E2PROM_REQUEST, &req) < 0) {
		perror("XM_E2PROM_REQUEST");
		return 1;
	}
	printf("handle %lu (bus %lu)\n", req.handle, req.i2c.handle);

	memset(&msg, 0, sizeof(msg));
	msg.addr_bytes = 1;
	msg.dev_addr = 0xa0;
	msg.reg_addr = addr;
	msg.len = len;
	msg.data = data;
	rw.handle = req.handle;
	rw.count = 1;
	rw.msgs = &msg;
	if (ioctl(fd, write ? XM_E2PROM_WRITE : XM_E2PROM_READ, &rw) < 0) {
		perror(write ? "XM_E2PROM_WRITE" : "XM_E2PROM_READ");
		ret = 1;
	} else if (!write) {
		hexdump(data, len, addr);
	}
	if (ioctl(fd, XM_E2PROM_CANCEL_REQUEST, &req.handle) < 0) {
		perror("XM_E2PROM_CANCEL_REQUEST");
		ret = 1;
	}
	return ret;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: xm_e2prom dump | rb ADDR | wb ADDR VAL |\n"
		"       read SCL_G SCL_N SDA_G SDA_N ADDR LEN |\n"
		"       write SCL_G SCL_N SDA_G SDA_N ADDR BYTE...\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct xm_e2prom_byte b;
	int fd, ret = 0;

	if (argc < 2)
		usage();
	fd = open(DEV, O_RDWR);
	if (fd < 0) {
		perror(DEV);
		return 1;
	}

	memset(&b, 0, sizeof(b));
	b.dev_addr = 0xa0;
	if (!strcmp(argv[1], "dump") && argc == 2) {
		ret = dump(fd);
	} else if (!strcmp(argv[1], "rb") && argc == 3) {
		b.reg = num(argv[2], 2047);
		if (ioctl(fd, XM_E2PROM_OLD_READ_BYTE, &b) < 0) {
			perror("ioctl 8");
			ret = 1;
		} else {
			printf("0x%03x: 0x%02x\n", b.reg, b.data);
		}
	} else if (!strcmp(argv[1], "wb") && argc == 4) {
		b.reg = num(argv[2], 2047);
		b.data = num(argv[3], 0xff);
		if (ioctl(fd, XM_E2PROM_OLD_WRITE_BYTE, &b) < 0) {
			perror("ioctl 7");
			ret = 1;
		}
	} else if (!strcmp(argv[1], "read") && argc == 8) {
		ret = with_handle(fd, argv + 2, argc - 2, 0);
	} else if (!strcmp(argv[1], "write") && argc >= 8) {
		ret = with_handle(fd, argv + 2, argc - 2, 1);
	} else {
		usage();
	}
	close(fd);
	return ret;
}
