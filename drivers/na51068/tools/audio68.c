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
 *   audio68 live DEV SRC MS [HZ TMS]
 *                                 live sound: record channel SRC played on
 *                                 device DEV for MS ms (SET_PLAYBACK_CH,
 *                                 SET_LVSND_OUT_CH, SET_RUNMODE 0); with HZ,
 *                                 then a writer's TMS ms HZ sine replaces it
 *                                 and, once drained (an underrun), MS ms of
 *                                 live sound again; then SET_RUNMODE 1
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
/* own: SET_IS_PLAYBACK first (the HDAL's way); else the writes alone take the device */
static int play(int fd, int dev, const char *path, int hz, int ms, int own)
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
	if (set(fd, AU68_SET_PLAYBACK_CH('f'), dev) ||
	    (own && set(fd, AU68_SET_IS_PLAYBACK('f'), 1))) {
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

/*
 * the engine's line for device dev in /proc/dsp/dsp_dump_ssp_status: mode,
 * source, delay; its counters of what the DMA played in live sound
 * (played / gaps, in periods) and the longest gap between two polls
 */
static void live_status(int dev, unsigned int *played, unsigned int *gaps, unsigned int *stall)
{
	FILE *f = fopen("/proc/dsp/dsp_dump_ssp_status", "r");
	char line[256], key[32], *p;

	if (!f)
		return;
	snprintf(key, sizeof(key), "play %d: mode", dev);
	while (fgets(line, sizeof(line), f))
		if (!strncmp(line, key, strlen(key))) {
			printf("live: %s", line);
			if ((p = strstr(line, "played ")))
				sscanf(p, "played %u, gaps %u, stall %u", played, gaps, stall);
		}
	fclose(f);
}

static int live(int fd, int dev, int src, int ms, int hz, int tms)
{
	unsigned int p0 = 0, g0 = 0, p1 = 0, g1 = 0, pa = 0, pb = 0, gb = 0, st = 0;
	int u0, u1 = -1, i, ret = 0;

	if (set(fd, AU68_SET_PLAYBACK_CH('f'), dev) || set(fd, AU68_SET_LVSND_OUT_CH('f'), src)) {
		perror("live");
		return 1;
	}
	u0 = get(fd, AU68_GETUNDERRUN_CNT);
	live_status(dev, &p0, &g0, &st);
	CHECK(!set(fd, AU68_SET_RUNMODE('f'), 0));
	usleep(ms * 1000);
	live_status(dev, &p1, &g1, &st);
	if (hz) {
		/* a writer: live sound stops for its data, resumes once it ran dry */
		/*
		 * the whole tone in one write (it fits the ring ahead): one
		 * owner, one underrun however late the guest runs (with
		 * SET_IS_PLAYBACK first, a guest starved past its hold would
		 * see two)
		 */
		pa = p1;
		ret = play(fd, dev, NULL, hz, tms, 0);
		for (i = 0; i < 300 && (u1 = get(fd, AU68_GETUNDERRUN_CNT)) == u0; i++)
			usleep(10000);
		printf("live: underruns %d -> %d, owner %d\n", u0, u1,
		       get(fd, AU68_GET_IS_PLAYBACK('f')));
		CHECK(u1 == u0 + 1);
		CHECK(get(fd, AU68_GET_IS_PLAYBACK('f')) == 0);
		live_status(dev, &pb, &gb, &st);	/* from here all is after the tone */
		usleep(ms * 1000);
		live_status(dev, &p1, &g1, &st);
	}
	CHECK(!set(fd, AU68_SET_RUNMODE('f'), 1));
	usleep(200000);
	live_status(dev, &p1, &g1, &st);
	/* for the host's check of the output (au68_live_check.py) */
	printf("live: device %d played %u gaps %u stall %u before %u after %u\n", dev, p1 - p0,
	       g1 - g0, st, pa - p0, hz ? p1 - pb : 0);
	printf("live: device %d from record channel %d, %d failure(s)\n", dev, src, fails);
	return ret || fails;
}

/* the first line of a /proc file has want in it */
static int proc_has(const char *path, const char *want)
{
	FILE *f = fopen(path, "r");
	char line[128] = "";

	if (f) {
		if (!fgets(line, sizeof(line), f))
			line[0] = 0;
		fclose(f);
	}
	return !!strstr(line, want);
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
		return play(fd, atoi(argv[2]), argv[3], 0, 0, 1);
	if (argc > 4 && !strcmp(argv[1], "tone"))
		return play(fd, atoi(argv[2]), NULL, atoi(argv[3]), atoi(argv[4]), 1);
	if (argc > 4 && !strcmp(argv[1], "live"))
		return live(fd, atoi(argv[2]), atoi(argv[3]), atoi(argv[4]),
			    argc > 6 ? atoi(argv[5]) : 0, argc > 6 ? atoi(argv[6]) : 0);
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
	/* the live sound source at open: record channel 0 (the slots record) */
	CHECK(proc_has("/proc/dsp/dsp_playch", "current play ch = 0"));
	CHECK(proc_has("/proc/dsp/dsp_playmode", "current play mode = 1"));
	CHECK(!set(fd, AU68_SET_RECORD_CH('f'), 15));
	CHECK(set(fd, AU68_SET_RECORD_CH('f'), 16) < 0 && errno == EFAULT);
	CHECK(!set(fd, AU68_SET_IS_RECORD('f'), 1));
	CHECK(get(fd, AU68_GET_IS_RECORD('f')) == 1);
	CHECK(!set(fd, AU68_SET_PLAYBACK_CH('f'), 1));
	CHECK(set(fd, AU68_SET_PLAYBACK_CH('f'), 2) < 0);
	/* PB_OWNER 1: an application has the device (live sound stops; the
	 * engine gives it back after N / 4 periods without data) */
	CHECK(get(fd, AU68_GETUNDERRUN_CNT) == 0);
	CHECK(!set(fd, AU68_SET_IS_PLAYBACK('f'), 1));
	CHECK(get(fd, AU68_GET_IS_PLAYBACK('f')) == 1);
	CHECK(!set(fd, AU68_SET_IS_PLAYBACK('f'), 0));
	CHECK(get(fd, AU68_GET_IS_PLAYBACK('f')) == 0);
	CHECK(!set(fd, AU68_SET_RUNMODE('f'), 1));
	CHECK(!set(fd, AU68_SET_LVSND_OUT_CH('f'), 3));
	CHECK(set(fd, AU68_SET_LVSND_OUT_CH('f'), 16) < 0 && errno == EFAULT);
	CHECK(proc_has("/proc/dsp/dsp_playch", "current play ch = 3"));	/* device 1's */
	CHECK(proc_has("/proc/dsp/dsp_playmode", "current play mode = 1"));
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
	/* /dev/gm_audev: GETMAXLIVE_CH is the vendor's constant 17 there */
	{
		int gm = open("/dev/gm_audev", O_RDWR);

		CHECK(gm >= 0);
		if (gm >= 0) {
			CHECK(!ioctl(gm, AU68_INIT_DSP('d'), &c));
			CHECK(get(gm, AU68_GETMAXLIVE_CH('d')) == 17);
			CHECK(get(gm, AU68_GETMAXRECORD_CH('d')) == 16);
			CHECK(!ioctl(gm, AU68_UNINIT_DSP('d'), &c));
			close(gm);
		}
	}
	CHECK(!ioctl(fd, AU68_UNINIT_DSP('f'), &c));
	CHECK(ioctl(fd, AU68_GETMAXRECORD_CH('f'), buf) < 0);
	close(fd);
	printf("audio68: %d failure(s)\n", fails);
	return !!fails;
}
