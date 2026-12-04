// SPDX-License-Identifier: GPL-2.0
/*
 * kflow_audioio: exercise /dev/kflow_audioio (open_kflow_audio).
 *
 *   kflow_audioio info                  device parameters and engine state
 *   kflow_audioio open  KIND N          KFLOW_AUDIOIO_IOC_FD_OPEN
 *   kflow_audioio close KIND N
 *   kflow_audioio status KIND N         jobs, over/underruns, buffers queued
 *   kflow_audioio basic KIND N [RATE BITS TYPE]   get or set
 *   kflow_audioio volume DEV VOL        playback volume 0..100 (DEV: 0..9)
 *   kflow_audioio live RXDEV CH TXDEV on|off      device numbers (RXDEV 4..7:
 *                                       a loopback; TXDEV 5..9: a TX2)
 *   kflow_audioio test [RXDEV TXDEV]    run them all, exit 1 on a failure
 *
 * KIND N: rx N, tx N (the DAI's record / playback device, dev = N), lb N
 * (its TX loopback, record dev 4 + N), tx2 N (its TX2, playback dev 5 + N).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <audioio/kflow_audioio.h>

static int fd = -1, failures;

static unsigned int em_fd(int tx, unsigned int dev)
{
	return (tx ? 0x80u : 0x81u) << 24 | dev << 12;
}

static int ioc(unsigned long cmd, void *arg, const char *what)
{
	int r = ioctl(fd, cmd, arg);

	if (r < 0)
		printf("  %s: %s\n", what, strerror(errno));
	return r;
}

static int is_tx(const char *s)
{
	return !strcmp(s, "tx") || !strcmp(s, "tx2");
}

/* the device number of KIND N */
static unsigned int kind_dev(const char *kind, const char *n)
{
	unsigned int v = strtoul(n, NULL, 0);

	if (!strcmp(kind, "lb"))
		return KFLOW_AUDIOIO_LB_DEV0 + v;
	if (!strcmp(kind, "tx2"))
		return KFLOW_AUDIOIO_TX2_DEV0 + v;
	return v;
}

static void info(void)
{
	struct kflow_audioio_hw_spec hw = { 0, 0 };
	unsigned int tx, dev;

	if (!ioc(KFLOW_AUDIOIO_IOC_HW_SPEC_INFO, &hw, "hw spec"))
		printf("alignment: in %u, out %u\n", hw.in_align, hw.out_align);
	for (tx = 0; tx < 2; tx++) {
		for (dev = 0; dev < (tx ? KFLOW_AUDIOIO_TX2_DEV0 + KFLOW_AUDIOIO_TX2_DEVS :
				     KFLOW_AUDIOIO_LB_DEV0 + KFLOW_AUDIOIO_LB_DEVS); dev++) {
			struct kflow_audioio_dev_param p = { .is_tx = tx, .dev = dev };
			struct kflow_audioio_kdrv_status k = { .is_tx = tx, .dev = dev };

			if (ioctl(fd, KFLOW_AUDIOIO_IOC_GET_DEV_PARAM, &p) < 0) {
				printf("%s%u: %s\n", tx ? "tx" : "rx", dev, strerror(errno));
				continue;
			}
			if (tx && dev >= KFLOW_AUDIOIO_TX2_DEV0)
				printf("(tx2 of %u) ", dev - KFLOW_AUDIOIO_TX2_DEV0);
			if (!tx && dev >= KFLOW_AUDIOIO_LB_DEV0)
				printf("(loopback of %u) ", dev - KFLOW_AUDIOIO_LB_DEV0);
			printf("%s%u: %u Hz, %u bit, %s, %u ch, %s", tx ? "tx" : "rx", dev,
			       p.sample_rate, p.sample_size, p.channel_type == 2 ? "stereo" : "mono",
			       p.channel_num, p.is_master ? "master" : "slave");
			if (ioctl(fd, KFLOW_AUDIOIO_IOC_KDRV_STATUS, &k) == 0)
				printf(", engine open, ready %u", k.ready);
			printf("\n");
		}
	}
}

static int status(int tx, unsigned int dev, struct kflow_audioio_dev_status *s)
{
	memset(s, 0, sizeof(*s));
	s->is_tx = tx;
	s->dev = dev;
	if (ioc(KFLOW_AUDIOIO_IOC_DEV_STATUS, s, "status"))
		return -1;
	printf("%s%u: jobs %u, xrun %u, queued %u\n", tx ? "tx" : "rx", dev, s->job_count, s->xrun,
	       s->queued);
	return 0;
}

static int live(unsigned int rx, unsigned int ch, unsigned int tx, int on)
{
	struct kflow_audioio_livesound l = {
		.rx_dev = rx, .rx_ch = ch, .tx_dev = tx, .enable = on,
	};

	return ioc(KFLOW_AUDIOIO_IOC_LIVESOUND, &l, "livesound");
}

#define T(cond) do { \
	if (!(cond)) { \
		printf("FAILED: %s (line %d)\n", #cond, __LINE__); \
		failures++; \
	} \
} while (0)

/* the sample rate of a device, 0 if it is not there */
static unsigned int dev_rate(int tx, unsigned int dev)
{
	struct kflow_audioio_dev_param p = { .is_tx = tx, .dev = dev };

	return ioctl(fd, KFLOW_AUDIOIO_IOC_GET_DEV_PARAM, &p) < 0 ? 0 : p.sample_rate;
}

/*
 * The TX loopback of DAI rx (record dev 4 + rx) and TX2 of DAI tx (playback
 * dev 5 + tx); the record device rx is open.
 */
static void test_lb_tx2(unsigned int rx, unsigned int tx)
{
	unsigned int lb = KFLOW_AUDIOIO_LB_DEV0 + rx, t2 = KFLOW_AUDIOIO_TX2_DEV0 + tx;
	struct kflow_audioio_one_param o = { .is_tx = 0, .dev = lb, .id = KFLOW_AUDIOIO_PARAM_CHANNEL_NUM };
	struct kflow_audioio_basic_param b = { .is_tx = 0, .dev = lb };
	struct kflow_audioio_dev_status s;
	struct kflow_audioio_fd f;

	if (rx >= KFLOW_AUDIOIO_LB_DEVS || !dev_rate(0, lb)) {
		printf("no loopback on dai%u\n", rx);
		return;
	}
	f.fd = em_fd(0, lb);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_OPEN, &f, "open lb") == 0);
	T(ioc(KFLOW_AUDIOIO_IOC_GET_INIT_PARAM, &o, "lb channels") == 0 && o.value == 1);
	T(ioctl(fd, KFLOW_AUDIOIO_IOC_SET_INIT_PARAM, &o) < 0);	/* not on a loopback */
	T(ioc(KFLOW_AUDIOIO_IOC_GET_BASIC, &b, "lb basic") == 0);
	printf("lb%u: %u Hz %u bit type %u\n", lb, b.sample_rate, b.sample_size, b.channel_type);
	b.sample_rate = 16000;
	T(ioc(KFLOW_AUDIOIO_IOC_SET_BASIC, &b, "lb set basic (skipped)") == 0);
	T(dev_rate(0, lb) == dev_rate(0, rx));
	f.fd = em_fd(1, t2);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_OPEN, &f, "open tx2") == 0);
	usleep(300000);
	T(status(0, lb, &s) == 0);
	T(s.queued > 0);			/* the loopback's ring is in the engine */
	/* live sound from the loopback, onto TX2 */
	T(live(lb, 0, t2, 1) == 0);
	usleep(300000);
	T(status(1, t2, &s) == 0);
	T(live(lb, 0, t2, 0) == 0);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_CLOSE, &f, "close tx2") == 0);
	f.fd = em_fd(0, lb);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_CLOSE, &f, "close lb") == 0);
}

static void test(unsigned int rx, unsigned int tx)
{
	struct kflow_audioio_fd f;
	struct kflow_audioio_dev_status s;
	struct kflow_audioio_basic_param b = { .is_tx = 0, .dev = rx };
	struct kflow_audioio_one_param o = { .is_tx = 0, .dev = rx, .id = KFLOW_AUDIOIO_PARAM_BITCLK };
	struct kflow_audioio_volume v = { .is_tx = 1, .dev = tx, .volume = 70 };

	info();
	/* init parameters work on a closed device */
	T(ioc(KFLOW_AUDIOIO_IOC_GET_INIT_PARAM, &o, "get init bitclk") == 0);
	printf("rx%u bit clock ratio %u\n", rx, o.value);
	T(ioc(KFLOW_AUDIOIO_IOC_SET_INIT_PARAM, &o, "set init bitclk") == 0);
	o.id = 9;
	T(ioctl(fd, KFLOW_AUDIOIO_IOC_GET_INIT_PARAM, &o) < 0);	/* unknown id */

	if (rx < KFLOW_AUDIOIO_LB_DEVS && dev_rate(0, KFLOW_AUDIOIO_LB_DEV0 + rx)) {
		f.fd = em_fd(0, KFLOW_AUDIOIO_LB_DEV0 + rx);
		T(ioctl(fd, KFLOW_AUDIOIO_IOC_FD_OPEN, &f) < 0);	/* its RX is not open */
	}
	f.fd = em_fd(0, rx);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_OPEN, &f, "open rx") == 0);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_OPEN, &f, "open rx again") == 0);
	f.fd = em_fd(1, tx);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_OPEN, &f, "open tx") == 0);
	f.fd = 0x30 << 24;
	T(ioctl(fd, KFLOW_AUDIOIO_IOC_FD_OPEN, &f) < 0);		/* not an audio fd */
	usleep(300000);
	T(status(0, rx, &s) == 0);
	T(s.queued > 0);			/* the record ring is in the engine */
	T(ioc(KFLOW_AUDIOIO_IOC_GET_BASIC, &b, "get basic") == 0);
	printf("rx%u basic: %u Hz %u bit type %u\n", rx, b.sample_rate, b.sample_size,
	       b.channel_type);
	b.sample_rate = b.sample_size = b.channel_type = 0;
	b.minor = 2;
	b.target_rate = 16000;
	T(ioc(KFLOW_AUDIOIO_IOC_SET_BASIC, &b, "set basic") == 0);
	T(ioc(KFLOW_AUDIOIO_IOC_VOLUME, &v, "volume") == 0);
	T(live(rx, 0, tx, 1) == 0);
	usleep(300000);
	T(status(1, tx, &s) == 0);
	T(live(rx, 0, tx, 0) == 0);
	/* live sound to the HDMI port: from the record rate to its 48 kHz */
	if (dev_rate(1, 4) == 48000 && tx != 4 && dev_rate(0, rx) && 48000 % dev_rate(0, rx) == 0) {
		T(live(rx, 0, 4, 1) == 0);
		usleep(300000);
		T(status(1, 4, &s) == 0);
		T(s.queued > 0);
		T(live(rx, 0, 4, 0) == 0);
	}
	test_lb_tx2(rx, tx);
	f.fd = em_fd(1, tx);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_CLOSE, &f, "close tx") == 0);
	f.fd = em_fd(0, rx);
	T(ioc(KFLOW_AUDIOIO_IOC_FD_CLOSE, &f, "close rx") == 0);
	T(ioctl(fd, _IOWR('a', 0x7f, int), &v) < 0 && errno == ENOTTY);
	printf("failures: %d\n", failures);
}

int main(int argc, char **argv)
{
	fd = open("/dev/" KFLOW_AUDIOIO_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" KFLOW_AUDIOIO_DEV_NAME);
		return 1;
	}
	if (argc < 2 || !strcmp(argv[1], "info")) {
		info();
	} else if ((!strcmp(argv[1], "open") || !strcmp(argv[1], "close")) && argc == 4) {
		struct kflow_audioio_fd f = { em_fd(is_tx(argv[2]), kind_dev(argv[2], argv[3])) };

		return ioc(argv[1][0] == 'o' ? KFLOW_AUDIOIO_IOC_FD_OPEN : KFLOW_AUDIOIO_IOC_FD_CLOSE,
			   &f, argv[1]) ? 1 : 0;
	} else if (!strcmp(argv[1], "status") && argc == 4) {
		struct kflow_audioio_dev_status s;

		return status(is_tx(argv[2]), kind_dev(argv[2], argv[3]), &s) ? 1 : 0;
	} else if (!strcmp(argv[1], "basic") && (argc == 4 || argc == 7)) {
		struct kflow_audioio_basic_param b = {
			.is_tx = is_tx(argv[2]), .dev = kind_dev(argv[2], argv[3]),
		};

		if (argc == 7) {
			b.sample_rate = strtoul(argv[4], NULL, 0);
			b.sample_size = strtoul(argv[5], NULL, 0);
			b.channel_type = strtoul(argv[6], NULL, 0);
			return ioc(KFLOW_AUDIOIO_IOC_SET_BASIC, &b, "set basic") ? 1 : 0;
		}
		if (ioc(KFLOW_AUDIOIO_IOC_GET_BASIC, &b, "get basic"))
			return 1;
		printf("%u Hz, %u bit, type %u\n", b.sample_rate, b.sample_size, b.channel_type);
	} else if (!strcmp(argv[1], "volume") && argc == 4) {
		struct kflow_audioio_volume v = {
			.is_tx = 1, .dev = strtoul(argv[2], NULL, 0), .volume = strtoul(argv[3], NULL, 0),
		};

		return ioc(KFLOW_AUDIOIO_IOC_VOLUME, &v, "volume") ? 1 : 0;
	} else if (!strcmp(argv[1], "live") && argc == 6) {
		return live(strtoul(argv[2], NULL, 0), strtoul(argv[3], NULL, 0),
			    strtoul(argv[4], NULL, 0), !strcmp(argv[5], "on")) ? 1 : 0;
	} else if (!strcmp(argv[1], "test")) {
		test(argc > 2 ? strtoul(argv[2], NULL, 0) : 1, argc > 3 ? strtoul(argv[3], NULL, 0) : 1);
		return failures ? 1 : 0;
	} else {
		fprintf(stderr, "usage: see the comment at the top of tools/kflow_audioio.c\n");
		return 2;
	}
	return 0;
}
