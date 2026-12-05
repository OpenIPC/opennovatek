// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_videodec. Paths are input n / output n of device 0.
 * Bound (output bound to a videoproc input and the line started), bitstreams
 * go to the kernel's datain of the line (hd_chip_send_bs); unbound, each
 * push decodes one picture into the caller's frame (a user trigger).
 */
#include <string.h>

#include "hdal_int.h"

static struct hd_dec_cfg dec_cfg[HD_VIDEODEC_PORTS];
static int dec_inited;

struct hd_dec_cfg *hd_dec_cfg(unsigned int out)
{
	return &dec_cfg[out < HD_VIDEODEC_PORTS ? out : 0];
}

static int dec_path(HD_PATH_ID path, unsigned int *out)
{
	enum hd_unit u;
	unsigned int dev, in;

	if (hd_path_split(path, &u, &dev, &in, out) < 0 || u != HD_UNIT_VIDEODEC)
		return -1;
	return 0;
}

HD_RESULT hd_videodec_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_VIDEODEC);
	if (r == HD_OK) {
		memset(dec_cfg, 0, sizeof(dec_cfg));
		dec_inited = 1;
	}
	return r == HD_ERR_INIT ? HD_ERR_NG : r;
}

HD_RESULT hd_videodec_uninit(VOID)
{
	dec_inited = 0;
	return hd_bind_uninit(HD_UNIT_VIDEODEC);
}

HD_RESULT hd_videodec_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	HD_RESULT r = hd_bind_open(HD_UNIT_VIDEODEC, in_id, out_id, p_path_id);
	unsigned int out;

	if (r == HD_OK && dec_path(*p_path_id, &out) == 0 && out != ~0u) {
		struct hd_dec_cfg *c = &dec_cfg[out];

		c->sub_ratio = 2;
		c->usr_fd = hd_chip_usr_fd(0x20, 0, 0, out);
		hd_chip_usr_queue(&c->usr_queue);
	}
	return r;
}

HD_RESULT hd_videodec_close(HD_PATH_ID path)
{
	unsigned int out;
	HD_RESULT r;

	r = hd_bind_close(path);
	if (r == HD_OK && dec_path(path, &out) == 0 && out != ~0u) {
		hd_chip_usr_close(dec_cfg[out].usr_fd, dec_cfg[out].usr_queue);
		memset(&dec_cfg[out], 0, sizeof(dec_cfg[out]));
	}
	return r;
}

HD_RESULT hd_videodec_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return hd_bind_bind(HD_UNIT_VIDEODEC, out_id, dest_in_id);
}

HD_RESULT hd_videodec_unbind(HD_OUT_ID out_id)
{
	return hd_bind_unbind(HD_UNIT_VIDEODEC, out_id);
}

static HD_RESULT check_config(HD_PATH_ID path)
{
	unsigned int out;
	const HD_VIDEODEC_MAXMEM *m;

	if (dec_path(path, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!dec_cfg[out].set)
		return HD_ERR_PARAM;
	m = &dec_cfg[out].path.max_mem;
	if (!m->dim.w || !m->dim.h || m->codec_type > HD_CODEC_TYPE_H265)
		return HD_ERR_PARAM;
	return HD_OK;
}

HD_RESULT hd_videodec_start_list(HD_PATH_ID *path_id, UINT num)
{
	UINT i;
	HD_RESULT r;

	if (!path_id)
		return HD_ERR_NULL_PTR;
	for (i = 0; i < num; i++)
		if ((r = check_config(path_id[i])) != HD_OK)
			return r;
	return hd_bind_start(HD_UNIT_VIDEODEC, path_id, num);
}

HD_RESULT hd_videodec_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_stop(HD_UNIT_VIDEODEC, path_id, num);
}

HD_RESULT hd_videodec_start(HD_PATH_ID path_id)
{
	return hd_videodec_start_list(&path_id, 1);
}

HD_RESULT hd_videodec_stop(HD_PATH_ID path_id)
{
	return hd_videodec_stop_list(&path_id, 1);
}

HD_RESULT hd_videodec_set(HD_PATH_ID path_id, HD_VIDEODEC_PARAM_ID id, VOID *p)
{
	unsigned int out;
	struct hd_dec_cfg *c;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (dec_path(path_id, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	c = &dec_cfg[out];
	switch (id) {
	case HD_VIDEODEC_PARAM_PATH_CONFIG: {
		HD_VIDEODEC_PATH_CONFIG *pc = p;

		c->path = *pc;
		if (!c->path.max_mem.max_ref_num || c->path.max_mem.max_ref_num > 16)
			c->path.max_mem.max_ref_num = 1;
		if (!c->codec_set)
			c->codec = c->path.max_mem.codec_type;
		c->set = 1;
		return HD_OK;
	}
	case HD_VIDEODEC_PARAM_IN: {
		HD_VIDEODEC_IN *in = p;

		if (in->codec_type > HD_CODEC_TYPE_H265)
			return HD_ERR_PARAM;
		c->codec = in->codec_type;
		c->codec_set = 1;
		return HD_OK;
	}
	case HD_VIDEODEC_PARAM_IN_DESC:
		return HD_OK;	/* the decoder finds SPS/PPS in the stream */
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

HD_RESULT hd_videodec_get(HD_PATH_ID path_id, HD_VIDEODEC_PARAM_ID id, VOID *p)
{
	unsigned int out;
	struct hd_dec_cfg *c;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (id == HD_VIDEODEC_PARAM_DEVCOUNT) {
		((HD_DEVCOUNT *)p)->max_dev_count = 1;
		return HD_OK;
	}
	if (id == HD_VIDEODEC_PARAM_SYSCAPS) {
		HD_VIDEODEC_SYSCAPS *s = p;
		unsigned int i;

		memset(s, 0, sizeof(*s));
		s->dev_id = HD_DAL_VIDEODEC(0);
		s->max_in_count = s->max_out_count = HD_VIDEODEC_PORTS;
		s->dev_caps = HD_CAPS_PATHCONFIG | HD_CAPS_LISTFUNC;
		for (i = 0; i < HD_VIDEODEC_MAX_IN; i++)
			s->in_caps[i] = HD_VIDEODEC_CAPS_JPEG | HD_VIDEODEC_CAPS_H264 | HD_VIDEODEC_CAPS_H265;
		for (i = 0; i < HD_VIDEODEC_MAX_OUT; i++)
			s->out_caps[i] = HD_VIDEO_CAPS_YUV420;
		s->max_dim.w = 5120;
		s->max_dim.h = 4096;
		return HD_OK;
	}
	if (dec_path(path_id, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	c = &dec_cfg[out];
	switch (id) {
	case HD_VIDEODEC_PARAM_PATH_CONFIG:
		*(HD_VIDEODEC_PATH_CONFIG *)p = c->path;
		return HD_OK;
	case HD_VIDEODEC_PARAM_IN:
		((HD_VIDEODEC_IN *)p)->codec_type = c->codec;
		return HD_OK;
	case HD_VIDEODEC_PARAM_STATUS:
		memset(p, 0, sizeof(HD_VIDEODEC_STATUS));
		return HD_OK;
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

/* bitstreams from user memory into bound decoders */
HD_RESULT hd_videodec_send_list(HD_VIDEODEC_SEND_LIST *list, UINT32 num, INT32 wait_ms)
{
	struct hd_chip_bs bs[64];
	HD_RESULT r;
	UINT32 i, j;
	int graph = -1;

	if (!list)
		return HD_ERR_NULL_PTR;
	if (num > 64)
		return HD_ERR_NOMEM;
	memset(bs, 0, num * sizeof(bs[0]));
	hd_bind_lock();
	for (i = 0; i < num; i++) {
		HD_VIDEODEC_USER_BS *u = &list[i].user_bs;
		unsigned int out;
		int gid;

		if (!list[i].path_id || !u->p_bs_buf || !u->bs_buf_size)
			continue;
		if (dec_path(list[i].path_id, &out) < 0 || out == ~0u) {
			hd_bind_unlock();
			return HD_ERR_PATH;
		}
		for (j = 0; j < i; j++)
			if (list[j].path_id == list[i].path_id) {
				hd_bind_unlock();
				return HD_ERR_NG;
			}
		if (hd_bind_dec_line(0, out, &bs[i].line_idx, &gid) < 0) {
			hd_bind_unlock();
			return HD_ERR_PATH;
		}
		if (graph >= 0 && gid != graph) {
			hd_bind_unlock();
			return HD_ERR_NG;	/* one call feeds one kernel graph */
		}
		graph = gid;
		bs[i].graph_id = gid;
		u->user_flag &= 3;
		if (dec_cfg[out].codec == HD_CODEC_TYPE_JPEG)
			u->user_flag |= 0x40000000;
		bs[i].buf = u->p_bs_buf;
		bs[i].len = u->bs_buf_size;
		bs[i].time_align = u->time_align;
		bs[i].time_diff = u->time_diff;
		bs[i].timestamp = u->timestamp;
		bs[i].user_flag = u->user_flag;
		bs[i].user_reserved = u->reserved[1];
	}
	hd_bind_unlock();
	if (graph < 0)
		return HD_ERR_NG;
	r = hd_chip_send_bs(bs, num, wait_ms);
	if (r == HD_OK)
		for (i = 0; i < num; i++) {
			list[i].user_bs.reserved[0] = bs[i].fail_jobs;
			list[i].user_bs.reserved[1] = bs[i].time_ofs;
		}
	return r;
}

HD_RESULT hd_videodec_push_in_buf(HD_PATH_ID path_id, HD_VIDEODEC_BS *in, HD_VIDEO_FRAME *out_frame,
				  INT32 wait_ms)
{
	unsigned int out;
	int line, gid;
	HD_RESULT r;

	if (!in)
		return HD_ERR_PARAM;
	if (dec_path(path_id, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	hd_bind_lock();
	r = hd_bind_dec_line(0, out, &line, &gid) == 0 ? HD_OK : HD_ERR_NOT_AVAIL;
	hd_bind_unlock();
	if (r == HD_OK) {
		HD_VIDEODEC_SEND_LIST l;
		void *va = hd_mem_map(0, in->phy_addr, in->size);

		if (!va)
			return HD_ERR_ALREADY_BIND;
		memset(&l, 0, sizeof(l));
		l.path_id = path_id;
		l.user_bs.p_bs_buf = va;
		l.user_bs.bs_buf_size = in->size;
		l.user_bs.time_align = HD_VIDEODEC_TIME_ALIGN_DISABLE;
		r = hd_videodec_send_list(&l, 1, wait_ms);
		hd_mem_unmap(va);
		return r;
	}
	if (!out_frame)
		return HD_ERR_NULL_PTR;
	return hd_chip_trigger_decode(out, in, out_frame, wait_ms);
}

HD_RESULT hd_videodec_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videodec_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f)
{
	return HD_ERR_NOT_SUPPORT;
}
