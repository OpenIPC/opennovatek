// SPDX-License-Identifier: GPL-2.0
/*
 * audio68: exercise /dev/nvt_audev (open_kflow_audio) as the HDAL does on
 * AHB80N16T-LM-V2: AU_DEV_INIT_DSP with SSP1 recording 16 TDM channels at
 * 8 kHz and playing, SSP6 (HDMI) playing at 48 kHz; the channel queries
 * and selections; the configuration read back; read() and write() moving
 * PCM; uninit.
 *
 *   audio68 [test]     the sequence above, exit status = failed checks
 *   audio68 config     print AU_DEV_GET_DRV_CONFIG
 *   audio68 init       AU_DEV_INIT_DSP with that configuration
 *   audio68 uninit     AU_DEV_UNINIT_DSP
 *   audio68 rec CH BYTES FILE     record channel CH (16-bit mono) to FILE
 *   audio68 play DEV FILE         play FILE (16-bit mono) on device DEV
 *   audio68 tone DEV HZ MS        play a sine on device DEV
 *   audio68 freq FILE [RATE]      a 16-bit mono file's peak level and its
 *                                 frequency from zero crossings (8 kHz)
 */
#include <math.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <audioio/audio68.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "audio68: %d: %s\n", __LINE__, #c); } } while (0)

static int get(int fd, unsigned long cmd)
{
	int v = -1;

	CHECK(!ioctl(fd, cmd, &v));
	return v;
}

static int set(int fd, unsigned long cmd, int v)
{
	return ioctl(fd, cmd, &v);
}

static void config(int fd)
{
	struct au68_init c;
	int i;

	memset(&c, 0, sizeof(c));
	CHECK(!ioctl(fd, AU68_GET_DRV_CONFIG, &c));
	for (i = 0; i < AU68_SSP_PORTS; i++)
		printf("slot %d: ssp %d rec %d pb %d ch %d ss %d sr %d sspclk %d bclk %d mst %d ratio %d\n",
		       i, c.audio_ssp_num[i], c.audio_in_enable[i], c.audio_out_enable[i],
		       c.audio_ssp_chan[i], c.sample_size[i], c.sample_rate[i], c.ssp_clock[i],
		       c.bit_clock[i], c.audio_ssp_master[i], c.resample_ratio[i]);
}

/* read() until BYTES of channel CH are in; a short read waits a little */
static int rec(int fd, int ch, int bytes, const char *path)
{
	FILE *f = fopen(path, "wb");
	char buf[4096];
	int got = 0, n, idle = 0;

	if (!f || set(fd, AU68_SET_RECORD_CH('f'), ch) || set(fd, AU68_SET_IS_RECORD('f'), 1)) {
		perror("rec");
		return 1;
	}
	while (got < bytes && idle < 200) {
		n = read(fd, buf, bytes - got < (int)sizeof(buf) ? bytes - got : (int)sizeof(buf));
		if (n < 0) {
			perror("read");
			fclose(f);
			return 1;
		}
		if (!n) {
			idle++;
			usleep(10000);
			continue;
		}
		idle = 0;
		fwrite(buf, 1, n, f);
		got += n;
	}
	fclose(f);
	printf("rec: channel %d, %d bytes\n", ch, got);
	return got < bytes;
}

/* write() a file, or MS of a HZ sine at the device's 8 kHz */
static int play(int fd, int dev, const char *path, int hz, int ms)
{
	static short pcm[8000 * 10];
	int len = 0, off = 0, n, idle = 0;

	if (path) {
		FILE *f = fopen(path, "rb");

		if (!f) {
			perror(path);
			return 1;
		}
		len = fread(pcm, 1, sizeof(pcm), f);
		fclose(f);
	} else {
		int i, cnt = 8 * ms;

		if (cnt > (int)(sizeof(pcm) / 2))
			cnt = sizeof(pcm) / 2;
		for (i = 0; i < cnt; i++)
			pcm[i] = (short)(8000 * sin(2 * M_PI * hz * i / 8000.0));
		len = cnt * 2;
	}
	if (set(fd, AU68_SET_PLAYBACK_CH('f'), dev) || set(fd, AU68_SET_IS_PLAYBACK('f'), 1)) {
		perror("play");
		return 1;
	}
	while (off < len && idle < 300) {
		n = write(fd, (char *)pcm + off, len - off);
		if (n < 0) {
			perror("write");
			return 1;
		}
		if (!n) {
			idle++;
			usleep(10000);
			continue;
		}
		idle = 0;
		off += n;
	}
	printf("play: device %d, %d bytes\n", dev, off);
	return off < len;
}

static int freq(const char *path, int rate)
{
	static short pcm[8000 * 10];
	FILE *f = fopen(path, "rb");
	int n, i, cross = 0, peak = 0;

	if (!f) {
		perror(path);
		return 1;
	}
	n = fread(pcm, 2, sizeof(pcm) / 2, f);
	fclose(f);
	for (i = 1; i < n; i++) {
		if ((pcm[i - 1] < 0) != (pcm[i] < 0))
			cross++;
		if (abs(pcm[i]) > peak)
			peak = abs(pcm[i]);
	}
	printf("freq: %d samples, peak %d, %d Hz\n", n, peak,
	       n > 1 ? (int)((long long)cross * rate / 2 / (n - 1)) : 0);
	return 0;
}

int main(int argc, char **argv)
{
	struct au68_init c = {
		.audio_ssp_num = { 1, 6, -1, -1 },
		.audio_in_enable = { 1, 0, 0, 0 },
		.audio_out_enable = { 1, 1, 0, 0 },
		.audio_ssp_chan = { 16, 1, 1, 1 },
		.sample_size = { 16, 16, 16, 16 },
		.sample_rate = { 8000, 8000, 8000, 8000 },
		.ssp_clock = { 12288000, 12288000, 12288000, 12288000 },
		.bit_clock = { 2048000, 3072000, 512000, 512000 },
		.audio_ssp_master = { 0, 1, 1, 1 },
		.resample_ratio = { 1, 6, 1, 1 },
		.live_sound_ch = { -1, -1, -1, -1 },
		.playback_chmap = { -1, -1, -1, -1 },
		.param_len = 4,
	};
	struct au68_hw_info hw = { 0, 0 };
	char buf[640];
	int fd;

	if (argc > 2 && !strcmp(argv[1], "freq"))
		return freq(argv[2], argc > 3 ? atoi(argv[3]) : 8000);
	fd = open("/dev/nvt_audev", O_RDWR);
	if (fd < 0) {
		perror("/dev/nvt_audev");
		return 1;
	}
	if (argc > 1 && !strcmp(argv[1], "init"))
		return ioctl(fd, AU68_INIT_DSP('f'), &c) ? (perror("INIT_DSP"), 1) : 0;
	if (argc > 1 && !strcmp(argv[1], "uninit"))
		return ioctl(fd, AU68_UNINIT_DSP('f'), &c) ? (perror("UNINIT_DSP"), 1) : 0;
	if (argc > 4 && !strcmp(argv[1], "rec"))
		return rec(fd, atoi(argv[2]), atoi(argv[3]), argv[4]);
	if (argc > 3 && !strcmp(argv[1], "play"))
		return play(fd, atoi(argv[2]), argv[3], 0, 0);
	if (argc > 4 && !strcmp(argv[1], "tone"))
		return play(fd, atoi(argv[2]), NULL, atoi(argv[3]), atoi(argv[4]));
	if (argc > 1 && !strcmp(argv[1], "config")) {
		config(fd);
		return !!fails;
	}
	/* before the set-up only INIT_DSP, UNINIT_DSP, GET_DRV_CONFIG */
	CHECK(ioctl(fd, AU68_GETMAXRECORD_CH('f'), buf) < 0);
	CHECK(!ioctl(fd, AU68_INIT_DSP('f'), &c));
	CHECK(get(fd, AU68_GETMAXRECORD_CH('f')) == 16);
	CHECK(get(fd, AU68_GETMAXLIVE_CH('f')) == 16);
	CHECK(get(fd, AU68_GETMAXPLAYBACK_CH('f')) == 2);
	CHECK(get(fd, AU68_GETBLKSIZE('f')) == 640);
	CHECK(!ioctl(fd, AU68_GET_HW_SPEC_INFO, &hw) && hw.in_align == 4 && hw.out_align == 4);
	CHECK(!set(fd, AU68_SET_RECORD_CH('f'), 15));
	CHECK(set(fd, AU68_SET_RECORD_CH('f'), 16) < 0 && errno == EFAULT);
	CHECK(!set(fd, AU68_SET_IS_RECORD('f'), 1));
	CHECK(get(fd, AU68_GET_IS_RECORD('f')) == 1);
	CHECK(!set(fd, AU68_SET_PLAYBACK_CH('f'), 1));
	CHECK(set(fd, AU68_SET_PLAYBACK_CH('f'), 2) < 0);
	CHECK(!set(fd, AU68_SET_IS_PLAYBACK('f'), 1));
	CHECK(get(fd, AU68_GET_IS_PLAYBACK('f')) == 1);
	CHECK(!set(fd, AU68_SET_RUNMODE('f'), 1));
	CHECK(!set(fd, AU68_SET_LVSND_OUT_CH('f'), 3));
	CHECK(get(fd, AU68_GETUNDERRUN_CNT) == 0);
	config(fd);
	/* PCM: reads and writes do not wait; within a second both move data */
	{
		int got = 0, put = 0, i, n;

		memset(buf, 0, sizeof(buf));
		for (i = 0; i < 100 && (!got || !put); i++) {
			n = read(fd, buf, sizeof(buf));
			CHECK(n >= 0);
			got += n > 0 ? n : 0;
			n = write(fd, buf, sizeof(buf));
			CHECK(n >= 0);
			put += n > 0 ? n : 0;
			usleep(10000);
		}
		CHECK(got > 0 && put > 0);
	}
	/* an unknown 'f' number: 0, another magic: not ours */
	CHECK(!ioctl(fd, _IOR('f', 40, int), buf));
	CHECK(ioctl(fd, _IOR('g', 1, int), buf) < 0);
	CHECK(!ioctl(fd, AU68_UNINIT_DSP('f'), &c));
	CHECK(ioctl(fd, AU68_GETMAXRECORD_CH('f'), buf) < 0);
	close(fd);
	printf("audio68: %d failure(s)\n", fails);
	return !!fails;
}
