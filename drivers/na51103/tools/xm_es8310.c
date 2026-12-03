// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/xm_es8310.
 *
 *   xm_es8310 init              run the codec start-up sequence, as Sofia does
 *   xm_es8310 read REG          print one register
 *   xm_es8310 write REG VAL     set one register
 *   xm_es8310 dump              print registers 0x00..0x7f
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_es8310.h>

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

static int read_reg(int fd, unsigned int reg, unsigned int *val)
{
	struct xm_es8310_reg r = { .dev_addr = 0, .reg = reg, .value = 0 };

	if (ioctl(fd, XM_ES8310_READ_REG, &r) < 0)
		return -1;
	*val = r.value & 0xff;
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: xm_es8310 init | read REG | write REG VAL | dump\n");
	exit(2);
}

int main(int argc, char **argv)
{
	unsigned int reg, val;
	int fd, ret = 0;

	if (argc < 2)
		usage();

	/* Sofia checks the node first and treats a missing one as "no codec" */
	if (access(XM_ES8310_DEVICE, F_OK)) {
		fprintf(stderr, "%s: not present (no codec)\n", XM_ES8310_DEVICE);
		return 1;
	}
	fd = open(XM_ES8310_DEVICE, O_RDWR);
	if (fd < 0) {
		perror(XM_ES8310_DEVICE);
		return 1;
	}

	if (!strcmp(argv[1], "init") && argc == 2) {
		if (ioctl(fd, XM_ES8310_INIT) < 0) {
			perror("XM_ES8310_INIT");
			ret = 1;
		} else {
			printf("init ok\n");
		}
	} else if (!strcmp(argv[1], "read") && argc == 3) {
		if (parse_byte(argv[2], &reg))
			usage();
		if (read_reg(fd, reg, &val)) {
			perror("XM_ES8310_READ_REG");
			ret = 1;
		} else {
			printf("0x%02x = 0x%02x\n", reg, val);
		}
	} else if (!strcmp(argv[1], "write") && argc == 4) {
		struct xm_es8310_reg r = { 0 };

		if (parse_byte(argv[2], &reg) || parse_byte(argv[3], &val))
			usage();
		r.reg = reg;
		r.value = val;
		if (ioctl(fd, XM_ES8310_WRITE_REG, &r) < 0) {
			perror("XM_ES8310_WRITE_REG");
			ret = 1;
		}
	} else if (!strcmp(argv[1], "dump") && argc == 2) {
		for (reg = 0; reg < 0x80; reg++) {
			if (reg % 16 == 0)
				printf("%s%02x:", reg ? "\n" : "", reg);
			if (read_reg(fd, reg, &val))
				printf(" --");
			else
				printf(" %02x", val);
		}
		printf("\n");
	} else {
		usage();
	}

	close(fd);
	return ret;
}
