// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_audiodec, the start of bitstream playback (audiodec ->
 * audioout).
 *
 * As in Novatek's NA51103 library: one device (0), path n bound to an
 * audioout input; once the line runs, push_in_buf (a bitstream in a block:
 * phy_addr, size) and send_list (bitstreams in the caller's memory) give
 * the kernel's datain the data, which the audioout device's playback
 * entity plays as HD_AUDIODEC_PARAM_IN says (codec, rate, bits, mode).
 * There is no decoder engine to pull frames from (pull_out_buf:
 * HD_ERR_NOT_SUPPORT, as the vendor's).
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_adec_cfg *adec;	/* [port] */

struct hd_adec_cfg *hd_adec_cfg(unsigned int port)
{
	static struct hd_adec_cfg none;

	if (!adec || port >= HD_AUDIODEC_PORTS)
		return &none;
	return &adec[port];
}

/* path -> port (~0u: the control path) */
static int adec_path(HD_PATH_ID path, unsigned int *port)
{
	enum hd_unit u;
	unsigned int dev, in;

	if (!adec || hd_path_split(path, &u, &dev, &in, port) < 0 || u != HD_UNIT_AUDIODEC)
		return -1;
	return 0;
}

HD_RESULT hd_audiodec_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_AUDIODEC);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	adec = calloc(HD_AUDIODEC_PORTS, sizeof(*adec));
	if (!adec) {
		hd_bind_uninit(HD_UNIT_AUDIODEC);
		return HD_ERR_NOMEM;
	}
	return HD_OK;
}

HD_RESULT hd_audiodec_uninit(VOID)
{
	HD_RESULT r;

	if (!adec)
		return HD_ERR_UNINIT;
	r = hd_bind_uninit(HD_UNIT_AUDIODEC);
	free(adec);
	adec = NULL;
	return r;
}

/* a path's settings when opened, as Novatek's library: PCM 8 kHz 16-bit mono, 2 KiB x 10 frames */
HD_RESULT hd_audiodec_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	unsigned int port;
	HD_RESULT r;

	if (!p_path_id)
		return HD_ERR_PARAM;
	if (!adec)
		return HD_ERR_UNINIT;
	r = hd_bind_open(HD_UNIT_AUDIODEC, in_id, out_id, p_path_id);
	if (r == HD_OK && adec_path(*p_path_id, &port) == 0 && port != ~0u) {
		struct hd_adec_cfg *c = &adec[port];

		memset(c, 0, sizeof(*c));
		c->path.data_pool[0].frame_sample_size = 0x800;
		c->path.data_pool[0].counts = HD_AUDIODEC_SET_COUNT(10, 0);
		c->path.data_pool[0].max_counts = HD_AUDIODEC_SET_COUNT(10, 0);
		c->in.codec_type = HD_AUDIO_CODEC_PCM;
		c->in.sample_rate = HD_AUDIO_SR_8000;
		c->in.sample_bit = HD_AUDIO_BIT_WIDTH_16;
		c->in.mode = HD_AUDIO_SOUND_MODE_MONO;
	}
	return r;
}

HD_RESULT hd_audiodec_close(HD_PATH_ID path_id)
{
	if (!adec)
		return HD_ERR_UNINIT;
	return hd_bind_close(path_id);
}

HD_RESULT hd_audiodec_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return hd_bind_bind(HD_UNIT_AUDIODEC, out_id, dest_in_id);
}

HD_RESULT hd_audiodec_unbind(HD_OUT_ID out_id)
{
	return hd_bind_unbind(HD_UNIT_AUDIODEC, out_id);
}

HD_RESULT hd_audiodec_start_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_start(HD_UNIT_AUDIODEC, path_id, num);
}

HD_RESULT hd_audiodec_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_stop(HD_UNIT_AUDIODEC, path_id, num);
}

HD_RESULT hd_audiodec_start(HD_PATH_ID path_id)
{
	return hd_audiodec_start_list(&path_id, 1);
}

HD_RESULT hd_audiodec_stop(HD_PATH_ID path_id)
{
	return hd_audiodec_stop_list(&path_id, 1);
}

HD_RESULT hd_audiodec_set(HD_PATH_ID path_id, HD_AUDIODEC_PARAM_ID id, VOID *p)
{
	unsigned int port;
	struct hd_adec_cfg *c;

	if (!adec)
		return HD_ERR_UNINIT;
	if (adec_path(path_id, &port) < 0 || port == ~0u)
		return HD_ERR_NG;
	if (!p)
		return HD_ERR_NULL_PTR;
	c = &adec[port];
	switch (id) {
	case HD_AUDIODEC_PARAM_PATH_CONFIG:
		c->path = *(const HD_AUDIODEC_PATH_CONFIG *)p;
		return HD_OK;
	case HD_AUDIODEC_PARAM_IN: {
		const HD_AUDIODEC_IN *i = p;

		if (i->codec_type < HD_AUDIO_CODEC_PCM || i->codec_type > HD_AUDIO_CODEC_ALAW || !i->sample_rate ||
		    !i->sample_bit || (i->mode != HD_AUDIO_SOUND_MODE_MONO && i->mode != HD_AUDIO_SOUND_MODE_STEREO))
			return HD_ERR_PARAM;
		c->in = *i;
		return HD_OK;
	}
	default:
		return HD_ERR_PARAM;
	}
}

HD_RESULT hd_audiodec_get(HD_PATH_ID path_id, HD_AUDIODEC_PARAM_ID id, VOID *p)
{
	unsigned int port;
	struct hd_adec_cfg *c;

	if (!adec)
		return HD_ERR_UNINIT;
	if (adec_path(path_id, &port) < 0)
		return HD_ERR_NG;
	if (!p)
		return HD_ERR_NULL_PTR;
	c = &adec[port == ~0u ? 0 : port];
	switch (id) {
	case HD_AUDIODEC_PARAM_DEVCOUNT:
		((HD_DEVCOUNT *)p)->max_dev_count = HD_AUDIODEC_DEVS;
		return HD_OK;
	case HD_AUDIODEC_PARAM_SYSCAPS: {
		HD_AUDIODEC_SYSCAPS *s = p;
		unsigned int i;

		memset(s, 0, sizeof(*s));
		s->max_in_count = HD_AUDIODEC_MAX_IN;
		s->max_out_count = HD_AUDIODEC_MAX_OUT;
		for (i = 0; i < HD_AUDIODEC_MAX_IN; i++)
			s->in_caps[i] = HD_AUDIODEC_CAPS_PCM;
		return HD_OK;
	}
	case HD_AUDIODEC_PARAM_PATH_CONFIG:
		memcpy(p, &c->path, sizeof(c->path));
		return HD_OK;
	case HD_AUDIODEC_PARAM_IN:
		memcpy(p, &c->in, sizeof(c->in));
		return HD_OK;
	case HD_AUDIODEC_PARAM_BUFINFO: {
		/* the audio playback pool (the vendor's leaves it as it was) */
		HD_AUDIODEC_BUFINFO *b = p;
		HD_COMMON_MEM_POOL_INFO pi;

		memset(b, 0, sizeof(*b));
		memset(&pi, 0, sizeof(pi));
		pi.type = HD_COMMON_MEM_AU_DEC_AU_RENDER_IN_POOL;
		if (hd_chip_pool_info(&pi) == HD_OK) {
			b->buf_info.phy_addr = pi.start_addr;
			b->buf_info.buf_size = pi.blk_size * pi.blk_cnt;
		}
		return HD_OK;
	}
	default:
		return HD_ERR_PARAM;
	}
}

/* the running line of path port (bind lock held) */
static int adec_line(unsigned int port, int *line_idx, int *graph_id)
{
	struct hd_line l;

	if (hd_bind_running_line(HD_UNIT_AUDIODEC, 0, port, &l, graph_id) < 0)
		return -1;
	*line_idx = l.idx;
	return 0;
}

/* a bitstream (a block's phy_addr / size) into the running line's datain */
HD_RESULT hd_audiodec_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_BS *in, HD_AUDIO_FRAME *p_user_out_audio_frame,
				  INT32 wait_ms)
{
	struct hd_chip_bs bs;
	unsigned int port;
	void *va;
	HD_RESULT r;

	(void)p_user_out_audio_frame;
	if (!adec)
		return HD_ERR_UNINIT;
	if (adec_path(path_id, &port) < 0 || port == ~0u)
		return HD_ERR_PATH;
	if (!in)
		return HD_ERR_NULL_PTR;
	memset(&bs, 0, sizeof(bs));
	hd_bind_lock();
	r = adec_line(port, &bs.line_idx, &bs.graph_id) == 0 ? HD_OK : HD_ERR_NOT_AVAIL;
	hd_bind_unlock();
	if (r != HD_OK)
		return r;
	if (!in->phy_addr || !in->size)
		return HD_ERR_PARAM;
	va = hd_mem_map(0, in->phy_addr, in->size);
	if (!va)
		return HD_ERR_NG;
	bs.buf = va;
	bs.len = in->size;
	bs.timestamp = in->timestamp;
	r = hd_chip_send_bs(&bs, 1, wait_ms);
	hd_mem_unmap(va);
	return r;
}

HD_RESULT hd_audiodec_send_list(HD_AUDIODEC_SEND_LIST *list, UINT32 num, INT32 wait_ms)
{
	struct hd_chip_bs *bs;
	unsigned int i, port, n = 0;
	HD_RESULT r;

	if (!adec)
		return HD_ERR_UNINIT;
	if (!list || !num)
		return HD_ERR_NULL_PTR;
	bs = calloc(num, sizeof(*bs));
	if (!bs)
		return HD_ERR_NOMEM;
	hd_bind_lock();
	for (i = 0; i < num; i++) {
		HD_AUDIODEC_USER_BS *u = &list[i].user_bs;

		list[i].retval = -1;
		if (!list[i].path_id || !u->p_user_buf || !u->user_buf_size)
			continue;
		if (adec_path(list[i].path_id, &port) < 0 || port == ~0u ||
		    adec_line(port, &bs[i].line_idx, &bs[i].graph_id) < 0)
			continue;
		bs[i].buf = u->p_user_buf;
		bs[i].len = u->user_buf_size;
		bs[i].timestamp = u->timestamp;
		list[i].retval = 0;
		n++;
	}
	hd_bind_unlock();
	r = n ? hd_chip_send_bs(bs, num, wait_ms) : HD_ERR_NOT_AVAIL;
	free(bs);
	return r;
}

HD_RESULT hd_audiodec_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame, INT32 wait_ms)
{
	(void)path_id;
	(void)p_audio_frame;
	(void)wait_ms;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_audiodec_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *p_audio_frame)
{
	(void)path_id;
	(void)p_audio_frame;
	return HD_ERR_NOT_SUPPORT;
}
