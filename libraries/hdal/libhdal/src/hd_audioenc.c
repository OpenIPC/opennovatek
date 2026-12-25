// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_audioenc, the end of a recording (audiocap -> audioenc).
 *
 * As in Novatek's NA51103 library there is one device (0) whose path n
 * (input n, output n) takes a bound audiocap output; once the line runs,
 * its frames come out of the kernel's dataout: pull_out_buf (by address,
 * until release_out_buf), or poll_list + recv_list (copied into the
 * caller's buffer). HD_AUDIOENC_PARAM_OUT's codec names what the record
 * entity is asked for (PCM, AAC, ADPCM, U-law, A-law); the kernel's record
 * flow decides what it delivers (NA51103's kflow_audioio: PCM). There is no
 * audio encoder engine to push frames into (push_in_buf: HD_ERR_NOT_SUPPORT,
 * as the vendor's).
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_aenc_cfg *aenc;	/* [port] */

struct hd_aenc_cfg *hd_aenc_cfg(unsigned int port)
{
	static struct hd_aenc_cfg none = { .out = { HD_AUDIO_CODEC_PCM, 0 } };

	if (!aenc || port >= HD_AUDIOENC_PORTS)
		return &none;
	return &aenc[port];
}

/* path -> port (~0u: the control path) */
static int aenc_path(HD_PATH_ID path, unsigned int *port)
{
	enum hd_unit u;
	unsigned int dev, in;

	if (!aenc || hd_path_split(path, &u, &dev, &in, port) < 0 || u != HD_UNIT_AUDIOENC)
		return -1;
	return 0;
}

HD_RESULT hd_audioenc_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_AUDIOENC);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	aenc = calloc(HD_AUDIOENC_PORTS, sizeof(*aenc));
	if (!aenc) {
		hd_bind_uninit(HD_UNIT_AUDIOENC);
		return HD_ERR_NOMEM;
	}
	return HD_OK;
}

HD_RESULT hd_audioenc_uninit(VOID)
{
	HD_RESULT r;

	if (!aenc)
		return HD_ERR_UNINIT;
	r = hd_bind_uninit(HD_UNIT_AUDIOENC);
	free(aenc);
	aenc = NULL;
	return r;
}

HD_RESULT hd_audioenc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	unsigned int port;
	HD_RESULT r;

	if (!p_path_id)
		return HD_ERR_PARAM;
	if (!aenc)
		return HD_ERR_UNINIT;
	r = hd_bind_open(HD_UNIT_AUDIOENC, in_id, out_id, p_path_id);
	if (r == HD_OK && aenc_path(*p_path_id, &port) == 0 && port != ~0u) {
		memset(&aenc[port], 0, sizeof(aenc[port]));
		aenc[port].out.codec_type = HD_AUDIO_CODEC_PCM;
	}
	return r;
}

HD_RESULT hd_audioenc_close(HD_PATH_ID path_id)
{
	if (!aenc)
		return HD_ERR_UNINIT;
	return hd_bind_close(path_id);
}

HD_RESULT hd_audioenc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return hd_bind_bind(HD_UNIT_AUDIOENC, out_id, dest_in_id);
}

HD_RESULT hd_audioenc_unbind(HD_OUT_ID out_id)
{
	return hd_bind_unbind(HD_UNIT_AUDIOENC, out_id);
}

HD_RESULT hd_audioenc_start_list(HD_PATH_ID *path_id, UINT num)
{
	UINT i;

	for (i = 0; path_id && i < num; i++) {
		unsigned int port;

		if (aenc_path(path_id[i], &port) == 0 && port != ~0u)
			aenc[port].out_mode = 0;
	}
	return hd_bind_start(HD_UNIT_AUDIOENC, path_id, num);
}

HD_RESULT hd_audioenc_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_stop(HD_UNIT_AUDIOENC, path_id, num);
}

HD_RESULT hd_audioenc_start(HD_PATH_ID path_id)
{
	return hd_audioenc_start_list(&path_id, 1);
}

HD_RESULT hd_audioenc_stop(HD_PATH_ID path_id)
{
	return hd_audioenc_stop_list(&path_id, 1);
}

HD_RESULT hd_audioenc_set(HD_PATH_ID path_id, HD_AUDIOENC_PARAM_ID id, VOID *p)
{
	unsigned int port;
	struct hd_aenc_cfg *c;

	if (!aenc)
		return HD_ERR_UNINIT;
	if (aenc_path(path_id, &port) < 0 || port == ~0u)
		return HD_ERR_NG;
	if (!p)
		return HD_ERR_NULL_PTR;
	c = &aenc[port];
	switch (id) {
	case HD_AUDIOENC_PARAM_PATH_CONFIG:
		c->path = *(const HD_AUDIOENC_PATH_CONFIG *)p;
		return HD_OK;
	case HD_AUDIOENC_PARAM_IN:
		c->in = *(const HD_AUDIOENC_IN *)p;
		return HD_OK;
	case HD_AUDIOENC_PARAM_OUT: {
		const HD_AUDIOENC_OUT *o = p;

		if (o->codec_type < HD_AUDIO_CODEC_PCM || o->codec_type > HD_AUDIO_CODEC_ALAW)
			return HD_ERR_PARAM;
		c->out = *o;
		return HD_OK;
	}
	default:		/* PATH_CONFIG2 included, as the vendor's */
		return HD_ERR_PARAM;
	}
}

HD_RESULT hd_audioenc_get(HD_PATH_ID path_id, HD_AUDIOENC_PARAM_ID id, VOID *p)
{
	unsigned int port;
	struct hd_aenc_cfg *c;

	if (!aenc)
		return HD_ERR_UNINIT;
	if (aenc_path(path_id, &port) < 0)
		return HD_ERR_NG;
	if (!p)
		return HD_ERR_NULL_PTR;
	c = &aenc[port == ~0u ? 0 : port];
	switch (id) {
	case HD_AUDIOENC_PARAM_DEVCOUNT:
		((HD_DEVCOUNT *)p)->max_dev_count = HD_AUDIOENC_DEVS;
		return HD_OK;
	case HD_AUDIOENC_PARAM_SYSCAPS: {
		HD_AUDIOENC_SYSCAPS *s = p;
		unsigned int i;

		memset(s, 0, sizeof(*s));
		s->max_in_count = HD_AUDIOENC_MAX_IN;
		s->max_out_count = HD_AUDIOENC_MAX_OUT;
		for (i = 0; i < HD_AUDIOENC_MAX_IN; i++) {
			s->in_caps[i] = HD_AUDIO_CAPS_BITS_16 | HD_AUDIO_CAPS_CH_MONO | HD_AUDIO_CAPS_CH_STEREO;
			s->out_caps[i] = HD_AUDIOENC_CAPS_PCM;
		}
		return HD_OK;
	}
	case HD_AUDIOENC_PARAM_PATH_CONFIG:
		memcpy(p, &c->path, sizeof(c->path));
		return HD_OK;
	case HD_AUDIOENC_PARAM_PATH_CONFIG2: {
		HD_AUDIOENC_PATH_CONFIG2 *p2 = p;

		memset(p2, 0, sizeof(*p2));
		p2->max_mem.codec_type = c->path.max_mem.codec_type;
		p2->max_mem.sample_rate = c->path.max_mem.sample_rate;
		p2->max_mem.sample_bit = c->path.max_mem.sample_bit;
		p2->max_mem.mode = c->path.max_mem.mode;
		return HD_OK;
	}
	case HD_AUDIOENC_PARAM_IN:
		memcpy(p, &c->in, sizeof(c->in));
		return HD_OK;
	case HD_AUDIOENC_PARAM_OUT:
		memcpy(p, &c->out, sizeof(c->out));
		return HD_OK;
	case HD_AUDIOENC_PARAM_BUFINFO: {
		/* the audio record pool, where pulled frames are (the vendor's: HD_ERR_PARAM) */
		HD_AUDIOENC_BUFINFO *b = p;
		HD_COMMON_MEM_POOL_INFO pi;

		memset(&pi, 0, sizeof(pi));
		pi.type = HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL;
		if (hd_chip_pool_info(&pi) != HD_OK || !pi.blk_size)
			return HD_ERR_PARAM;
		b->buf_info.phy_addr = pi.start_addr;
		b->buf_info.buf_size = pi.blk_size * pi.blk_cnt;
		return HD_OK;
	}
	default:
		return HD_ERR_PARAM;
	}
}

/* the running line of path port, as the chip layer names it */
static int aenc_line(unsigned int port, struct hd_aenc_line *al)
{
	struct hd_line l;
	int gid;

	if (hd_bind_running_line(HD_UNIT_AUDIOENC, 0, port, &l, &gid) < 0)
		return -1;
	al->line_idx = l.idx;
	al->graph_id = gid;
	al->codec = aenc[port].out.codec_type;
	return 0;
}

HD_RESULT hd_audioenc_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_in_audio_frame, HD_AUDIO_BS *p_user_out_audio_bs,
				  INT32 wait_ms)
{
	(void)path_id;
	(void)p_in_audio_frame;
	(void)p_user_out_audio_bs;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

/*
 * AAC without ADTS (HD_AUDIOENC_OUT aac_adts FALSE): the kernel's encoder
 * (open_kflow_audio) writes ADTS frames; their 7-byte headers are taken
 * out, the raw access units moved together. Returns the new length.
 */
static UINT32 adts_strip(unsigned char *p, UINT32 n)
{
	UINT32 r = 0, w = 0;

	while (r + 7 <= n && p[r] == 0xff && (p[r + 1] & 0xf6) == 0xf0) {
		UINT32 fl = ((p[r + 3] & 3u) << 11) | ((UINT32)p[r + 4] << 3) | (p[r + 5] >> 5);
		UINT32 hl = (p[r + 1] & 1) ? 7 : 9;	/* protection_absent, else a CRC follows */

		if (fl < hl || r + fl > n)
			break;
		memmove(p + w, p + r + hl, fl - hl);
		w += fl - hl;
		r += fl;
	}
	return r ? w : n;	/* not ADTS: as it is */
}

static int aenc_raw_aac(unsigned int port)
{
	return aenc[port].out.codec_type == HD_AUDIO_CODEC_AAC && !aenc[port].out.aac_adts;
}

HD_RESULT hd_audioenc_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_BS *bs, INT32 wait_ms)
{
	struct hd_aenc_line al;
	unsigned int port;
	HD_RESULT r;

	if (!aenc)
		return HD_ERR_UNINIT;
	if (aenc_path(path_id, &port) < 0 || port == ~0u)
		return HD_ERR_PATH;
	if (!bs)
		return HD_ERR_NULL_PTR;
	hd_bind_lock();
	if (aenc_line(port, &al) < 0) {
		hd_bind_unlock();
		return HD_ERR_NOT_START;
	}
	hd_bind_unlock();
	if (aenc[port].out_mode == 1)
		return HD_ERR_STATE;
	aenc[port].out_mode = 2;
	r = hd_chip_aenc_pull(&al, bs, wait_ms);
	if (r == HD_OK && aenc_raw_aac(port) && bs->size) {
		unsigned char *va = hd_mem_map(0, bs->phy_addr, bs->size);

		/* raw AAC asked for: a bitstream its headers cannot be taken out of goes back */
		if (!va) {
			hd_chip_aenc_release(bs);
			memset(bs, 0, sizeof(*bs));
			return HD_ERR_SYS;
		}
		bs->size = adts_strip(va, bs->size);
		hd_mem_unmap(va);
	}
	return r;
}

HD_RESULT hd_audioenc_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_BS *bs)
{
	unsigned int port;

	if (!aenc)
		return HD_ERR_UNINIT;
	if (aenc_path(path_id, &port) < 0 || port == ~0u)
		return HD_ERR_PATH;
	if (!bs)
		return HD_ERR_NULL_PTR;
	return hd_chip_aenc_release(bs);
}

HD_RESULT hd_audioenc_poll_list(HD_AUDIOENC_POLL_LIST *p, UINT32 num, INT32 wait_ms)
{
	struct hd_aenc_line *al;
	unsigned int i, port, running = 0;
	HD_RESULT r;

	if (!aenc)
		return HD_ERR_UNINIT;
	if (!p || !num)
		return HD_ERR_NULL_PTR;
	al = calloc(num, sizeof(*al));
	if (!al)
		return HD_ERR_NOMEM;
	hd_bind_lock();
	for (i = 0; i < num; i++) {
		p[i].revent.event = FALSE;
		p[i].revent.bs_size = 0;
		al[i].graph_id = -1;
		if (aenc_path(p[i].path_id, &port) == 0 && port != ~0u && aenc_line(port, &al[i]) == 0)
			running++;
	}
	hd_bind_unlock();
	r = running ? hd_chip_aenc_poll(al, p, num, wait_ms) : HD_ERR_NOT_START;
	free(al);
	return r;
}

HD_RESULT hd_audioenc_recv_list(HD_AUDIOENC_RECV_LIST *rl, UINT32 num)
{
	struct hd_aenc_line *al;
	unsigned int i, port, running = 0;
	HD_RESULT r;

	if (!aenc)
		return HD_ERR_UNINIT;
	if (!rl || !num)
		return HD_ERR_NULL_PTR;
	al = calloc(num, sizeof(*al));
	if (!al)
		return HD_ERR_NOMEM;
	hd_bind_lock();
	for (i = 0; i < num; i++) {
		al[i].graph_id = -1;
		if (aenc_path(rl[i].path_id, &port) == 0 && port != ~0u && aenc_line(port, &al[i]) == 0 &&
		    aenc[port].out_mode != 2) {
			aenc[port].out_mode = 1;
			running++;
		}
	}
	hd_bind_unlock();
	r = running ? hd_chip_aenc_recv(al, rl, num) : HD_ERR_NOT_START;
	free(al);
	for (i = 0; r == HD_OK && i < num; i++)
		if (aenc_path(rl[i].path_id, &port) == 0 && port != ~0u && aenc_raw_aac(port) &&
		    rl[i].retval == 0 && rl[i].user_bs.p_user_buf && rl[i].user_bs.size)
			rl[i].user_bs.size = adts_strip((unsigned char *)rl[i].user_bs.p_user_buf,
							rl[i].user_bs.size);
	return r;
}
