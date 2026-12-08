// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51068: the kernel interface of the NT98321 / NT98323 HDAL modules.
 *
 * NA51068 runs the same HDAL generation as NA51103: the same devices, graph
 * descriptions, entity types, pool types and most ioctls. The chip layer's
 * sources are NA51103's (src/na51103, built here through one-line
 * wrappers); they fill NA51103's structures (kapi.h), and every kernel call
 * they make goes through hd_chip_ioctl(). Here that call speaks NA51068's
 * ABI (kapi68.h): where a structure is laid out otherwise it is converted
 * on the way in and back on the way out, where only the ioctl number
 * differs it is renumbered, and an NA51103 ioctl NA51068 has not is
 * refused (ENOTTY) before it reaches a kernel that might take the number
 * for something else. Everything else goes through as it is.
 *
 * What differs (the vendor vpd v2.67 of the boards, open_vpd in front of
 * NA51103's driver in opennovatek drivers/na51068):
 *  - the em fd encoding: chip [19:16], engine [15:8], minor [7:0]
 *    (hdal_chip.h; the shared sources build fds with EM_FD());
 *  - the user triggers, VG buffers and datain entries: 60-byte buffer
 *    descriptions, 40-byte picture descriptions (no buffer size, no
 *    decoder output modes), no side information, other result layouts;
 *  - graph entity data: decoder 44 bytes, datain 24, vpe 264;
 *  - the platform information (12816 bytes: the capture and display part
 *    as NA51103's, other audio entries) and the QP tables (120 bytes);
 *  - the pools: 32-byte entries with one shared pool, no DDR table (the
 *    HDAL memory is /dev/nvtmem0's, 64-byte answer);
 *  - ms's alloc / free (no owner name), VPD_CLEAR_ALL_BLK's number,
 *    the decoder's HW spec (144 bytes), nvtmem's mapping types.
 */
#include <errno.h>
#include <pthread.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"
#include "kapi68.h"

#define VPD_ABI_NA51068		68

int nvt_vpd_abi_detect(void)
{
	g_nvt.vpd_abi = VPD_ABI_NA51068;
	return g_nvt.vpd_abi;
}

const char *nvt_vpd_abi_name(void)
{
	return "na51068";
}

int nvt_vpd_ioctl(unsigned long cmd, void *arg, size_t dump_len)
{
	return hd_chip_ioctl(g_nvt.vpd_fd, cmd, arg, dump_len);
}

/* ---- buffer and picture descriptions ---- */

/* (any alignment: they sit unaligned in packed structures) */
static void buf_to68(const void *src, void *dst)
{
	usr_buf_t s;
	k68_buf_t d;

	memcpy(&s, src, sizeof(s));
	memset(&d, 0, sizeof(d));
	d.ddr_id = s.ddr_id;
	d.addr_pa = (uint32_t)s.addr_pa;
	d.addr_va = (uint32_t)s.addr_va;
	d.size = s.size;
	d.addr_pa2 = (uint32_t)s.addr_pa2;
	d.addr_va2 = (uint32_t)s.addr_va2;
	d.size2 = s.size2;
	memcpy(d.pool_name, s.pool_name, sizeof(d.pool_name));
	memcpy(dst, &d, sizeof(d));
}

static void buf_from68(const void *src, void *dst)
{
	k68_buf_t s;
	usr_buf_t d;

	memcpy(&s, src, sizeof(s));
	memcpy(&d, dst, sizeof(d));
	d.ddr_id = s.ddr_id;
	d.addr_pa = s.addr_pa;
	d.addr_va = s.addr_va;
	d.size = s.size;
	d.addr_pa2 = s.addr_pa2;
	d.addr_va2 = s.addr_va2;
	d.size2 = s.size2;
	memcpy(d.pool_name, s.pool_name, sizeof(d.pool_name));
	memcpy(dst, &d, sizeof(d));
}

static void frame_to68(const void *src, void *dst)
{
	usr_frame_info_t s;
	k68_frame_t d;

	memcpy(&s, src, sizeof(s));
	memset(&d, 0, sizeof(d));
	d.type = s.type;
	d.w = s.w;
	d.h = s.h;
	d.poc_info = s.poc_info;
	d.src_fmt = s.src_fmt;
	d.timestamp = s.timestamp;
	d.sub_yuv_ratio = s.sub_yuv_ratio;
	d.pathid = s.pathid;
	memcpy(dst, &d, sizeof(d));
}

/* NA51068 says no buffer size: the picture's */
static void frame_from68(const void *src, void *dst)
{
	k68_frame_t s;
	usr_frame_info_t d;

	memcpy(&s, src, sizeof(s));
	memcpy(&d, dst, sizeof(d));
	d.type = s.type;
	d.w = s.w;
	d.h = s.h;
	d.bg_w = s.w;
	d.bg_h = s.h;
	d.poc_info = s.poc_info;
	d.src_fmt = s.src_fmt;
	d.timestamp = s.timestamp;
	d.sub_yuv_ratio = s.sub_yuv_ratio;
	d.pathid = s.pathid;
	memcpy(dst, &d, sizeof(d));
}

static uint32_t rd32(const unsigned char *p)
{
	uint32_t v;

	memcpy(&v, p, 4);
	return v;
}

static void wr32(unsigned char *p, uint32_t v)
{
	memcpy(p, &v, 4);
}

/* ---- graphs: entity data re-laid ---- */

static unsigned int data_size68(unsigned int type, unsigned int size)
{
	switch (type) {
	case VPD_DEC_ENTITY: return size >= 52 ? K68_DEC_DATA_SIZE : size;
	case VPD_DIN_ENTITY: return size >= 40 ? K68_DIN_DATA_SIZE : size;
	case VPD_VPE_1_ENTITY: return size >= 268 ? K68_VPE_DATA_SIZE : size;
	case VPD_MJPEG_ENTITY: return size >= VPD_MJPEG_DATA_SIZE ? K68_MJPEG_DATA_SIZE : size;
	case VPD_H26X_ENTITY: return size >= VPD_H26X_DATA_SIZE ? K68_H26X_DATA_SIZE : size;
	default: return size;
	}
}

/* the H.26x parameter set: NA51103's rate control block 16 bytes longer */
static void h26x_set_to68(const unsigned char *s, unsigned char *d)
{
	memcpy(d, s, K68_H26X_RC_OFF + K68_H26X_RC_SIZE);
	memcpy(d + K68_H26X_RC_OFF + K68_H26X_RC_SIZE, s + K68_H26X_RC_OFF + K68_H26X_RC_SIZE + 16,
	       K68_H26X_SET_SIZE - K68_H26X_RC_OFF - K68_H26X_RC_SIZE);
}

/*
 * The MJPEG entity: NA51103's {pch, src_fmt, bg, rect, rc {vbr_mode,
 * quality, min, max, bitrate, rate base, rate incr}, rotate, restart};
 * NA51068's rate control {mode, source rate, fps ratio, quality, bitrate,
 * bitrate max}: mode 0 and ratio 30/30 as the vendor library sends them,
 * the source rate the output's
 */
static void mjpeg_to68(const unsigned char *s, unsigned char *d)
{
	uint32_t fri = rd32(s + 56) ? rd32(s + 56) : 1;

	memcpy(d, s, 32);
	wr32(d + 32, 0);
	wr32(d + 36, rd32(s + 52) / fri);
	wr32(d + 40, 0x001e001e);
	wr32(d + 44, rd32(s + 36));
	wr32(d + 48, rd32(s + 48));
	wr32(d + 52, rd32(s + 48));
	wr32(d + 56, rd32(s + 60));
	wr32(d + 60, rd32(s + 64));
}

static void data_to68(unsigned int type, const unsigned char *s, unsigned int size, unsigned char *d)
{
	if (type == VPD_H26X_ENTITY && size >= VPD_H26X_DATA_SIZE) {
		memcpy(d, s, 0x108);
		h26x_set_to68(s + 0x108, d + 0x108);
		return;
	}
	if (type == VPD_MJPEG_ENTITY && size >= VPD_MJPEG_DATA_SIZE) {
		mjpeg_to68(s, d);
		return;
	}
	if (type == VPD_DIN_ENTITY && size >= 40) {
		/* pch, fmt, buf_dim; not dim; attr_vch, is_audio; not the side information */
		memcpy(d, s, 16);
		memcpy(d + 16, s + 24, 8);
		return;
	}
	/* the decoder and the vpe: NA51103's has words more at its end */
	memcpy(d, s, data_size68(type, size));
}

#define ENT_HEAD	8	/* "ENTY", the next record's offset */
#define MAX_ENT		1024

/*
 * A VPD_SET_GRAPH description in NA51103's layout (the graph builder's)
 * into NA51068's: the header, the entity records in order with their data
 * re-laid, then the line records shifted, every record offset in them and
 * in the header mapped. The kernel writes the graph id back into the
 * header, which goes back to the caller's.
 */
static int set_graph68(int fd, unsigned long cmd, unsigned char *in, size_t dump_len)
{
	vpd_graph_t h;
	unsigned int *from, *to, n = 0, o, ent_end = 0, out_len, i;
	unsigned char *out;
	size_t cap;
	int r, err;

	memcpy(&h, in, sizeof(h));
	if (!h.entity_nr || !h.entity_offs || h.len < (int)sizeof(h))
		return hd_sys_ioctl(fd, cmd, in, dump_len);
	cap = (size_t)(h.buf_size > h.len ? h.buf_size : h.len);
	out = calloc(1, cap);
	from = malloc(2 * MAX_ENT * sizeof(*from));
	if (!out || !from) {
		free(out);
		free(from);
		errno = ENOMEM;
		return -1;
	}
	to = from + MAX_ENT;
	memcpy(out, in, sizeof(h));
	out_len = sizeof(h);
	/* the entities, in buffer order */
	for (o = h.entity_offs; o && n < MAX_ENT && o + ENT_HEAD + sizeof(vpd_entity_t) <= (unsigned int)h.len; n++) {
		const vpd_entity_t *e = (const vpd_entity_t *)(in + o + ENT_HEAD);
		unsigned int next = rd32(in + o + 4);
		unsigned int end = next ? next : (h.line_offs ? (unsigned int)h.line_offs : (unsigned int)h.len);
		unsigned int size = end - o - ENT_HEAD - sizeof(vpd_entity_t), size68;

		if (end <= o || end > (unsigned int)h.len)
			break;
		size68 = data_size68(e->type, size);
		from[n] = o;
		to[n] = out_len;
		memcpy(out + out_len, in + o, ENT_HEAD + sizeof(vpd_entity_t));
		data_to68(e->type, in + o + ENT_HEAD + sizeof(vpd_entity_t), size,
			  out + out_len + ENT_HEAD + sizeof(vpd_entity_t));
		out_len += ENT_HEAD + sizeof(vpd_entity_t) + size68;
		ent_end = end;
		o = next;
	}
	/* entity links and data pointers */
	for (i = 0; i < n; i++) {
		vpd_entity_t e;
		unsigned int next = i + 1 < n ? to[i + 1] : 0;

		wr32(out + to[i] + 4, next);
		memcpy(&e, out + to[i] + ENT_HEAD, sizeof(e));
		e.e = (kulong)(uintptr_t)(out + to[i] + ENT_HEAD + sizeof(vpd_entity_t));
		memcpy(out + to[i] + ENT_HEAD, &e, sizeof(e));
	}
	/* the line records after them, their entity offsets mapped */
	if (h.line_offs && (unsigned int)h.line_offs >= ent_end && (unsigned int)h.len > ent_end) {
		unsigned int shift_out = out_len, lo = h.line_offs;

		memcpy(out + out_len, in + ent_end, h.len - ent_end);
		out_len += h.len - ent_end;
		for (o = lo; o && o + 16 <= (unsigned int)h.len;) {
			unsigned char *rec = out + shift_out + (o - ent_end);
			unsigned int next = rd32(rec + 4), nl = rd32(rec + 12), k, j;

			if (rd32(rec) != VPD_LINE_MAGIC)
				break;
			for (k = 0; k < 2 * nl && o + 16 + 4 * k + 4 <= (unsigned int)h.len; k++) {
				unsigned int v = rd32(rec + 16 + 4 * k);

				for (j = 0; j < n; j++)
					if (from[j] == v)
						wr32(rec + 16 + 4 * k, to[j]);
			}
			wr32(rec + 4, next ? next - ent_end + shift_out : 0);
			if (!next || next <= o)
				break;
			o = next;
		}
		h.line_offs = h.line_offs - ent_end + shift_out;
	}
	h.len = HD_ALIGN_UP(out_len, 8);
	h.entity_offs = n ? to[0] : 0;
	memcpy(out, &h, sizeof(h));
	r = hd_sys_ioctl(fd, cmd, out, h.len);
	err = errno;
	if (r >= 0) {
		vpd_graph_t back;

		/* what the kernel wrote into the header (the graph id), the caller's layout kept */
		memcpy(&back, out, sizeof(back));
		memcpy(&h, in, sizeof(h));
		h.id = back.id;
		h.valid = back.valid;
		h.group = back.group;
		h.gs_priv = back.gs_priv;
		h.entity_priv = back.entity_priv;
		memcpy(in, &h, sizeof(h));
	}
	free(from);
	free(out);
	errno = err;
	return r;
}

/*
 * VPD_UPDATE_ENTITY_SETTING (a running line's vpe after a crop change):
 * NA51068's header has the graph id before the channel (NA51103's after
 * it), the channel's em fd and verifier left 0 (as NA51068's library), and
 * the entity data its own size
 */
static int update_entity68(int fd, unsigned long cmd, const unsigned char *s, size_t dump_len)
{
	vpd_update_entity_t h;
	unsigned char *d;
	unsigned int size, size68;
	uint32_t w[6];
	int r, err;

	memcpy(&h, s, sizeof(h));
	if (h.len < (int)sizeof(h) || h.entity_offs < sizeof(h) || h.entity_offs > (unsigned int)h.len)
		return hd_sys_ioctl(fd, cmd, (void *)s, dump_len);
	size = h.len - h.entity_offs;
	size68 = data_size68(h.entity.type, size);
	d = calloc(1, sizeof(h) + size);
	if (!d) {
		errno = ENOMEM;
		return -1;
	}
	memcpy(d, &h, sizeof(h));
	/* the 24 bytes from the channel on: the graph id, then line index and graph id of the channel */
	memset(w, 0, sizeof(w));
	w[0] = (uint32_t)h.id;
	w[1] = (uint32_t)h.channel_fd.line_idx;
	w[2] = (uint32_t)h.channel_fd.id;
	memcpy(d + offsetof(vpd_update_entity_t, channel_fd), w, sizeof(w));
	data_to68(h.entity.type, s + h.entity_offs, size, d + sizeof(h));
	wr32(d + offsetof(vpd_update_entity_t, entity_offs), sizeof(h));
	wr32(d + offsetof(vpd_update_entity_t, len), sizeof(h) + size68);
	r = hd_sys_ioctl(fd, cmd, d, sizeof(h) + size68);
	err = errno;
	free(d);
	errno = err;
	return r;
}

static int clear_win68(int fd, unsigned long cmd, const vpd_clr_win_t *s)
{
	k68_clr_win_t d;

	memset(&d, 0, sizeof(d));
	d.in_width = s->in_width;
	d.in_height = s->in_height;
	d.in_fmt = s->in_fmt;
	d.in_buf = (uint32_t)s->in_buf;
	d.lcd_vch = s->lcd_vch;
	d.out_x = s->out_x;
	d.out_y = s->out_y;
	d.out_w = s->out_w;
	d.out_h = s->out_h;
	d.mode = s->mode;
	memcpy(d.channel_fd, &s->channel_fd, sizeof(d.channel_fd));
	return hd_sys_ioctl(fd, cmd, &d, 0);
}

/* ---- the platform information ---- */

static unsigned char sys68[K68_SYS_INFO_SIZE];	/* the last one read: what an update writes back */
#define SYS103_TAIL_OFF		(sizeof(vpd_sys_info_t) - K68_SYS_INFO_TAIL)

/*
 * NA51068's audio entries (84 bytes) are not NA51103's: the shared audio
 * code finds none (word 0 id 0x3ff: unused) until they are mapped.
 */
static void sys_from68(const unsigned char *s, vpd_sys_info_t *d)
{
	unsigned char *b = (unsigned char *)d;
	unsigned int i;

	memset(d, 0, sizeof(*d));
	memcpy(b, s, K68_SYS_INFO_SHARED);
	for (i = 0; i < VPD_AU_ENTRIES; i++) {
		wr32(d->rest + VPD_AU_GRAB_OFF + i * VPD_AU_GRAB_SIZE, 0x3ff);
		wr32(d->rest + VPD_AU_RENDER_OFF + i * VPD_AU_RENDER_SIZE, 0x3ff);
	}
	memcpy(b + SYS103_TAIL_OFF, s + K68_SYS_INFO_TAIL_OFF, K68_SYS_INFO_TAIL);
}

const unsigned char *k68_sys_info(void)
{
	return sys68;
}

static int sys_info68(int fd, unsigned long cmd, vpd_sys_info_t *info)
{
	int r;

	if (cmd == VPD_GET_PLATFORM_INFO) {
		r = hd_sys_ioctl(fd, K68_VPD_GET_PLATFORM_INFO, sys68, 0);
		if (r >= 0)
			sys_from68(sys68, info);
		return r;
	}
	/* an update: what was read, with the shared parts as the caller has them */
	memcpy(sys68, info, K68_SYS_INFO_SHARED);
	memcpy(sys68 + K68_SYS_INFO_TAIL_OFF, (unsigned char *)info + SYS103_TAIL_OFF, K68_SYS_INFO_TAIL);
	return hd_sys_ioctl(fd, K68_VPD_UPDATE_PLATFORM_INFO, sys68, 0);
}

/* the QP tables: JPEG's 20 entries, the last repeated to NA51103's 100 */
static int spec_info68(int fd, vpd_sys_spec_info_t *d)
{
	unsigned char s[K68_SPEC_SIZE];
	unsigned int i;
	int r = hd_sys_ioctl(fd, K68_VPD_GET_SYS_SPEC_INFO, s, 0);

	if (r < 0)
		return r;
	memset(d, 0, sizeof(*d));
	memcpy(d->data, s, K68_SPEC_SIZE);
	for (i = 20; i < 100; i++)
		memcpy(d->data + 80 + 2 * i, s + 80 + 2 * 19, 2);
	return r;
}

/* ---- pools ---- */

static void pool_to68(const vpd_pool_size_info_t *s, k68_pool_info_t *d)
{
	memset(d, 0, sizeof(*d));
	d->ddr_id = s->ddr_id;
	d->type = s->type;
	d->size = s->size;
	d->start_addr = (uint32_t)s->start_addr;
	d->blk_size = s->blk_size;
	d->blk_cnt = s->blk_cnt;
	d->shared_pool = s->size ? s->shared_pool[0] : 0;
	d->add_to_ms = s->add_to_ms;
}

static int mem_init68(int fd, const vpd_mem_init_t *mi)
{
	k68_pool_info_t *p = calloc(K68_MAX_POOL_NUM, sizeof(*p));
	unsigned int i;
	int r, err;

	if (!p) {
		errno = ENOMEM;
		return -1;
	}
	for (i = 0; i < K68_MAX_POOL_NUM && i < VPD_MAX_POOL_NUM; i++)
		pool_to68(&mi->pool_info[i], &p[i]);
	r = hd_sys_ioctl(fd, K68_VPD_SET_MEM_INIT, p, 0);
	err = errno;
	free(p);
	errno = err;
	return r;
}

static int pool_info68(int fd, vpd_pool_size_info_t *q)
{
	k68_pool_info_t p;
	unsigned int k;
	int r;

	pool_to68(q, &p);
	r = hd_sys_ioctl(fd, K68_VPD_GET_POOL_INFO, &p, 0);
	if (r < 0)
		return r;
	q->size = p.size;
	q->start_addr = p.start_addr;
	q->blk_size = p.blk_size;
	q->blk_cnt = p.blk_cnt;
	q->shared_pool[0] = p.shared_pool;
	for (k = 1; k < ARRAY_SIZE(q->shared_pool); k++)
		q->shared_pool[k] = VPD_POOL_END;
	q->add_to_ms = p.add_to_ms;
	return r;
}

/* the HDAL memory per DDR, NA51068's answer in NA51103's layout */
static int hdal_base68(int fd, struct nvtmem_hdal_base *d)
{
	k68_hdal_base_t s;
	unsigned int i;
	int r;

	memset(&s, 0, sizeof(s));
	r = hd_sys_ioctl(fd, K68_NVTMEM_GET_DTS_HDAL_BASE, &s, 0);
	if (r < 0)
		return r;
	memset(d, 0, sizeof(*d));
	for (i = 0; i < 8; i++) {
		d->ddr_id[i] = i;
		d->base[i] = s.base[i];
		d->size[i] = s.size[i];
	}
	return r;
}

/*
 * VPD_GET_HDAL_DDR_INFO (NA51103 only): the HDAL memory of each DDR as
 * {id, start, end, size}, from /dev/nvtmem0 here
 */
static int ddr_info68(kulong *w)
{
	struct nvtmem_hdal_base b;
	unsigned int i;
	int fd = hd_sys_open("/dev/nvtmem0", O_RDWR), r;

	if (fd < 0)
		return -1;
	r = hdal_base68(fd, &b);
	hd_sys_close(fd);
	if (r < 0)
		return r;
	memset(w, 0, sizeof(kulong) * 32);
	for (i = 0; i < 8; i++) {
		if (!b.size[i])
			continue;
		w[i * 4 + 0] = i;
		w[i * 4 + 1] = b.base[i];
		w[i * 4 + 2] = b.base[i] + b.size[i];
		w[i * 4 + 3] = b.size[i];
	}
	return 0;
}

/* NVTMEM_ALLOC_TYPE: NA51103's flags to NA51068's types */
static int alloc_type68(int fd, unsigned long cmd, const uintptr_t *flags)
{
	unsigned int t = (*flags & NVTMEM_ALLOC_CACHEABLE) ? K68_NVTMEM_CACHED : K68_NVTMEM_WC;

	return hd_sys_ioctl(fd, cmd, &t, 0);
}

/* the decoder's HW spec: NA51068's codec blocks are two words shorter */
static int vdec_spec68(int fd, unsigned char *d)
{
	unsigned char s[0x90];
	int r;

	memset(s, 0, sizeof(s));
	r = hd_sys_ioctl(fd, K68_VDODEC_GET_HW_SPEC_INFO, s, 0);
	if (r < 0)
		return r;
	memset(d, 0, 0xa0);
	memcpy(d, s, 0x34);		/* H.264 */
	memcpy(d + 0x3c, s + 0x34, 0x34);	/* H.265 */
	memcpy(d + 0x78, s + 0x68, 0x28);	/* the bitstream alignment, JPEG */
	return r;
}

/* ---- datain ---- */

static int put_din68(int fd, unsigned long cmd, vpd_put_copy_multi_bs_t *h)
{
	vpd_multi_din_t *s = (vpd_multi_din_t *)(uintptr_t)h->multi_bs;
	vpd_put_copy_multi_bs_t h68 = *h;
	k68_multi_din_t *d;
	int i, r, err;

	if (h->nr_bs <= 0 || !s)
		return hd_sys_ioctl(fd, cmd, h, 0);
	d = calloc(h->nr_bs, sizeof(*d));
	if (!d) {
		errno = ENOMEM;
		return -1;
	}
	for (i = 0; i < h->nr_bs; i++) {
		uint32_t res[3];

		memcpy(d[i].user_private, s[i].lib_private, sizeof(d[i].user_private));
		memcpy(d[i].din.channel_fd, &s[i].din.channel_fd, sizeof(d[i].din.channel_fd));
		d[i].din.bs_len = s[i].din.bs_len;
		d[i].din.bs_buf = (uint32_t)s[i].din.bs_buf;
		d[i].din.time_align_by_user = s[i].din.time_align_by_user;
		d[i].din.timeout_ms = s[i].din.timeout_ms;
		/* the user's time stamp and flags (words 0..2 of NA51103's reserved) */
		memcpy(res, s[i].din.reserved, sizeof(res));
		d[i].din.ap_timestamp[0] = res[0];
		d[i].din.ap_timestamp[1] = res[1];
		d[i].din.user_flag = res[2];
	}
	h68.multi_bs = (kulong)(uintptr_t)d;
	r = hd_sys_ioctl(fd, cmd, &h68, 0);
	err = errno;
	for (i = 0; i < h->nr_bs; i++) {
		s[i].din.din_buf.fail_job_count = d[i].din.din_buf.fail_job_count;
		s[i].din.din_buf.time_ofs = 0;
	}
	free(d);
	errno = err;
	return r;
}

/* ---- buffers of running lines ---- */

static int vg_buffer68(int fd, unsigned long cmd, vpd_vg_buffer_t *v)
{
	k68_vg_buffer_t d;
	int r;

	memset(&d, 0, sizeof(d));
	d.bind_fd = v->bind_fd;
	d.entity_type = v->entity_type;
	d.entity_fd = v->entity_fd;
	buf_to68(&v->buf, &d.buf);
	frame_to68(&v->info, &d.info);
	memcpy(d.enc_info, v->enc_info, sizeof(d.enc_info));
	d.post_handling = v->post_handling;
	d.timeout_ms = v->timeout_ms;
	r = hd_sys_ioctl(fd, cmd == VPD_GET_VG_BUFFER ? K68_VPD_GET_VG_BUFFER : K68_VPD_RELEASE_VG_BUFFER, &d, 0);
	if (r < 0)
		return r;
	v->bind_fd = d.bind_fd;
	v->entity_type = d.entity_type;
	v->entity_fd = d.entity_fd;
	buf_from68(&d.buf, &v->buf);
	frame_from68(&d.info, &v->info);
	memcpy(v->enc_info, d.enc_info, sizeof(d.enc_info));
	return r;
}

/* ---- user triggers ---- */

static int trig_dec68(int fd, usr_trigger_decode_t *s)
{
	k68_trig_dec_t d;
	int r;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->in_bs, &d.in_bs);
	buf_to68(&s->out, &d.out);
	buf_to68(&s->vps, &d.vps);
	buf_to68(&s->sps, &d.sps);
	buf_to68(&s->pps, &d.pps);
	buf_to68(&s->ref, &d.ref);
	frame_to68(&s->info, &d.info);
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = (uint32_t)s->p_user_data;
	r = hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_DECODE, &d, 0);
	if (r >= 0)
		frame_from68(&d.info, &s->info);
	return r;
}

/* VPD_VPE_GROUP entries of NA51103 (the first vpe_num used): NA51068 chains them by p_next */
#define VPE_GROUP	16

static int trig_vpe68(int fd, unsigned long cmd, usr_trigger_vpe_t *s)
{
	k68_trig_vpe_t d[VPE_GROUP];
	unsigned int n = s->vpe_num, i;

	if (n < 1 || n > VPE_GROUP)
		n = 1;
	memset(d, 0, sizeof(d));
	for (i = 0; i < n; i++) {
		const usr_trigger_vpe_t *v = &s[i];

		d[i].fd = v->fd;
		buf_to68(&v->in, &d[i].in);
		buf_to68(&v->out, &d[i].out);
		frame_to68(&v->in_info, &d[i].in_info);
		frame_to68(&v->out_info, &d[i].out_info);
		memcpy(d[i].src_rect, &v->src_rect, sizeof(d[i].src_rect));
		memcpy(d[i].dst_rect, &v->dst_rect, sizeof(d[i].dst_rect));
		d[i].transform_enable = v->transform_enable;
		d[i].flip_mode = v->flip_mode;
		d[i].rotate_mode = v->rotate_mode;
		d[i].quality_enable = v->quality_enable;
		d[i].di_mode = v->di_mode;
		d[i].dn_mode = v->dn_mode;
		d[i].shrp_mode = v->shrp_mode;
		d[i].false_color = v->false_color;
		d[i].queue_handle = (uint32_t)v->queue_handle;
		d[i].p_user_data = (uint32_t)v->p_user_data;
		d[i].p_next = i + 1 < n ? (uint32_t)(uintptr_t)&d[i + 1] : 0;
		d[i].vpe_num = i ? 0 : n;
		d[i].uv_swap = v->uv_swap;
		d[i].sub_ratio_thld = v->sub_ratio_thld;
	}
	return hd_sys_ioctl(fd, cmd == USR_PROC_PUSH_LIST_VPE ? K68_USR_PROC_PUSH_LIST_VPE :
			    K68_USR_PROC_TRIGGER_VPE, d, sizeof(d[0]) * n);
}

static int trig_lcd68(int fd, const usr_trigger_lcd_t *s)
{
	k68_trig_lcd_t d;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->in, &d.in);
	frame_to68(&s->info, &d.info);
	memcpy(d.lcd, &s->lcd_ch, sizeof(d.lcd));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = (uint32_t)s->p_user_data;
	return hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_LCD, &d, 0);
}

static int trig_cap68(int fd, const usr_trigger_cap_t *s)
{
	k68_trig_cap_t d;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->out, &d.out);
	frame_to68(&s->info, &d.info);
	d.src_bg_w = s->src_bg_w;
	d.src_bg_h = s->src_bg_h;
	d.ch = s->ch;
	d.path = s->path;
	d.frame_rate = s->frame_rate;
	d.scale_enable = s->scale_enable;
	memcpy(d.src_crop, &s->src_crop, sizeof(d.src_crop));
	memcpy(d.dst_rect, &s->dst_rect, sizeof(d.dst_rect));
	d.flip_mode = s->flip_mode;
	d.ext_manual_h = s->ext_manual_h;
	d.ext_manual_v = s->ext_manual_v;
	d.dst_bg_w = s->dst_bg_w;
	d.dst_bg_h = s->dst_bg_h;
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = (uint32_t)s->p_user_data;
	return hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_CAPTURE, &d, 0);
}

/* audio: the 60-byte buffer description; the parameters NA51103's */
static int trig_au_grab68(int fd, const usr_trigger_au_grab_t *s)
{
	k68_trig_au_grab_t d;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->out, &d.out);
	memcpy(d.param, &s->param, sizeof(d.param));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = (uint32_t)s->p_user_data;
	return hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_AU_GRAB, &d, 0);
}

static int trig_au_render68(int fd, const usr_trigger_au_render_t *s)
{
	k68_trig_au_render_t d;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->in, &d.in);
	memcpy(d.param, &s->param, sizeof(d.param));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = (uint32_t)s->p_user_data;
	d.is_cb_put_queue = s->is_cb_put_queue;
	return hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_AU_RENDER, &d, 0);
}

/*
 * The OSG trigger: the 60-byte buffer and 40-byte picture descriptions. Its
 * result (24 bytes) has no picture address, NA51103's has: the frames in
 * flight are remembered here (queue, user data, address), and the kernel
 * is given a cookie of ours as the user data, unique among them, by which
 * the result finds its frame and the caller's user data again (several
 * frames in flight may carry the same user data, 0 by default).
 */
#define OSG_PENDING	32

static struct {
	pthread_mutex_t lock;
	uint32_t next;
	struct { uint32_t queue, user, pa, cookie; int used; } e[OSG_PENDING];
} osg68 = { PTHREAD_MUTEX_INITIALIZER, 0, { { 0, 0, 0, 0, 0 } } };

/* a frame in flight; its cookie, 0 when OSG_PENDING are in flight already */
static uint32_t osg_note(uint32_t queue, uint32_t user, uint32_t pa)
{
	uint32_t cookie = 0;
	unsigned int i;

	pthread_mutex_lock(&osg68.lock);
	for (i = 0; i < OSG_PENDING; i++)
		if (!osg68.e[i].used) {
			if (!++osg68.next)
				osg68.next = 1;
			cookie = osg68.next;
			osg68.e[i].queue = queue;
			osg68.e[i].user = user;
			osg68.e[i].pa = pa;
			osg68.e[i].cookie = cookie;
			osg68.e[i].used = 1;
			break;
		}
	pthread_mutex_unlock(&osg68.lock);
	return cookie;
}

/* the frame of a cookie, forgotten: 0 if none (its address and user data at *pa, *user) */
static int osg_take(uint32_t queue, uint32_t cookie, uint32_t *pa, uint32_t *user)
{
	unsigned int i;
	int found = 0;

	pthread_mutex_lock(&osg68.lock);
	for (i = 0; i < OSG_PENDING; i++)
		if (osg68.e[i].used && osg68.e[i].queue == queue && osg68.e[i].cookie == cookie) {
			*pa = osg68.e[i].pa;
			*user = osg68.e[i].user;
			osg68.e[i].used = 0;
			found = 1;
			break;
		}
	pthread_mutex_unlock(&osg68.lock);
	return found;
}

static int trig_osg68(int fd, const usr_trigger_osg_t *s)
{
	k68_trig_osg_t d;
	uint32_t pa, user;
	int r, err;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->in, &d.in);
	frame_to68(&s->info, &d.info);
	d.direction = s->direction;
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = osg_note(d.queue_handle, (uint32_t)s->p_user_data, d.in.addr_pa);
	if (!d.p_user_data) {
		errno = ENOSPC;		/* not sent: its result could not be matched */
		return -1;
	}
	r = hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_OSG, &d, 0);
	if (r < 0) {
		err = errno;
		osg_take(d.queue_handle, d.p_user_data, &pa, &user);
		errno = err;
	}
	return r;
}

static int recv_osg68(int fd, usr_recv_osg_t *s)
{
	k68_recv_osg_t d;
	uint32_t pa = 0, user = 0;
	int r;

	memset(&d, 0, sizeof(d));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.wait_ms = s->wait_ms;
	r = hd_sys_ioctl(fd, K68_USR_PROC_RECV_DATA_OSG, &d, 0);
	if (r < 0)
		return r;
	s->fd = d.fd;
	if (!osg_take(d.queue_handle, d.p_user_data, &pa, &user))
		user = d.p_user_data;	/* not one of ours (0 address, as before) */
	s->addr_pa = pa;
	s->status = d.status;
	s->p_user_data = user;
	return r;
}

static int recv_vpe68(int fd, usr_recv_vpe_t *s)
{
	k68_recv_vpe_t d;
	int r;

	memset(&d, 0, sizeof(d));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.wait_ms = s->wait_ms;
	r = hd_sys_ioctl(fd, K68_USR_PROC_RECV_DATA_VPE, &d, 0);
	if (r < 0)
		return r;
	s->fd = d.fd;
	s->ddr_id = 0;		/* one DDR */
	s->addr_pa = d.addr_pa;
	s->status = d.status;
	s->p_user_data = d.p_user_data;
	return r;
}

static int recv_dec68(int fd, usr_recv_dec_t *s)
{
	k68_recv_dec_t d;
	int r;

	memset(&d, 0, sizeof(d));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.wait_ms = s->wait_ms;
	r = hd_sys_ioctl(fd, K68_USR_PROC_RECV_DATA_DEC, &d, 0);
	if (r < 0)
		return r;
	s->fd = d.fd;
	s->status = d.status;
	s->w = d.w;
	s->h = d.h;
	s->w2 = d.w2;
	s->h2 = d.h2;
	s->bg_w = d.bg_w;
	s->bg_h = d.bg_h;
	s->bg_w2 = d.bg_w2;
	s->bg_h2 = d.bg_h2;
	s->buf_type = d.buf_type;
	s->buf_type2 = d.addr_pa2 ? d.buf_type : 0;
	s->addr_pa = d.addr_pa;
	s->addr_pa2 = d.addr_pa2;
	s->poc_info = d.poc_info;
	s->ddr_id = d.ddr_id;
	s->p_user_data = d.p_user_data;
	s->timestamp = d.timestamp;
	return r;
}

/* ---- the encoder: user trigger, results, dataout ---- */

static int trig_enc68(int fd, usr_trigger_enc_t *s)
{
	k68_trig_enc_t d;
	int r;

	memset(&d, 0, sizeof(d));
	d.fd = s->fd;
	buf_to68(&s->in, &d.in);
	buf_to68(&s->out, &d.out);
	frame_to68(&s->info, &d.info);
	buf_to68(&s->ref, &d.ref);
	d.enc_type = s->enc_type;
	d.src_frame_rate = s->src_frame_rate;
	d.fps_ratio = s->fps_ratio;
	if (s->enc_type) {
		h26x_set_to68(s->param, d.param);
	} else {
		/*
		 * JPEG: NA51068's {rc_mode, init_quality, bitrate, src_dim,
		 * rotate} from NA51103's {quality, w, h, rotate, bitrate, rate
		 * base, rate incr, quality, min, max, vbr_mode}
		 */
		const unsigned char *j = s->param;
		uint32_t vbr = rd32(j + 40);

		wr32(d.param, vbr == 2 ? 3 : vbr ? 2 : 1);
		wr32(d.param + 4, rd32(j));
		wr32(d.param + 8, rd32(j + 16));
		wr32(d.param + 12, rd32(j + 4));
		wr32(d.param + 16, rd32(j + 8));
		wr32(d.param + 20, rd32(j + 12));
	}
	d.queue_handle = (uint32_t)s->queue_handle;
	d.p_user_data = (uint32_t)s->p_user_data;
	r = hd_sys_ioctl(fd, K68_USR_PROC_TRIGGER_ADV_ENCODE, &d, 0);
	if (r >= 0) {
		s->out_bs_length = d.out_bs_length;
		s->out_slice_type = d.out_slice_type;
	}
	return r;
}

static int recv_enc68(int fd, usr_recv_enc_t *s)
{
	k68_recv_enc_t d;
	int r;

	memset(&d, 0, sizeof(d));
	d.queue_handle = (uint32_t)s->queue_handle;
	d.wait_ms = s->wait_ms;
	r = hd_sys_ioctl(fd, K68_USR_PROC_RECV_DATA_ADV_ENC, &d, 0);
	if (r < 0)
		return r;
	s->fd = d.fd;
	s->status = d.status;
	s->addr_pa = d.addr_pa;
	s->bs_info = 0;		/* NA51068 says no JPEG offset: the picture at the start */
	s->ddr_id = d.ddr_id;
	s->bs_len = d.bs_len;
	s->p_user_data = d.p_user_data;
	s->qp = d.qp;
	s->evbr_state = d.evbr_state;
	s->frame_type = d.frame_type;
	s->slice_type = d.slice_type;
	memcpy(&s->sps_offset, d.stats, sizeof(d.stats));
	s->motion_ratio = d.motion_ratio;
	s->timestamp = d.timestamp;
	return r;
}

static int poll68(int fd, unsigned long cmd, vpd_poll_t *p)
{
	vpd_poll_obj_t *s = (vpd_poll_obj_t *)(uintptr_t)p->poll_objs;
	vpd_poll_t p68 = *p;
	k68_poll_obj_t *d;
	unsigned int i;
	int r, err;

	if (!p->nr_poll || !s)
		return hd_sys_ioctl(fd, cmd, p, 0);
	d = calloc(p->nr_poll, sizeof(*d));
	if (!d) {
		errno = ENOMEM;
		return -1;
	}
	for (i = 0; i < p->nr_poll; i++) {
		d[i].fd = (uint32_t)s[i].fd;
		d[i].event = s[i].event;
		memcpy(d[i].channel_fd, &s[i].channel_fd, sizeof(d[i].channel_fd));
	}
	p68.poll_objs = (kulong)(uintptr_t)d;
	r = hd_sys_ioctl(fd, cmd, &p68, 0);
	err = errno;
	for (i = 0; i < p->nr_poll; i++) {
		s[i].r_event = d[i].r_event;
		s[i].r_bs_len = d[i].r_bs_len;
		s[i].r_extra_len = d[i].r_extra_len;
		s[i].r_keyframe = d[i].r_keyframe;
	}
	free(d);
	errno = err;
	return r;
}

/* a bitstream description, NA51068's into NA51103's (the DDR id and the physical address as given) */
static void dout_bs_from68(const k68_dout_bs_t *s, vpd_dout_bs_t *d, uint32_t ddr_id, uint32_t pa)
{
	memset(d, 0, sizeof(*d));
	d->extra_va = s->extra_va;
	d->extra_len = s->extra_len;
	d->ddr_id = ddr_id;
	d->bs_va = s->bs_va;
	d->bs_pa = pa;
	d->bs_len = s->bs_len;
	d->new_bs = s->new_bs;
	d->codec = s->codec;
	d->bitstream_type = s->slice_type;
	d->ref_frame = s->ref_frame;
	d->checksum = s->checksum;
	memcpy(d->timestamp, s->timestamp, sizeof(s->timestamp));
	memcpy(d->slice_offset, s->rest, sizeof(s->rest));
}

static void dout_bs_to68(const vpd_dout_bs_t *s, k68_dout_bs_t *d)
{
	memset(d, 0, sizeof(*d));
	d->extra_va = s->extra_va;
	d->extra_len = s->extra_len;
	d->bs_va = s->bs_va;
	d->bs_len = s->bs_len;
	d->new_bs = s->new_bs;
	d->codec = s->codec;
	d->slice_type = s->bitstream_type;
	d->ref_frame = s->ref_frame;
	d->checksum = s->checksum;
	memcpy(d->timestamp, s->timestamp, sizeof(d->timestamp));
	memcpy(d->rest, s->slice_offset, sizeof(d->rest));
}

static void dout_to68(const vpd_dout_t *s, k68_dout_t *d)
{
	memset(d, 0, sizeof(*d));
	dout_bs_to68(&s->bs, &d->bs);
	memcpy(d->channel_fd, &s->channel_fd, sizeof(d->channel_fd));
	d->bs_buf_len = s->bs_buf_len;
	d->bs_buf = (uint32_t)s->bs_buf;
	d->extra_buf_len = s->extra_buf_len;
	d->extra_buf = (uint32_t)s->extra_buf;
	d->retval = s->retval;
	d->priv2 = s->priv;
}

static void dout_from68(const k68_dout_t *s, vpd_dout_t *d)
{
	dout_bs_from68(&s->bs, &d->bs, 0, 0);
	d->bs_buf_len = s->bs_buf_len;
	d->extra_buf_len = s->extra_buf_len;
	d->retval = s->retval;
	d->priv = s->priv2;
}

static int multi_dout68(int fd, unsigned long cmd, vpd_get_copy_multi_bs_t *h)
{
	vpd_multi_dout_t *s = (vpd_multi_dout_t *)(uintptr_t)h->multi_bs;
	vpd_get_copy_multi_bs_t h68 = *h;
	k68_multi_dout_t *d;
	unsigned int i;
	int r, err;

	if (!h->nr_bs || !s)
		return hd_sys_ioctl(fd, cmd, h, 0);
	d = calloc(h->nr_bs, sizeof(*d));
	if (!d) {
		errno = ENOMEM;
		return -1;
	}
	for (i = 0; i < h->nr_bs; i++) {
		memcpy(d[i].user_private, s[i].user_private, sizeof(d[i].user_private));
		dout_to68(&s[i].dout, &d[i].dout);
	}
	h68.multi_bs = (kulong)(uintptr_t)d;
	r = hd_sys_ioctl(fd, cmd, &h68, 0);
	err = errno;
	for (i = 0; i < h->nr_bs; i++)
		dout_from68(&d[i].dout, &s[i].dout);
	free(d);
	errno = err;
	return r;
}

static int pull_out68(int fd, vpd_pull_t *s)
{
	k68_pull_t d;
	vpd_dout_bs_t bs;
	int r;

	memset(&d, 0, sizeof(d));
	memcpy(d.channel_fd, &s->channel_fd, sizeof(d.channel_fd));
	d.timeout_ms = s->timeout_ms;
	r = hd_sys_ioctl(fd, K68_VPD_PULL_OUT_BUFFER, &d, sizeof(d));
	if (r < 0)
		return r;
	dout_bs_from68(&d.bs, &bs, d.ddr_id, d.buf_pa);
	memcpy(s->bs, &bs, sizeof(s->bs));
	s->ddr_id = d.ddr_id;
	s->bs_pa = d.buf_pa;
	s->bs_len = d.buf_size;
#if !KAPI_LP64	/* (NA51068 is AArch32; an LP64 build is the host tests') */
	s->bs2_pa = 0;
	s->bs2_len = 0;
#endif
	memset(&s->dout, 0, sizeof(s->dout));
	dout_from68(&d.dout, &s->dout);
	s->dout.channel_fd = s->channel_fd;
	memcpy(&s->dout.bs, &bs, sizeof(bs));
	return r;
}

/* VPD_RELEASE_OUT_BUFFER: the dout part (232 bytes under the VG buffer's number) */
static int release_out68(int fd, const vpd_dout_t *s)
{
	k68_dout_t d;

	dout_to68(s, &d);
	return hd_sys_ioctl(fd, K68_VPD_RELEASE_OUT_BUFFER, &d, sizeof(d));
}

/* ---- the capture ---- */

/* VCAP_IOC_HOST_INIT: the version, host, VI count, 16 VIs, the MD word and the reserved words */
static int vcap_host68(int fd, const vcap_ioc_host_t *s)
{
	unsigned char d[0xb0];

	memset(d, 0, sizeof(d));
	memcpy(d, s, offsetof(vcap_ioc_host_t, vi) + K68_VCAP_HOST_VI * sizeof(s->vi[0]));
	memcpy(d + offsetof(vcap_ioc_host_t, vi) + K68_VCAP_HOST_VI * sizeof(s->vi[0]), &s->md,
	       sizeof(s->md) + sizeof(s->reserved));
	return hd_sys_ioctl(fd, K68_VCAP_IOC_HOST_INIT, d, 0);
}

/* ---- the funnel ---- */

/* an ioctl number with another size */
#define IOC_SIZE(cmd, size)	(((cmd) & ~(0x3fffUL << 16)) | (unsigned long)(size) << 16)

/*
 * NA51103 ioctls NA51068's modules have not (or serve under the same number
 * with another meaning or layout this file does not convert yet): refused
 */
static const unsigned long refused[] = {
	VPD_DRAW_LINE, VPD_GET_DRAW_LINE, VPD_SET_HDAL_MODULE_INFO, VPD_GET_HDAL_MODULE_INFO,
	VPD_CLEAR_BLK_BY_POOL, VPD_SET_CHK_TRI_BUF_INFO, VPD_GET_CHK_TRI_BUF_INFO, USR_MS_GET_POOL_SIZE,
	VPE_IOC_SET_SCA_UV_SWAP, H26X_ENC_IOC_SET_INFO_BUFFER_INFO,
	/* the encoder's limits: another layout (the library then checks none) */
	KFLOW_VIDEOENC_IOC_GET_HW_SPEC,
};

int hd_chip_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(refused); i++) {
		if (cmd == refused[i]) {
			errno = ENOTTY;
			return -1;
		}
	}
	switch (cmd) {
	case VPD_SET_GRAPH:
		return set_graph68(fd, cmd, arg, dump_len);
	case VPD_UPDATE_ENTITY_SETTING:
		return update_entity68(fd, cmd, arg, dump_len);
	case VPD_CLEAR_WINDOW:
		return clear_win68(fd, cmd, arg);
	case VPD_GET_PLATFORM_INFO:
	case VPD_UPDATE_PLATFORM_INFO:
		return sys_info68(fd, cmd, arg);
	case VPD_GET_SYS_SPEC_INFO:
		return spec_info68(fd, arg);
	case VPD_SET_MEM_INIT:
		return mem_init68(fd, arg);
	case VPD_GET_POOL_INFO:
		return pool_info68(fd, arg);
	case VPD_CLEAR_ALL_BLK:
		return hd_sys_ioctl(fd, K68_VPD_CLEAR_ALL_BLK, arg, dump_len);
	case VPD_GET_HDAL_DDR_INFO:
		return ddr_info68(arg);
	case VPD_PUT_COPY_MULTI_DIN:
		return put_din68(fd, cmd, arg);
	case VPD_GET_VG_BUFFER:
	case VPD_RELEASE_VG_BUFFER:
		return vg_buffer68(fd, cmd, arg);
	case USR_PROC_TRIGGER_DECODE:
		return trig_dec68(fd, arg);
	case USR_PROC_TRIGGER_VPE:
	case USR_PROC_PUSH_LIST_VPE:
		return trig_vpe68(fd, cmd, arg);
	case USR_PROC_TRIGGER_LCD:
		return trig_lcd68(fd, arg);
	case USR_PROC_TRIGGER_CAPTURE:
		return trig_cap68(fd, arg);
	case USR_PROC_TRIGGER_AU_GRAB:
		return trig_au_grab68(fd, arg);
	case USR_PROC_TRIGGER_AU_RENDER:
		return trig_au_render68(fd, arg);
	case USR_PROC_TRIGGER_OSG:
		return trig_osg68(fd, arg);
	case USR_PROC_RECV_DATA_OSG:
		return recv_osg68(fd, arg);
	case USR_PROC_RECV_DATA_VPE:
		return recv_vpe68(fd, arg);
	case USR_PROC_RECV_DATA_DEC:
		return recv_dec68(fd, arg);
	case USR_MS_ALLOC_BUFFER:
		/* NA51068's is NA51103's without the owner name after it */
		return hd_sys_ioctl(fd, K68_USR_MS_ALLOC_BUFFER, arg, dump_len);
	case USR_MS_FREE_BUFFER:
		return hd_sys_ioctl(fd, K68_USR_MS_FREE_BUFFER, arg, dump_len);
	case NVTMEM_ALLOC_TYPE:
		return alloc_type68(fd, cmd, arg);
	case NVTMEM_GET_DTS_HDAL_BASE:
		return hdal_base68(fd, arg);
	case _IOC(_IOC_READ | _IOC_WRITE, 'd', 102, 160):
		return vdec_spec68(fd, arg);
	case VCAP_IOC_HOST_INIT:
		return vcap_host68(fd, arg);
	case USR_PROC_TRIGGER_ADV_ENCODE:
		return trig_enc68(fd, arg);
	case USR_PROC_RECV_DATA_ADV_ENC:
		return recv_enc68(fd, arg);
	case VPD_POLL:
		return poll68(fd, cmd, arg);
	case VPD_GET_COPY_MULTI_DOUT:
		return multi_dout68(fd, cmd, arg);
	case VPD_PULL_OUT_BUFFER:
		return pull_out68(fd, arg);
	case VPD_RELEASE_OUT_BUFFER:
		return release_out68(fd, arg);
	case VPE_IOC_GET_HW_SPEC_INFO:
		/* NA51068's is NA51103's without the two valid bytes and the padding */
		return hd_sys_ioctl(fd, IOC_SIZE(cmd, 44), arg, dump_len);
	default:
		return hd_sys_ioctl(fd, cmd, arg, dump_len);
	}
}
