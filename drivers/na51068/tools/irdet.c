// SPDX-License-Identifier: GPL-2.0
/*
 * Exercise /dev/nvt_irdet0 (open_kdrv_irdet):
 *   irdet regs              dump the registers
 *   irdet proto <0..5>      IRDET_IOC_SET_PROTOCOL (0 NEC .. 5 NRC17)
 *   irdet get               IRDET_IOC_GET_DATA (last frame)
 *   irdet wait <ms>         IRDET_IOC_SET_DATA_WAIT + GET_DATA_WAIT; exit 3 on timeout
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <comm/irdet_ioctl.h>

int main(int argc, char **argv)
{
	struct irdet_pattern p;
	int fd = open("/dev/nvt_irdet0", O_RDWR);

	if (fd < 0) {
		perror("/dev/nvt_irdet0");
		return 1;
	}
	if (argc >= 2 && !strcmp(argv[1], "regs")) {
		struct irdet_reg_info_list l = { .count = 8 };
		unsigned int i;

		for (i = 0; i < 8; i++)
			l.list[i].addr = i * 4;
		if (ioctl(fd, IRDET_IOC_READ_REG_LIST, &l)) {
			perror("READ_REG_LIST");
			return 1;
		}
		for (i = 0; i < 8; i++)
			printf("0x%02x: 0x%08x\n", l.list[i].addr, l.list[i].value);
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "proto")) {
		uint32_t v = strtoul(argv[2], NULL, 0);

		if (ioctl(fd, IRDET_IOC_SET_PROTOCOL, &v)) {
			perror("SET_PROTOCOL");
			return 1;
		}
		return 0;
	}
	if (argc >= 2 && !strcmp(argv[1], "get")) {
		if (ioctl(fd, IRDET_IOC_GET_DATA, &p)) {
			perror("GET_DATA");
			return 1;
		}
		printf("low 0x%08x high 0x%08x\n", p.low, p.high);
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "wait")) {
		uint32_t ms = strtoul(argv[2], NULL, 0);

		if (ioctl(fd, IRDET_IOC_SET_DATA_WAIT, &ms)) {
			perror("SET_DATA_WAIT");
			return 1;
		}
		if (ioctl(fd, IRDET_IOC_GET_DATA_WAIT, &p)) {
			if (errno == ETIME) {
				printf("timeout\n");
				return 3;
			}
			perror("GET_DATA_WAIT");
			return 1;
		}
		printf("low 0x%08x high 0x%08x\n", p.low, p.high);
		return 0;
	}
	fprintf(stderr, "usage: irdet regs | proto <n> | get | wait <ms>\n");
	return 2;
}
