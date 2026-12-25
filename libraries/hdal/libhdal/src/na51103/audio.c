// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: the audio devices (/dev/kflow_audioio and the platform
 * information's audio entries), the audio user triggers and the dataout of
 * a bound recording.
 *
 * The audio devices are the platform information's audio entries (vpd
 * builds them from kflow_audioio's vg_info): 10 record ("grab") entries,
 * then 10 playback ("render") ones; audiocap device n is grab entry n,
 * audioout device n render entry n, as in Novatek's library. Each names
 * the kflow device (chip, dev) the em entities (0x81 grab, 0x80 render)
 * and the /dev/kflow_audioio parameters address.
 *
 * Playback by user push: USR_PROC_TRIGGER_AU_RENDER, one buffer of PCM a
 * job, its result not queued (the vendor's). Recording by user pull (an
 * addition: Novatek's NA51103 library has no audiocap pull_out_buf):
 * USR_PROC_TRIGGER_AU_GRAB of one frame into a buffer and its result
 * (USR_PROC_RECV_DATA_AU_GRAB). A bound recording (audiocap -> audioenc)
 * ends in a dataout entity: VPD_POLL, VPD_GET_COPY_MULTI_DOUT and
 * VPD_PULL_OUT_BUFFER / VPD_RELEASE_OUT_BUFFER as for the video encoder.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

/*
 * The audio devices and their configuration through /dev/kflow_audioio;
 * a chip with another audio device (NA51068: /dev/nvt_audev) defines
 * HDAL_AU_DEVICE_OWN and its own versions of these.
 */
#ifndef HDAL_AU_DEVICE_OWN
static struct {
	int fd;				/* /dev/kflow_audioio */
	int users;
	kflow_au_hw_spec_t spec;
} au = { -1, 0, { 4, 4 } };

static uint32_t get32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static const unsigned char *entry(int tx, unsigned int n)
{
	if (n >= VPD_AU_ENTRIES)
		return NULL;
	return g_nvt.info.rest + (tx ? VPD_AU_RENDER_OFF + n * VPD_AU_RENDER_SIZE :
				      VPD_AU_GRAB_OFF + n * VPD_AU_GRAB_SIZE);
}

int hd_chip_au_hw(int tx, unsigned int n, struct hd_au_hw *hw)
{
	const unsigned char *e = entry(tx, n);
	uint32_t w;

	if (!e)
		return -1;
	w = get32(e);
	if ((w & 0x3ff) == 0x3ff)
		return -1;
	memset(hw, 0, sizeof(*hw));
	hw->chip = (w >> 10) & 0xf;
	hw->dev = (w >> 14) & 0xf;
	hw->tdm = (w >> 18) & 3 ? 1 : 0;
	hw->engine = get32(e + 4);
	if (tx) {
		hw->rate = get32(e + 8);
		hw->bits = get32(e + 12);
		hw->channels = get32(e + 16);
		hw->chnum = get32(e + 20);
	} else {
		hw->rate = get32(e + 12);
		hw->bits = get32(e + 16);
		hw->channels = get32(e + 20);
		hw->chnum = get32(e + 24);
	}
	return 0;
}

unsigned int hd_chip_au_count(int tx)
{
	struct hd_au_hw hw;
	unsigned int n, c = 0;

	for (n = 0; n < VPD_AU_ENTRIES; n++)
		if (hd_chip_au_hw(tx, n, &hw) == 0)
			c++;
	return c;
}

HD_RESULT hd_chip_au_init(void)
{
	if (au.users++)
		return HD_OK;
	au.fd = hd_sys_open("/dev/kflow_audioio", O_RDWR);
	if (au.fd < 0) {
		HDAL_ERR("open /dev/kflow_audioio: %s", strerror(errno));
		au.users = 0;
		return HD_ERR_SYS;
	}
	memset(&au.spec, 0, sizeof(au.spec));
	if (hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_HW_SPEC_INFO, &au.spec, 0) < 0) {
		HDAL_ERR("KFLOW_AUDIOIO_IOC_HW_SPEC_INFO: %s", strerror(errno));
		hd_sys_close(au.fd);
		au.fd = -1;
		au.users = 0;
		return HD_ERR_SYS;
	}
	return HD_OK;
}

void hd_chip_au_uninit(void)
{
	if (!au.users || --au.users)
		return;
	hd_sys_close(au.fd);
	au.fd = -1;
}

UINT32 hd_chip_au_align(void)
{
	return au.spec.in_align ? au.spec.in_align : 4;
}

HD_RESULT hd_chip_au_open(int tx, const struct hd_au_hw *hw, int *fd, unsigned long *queue)
{
	uint32_t f;

	*fd = hd_chip_usr_fd(tx ? 0x80 : 0x81, hw->chip, hw->dev, 0);
	if (!*fd) {
		HDAL_ERR("no em fd for audio %s device %u", tx ? "playback" : "record", hw->dev);
		return HD_ERR_NG;
	}
	if (hd_chip_usr_queue(queue) < 0) {
		HDAL_ERR("no result queue");
		return HD_ERR_SYS;
	}
	f = *fd;
	if (hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_FD_OPEN, &f, 0) < 0) {
		HDAL_ERR("KFLOW_AUDIOIO_IOC_FD_OPEN %#x: %s", (unsigned int)*fd, strerror(errno));
		hd_chip_usr_queue_free(*queue);
		*queue = 0;
		return HD_ERR_SYS;
	}
	return HD_OK;
}

void hd_chip_au_close(int fd, unsigned long queue)
{
	uint32_t f = fd;

	if (fd)
		hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_FD_CLOSE, &f, 0);
	hd_chip_usr_queue_free(queue);
}

HD_RESULT hd_chip_au_get_basic(int tx, const struct hd_au_hw *hw, UINT32 *rate, UINT32 *bits, UINT32 *mode)
{
	kflow_au_basic_t b;

	memset(&b, 0, sizeof(b));
	b.is_tx = !!tx;
	b.chip = hw->chip;
	b.dev = hw->dev;
	if (au.fd < 0 || hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_GET_BASIC, &b, 0) < 0)
		return HD_ERR_SYS;
	*rate = b.sample_rate;
	*bits = b.sample_size;
	*mode = b.channel_type;
	return HD_OK;
}

HD_RESULT hd_chip_au_set_basic(int tx, const struct hd_au_hw *hw, UINT32 rate, UINT32 bits, UINT32 mode,
			       UINT32 minor, UINT32 target_rate)
{
	kflow_au_basic_t b;

	memset(&b, 0, sizeof(b));
	b.is_tx = !!tx;
	b.chip = hw->chip;
	b.dev = hw->dev;
	b.sample_rate = rate;
	b.sample_size = bits;
	b.channel_type = mode;
	b.minor = minor;
	b.target_rate = target_rate;
	if (au.fd < 0 || hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_SET_BASIC, &b, 0) < 0) {
		HDAL_ERR("KFLOW_AUDIOIO_IOC_SET_BASIC_PARAM: %s", strerror(errno));
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_chip_au_volume(const struct hd_au_hw *hw, UINT32 volume)
{
	kflow_au_volume_t v;

	v.is_tx = 1;
	v.chip = hw->chip;
	v.dev = hw->dev;
	v.volume = volume;
	if (au.fd < 0 || hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_SET_VOLUME, &v, 0) < 0) {
		HDAL_ERR("KFLOW_AUDIOIO_IOC_SET_VOLUME: %s", strerror(errno));
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_chip_au_livesound(const struct hd_au_hw *rx, unsigned int rx_ch, const struct hd_au_hw *tx, int on)
{
	kflow_au_livesound_t l;

	l.rx_chip = rx->chip;
	l.rx_dev = rx->dev;
	l.rx_ch = rx_ch;
	l.tx_chip = tx->chip;
	l.tx_dev = tx->dev;
	l.enable = !!on;
	if (au.fd < 0 || hd_chip_ioctl(au.fd, KFLOW_AUDIOIO_IOC_LIVESOUND, &l, 0) < 0) {
		HDAL_ERR("KFLOW_AUDIOIO_IOC_LIVESOUND (%s): %s", on ? "on" : "off", strerror(errno));
		return HD_ERR_NG;
	}
	return HD_OK;
}

/* DRV_CONFIG: NA51103's audio ports are the device tree's, the settings only kept */
HD_RESULT hd_chip_au_drv_config(int tx, const void *cfg)
{
	(void)tx;
	(void)cfg;
	return HD_OK;
}
#endif /* HDAL_AU_DEVICE_OWN */

/* the vendor library's user data word of a playback job */
#define AU_RENDER_USER_DATA	0xea

HD_RESULT hd_chip_au_render(int fd, unsigned long queue, unsigned int dev, const HD_AUDIO_FRAME *f)
{
	usr_trigger_au_render_t t;

	memset(&t, 0, sizeof(t));
	t.fd = fd;
	t.in.ddr_id = f->ddr_id;
	t.in.addr_pa = f->phy_addr[0];
	t.in.size = f->size;
	snprintf(t.in.pool_name, sizeof(t.in.pool_name), "au_dec_ddr%u", (unsigned int)f->ddr_id);
	/* the audioout device's bit, as the vendor's */
	t.param.ch_bmp = 1u << dev;
	t.param.sample_rate = f->sample_rate;
	t.param.bit_width = f->bit_width;
	t.param.mode = f->sound_mode;
	t.param.codec_type = HD_AUDIO_CODEC_PCM;
	t.queue_handle = queue;
	t.p_user_data = AU_RENDER_USER_DATA;
	/* the result queued: push_in_buf waits on it for room (the vendor's: not queued) */
	t.is_cb_put_queue = 1;
	if (nvt_vpd_ioctl(USR_PROC_TRIGGER_AU_RENDER, &t, sizeof(t)) < 0) {
		if (errno == 2)
			HDAL_ERR("the buffer at %#lx is still in use", (unsigned long)f->phy_addr[0]);
		else
			HDAL_ERR("USR_PROC_TRIGGER_AU_RENDER: %s", strerror(errno));
		return HD_ERR_NG;
	}
	return HD_OK;
}

/* a played frame's result: 1 taken, 0 none within wait_ms, -1 failed */
int hd_chip_au_render_done(unsigned long queue, INT32 wait_ms)
{
	usr_recv_au_render_t r;

	memset(&r, 0, sizeof(r));
	r.queue_handle = queue;
	r.wait_ms = wait_ms;
	if (hd_chip_ioctl(g_nvt.vpd_fd, USR_PROC_RECV_DATA_AU_RENDER, &r, 0) < 0)
		return errno == 15 || errno == ETIMEDOUT ? 0 : -1;
	return 1;
}

/*
 * One frame of channel ch into f's buffer (phy_addr[0], size), or into a
 * buffer of the audio record pool (else the common pool) taken here; the
 * result waited for.
 */
HD_RESULT hd_chip_au_grab(int fd, unsigned long queue, const struct hd_au_hw *hw, unsigned int ch,
			  const HD_AUDIOCAP_IN *in, HD_AUDIO_FRAME *f, INT32 wait_ms)
{
	usr_trigger_au_grab_t t;
	usr_recv_au_grab_t r;
	unsigned int ddr = f->ddr_id, bytes = (in->sample_bit ? in->sample_bit : 16) / 8;
	unsigned int tracks = in->mode == HD_AUDIO_SOUND_MODE_STEREO ? 2 : 1;
	unsigned long long need64 = (unsigned long long)in->frame_sample * bytes * tracks;
	UINT32 need = (UINT32)need64;
	UINTPTR pa = f->phy_addr[0];
	int taken = 0, ret;
	char name[48];

	(void)hw;
	/* 8, 16, 24 or 32-bit samples; a frame the kernel's 32-bit size and int sample count hold */
	if (!need || (in->sample_bit && (in->sample_bit % 8 || in->sample_bit > 32)) ||
	    in->frame_sample > 0x7fffffff || need64 > 0x7fffffff)
		return HD_ERR_PARAM;
	if (pa && f->size < need)
		return HD_ERR_NOBUF;
	if (!pa) {
		ddr = 0;
		hd_chip_pool_name(HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL, ddr, name, sizeof(name));
		if (!nvt_pool_exists(VPD_POOL_AU_ENC_GRAB_OUT, ddr) || hd_mem_alloc_blk(name, need, ddr, &pa) < 0) {
			hd_chip_pool_name(HD_COMMON_MEM_COMMON_POOL, ddr, name, sizeof(name));
			if (hd_mem_alloc_blk(name, need, ddr, &pa) < 0)
				return HD_ERR_NOBUF;
		}
		taken = 1;
	}
	memset(&t, 0, sizeof(t));
	t.fd = fd;
	t.out.ddr_id = ddr;
	t.out.addr_pa = pa;
	t.out.size = need;
	t.param.ch_bmp = 1u << ch;
	t.param.sample_rate = in->sample_rate;
	t.param.bit_width = in->sample_bit;
	t.param.mode = tracks;
	t.param.codec_type = HD_AUDIO_CODEC_PCM;
	t.param.frame_samples = in->frame_sample;
	t.queue_handle = queue;
	if (nvt_vpd_ioctl(USR_PROC_TRIGGER_AU_GRAB, &t, sizeof(t)) < 0) {
		HDAL_ERR("USR_PROC_TRIGGER_AU_GRAB: %s", strerror(errno));
		if (taken)
			hd_mem_free_blk(pa, ddr);
		return HD_ERR_NG;
	}
	memset(&r, 0, sizeof(r));
	r.queue_handle = queue;
	r.wait_ms = wait_ms < 0 ? 10000 : wait_ms;
	ret = hd_chip_ioctl(g_nvt.vpd_fd, USR_PROC_RECV_DATA_AU_GRAB, &r, 0);
	if (ret < 0 || r.status != 1) {
		int err = errno;

		/* a job not done in time is stopped so that its buffer can go */
		hd_chip_usr_stop(fd, 0);
		if (taken)
			hd_mem_free_blk(pa, ddr);
		return ret < 0 && err == 15 ? HD_ERR_TIMEDOUT : HD_ERR_FAIL;
	}
	f->sign = MAKEFOURCC('A', 'F', 'R', 'M');
	f->ddr_id = ddr;
	f->phy_addr[0] = pa + r.ch[0].offset;
	f->phy_addr[1] = 0;
	f->size = r.ch[0].size ? r.ch[0].size : need;
	f->bit_width = in->sample_bit;
	f->sound_mode = in->mode;
	f->sample_rate = in->sample_rate;
	f->timestamp = (UINT64)r.timestamp * 1000;
	return HD_OK;
}

/* ---- a bound recording's dataout ---- */

#define AU_PULL_SIGN	0x53425550u	/* "PUBS", as the vendor's handle */

struct au_pull {
	uint32_t sign;
	vpd_dout_t dout;
};

static HD_RESULT kerr(int err)
{
	return err == EINTR || err == ETIMEDOUT || err == 4 || err == 15 ? HD_ERR_TIMEDOUT : HD_ERR_NG;
}

static UINT64 bs_ts(const vpd_dout_bs_t *k)
{
	return (UINT64)k->timestamp[1] << 32 | k->timestamp[0];
}

HD_RESULT hd_chip_aenc_poll(const struct hd_aenc_line *l, HD_AUDIOENC_POLL_LIST *p, unsigned int n, INT32 wait_ms)
{
	vpd_poll_obj_t *o;
	vpd_poll_t h;
	unsigned int i, usable = 0;

	o = calloc(n ? n : 1, sizeof(*o));
	if (!o)
		return HD_ERR_NOMEM;
	for (i = 0; i < n; i++) {
		if (l[i].graph_id < 0)
			continue;
		o[i].channel_fd.line_idx = l[i].line_idx;
		o[i].channel_fd.id = l[i].graph_id;
		o[i].event = 1;
		usable++;
	}
	if (!usable) {
		free(o);
		return HD_ERR_SYS;
	}
	memset(&h, 0, sizeof(h));
	h.timeout_ms = wait_ms;
	h.nr_poll = n;
	h.poll_objs = (kulong)(uintptr_t)o;
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_POLL, &h, 0) < 0) {
		int err = errno;

		free(o);
		return kerr(err);
	}
	for (i = 0; i < n; i++) {
		p[i].revent.event = o[i].r_event == 1;
		p[i].revent.bs_size = o[i].r_event == 1 ? o[i].r_bs_len : 0;
	}
	free(o);
	return HD_OK;
}

HD_RESULT hd_chip_aenc_recv(const struct hd_aenc_line *l, HD_AUDIOENC_RECV_LIST *rl, unsigned int n)
{
	vpd_multi_dout_t *m;
	vpd_get_copy_multi_bs_t h;
	unsigned int i;

	m = calloc(n ? n : 1, sizeof(*m));
	if (!m)
		return HD_ERR_NOMEM;
	for (i = 0; i < n; i++) {
		vpd_dout_t *d = &m[i].dout;

		if (l[i].graph_id < 0)
			continue;
		d->channel_fd.line_idx = l[i].line_idx;
		d->channel_fd.id = l[i].graph_id;
		d->bs_buf_len = rl[i].user_bs.user_buf_size;
		d->bs_buf = (kulong)(uintptr_t)rl[i].user_bs.p_user_buf;
		d->retval = -1;
	}
	memset(&h, 0, sizeof(h));
	h.nr_bs = n;
	h.multi_bs = (kulong)(uintptr_t)m;
	if (nvt_vpd_ioctl(VPD_GET_COPY_MULTI_DOUT, &h, 0) < 0) {
		free(m);
		return HD_ERR_NG;
	}
	for (i = 0; i < n; i++) {
		const vpd_dout_t *d = &m[i].dout;
		HD_AUDIOENC_USER_BS *u = &rl[i].user_bs;

		if (l[i].graph_id < 0) {
			rl[i].retval = -1;
			continue;
		}
		rl[i].retval = d->retval;
		if (d->retval < 0) {
			u->size = d->bs.bs_len;	/* -2: the size needed */
			continue;
		}
		u->sign = MAKEFOURCC('A', 'S', 'T', 'M');
		u->p_next = NULL;
		u->acodec_format = l[i].codec;
		u->timestamp = bs_ts(&d->bs);
		u->size = d->bs.bs_len;
		u->newbs_flag = d->bs.new_bs;
	}
	free(m);
	return HD_OK;
}

HD_RESULT hd_chip_aenc_pull(const struct hd_aenc_line *l, HD_AUDIO_BS *b, INT32 wait_ms)
{
	vpd_pull_t p;
	vpd_dout_bs_t k;
	struct au_pull *hnd;

	memset(&p, 0, sizeof(p));
	p.channel_fd.line_idx = l->line_idx;
	p.channel_fd.id = l->graph_id;
	p.timeout_ms = wait_ms;
	if (nvt_vpd_ioctl(VPD_PULL_OUT_BUFFER, &p, sizeof(p)) < 0)
		return kerr(errno);
	memset(&k, 0, sizeof(k));
	memcpy(&k, p.bs, sizeof(p.bs));
	hnd = calloc(1, sizeof(*hnd));
	if (!hnd) {
		nvt_vpd_ioctl(VPD_RELEASE_OUT_BUFFER, &p.dout, sizeof(p.dout));
		return HD_ERR_NOMEM;
	}
	hnd->sign = AU_PULL_SIGN;
	hnd->dout = p.dout;
	memset(b, 0, sizeof(*b));
	b->sign = MAKEFOURCC('A', 'S', 'T', 'M');
	b->p_next = (HD_METADATA *)hnd;
	b->acodec_format = l->codec;
	b->timestamp = bs_ts(&k);
	b->size = p.bs_len;
	b->ddr_id = p.ddr_id;
	b->phy_addr = p.bs_pa;
	return HD_OK;
}

HD_RESULT hd_chip_aenc_release(HD_AUDIO_BS *b)
{
	struct au_pull *hnd = (struct au_pull *)b->p_next;

	if (!hnd || hnd->sign != AU_PULL_SIGN)
		return HD_ERR_NOT_AVAIL;
	if (nvt_vpd_ioctl(VPD_RELEASE_OUT_BUFFER, &hnd->dout, sizeof(hnd->dout)) < 0)
		return HD_ERR_NG;
	hnd->sign = 0;
	free(hnd);
	b->p_next = NULL;
	return HD_OK;
}
