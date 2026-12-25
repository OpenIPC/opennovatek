// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for /dev/XmDs18b20: print the temperature in degrees Celsius.
 *
 *   xm_ds18b20 [-n COUNT] [-i SECONDS]
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <xm/xm_ds18b20.h>

int main(int argc, char **argv)
{
	int count = 1, interval = 1, opt, fd, i, ret = 0;

	while ((opt = getopt(argc, argv, "n:i:")) != -1) {
		switch (opt) {
		case 'n':
			count = atoi(optarg);
			break;
		case 'i':
			interval = atoi(optarg);
			break;
		default:
			fprintf(stderr, "usage: xm_ds18b20 [-n COUNT] [-i SECONDS]\n");
			return 2;
		}
	}
	if (count < 1 || interval < 0) {
		fprintf(stderr, "bad -n or -i\n");
		return 2;
	}

	fd = open(XM_DS18B20_DEVICE, O_RDWR);
	if (fd < 0) {
		perror(XM_DS18B20_DEVICE);
		return 1;
	}
	for (i = 0; i < count; i++) {
		short temp = 0;

		if (i)
			sleep(interval);
		if (ioctl(fd, XM_DS18B20_GET_TEMP, &temp) < 0) {
			perror("XM_DS18B20_GET_TEMP");
			ret = 1;
			continue;
		}
		printf("%d C\n", temp);
		fflush(stdout);
	}
	close(fd);
	return ret;
}
