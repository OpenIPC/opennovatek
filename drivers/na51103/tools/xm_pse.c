// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/xm_pse and /proc/pseinfo (open_XmPse), using the
 * calls libXmDvr makes plus the raw register ioctls.
 *
 *   xm_pse info                  XM_PSE_GET_VERSION
 *   xm_pse status                parse /proc/pseinfo like libXmDvr
 *   xm_pse map P0,P1,...         XM_PSE_SET_PORT_MAP (physical ports)
 *   xm_pse power PORT on|off     XM_PSE_SET_PORT_POWER (logical, 0-based)
 *   xm_pse reset                 XM_PSE_RESET
 *   xm_pse rd ADDR PAGE REG LEN  XM_PSE_REG_READ
 *   xm_pse wr ADDR PAGE REG BYTE...  XM_PSE_REG_WRITE
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_pse.h>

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

static int status(void)
{
	FILE *f = fopen(XM_PSE_PROC, "r");
	char line[256];
	unsigned int p, s, t, v, i;
	int raw;
	unsigned long long w;

	if (!f) {
		perror(XM_PSE_PROC);
		return 1;
	}
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "P:%u S:%u<%d> T:%umc V:%umv I:%uuA W:%lluuW\n",
			   &p, &s, &raw, &t, &v, &i, &w) != 7) {
			fprintf(stderr, "unparsable: %s", line);
			continue;
		}
		printf("port %u: class %u (raw %d) %d.%03u C %u mV %u uA %llu uW\n",
		       p, s, raw, (int)t / 1000, t % 1000, v, i, w);
	}
	fclose(f);
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: xm_pse info | status | map P0,P1,... | power PORT on|off |\n"
		"       reset | rd ADDR PAGE REG LEN | wr ADDR PAGE REG BYTE...\n");
	exit(2);
}

int main(int argc, char **argv)
{
	unsigned char data[4096];
	struct xm_pse_version ver;
	struct xm_pse_reg r;
	int fd, ret = 0, i;

	if (argc < 2)
		usage();
	if (!strcmp(argv[1], "status"))
		return status();

	fd = open(XM_PSE_DEVICE, O_RDWR);
	if (fd < 0) {
		perror(XM_PSE_DEVICE);
		return 1;
	}

	if (!strcmp(argv[1], "info") && argc == 2) {
		if (ioctl(fd, XM_PSE_GET_VERSION, &ver) < 0) {
			perror("XM_PSE_GET_VERSION");
			ret = 1;
		} else {
			printf("hwRev:0x%x buildtime:%u-%u-%u %02u:%02u:%02u\n",
			       ver.hw_rev, ver.year, ver.month, ver.day,
			       ver.hour, ver.minute, ver.second);
		}
	} else if (!strcmp(argv[1], "map") && argc == 3) {
		__u32 ports[XM_PSE_PORTS];
		struct xm_pse_port_map pm = { .count = 0, .ports = ports };
		char *tok = strtok(argv[2], ",");

		while (tok && pm.count < XM_PSE_PORTS) {
			ports[pm.count++] = num(tok, 255);
			tok = strtok(NULL, ",");
		}
		if (ioctl(fd, XM_PSE_SET_PORT_MAP, &pm) < 0) {
			perror("XM_PSE_SET_PORT_MAP");
			ret = 1;
		}
	} else if (!strcmp(argv[1], "power") && argc == 4) {
		struct xm_pse_port_power pw = {
			.port = num(argv[2], 255),
			.on = !strcmp(argv[3], "on"),
		};

		if (ioctl(fd, XM_PSE_SET_PORT_POWER, &pw) < 0) {
			perror("XM_PSE_SET_PORT_POWER");
			ret = 1;
		}
	} else if (!strcmp(argv[1], "reset") && argc == 2) {
		if (ioctl(fd, XM_PSE_RESET) < 0) {
			perror("XM_PSE_RESET");
			ret = 1;
		}
	} else if ((!strcmp(argv[1], "rd") && argc == 6) ||
		   (!strcmp(argv[1], "wr") && argc >= 6)) {
		int rd = argv[1][0] == 'r';

		memset(&r, 0, sizeof(r));
		r.dev_addr = num(argv[2], 0xff);
		r.page = num(argv[3], 1);
		r.reg = num(argv[4], 0xff);
		r.data = data;
		if (rd) {
			r.len = num(argv[5], sizeof(data));
		} else {
			r.len = argc - 5;
			for (i = 5; i < argc; i++)
				data[i - 5] = num(argv[i], 0xff);
		}
		if (ioctl(fd, rd ? XM_PSE_REG_READ : XM_PSE_REG_WRITE, &r) < 0) {
			perror(rd ? "XM_PSE_REG_READ" : "XM_PSE_REG_WRITE");
			ret = 1;
		} else if (rd) {
			for (i = 0; i < (int)r.len; i++)
				printf("%02x%c", data[i],
				       i % 16 == 15 || i == (int)r.len - 1 ? '\n' : ' ');
		}
	} else {
		usage();
	}
	close(fd);
	return ret;
}
