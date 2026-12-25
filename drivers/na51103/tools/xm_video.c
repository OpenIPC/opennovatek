// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/fvideodev (open_XmVideo.ko).
 *
 *   xm_video read CHIP REG [1]        one register (8-bit address); 1: second bus
 *   xm_video write CHIP REG VAL [1]   set one register
 *   xm_video dump CHIP [1]            registers 0x00..0xff
 *   xm_video selftest                 every command once; reads of a chip
 *                                     that is not there must give 0xff
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_video.h>

static int parse_byte(const char *s, unsigned int *out)
{
	char *end;
	unsigned long v;

	errno = 0;
	v = strtoul(s, &end, 0);
	if (errno || *end || end == s || v > 0xff) {
		fprintf(stderr, "bad byte value: %s\n", s);
		return -1;
	}
	*out = (unsigned int)v;
	return 0;
}

static int rd(int fd, int bus1, unsigned int chip, unsigned int reg, unsigned int *val)
{
	struct fvideo_reg r = { .chip_addr = chip, .reg = reg, .data = 0 };

	if (ioctl(fd, bus1 ? FVIDEO_READ_REG1 : FVIDEO_READ_REG, &r) < 0)
		return -1;
	*val = r.data;
	return 0;
}

static int wr(int fd, int bus1, unsigned int chip, unsigned int reg, unsigned int val)
{
	struct fvideo_reg r = { .chip_addr = chip, .reg = reg, .data = val };

	return ioctl(fd, bus1 ? FVIDEO_WRITE_REG1 : FVIDEO_WRITE_REG, &r);
}

static int selftest(int fd)
{
	struct fvideo_table t;
	struct fvideo_reg r;
	unsigned int v = 0;
	int fails = 0;

	/* 0xfc (7-bit 0x7e): an address no board chip uses */
	if (rd(fd, 0, 0xfc, 0x00, &v) || v != FVIDEO_READ_FAILED) {
		printf("READ_REG of an absent chip: %#x\n", v);
		fails++;
	}
	if (rd(fd, 1, 0xfc, 0x00, &v) || v != FVIDEO_READ_FAILED) {
		printf("READ_REG1 of an absent chip: %#x\n", v);
		fails++;
	}
	if (wr(fd, 0, 0xfc, 0x00, 0x00) || wr(fd, 1, 0xfc, 0x00, 0x00)) {
		perror("WRITE_REG");
		fails++;
	}
	memset(&t, 0, sizeof(t));
	if (ioctl(fd, FVIDEO_WRITE_TABLE, &t) < 0) {
		perror("WRITE_TABLE");
		fails++;
	}
	r = (struct fvideo_reg){ 0x88, 1, 0x55 };
	if (ioctl(fd, FVIDEO_SPREAD_REG, &r) < 0 || r.data != 0) {
		printf("SPREAD_REG: data %#x\n", r.data);
		fails++;
	}
	if (ioctl(fd, FVIDEO_SPWRITE_REG, &r) < 0) {
		perror("SPWRITE_REG");
		fails++;
	}
	if (ioctl(fd, 7, &r) == 0 || errno != ENOTTY) {
		printf("unknown command accepted\n");
		fails++;
	}
	if (ioctl(fd, FVIDEO_READ_REG, (void *)16) == 0 || errno != EFAULT) {
		printf("bad pointer accepted\n");
		fails++;
	}
	printf("selftest: %s\n", fails ? "FAIL" : "ok");
	return fails ? 1 : 0;
}

static void usage(void)
{
	fprintf(stderr, "usage: xm_video read CHIP REG [1] | write CHIP REG VAL [1] |"
		" dump CHIP [1] | selftest\n");
	exit(2);
}

int main(int argc, char **argv)
{
	unsigned int chip, reg, val;
	int fd, ret = 0, bus1;

	if (argc < 2)
		usage();
	fd = open(XM_VIDEO_DEVICE, O_RDWR);
	if (fd < 0) {
		perror(XM_VIDEO_DEVICE);
		return 1;
	}
	if (!strcmp(argv[1], "selftest")) {
		ret = selftest(fd);
	} else if (!strcmp(argv[1], "read") && (argc == 4 || argc == 5)) {
		bus1 = argc == 5 && !strcmp(argv[4], "1");
		if (parse_byte(argv[2], &chip) || parse_byte(argv[3], &reg))
			return 2;
		ret = rd(fd, bus1, chip, reg, &val);
		if (!ret)
			printf("0x%02x\n", val);
	} else if (!strcmp(argv[1], "write") && (argc == 5 || argc == 6)) {
		bus1 = argc == 6 && !strcmp(argv[5], "1");
		if (parse_byte(argv[2], &chip) || parse_byte(argv[3], &reg) ||
		    parse_byte(argv[4], &val))
			return 2;
		ret = wr(fd, bus1, chip, reg, val);
	} else if (!strcmp(argv[1], "dump") && (argc == 3 || argc == 4)) {
		bus1 = argc == 4 && !strcmp(argv[3], "1");
		if (parse_byte(argv[2], &chip))
			return 2;
		for (reg = 0; reg < 0x100 && !ret; reg++) {
			ret = rd(fd, bus1, chip, reg, &val);
			printf("%s%02x", reg % 16 ? " " : (reg ? "\n" : ""), val);
		}
		printf("\n");
	} else {
		usage();
	}
	if (ret < 0)
		perror("ioctl");
	close(fd);
	return ret ? 1 : 0;
}
