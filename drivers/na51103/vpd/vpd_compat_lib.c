// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd in AArch64: the AArch32 layouts for 32-bit callers, as segment
 * lists (vpd_compat_lib.h). No kernel services; tests/vpd_test.c builds
 * this on the host.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/ioctl.h>
#else
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#endif
#include "vpd_compat_lib.h"

#if NVT_ABI_64

#define SR(n)		{ VS_R, (n), NULL }
#define SU(n)		{ VS_U, (n), NULL }
#define SP(n)		{ VS_P, (n), NULL }
#define SQ(n)		{ VS_Q, (n), NULL }
#define SSUB(l, n)	{ VS_SUB, (n), (l) }
#define SBS		{ VS_BS, 1, NULL }
#define SEND		{ VS_END, 0, NULL }

/* ---- the interpreter ---- */

static unsigned int c_rd32(const void *p)
{
	unsigned int v;

	memcpy(&v, p, 4);
	return v;
}

static void c_wr32(void *p, unsigned int v)
{
	memcpy(p, &v, 4);
}

static unsigned long c_rdl(const void *p)
{
	unsigned long v;

	memcpy(&v, p, sizeof(v));
	return v;
}

static void c_wrl(void *p, unsigned long v)
{
	memcpy(p, &v, sizeof(v));
}

size_t vpd_seg_size(const struct vpd_seg *s, int w64)
{
	size_t n = 0;

	for (; s->k != VS_END; s++) {
		switch (s->k) {
		case VS_R:	n += s->n; break;
		case VS_U:	n += s->n * (w64 ? 8 : 4); break;
		case VS_P:	n += w64 ? s->n : 0; break;
		case VS_Q:	n += w64 ? 0 : s->n; break;
		case VS_SUB:	n += s->n * vpd_seg_size(s->sub, w64); break;
		case VS_BS:	n += w64 ? sizeof(vpd_dout_bs_t) : VPD32_BS; break;
		}
	}
	return n;
}

/*
 * The bitstream description: the AArch32 head (extra_va, extra_len,
 * ddr_id, bs_va, bs_pa, bs_len, bs2_va, bs2_pa, bs2_len, new_bs, codec,
 * bitstream_type, ref_frame, reserved, checksum, reserved: 16 words), the
 * same from timestamp (64) to motion_ratio (180), then priv and a word.
 */
static void bs_in(const unsigned char *s, vpd_dout_bs_t *d)
{
	d->extra_va = c_rd32(s + 0);
	d->extra_len = c_rd32(s + 4);
	d->ddr_id = c_rd32(s + 8);
	d->bs_va = c_rd32(s + 12);
	d->bs_pa = c_rd32(s + 16);
	d->bs_len = c_rd32(s + 20);
	d->bs2_va = c_rd32(s + 24);
	d->bs2_pa = c_rd32(s + 28);
	d->bs2_len = c_rd32(s + 32);
	d->new_bs = c_rd32(s + 36);
	d->codec = c_rd32(s + 40);
	d->bitstream_type = c_rd32(s + 44);
	d->ref_frame = c_rd32(s + 48);
	d->checksum = c_rd32(s + 56);
	memcpy(&d->timestamp, s + 64, offsetof(vpd_dout_bs_t, priv) - 64);
	d->priv = c_rd32(s + 184);
}

static void bs_out(const vpd_dout_bs_t *d, unsigned char *s)
{
	c_wr32(s + 0, (unsigned int)d->extra_va);
	c_wr32(s + 4, d->extra_len);
	c_wr32(s + 8, d->ddr_id);
	c_wr32(s + 12, (unsigned int)d->bs_va);
	c_wr32(s + 16, (unsigned int)(d->bs_pa & ~0xfUL));	/* v2.136 has the DDR id in [3:0] */
	c_wr32(s + 20, d->bs_len);
	c_wr32(s + 24, (unsigned int)d->bs2_va);
	c_wr32(s + 28, d->bs2_pa);
	c_wr32(s + 32, d->bs2_len);
	c_wr32(s + 36, d->new_bs);
	c_wr32(s + 40, d->codec);
	c_wr32(s + 44, d->bitstream_type);
	c_wr32(s + 48, d->ref_frame);
	c_wr32(s + 56, d->checksum);
	memcpy(s + 64, &d->timestamp, offsetof(vpd_dout_bs_t, priv) - 64);
	c_wr32(s + 184, (unsigned int)d->priv);
}

static void walk(const struct vpd_seg *s, const unsigned char **p32, unsigned char **p64, int in)
{
	unsigned int i;

	for (; s->k != VS_END; s++) {
		switch (s->k) {
		case VS_R:
			if (in)
				memcpy(*p64, *p32, s->n);
			else
				memcpy((void *)*p32, *p64, s->n);
			*p32 += s->n;
			*p64 += s->n;
			break;
		case VS_U:
			for (i = 0; i < s->n; i++) {
				if (in)
					c_wrl(*p64, c_rd32(*p32));
				else
					c_wr32((void *)*p32, (unsigned int)c_rdl(*p64));
				*p32 += 4;
				*p64 += 8;
			}
			break;
		case VS_P:
			*p64 += s->n;
			break;
		case VS_Q:
			*p32 += s->n;
			break;
		case VS_SUB:
			for (i = 0; i < s->n; i++)
				walk(s->sub, p32, p64, in);
			break;
		case VS_BS: {
			vpd_dout_bs_t b;

			if (in) {
				memset(&b, 0, sizeof(b));
				bs_in(*p32, &b);
				memcpy(*p64, &b, sizeof(b));
			} else {
				memcpy(&b, *p64, sizeof(b));
				bs_out(&b, (unsigned char *)*p32);
			}
			*p32 += VPD32_BS;
			*p64 += sizeof(b);
			break;
		}
		}
	}
}

void vpd_seg_in(const struct vpd_seg *s, const void *s32, void *n64)
{
	const unsigned char *a = s32;
	unsigned char *b = n64;

	walk(s, &a, &b, 1);
}

void vpd_seg_out(const struct vpd_seg *s, const void *n64, void *s32)
{
	const unsigned char *a = s32;
	unsigned char *b = (unsigned char *)n64;

	walk(s, &a, &b, 0);
}

/* ---- the structures ---- */

/* usr_buffer_info_t (natural layout): 64 / 88 */
static const struct vpd_seg seg_buf[] = {
	SR(4), SP(4), SU(2), SR(8), SU(2), SR(4), SR(32), SP(4), SEND
};
/* usr_video_frame_info_t: alike (64) */
#define FRAME	SR(64)
/* vpd_channel_fd_t: 20 / 24 (entity_fd a long) */
const struct vpd_seg vpd_seg_chfd[] = { SR(8), SU(1), SR(8), SEND };
#define CHFD	SSUB(vpd_seg_chfd, 1)
/* h26x_param_set: 468 / 480 (usr_qp's address a long) */
/* rate control ends at 172; usr_qp at 176 (its address at 184) in the native layout */
const struct vpd_seg vpd_seg_h26x[] = { SR(172), SP(4), SR(4), SP(4), SU(1), SR(288), SEND };
#define H26X	SSUB(vpd_seg_h26x, 1)
#define BUF	SSUB(seg_buf, 1)

/* graphs */
const struct vpd_seg vpd_seg_graph[] = { SR(48), SU(3), SR(8), SQ(4), SEND };	/* 72 / 80 */
const struct vpd_seg vpd_seg_entity[] = { SR(512), SU(2), SR(12), SP(4), SEND };	/* 532 / 544 */
static const struct vpd_seg seg_get_fd[] = { SR(8), CHFD, SR(8), SQ(4), SEND };	/* 40 / 40 */
static const struct vpd_seg seg_query[] = { SR(4), SU(1), SP(4), SEND };		/* 8 / 16 */

/* system */
static const struct vpd_seg seg_ptr8[] = { SR(4), SP(4), SU(1), SEND };		/* send_log, qp ratio */
static const struct vpd_seg seg_lcd[] = { SR(188), SP(4), SU(1), SR(36), SP(4), SEND };	/* 228 / 240 */
static const struct vpd_seg seg_sys[] = { SR(5284), SSUB(seg_lcd, VPD_MAX_LCD_NUM), SR(1676), SEND };
const struct vpd_seg vpd_seg_sig[] = { SR(4), SP(4), SU(2), SR(52), SP(4), SEND };	/* 64 / 80 */
static const struct vpd_seg seg_pool[] = { SR(16), SU(1), SR(32), SEND };		/* 52 / 56 */
static const struct vpd_seg seg_mem[] = { SSUB(seg_pool, VPD_MAX_POOL_NUM), SU(32), SEND };
static const struct vpd_seg seg_flush[] = { SR(4), SP(4), SU(1), SR(4), SP(4), SEND };	/* 12 / 24 */
static const struct vpd_seg seg_va_info[] = { SU(2), SR(4), SP(4), SEND };		/* 12 / 24 */
static const struct vpd_seg seg_ts2[] = { SU(2), SEND };				/* 8 / 16 */

/* display */
static const struct vpd_seg seg_clr_win[] = { CHFD, SR(12), SU(1), SR(44), SEND };	/* 80 / 88 */
static const struct vpd_seg seg_draw[] = { SU(1), SR(8), SR(16), SQ(4), SEND };	/* 32 / 32 */

/* user triggers (packed) and their results */
static const struct vpd_seg seg_q_info[] = { SU(1), SQ(4), SEND };		/* 8 / 8 */
static const struct vpd_seg seg_q_status[] = { SR(24), SU(1), SR(12), SP(4), SEND };	/* 40 / 48 */
static const struct vpd_seg seg_t_cap[] = {
	SR(4), BUF, FRAME, SR(8), SR(12), SR(36), SR(16), SR(8), SU(2), SQ(4), SP(4), SEND
};
const struct vpd_seg vpd_seg_vpe[] = {
	SR(4), BUF, BUF, FRAME, FRAME, SR(32), SR(12), SR(20), SU(3), SR(20), SP(4), SQ(4), SP(4), SEND
};
static const struct vpd_seg seg_t_osg[] = { SR(4), BUF, FRAME, SR(4), SU(2), SEND };
static const struct vpd_seg seg_t_lcd[] = { SR(4), BUF, FRAME, SR(48), SR(4), SU(2), SEND };
static const struct vpd_seg seg_t_grab[] = { SR(4), BUF, SR(24), SU(2), SQ(4), SP(4), SEND };
static const struct vpd_seg seg_t_render[] = { SR(4), BUF, SR(20), SU(2), SR(4), SQ(4), SP(4), SEND };
static const struct vpd_seg seg_t_dec[] = { SR(4), SSUB(seg_buf, 6), FRAME, SU(2), SQ(4), SP(4), SEND };
static const struct vpd_seg seg_t_enc[] = {
	SR(4), BUF, BUF, FRAME, BUF, SR(16), H26X, SR(8), SU(2), SP(4), SEND
};
static const struct vpd_seg seg_r_cap[] = { SU(1), SR(20), SU(1), SR(12), SU(1), SQ(4), SEND };
static const struct vpd_seg seg_r_vpe[] = { SU(1), SR(12), SU(1), SR(4), SU(1), SQ(4), SEND };
static const struct vpd_seg seg_r_dec[] = {
	SU(1), SR(12), SR(32), SR(8), SU(2), SR(8), SU(1), SR(8), SQ(4), SP(4), SEND
};
static const struct vpd_seg seg_r_enc[] = { SU(1), SR(12), SU(1), SR(12), SU(1), SR(112), SQ(4), SEND };
static const struct vpd_seg seg_r_lcd[] = { SU(2), SR(16), SU(1), SQ(4), SEND };
static const struct vpd_seg seg_r_osg[] = { SU(1), SR(8), SU(1), SR(4), SU(1), SP(4), SEND };
static const struct vpd_seg seg_r_grab[] = { SU(1), SR(272), SU(1), SEND };
static const struct vpd_seg seg_r_render[] = { SU(1), SR(12), SU(1), SQ(4), SP(4), SEND };

/* bitstreams */
const struct vpd_seg vpd_seg_pollobj[] = { CHFD, SU(1), SR(32), SEND };		/* 56 / 64 */
const struct vpd_seg vpd_seg_bs[] = { SBS, SEND };				/* 192 / 200 */
const struct vpd_seg vpd_seg_dout[] = {						/* 256 / 280 */
	CHFD, SBS, SR(4), SU(1), SR(4), SU(1), SR(28), SP(4), SEND
};
const struct vpd_seg vpd_seg_mdout[] = { SR(224), SP(16), SSUB(vpd_seg_dout, 1), SEND };	/* 480 / 520 */
static const struct vpd_seg seg_vg_buf[] = { SR(12), BUF, FRAME, SR(104), SR(12), SEND };	/* 256 / 280 */

/*
 * The commands converted as one structure. The ones whose layout is alike
 * (or that take no structure) are not listed: they pass through.
 */
const struct vpd_compat_cmd vpd_compat_cmds[] = {
	{ VPD_REQUEST_KEYFRAME, 20, 0, vpd_seg_chfd },
	{ VPD_QUERY_GRAPH, 8, 0, seg_query },
	{ VPD_GET_FD, 40, 0, seg_get_fd },
	{ VPD_SEND_LOGMSG, 8, 0, seg_ptr8 },
	{ VPD_SET_ENC_QP_RATIO, 8, 0, seg_ptr8 },
	{ VPD_GET_PLATFORM_INFO, 8328, 0, seg_sys },
	{ VPD_UPDATE_PLATFORM_INFO, 8328, 0, seg_sys },
	{ VPD_GET_SIG_INFO, 64, 0, vpd_seg_sig },
	{ VPD_GET_TIMESTAMP2, 8, 0, seg_ts2 },
	{ VPD_SET_MEM_INIT, 6784, 0, seg_mem },
	{ VPD_GET_POOL_INFO, 52, 0, seg_pool },
	{ VPD_FLUSH, 12, 0, seg_flush },
	{ VPD_GET_USR_VA_INFO, 12, 0, seg_va_info },
	{ VPD_CLEAR_WINDOW, 80, 0, seg_clr_win },
	{ VPD_DRAW_LINE, 32, 0, seg_draw },
	{ VPD_GET_DRAW_LINE, 32, VPD_CC_OUT, seg_draw },
	{ VPD_GET_VG_BUFFER, 256, 0, seg_vg_buf },
	{ VPD_RELEASE_VG_BUFFER, 256, 0, seg_vg_buf },
	{ VPD_RELEASE_OUT_BUFFER, 256, 0, vpd_seg_dout },
	{ USR_PROC_CREATE_CB_QUEUE, 8, 0, seg_q_info },
	{ USR_PROC_DESTROY_CB_QUEUE, 8, 0, seg_q_info },
	{ USR_PROC_QUERY_STATUS, 40, 0, seg_q_status },
	{ USR_PROC_TRIGGER_VPE, 360, VPD_CC_VPE, vpd_seg_vpe },
	{ USR_PROC_PUSH_LIST_VPE, 360, VPD_CC_VPE, vpd_seg_vpe },
	{ USR_PROC_TRIGGER_DECODE, 464, 0, seg_t_dec },
	{ USR_PROC_TRIGGER_CAPTURE, 224, 0, seg_t_cap },
	{ USR_PROC_TRIGGER_OSG, 144, 0, seg_t_osg },
	{ USR_PROC_TRIGGER_LCD, 192, 0, seg_t_lcd },
	{ USR_PROC_TRIGGER_ADV_ENCODE, 760, 0, seg_t_enc },
	{ USR_PROC_TRIGGER_AU_GRAB, 104, 0, seg_t_grab },
	{ USR_PROC_TRIGGER_AU_RENDER, 104, 0, seg_t_render },
	{ USR_PROC_RECV_DATA_CAPTURE, 48, 0, seg_r_cap },
	{ USR_PROC_RECV_DATA_VPE, 32, 0, seg_r_vpe },
	{ USR_PROC_RECV_DATA_DEC, 88, 0, seg_r_dec },
	{ USR_PROC_RECV_DATA_ADV_ENC, 152, 0, seg_r_enc },
	{ USR_PROC_RECV_DATA_LCD, 32, 0, seg_r_lcd },
	{ USR_PROC_RECV_DATA_OSG, 24, 0, seg_r_osg },
	{ USR_PROC_RECV_DATA_AU_GRAB, 280, 0, seg_r_grab },
	{ USR_PROC_RECV_DATA_AU_RENDER, 24, 0, seg_r_render },
};
const unsigned int vpd_compat_ncmds = sizeof(vpd_compat_cmds) / sizeof(vpd_compat_cmds[0]);

unsigned int vpd_compat_cmd32(const struct vpd_compat_cmd *c)
{
	return _IOC(_IOC_DIR(c->cmd), _IOC_TYPE(c->cmd), _IOC_NR(c->cmd), c->size32);
}

const struct vpd_compat_cmd *vpd_compat_find(unsigned int cmd32)
{
	unsigned int i;

	for (i = 0; i < vpd_compat_ncmds; i++)
		if (vpd_compat_cmd32(&vpd_compat_cmds[i]) == cmd32)
			return &vpd_compat_cmds[i];
	return NULL;
}

/* the v2.132 build's commands (vpd_compat_lib.h) */
const struct vpd_compat_v2132 vpd_compat_v2132_cmds[] = {
	{ USR_PROC_TRIGGER_VPE, 352, 0, 2, { VPD32_VPE_BUFS } },
	{ USR_PROC_PUSH_LIST_VPE, 352, 0, 2, { VPD32_VPE_BUFS } },
	{ USR_PROC_TRIGGER_DECODE, 440, 0, 6, { VPD32_DEC_BUFS } },
	{ USR_PROC_TRIGGER_CAPTURE, 216, 0, 1, { VPD32_ONE_BUF } },
	{ USR_PROC_TRIGGER_AU_GRAB, 96, 0, 1, { VPD32_ONE_BUF } },
	{ USR_PROC_TRIGGER_AU_RENDER, 96, 0, 1, { VPD32_ONE_BUF } },
	{ USR_PROC_TRIGGER_ADV_ENCODE, VPD_V2132_ENC_SIZE, VPD_CV_ENC, 3, { VPD32_ENC_BUFS } },
	{ USR_PROC_TRIGGER_OSG, 144, VPD_CV_SAME, 1, { VPD32_ONE_BUF } },
	{ USR_PROC_TRIGGER_LCD, 192, VPD_CV_SAME, 1, { VPD32_ONE_BUF } },
	{ VPD_GET_VG_BUFFER, 248, 0, 1, { VPD32_VG_BUF } },
	{ VPD_RELEASE_VG_BUFFER, 248, 0, 1, { VPD32_VG_BUF } },
};
const unsigned int vpd_compat_v2132_ncmds = sizeof(vpd_compat_v2132_cmds) / sizeof(vpd_compat_v2132_cmds[0]);

unsigned int vpd_compat_v2132_cmd32(const struct vpd_compat_v2132 *x)
{
	return _IOC(_IOC_DIR(x->cmd), _IOC_TYPE(x->cmd), _IOC_NR(x->cmd), x->size);
}

const struct vpd_compat_v2132 *vpd_compat_find_v2132(unsigned int cmd32, int v2132)
{
	unsigned int i;

	for (i = 0; i < vpd_compat_v2132_ncmds; i++) {
		const struct vpd_compat_v2132 *x = &vpd_compat_v2132_cmds[i];

		if (vpd_compat_v2132_cmd32(x) == cmd32 && (v2132 || !(x->flags & VPD_CV_SAME)))
			return x;
	}
	return NULL;
}

const struct vpd_compat_cmd *vpd_compat_find_native(unsigned int cmd)
{
	unsigned int i;

	for (i = 0; i < vpd_compat_ncmds; i++)
		if (vpd_compat_cmds[i].cmd == cmd)
			return &vpd_compat_cmds[i];
	return NULL;
}

/* ---- graph descriptions ---- */

int vpd_compat_entity_size(unsigned int type)
{
	int n = vpd_entity_data_size(type);

	if (n < 0)
		return n;
	if (type == VPD_VPE_1_ENTITY_TYPE)
		return n - 4;		/* v2.136's one word more */
	if (type == VPD_H26X_ENC_ENTITY_TYPE)
		return n - (int)(sizeof(h26x_param_set) - 468);
	return n;
}

void vpd_compat_entity_in(unsigned int type, const void *d32, void *d64)
{
	int n32 = vpd_compat_entity_size(type);

	if (n32 <= 0)
		return;
	if (type == VPD_H26X_ENC_ENTITY_TYPE) {
		size_t at = offsetof(vpd_h26x_enc_entity_t, hdal_params);

		memcpy(d64, d32, at);
		vpd_seg_in(vpd_seg_h26x, (const char *)d32 + at, (char *)d64 + at);
		return;
	}
	memcpy(d64, d32, n32);		/* vpe: the extra word stays 0 */
}

#define GRAPH_MAX_ENTITIES	4096	/* as vpd_graph_check() in set_graph() */
#define GRAPH_MAX_LEN		0x1000000

#define REJ(w, a, v, l) do {						\
	if (err) {							\
		err->what = (w);					\
		err->at = (a);						\
		err->val = (v);						\
		err->lim = (l);						\
	}								\
	return -1;							\
} while (0)

/*
 * The AArch32 build's entity_ok() on an AArch32 entity at offs (named by
 * the word at where): its data size for the caller, or -1.
 */
static int entity32_ok(const unsigned char *a, unsigned int len32, unsigned int offs,
		       unsigned int where, struct vpd_compat_err *err)
{
	unsigned int type;
	int s32;

	if (offs < VPD32_GRAPH || (offs & 3) || offs > len32 ||
	    len32 - offs < VPD_ENTITY_HEAD_LEN + VPD32_ENTITY)
		REJ("entity offset outside the description", where, offs, len32);
	if (c_rd32(a + offs) != VPD_ENTITY_MAGIC_NUM)
		REJ("entity magic", offs, c_rd32(a + offs), VPD_ENTITY_MAGIC_NUM);
	type = c_rd32(a + offs + VPD_ENTITY_HEAD_LEN);
	s32 = vpd_compat_entity_size(type);
	if (s32 < 0 || type == VPD_NONE_ENTITY_TYPE)
		REJ("entity type", offs + VPD_ENTITY_HEAD_LEN, type, VPD_TOTAL_ENTITY_CNT);
	if (offs + VPD_ENTITY_HEAD_LEN + VPD32_ENTITY + (unsigned int)s32 > len32)
		REJ("entity data past the end", offs, offs + VPD_ENTITY_HEAD_LEN + VPD32_ENTITY + s32,
		    len32);
	return s32;
}

/*
 * The entity at offs (checked) at *at in b (when b), unchained; its native
 * offset goes to o64[offs / 4]. Both passes advance *at alike.
 */
static int put_entity(const unsigned char *a, unsigned int offs, unsigned int *o64,
		      unsigned char *b, unsigned int cap, unsigned int *at,
		      struct vpd_compat_err *err)
{
	unsigned int type = c_rd32(a + offs + VPD_ENTITY_HEAD_LEN);
	unsigned int n64 = VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + vpd_entity_data_size(type);
	const unsigned char *e32 = a + offs + VPD_ENTITY_HEAD_LEN;
	unsigned char *e64;

	if (b) {
		if (*at + n64 > cap)
			REJ("no room for the native description", offs, *at + n64, cap);
		e64 = b + *at + VPD_ENTITY_HEAD_LEN;
		c_wr32(b + *at, VPD_ENTITY_MAGIC_NUM);
		vpd_seg_in(vpd_seg_entity, e32, e64);
		vpd_compat_entity_in(type, e32 + VPD32_ENTITY, e64 + sizeof(vpd_entity_t));
	}
	o64[offs / 4] = *at;
	*at += n64;
	return 0;
}

int vpd_compat_graph(const void *g32, unsigned int len32, unsigned int *o64, void *g64,
		     unsigned int cap, unsigned int *len64, struct vpd_compat_err *err)
{
	const unsigned char *a = g32;
	unsigned char *b = g64;
	unsigned int offs, next, at, n = 0, steps = 0, prev = 0, prev32 = 0, l;

	if (len32 < VPD32_GRAPH)
		REJ("description shorter than its header", VPD32_GRAPH_LEN, len32, VPD32_GRAPH);
	if (c_rd32(a + VPD32_GRAPH_LEN) != len32)
		REJ("len is not the size copied", VPD32_GRAPH_LEN, c_rd32(a + VPD32_GRAPH_LEN), len32);
	if (len32 > GRAPH_MAX_LEN)
		REJ("len", VPD32_GRAPH_LEN, len32, GRAPH_MAX_LEN);
	memset(o64, 0, VPD_COMPAT_GRAPH_SCRATCH(len32));
	if (b) {
		if (cap < sizeof(vpd_graph_t))
			REJ("no room for the native description", 0, sizeof(vpd_graph_t), cap);
		memset(b, 0, cap);
		vpd_seg_in(vpd_seg_graph, a, b);
	}
	at = sizeof(vpd_graph_t);

	/* entities, in chain order (the chain moves forward) */
	for (offs = c_rd32(a + VPD32_GRAPH_ENTITY_OFFS); offs; offs = next) {
		unsigned int where = prev ? prev + 4 : VPD32_GRAPH_ENTITY_OFFS;
		unsigned int here = at;

		if (entity32_ok(a, len32, offs, where, err) < 0)
			return -1;
		if (++n > GRAPH_MAX_ENTITIES)
			REJ("more entities than vpd takes", offs, n, GRAPH_MAX_ENTITIES);
		next = c_rd32(a + offs + 4);
		if (next && next <= offs)
			REJ("entity chain does not move forward", offs + 4, next, offs);
		if (put_entity(a, offs, o64, b, cap, &at, err))
			return -1;
		if (b) {
			if (prev)
				c_wr32(b + o64[prev / 4] + 4, here);
			else
				((vpd_graph_t *)b)->entity_offs = here;
		}
		prev = offs;
	}

	/*
	 * lines, in chain order, their links remapped; a link may name an
	 * entity off the chain (the AArch32 check takes any entity): it is
	 * converted here, unchained, before the line
	 */
	prev = 0;
	for (offs = c_rd32(a + VPD32_GRAPH_LINE_OFFS); offs; offs = next) {
		unsigned int nr, where = prev32 ? prev32 + 4 : VPD32_GRAPH_LINE_OFFS;

		if (offs < VPD32_GRAPH || (offs & 3) || offs > len32 - VPD_LINE_HEAD_LEN)
			REJ("line offset outside the description", where, offs, len32);
		if (c_rd32(a + offs) != VPD_LINE_MAGIC_NUM)
			REJ("line magic", offs, c_rd32(a + offs), VPD_LINE_MAGIC_NUM);
		nr = c_rd32(a + offs + 12);
		if (nr > VPD_MAX_LINE_ENTITY_NUM)
			REJ("line link_nr", offs + 12, nr, VPD_MAX_LINE_ENTITY_NUM);
		if (offs + VPD_LINE_HEAD_LEN + nr * 8 > len32)
			REJ("line links past the end", offs + 12, offs + VPD_LINE_HEAD_LEN + nr * 8,
			    len32);
		for (l = 0; l < nr * 2; l++) {
			unsigned int w = offs + VPD_LINE_HEAD_LEN + l * 4, o = c_rd32(a + w);

			if (o < len32 && !(o & 3) && o64[o / 4])
				continue;	/* converted */
			if (entity32_ok(a, len32, o, w, err) < 0 ||
			    put_entity(a, o, o64, b, cap, &at, err))
				return -1;
		}
		next = c_rd32(a + offs + 4);
		if (next && next <= offs)
			REJ("line chain does not move forward", offs + 4, next, offs);
		if (++steps > 4096)
			REJ("more lines than vpd takes", offs, steps, 4096);
		if (b) {
			if (at + VPD_LINE_HEAD_LEN + nr * 8 > cap)
				REJ("no room for the native description", offs,
				    at + VPD_LINE_HEAD_LEN + nr * 8, cap);
			memcpy(b + at, a + offs, VPD_LINE_HEAD_LEN);
			c_wr32(b + at + 4, 0);
			for (l = 0; l < nr * 2; l++)
				c_wr32(b + at + VPD_LINE_HEAD_LEN + l * 4,
				       o64[c_rd32(a + offs + VPD_LINE_HEAD_LEN + l * 4) / 4]);
			if (prev)
				c_wr32(b + prev + 4, at);
			else
				((vpd_graph_t *)b)->line_offs = at;
		}
		prev = at;
		prev32 = offs;
		at += VPD_LINE_HEAD_LEN + nr * 8;
	}
	if (b) {
		if (at > cap)
			REJ("no room for the native description", 0, at, cap);
		((vpd_graph_t *)b)->len = at;
	}
	*len64 = at;
	return 0;
}

#undef REJ

/* ---- datain entries ---- */

void vpd_compat_din_in(const void *e32, int v2132, vpd_multi_din_v2132_t *n)
{
	const unsigned char *e = e32;
	vpd_put_copy_din_v2132_t *d = &n->din;
	unsigned int b = 84;	/* din_buf in the AArch32 entry */

	memset(n, 0, sizeof(*n));
	memcpy(n->user_private, e, 48);
	vpd_seg_in(vpd_seg_chfd, e + 48, &d->channel_fd);
	d->bs_len = c_rd32(e + 68);
	d->bs_buf = c_rd32(e + 72);
	d->time_align_by_user = c_rd32(e + 76);
	d->timeout_ms = (int)c_rd32(e + 80);
	d->din_buf.va = c_rd32(e + b);
	d->din_buf.pa = c_rd32(e + b + 4);
	d->din_buf.size = c_rd32(e + b + 8);
	if (!v2132)
		b += 16;	/* va2, pa2, size2, total: filled by vpd, not passed */
	d->din_buf.used_size = c_rd32(e + b + 12);
	d->din_buf.user_flag = c_rd32(e + b + 16);
	d->din_buf.fail_job_count = c_rd32(e + b + 20);
	d->din_buf.reserved = c_rd32(e + b + 24);
	d->din_buf.time_ofs = c_rd32(e + b + 28);
	memcpy(&d->din_buf.timestamp, e + b + 32, 8);
	memcpy(&d->din_buf.ap_timestamp, e + b + 40, 8);
	d->din_buf.priv = c_rd32(e + b + 48);
	memcpy(d->reserved, e + b + 52, sizeof(d->reserved));
}

void vpd_compat_din_out(const vpd_multi_din_v2132_t *n, int v2132, void *e32)
{
	unsigned char *e = e32;

	c_wr32(e + (v2132 ? 104 : 120), n->din.din_buf.fail_job_count);
	c_wr32(e + (v2132 ? 112 : 128), n->din.din_buf.time_ofs);
}

/* ---- pulled bitstreams ---- */

/*
 * AArch32: channel_fd 0, reserved1[7] 20, bs[184] 48, ddr_id 232, bs_pa
 * 236, bs_len 240, bs2_pa 244, bs2_len 248, timeout_ms 252, reserved2[2]
 * 256, dout 264.
 */
void vpd_compat_pull_in(const void *p32, vpd_pull_t *n)
{
	const unsigned char *p = p32;

	memset(n, 0, sizeof(*n));
	vpd_seg_in(vpd_seg_chfd, p, &n->channel_fd);
	memcpy(n->reserved1, p + 20, 28);
	n->timeout_ms = (int)c_rd32(p + 252);
	vpd_seg_in(vpd_seg_dout, p + 264, &n->dout);
}

void vpd_compat_pull_out(const vpd_pull_t *n, void *p32)
{
	unsigned char *p = p32;
	unsigned char bs32[VPD32_BS];
	vpd_dout_bs_t bs;

	vpd_seg_out(vpd_seg_chfd, &n->channel_fd, p);
	memset(&bs, 0, sizeof(bs));
	memcpy(&bs, n->bs, sizeof(n->bs));
	memset(bs32, 0, sizeof(bs32));
	vpd_seg_out(vpd_seg_bs, &bs, bs32);
	memcpy(p + 48, bs32, 184);
	c_wr32(p + 232, n->ddr_id);
	c_wr32(p + 236, (unsigned int)n->bs_pa);
	c_wr32(p + 240, n->bs_len);
	/* a wrapped bitstream's rest: the native pull keeps it in bs for a converted call */
	c_wr32(p + 244, bs.bs2_pa);
	c_wr32(p + 248, bs.bs2_len);
	c_wr32(p + 252, (unsigned int)n->timeout_ms);
	vpd_seg_out(vpd_seg_dout, &n->dout, p + 264);
}

void vpd_compat_pull_from_v2132(const void *o, void *p32)
{
	memset(p32, 0, VPD32_PULL);
	memcpy(p32, o, VPD32_CHFD);
	memcpy((unsigned char *)p32 + 252, (const unsigned char *)o + 220, 4);
}

void vpd_compat_pull_to_v2132(const void *p32, void *o)
{
	const unsigned char *p = p32;
	unsigned char *d = o, bs32[VPD32_BS];
	unsigned int k[42];

	memset(d, 0, VPD_V2132_PULL_SIZE);
	memcpy(d, p, VPD32_CHFD);
	memset(bs32, 0, sizeof(bs32));
	memcpy(bs32, p + 48, 184);		/* up to motion_ratio */
	vpd_bs_to_v2132(k, bs32);
	memcpy(d + 48, k, 160);
	memcpy(d + 208, p + 232, 12);		/* ddr_id, bs_pa, bs_len */
	memcpy(d + 220, p + 252, 4);		/* timeout_ms */
	vpd_dout_to_v2132(d + 224, p + 264);
}

#undef SR
#undef SU
#undef SP
#undef SQ
#undef SSUB
#undef SBS
#undef SEND
#undef FRAME
#undef CHFD
#undef H26X
#undef BUF
#endif /* NVT_ABI_64 */
