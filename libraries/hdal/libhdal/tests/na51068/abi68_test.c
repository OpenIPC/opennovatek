// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51068 kernel ABI (src/na51068/abi68.c): what the shared chip sources'
 * NA51103 structures become on the way to an NA51068 kernel and back. A
 * fake system-call layer records each ioctl's number and argument; the
 * checks read the NA51068 layouts at their byte offsets (the opennovatek
 * drivers/na51068 sizes) and the public header values of hd_chip.h.
 * AArch32 layouts: run with HOSTCC="arm-linux-gnueabihf-gcc -static" (on
 * an LP64 host only the header values are checked).
 */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

static int failures;

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* public header values of the NA51068 build */
_Static_assert(HD_CHIP == HD_CHIP_NA51068, "built for NA51068");
_Static_assert(HD_VIDEOOUT_MAX_IN == 32, "videoout inputs");
_Static_assert(HD_VIDEOENC_MAX_IN == 64 && HD_VIDEOENC_MAX_OUT == 64, "videoenc ports");
_Static_assert(HD_VIDEOCAP_VI_MAX == 16, "VIs");
_Static_assert(HD_MASK_0 == 0xe1 && HD_MASK_EX_0 == 0xe9 && HD_STAMP_EX_63 == 0xe0, "OSG ports");
#if !KAPI_LP64
_Static_assert(sizeof(HD_VIDEOOUT_SYSCAPS) == 224, "HD_VIDEOOUT_SYSCAPS");
_Static_assert(sizeof(HD_VIDEOENC_SYSCAPS) == 548, "HD_VIDEOENC_SYSCAPS");
_Static_assert(sizeof(HD_VIDEOCAP_HOST) == 172, "HD_VIDEOCAP_HOST");
_Static_assert(sizeof(HD_VIDEOENC_OUT) == 44 && sizeof(HD_VIDEOENC_OUT2) == 44, "HD_VIDEOENC_OUT");
#endif

/* ---- the fake system calls ---- */

static unsigned char last[16384];
static unsigned long last_cmd;
static int nr_ioctl;
static unsigned char answer[16384];	/* copied into the argument after the call, answer_len bytes */
static size_t answer_len;

int hd_sys_open(const char *path, int flags)
{
	return strcmp(path, "/dev/nvtmem0") ? 3 : 4;
}

int hd_sys_close(int fd)
{
	return 0;
}

int hd_sys_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len)
{
	size_t n = (cmd >> 16) & 0x3fff;

	if (dump_len > n)
		n = dump_len;
	if (n > sizeof(last))
		n = sizeof(last);
	last_cmd = cmd;
	nr_ioctl++;
	if (arg && n)
		memcpy(last, arg, n);
	if (arg && answer_len) {
		memcpy(arg, answer, answer_len);
		answer_len = 0;
	}
	return 0;
}

void *hd_sys_mmap(size_t len, int fd, uint64_t off)
{
	return NULL;
}

int hd_sys_ioctl_val(int fd, unsigned long cmd, unsigned long val)
{
	(void)fd;
	(void)cmd;
	(void)val;
	errno = ENOTTY;
	return -1;
}

int hd_sys_munmap(void *p, size_t len)
{
	return 0;
}

ssize_t hd_sys_read(int fd, void *buf, size_t len)
{
	return -1;
}

int hd_sys_poll_in(int fd, int timeout_ms)
{
	return 0;
}

int hd_sys_access(const char *path)
{
	return -1;
}

static __attribute__((unused)) uint32_t rd(const unsigned char *b, size_t o)
{
	uint32_t v;

	memcpy(&v, b + o, 4);
	return v;
}

static __attribute__((unused)) void wr(unsigned char *b, size_t o, uint32_t v)
{
	memcpy(b + o, &v, 4);
}

#if !KAPI_LP64

/* a decoder's frame: H.264 the picture alone, H.265 its MB info after it */
static void test_dec_frame_size(void)
{
	HD_VIDEO_FRAME f;

	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('2', '6', '4', 'D');
	f.dim.w = 800;
	f.dim.h = 448;
	CHECK(hd_common_mem_calc_buf_size(&f) == 832 * 448 * 3 / 2);
	f.sign = MAKEFOURCC('2', '6', '5', 'D');
	CHECK(hd_common_mem_calc_buf_size(&f) == 832 * 448 * 3 / 2 + 832 * 448 / 16);
}

static void test_triggers(void)
{
	usr_trigger_vpe_t vpe[16];
	usr_trigger_decode_t dec;
	usr_trigger_lcd_t lcd;
	usr_recv_dec_t rd68;
	vpd_vg_buffer_t vg;

	memset(vpe, 0, sizeof(vpe));
	vpe[0].fd = 0x40000003;
	vpe[0].in.addr_pa = 0x12000000;
	vpe[0].in.size = 1000;
	vpe[0].out.addr_pa = 0x13000000;
	vpe[0].in_info.type = 0x10;
	vpe[0].in_info.w = 640;
	vpe[0].in_info.bg_w = 999;	/* NA51068 has no buffer size */
	vpe[0].in_info.h = 360;
	vpe[0].out_info.w = 960;
	vpe[0].src_rect.w = 640;
	vpe[0].dst_rect.x = 960;
	vpe[0].di_mode = 3;
	vpe[0].queue_handle = 0x1234;
	vpe[0].p_user_data = 0x77;
	vpe[0].vpe_num = 1;
	vpe[0].side_info_ofs = 5;
	CHECK(hd_chip_ioctl(3, USR_PROC_TRIGGER_VPE, vpe, 0) == 0);
	CHECK(last_cmd == 0xc128550aUL);
	CHECK(rd(last, 0) == 0x40000003);
	CHECK(rd(last, 4 + 4) == 0x12000000 && rd(last, 4 + 12) == 1000);	/* in: ddr, pa, va, size */
	CHECK(rd(last, 64 + 4) == 0x13000000);					/* out */
	CHECK(rd(last, 124) == 0x10 && rd(last, 128) == 640 && rd(last, 132) == 360);	/* in_info: type, w, h */
	CHECK(rd(last, 164 + 4) == 960);					/* out_info.w */
	CHECK(rd(last, 204 + 8) == 640 && rd(last, 220) == 960);		/* src_rect.w, dst_rect.x */
	CHECK(rd(last, 248 + 4) == 3);						/* quality.di_mode */
	CHECK(rd(last, 268) == 0x1234 && rd(last, 272) == 0x77);		/* queue, user */
	CHECK(rd(last, 276) == 0 && rd(last, 280) == 1);			/* p_next, vpe_num */

	memset(&dec, 0, sizeof(dec));
	dec.fd = 0x20000001;
	dec.in_bs.addr_pa = 0x12100000;
	dec.out.addr_pa = 0x12200000;
	dec.out.addr_pa2 = 0x12300000;
	strcpy(dec.in_bs.pool_name, "disp_dec_out");
	dec.info.type = 0x10;
	dec.info.src_fmt = 1;
	dec.info.timestamp = 0x1122334455667788ULL;
	dec.info.sub_yuv_ratio = 2;
	dec.queue_handle = 0x55;
	dec.p_user_data = 0x66;
	CHECK(hd_chip_ioctl(3, USR_PROC_TRIGGER_DECODE, &dec, 0) == 0);
	CHECK(last_cmd == 0xc1a0550bUL);
	CHECK(rd(last, 4 + 4) == 0x12100000 && !strcmp((char *)last + 4 + 28, "disp_dec_out"));
	CHECK(rd(last, 64 + 4) == 0x12200000 && rd(last, 64 + 16) == 0x12300000);	/* out: pa, pa2 */
	CHECK(rd(last, 364) == 0x10 && rd(last, 364 + 16) == 1);			/* info: type, src_fmt */
	CHECK(rd(last, 364 + 24) == 0x55667788 && rd(last, 364 + 28) == 0x11223344);	/* info.timestamp */
	CHECK(rd(last, 364 + 32) == 2);							/* info.sub_yuv_ratio */
	CHECK(rd(last, 404) == 0x55 && rd(last, 408) == 0x66);

	memset(&lcd, 0, sizeof(lcd));
	lcd.fd = 0x60000000;
	lcd.in.addr_pa = 0x14000000;
	lcd.lcd_ch = 0;
	lcd.src_fps = 30;
	lcd.feature = 1;
	lcd.queue_handle = 0x99;
	CHECK(hd_chip_ioctl(3, USR_PROC_TRIGGER_LCD, &lcd, 0) == 0);
	CHECK(last_cmd == 0xc0a05510UL);
	CHECK(rd(last, 104 + 4) == 30 && rd(last, 104 + 44) == 1 && rd(last, 152) == 0x99);

	/* a decoded picture's result: NA51068's layout into NA51103's */
	memset(answer, 0, 80);
	wr(answer, 8, 0x20000001);	/* fd */
	wr(answer, 12, 1);		/* status */
	wr(answer, 16, 640);		/* w */
	wr(answer, 32, 640);		/* bg_w */
	wr(answer, 48, 0x10);		/* buf_type */
	wr(answer, 52, 0x12200000);	/* addr_pa */
	wr(answer, 60, 7);		/* poc */
	wr(answer, 68, 0x88);		/* p_user_data */
	answer_len = 80;
	memset(&rd68, 0, sizeof(rd68));
	rd68.queue_handle = 0x55;
	rd68.wait_ms = 100;
	CHECK(hd_chip_ioctl(3, USR_PROC_RECV_DATA_DEC, &rd68, 0) == 0);
	CHECK(last_cmd == 0xc0505520UL && rd(last, 0) == 0x55 && rd(last, 4) == 100);
	CHECK(rd68.status == 1 && rd68.w == 640 && rd68.bg_w == 640 && rd68.buf_type == 0x10);
	CHECK(rd68.addr_pa == 0x12200000 && rd68.poc_info == 7 && rd68.p_user_data == 0x88);

	/* a VG buffer: the answer's picture without a buffer size gets the picture's */
	memset(answer, 0, 224);
	wr(answer, 12 + 4, 0x15000000);	/* buf.addr_pa */
	wr(answer, 72, 0x10);		/* info.type */
	wr(answer, 76, 960);
	wr(answer, 80, 540);
	answer_len = 224;
	memset(&vg, 0, sizeof(vg));
	vg.bind_fd = 0x01000002;
	vg.entity_type = VPD_VPE_1_ENTITY;
	vg.timeout_ms = 500;
	CHECK(hd_chip_ioctl(3, VPD_GET_VG_BUFFER, &vg, 0) == 0);
	CHECK(last_cmd == 0xc0e05616UL && rd(last, 0) == 0x01000002 && rd(last, 220) == 500);
	CHECK(vg.buf.addr_pa == 0x15000000 && vg.info.w == 960 && vg.info.bg_w == 960 && vg.info.bg_h == 540);
}

/* entity records of a description (8-byte head, vpd_entity_t, data) */
static size_t put_entity(unsigned char *b, size_t o, unsigned int type, unsigned int data_size, uint32_t first)
{
	vpd_entity_t e;
	unsigned int k;

	wr(b, o, VPD_ENTITY_MAGIC);
	memset(&e, 0, sizeof(e));
	e.type = type;
	e.sn = (int)(type << 24);
	memcpy(b + o + 8, &e, sizeof(e));
	for (k = 0; k < data_size; k += 4)
		wr(b, o + 8 + sizeof(e) + k, first + k / 4);
	return o + 8 + sizeof(e) + data_size;
}

/* the OSG trigger's result finds its own frame, whatever the user data and order */
static uint32_t osg_trig(uint32_t pa, uint32_t user)
{
	usr_trigger_osg_t t;

	memset(&t, 0, sizeof(t));
	t.fd = 0x50000001;
	t.in.addr_pa = pa;
	t.queue_handle = 9;
	t.p_user_data = user;
	if (hd_chip_ioctl(3, USR_PROC_TRIGGER_OSG, &t, 0) < 0)
		return 0;
	CHECK(rd(last, 108) == 9 && rd(last, 4 + 4) == pa);	/* queue, in.addr_pa */
	return rd(last, 112);					/* the cookie sent as user data */
}

static void osg_recv(uint32_t cookie, uint32_t pa, uint32_t user)
{
	usr_recv_osg_t r;

	memset(&r, 0, sizeof(r));
	r.queue_handle = 9;
	memset(answer, 0, 24);
	wr(answer, 0, 9);
	wr(answer, 8, 0x50000001);
	wr(answer, 12, 1);
	wr(answer, 16, cookie);
	answer_len = 24;
	CHECK(hd_chip_ioctl(3, USR_PROC_RECV_DATA_OSG, &r, 0) == 0);
	CHECK(r.addr_pa == pa && r.p_user_data == user && r.status == 1);
}

static void test_osg(void)
{
	uint32_t c[40];
	unsigned int i;

	c[0] = osg_trig(0x14000000, 0);
	c[1] = osg_trig(0x14100000, 0);
	CHECK(c[0] && c[1] && c[0] != c[1]);
	osg_recv(c[0], 0x14000000, 0);
	c[2] = osg_trig(0x14200000, 0);		/* in the slot frame 0 left */
	osg_recv(c[1], 0x14100000, 0);		/* not frame 2 */
	osg_recv(c[2], 0x14200000, 0);
	/* the caller's user data comes back; at most 32 in flight, the next refused */
	for (i = 0; i < 32; i++)
		CHECK((c[i] = osg_trig(0x15000000 + i * 0x1000, 0x100 + i)) != 0);
	CHECK(osg_trig(0x16000000, 0) == 0 && errno == ENOSPC);
	for (i = 32; i-- > 0;)
		osg_recv(c[i], 0x15000000 + i * 0x1000, 0x100 + i);
}

static void test_graph(void)
{
	static unsigned char g[8192];
	vpd_graph_t h;
	size_t o_din, o_dec, o_vpe, o_line, end, n_din, n_dec, n_vpe, n_line;
	vpd_entity_t e;

	memset(g, 0, sizeof(g));
	o_din = sizeof(vpd_graph_t);
	o_dec = put_entity(g, o_din, VPD_DIN_ENTITY, 40, 100);
	o_vpe = put_entity(g, o_dec, VPD_DEC_ENTITY, 52, 200);
	o_line = put_entity(g, o_vpe, VPD_VPE_1_ENTITY, 268, 300);
	wr(g, o_din + 4, o_dec);
	wr(g, o_dec + 4, o_vpe);
	wr(g, o_line, VPD_LINE_MAGIC);
	wr(g, o_line + 8, 0);		/* line index */
	wr(g, o_line + 12, 2);		/* links */
	wr(g, o_line + 16, o_din);
	wr(g, o_line + 20, o_dec);
	wr(g, o_line + 24, o_dec);
	wr(g, o_line + 28, o_vpe);
	end = o_line + 32;
	memset(&h, 0, sizeof(h));
	h.valid = 1;
	h.len = end;
	h.buf_size = sizeof(g);
	h.type = 2;
	h.entity_nr = 3;
	h.line_nr = 1;
	h.entity_offs = o_din;
	h.line_offs = o_line;
	memcpy(g, &h, sizeof(h));
	memset(answer, 0, sizeof(h));
	((vpd_graph_t *)answer)->id = 0x10001;
	answer_len = sizeof(h);		/* the kernel's header, the id written */
	CHECK(hd_chip_ioctl(3, VPD_SET_GRAPH, g, end) == 0);
	CHECK(last_cmd == VPD_SET_GRAPH);
	n_din = sizeof(vpd_graph_t);
	n_dec = n_din + 8 + sizeof(vpd_entity_t) + 24;
	n_vpe = n_dec + 8 + sizeof(vpd_entity_t) + 44;
	n_line = n_vpe + 8 + sizeof(vpd_entity_t) + 264;
	memcpy(&h, last, sizeof(h));
	CHECK(h.entity_offs == (unsigned int)n_din && h.line_offs == (unsigned int)n_line);
	CHECK(h.len == (int)HD_ALIGN_UP(n_line + 32, 8));
	CHECK(rd(last, n_din + 4) == n_dec && rd(last, n_dec + 4) == n_vpe && rd(last, n_vpe + 4) == 0);
	/* datain: pch, fmt, buf_dim, then attr_vch, is_audio (NA51103's words 6, 7) */
	CHECK(rd(last, n_din + 8 + sizeof(vpd_entity_t)) == 100 && rd(last, n_din + 8 + sizeof(vpd_entity_t) + 12) == 103);
	CHECK(rd(last, n_din + 8 + sizeof(vpd_entity_t) + 16) == 106 && rd(last, n_din + 8 + sizeof(vpd_entity_t) + 20) == 107);
	CHECK(rd(last, n_dec + 8 + sizeof(vpd_entity_t) + 40) == 210);	/* decoder: the first 11 words */
	CHECK(rd(last, n_vpe + 8 + sizeof(vpd_entity_t) + 260) == 365);	/* vpe: the first 66 words */
	memcpy(&e, last + n_vpe + 8, sizeof(e));
	CHECK(e.type == VPD_VPE_1_ENTITY && e.e != 0);
	CHECK(rd(last, n_line) == VPD_LINE_MAGIC && rd(last, n_line + 16) == n_din && rd(last, n_line + 20) == n_dec);
	CHECK(rd(last, n_line + 24) == n_dec && rd(last, n_line + 28) == n_vpe);
	/* the id back in the caller's header, its layout kept */
	memcpy(&h, g, sizeof(h));
	CHECK(h.id == 0x10001 && h.len == (int)end && h.line_offs == (unsigned int)o_line);
}

static void test_platform(void)
{
	static vpd_sys_info_t info;
	vpd_mem_init_t *mi = calloc(1, sizeof(*mi));
	struct nvtmem_hdal_base hb;
	vpd_pool_size_info_t q;
	unsigned char *b = (unsigned char *)&info;

	memset(answer, 0, 12816);
	wr(answer, 0, 2);			/* graph type */
	wr(answer, 5284 + 196, 0x10);		/* display 0's lcd_fmt */
	wr(answer, 12700, 0xabc);		/* the common tail */
	wr(answer, 12782 & ~3u, 0x01000000);	/* chip_num (byte 12782) */
	answer_len = 12816;
	CHECK(hd_chip_ioctl(3, VPD_GET_PLATFORM_INFO, &info, 0) == 0);
	CHECK(last_cmd == 0xb2105634UL);
	memcpy(&g_nvt.info, &info, sizeof(info));
	CHECK(info.graph_type == 2 && nvt_lcd(0)->lcd_fmt == 0x10 && rd(b, 8212) == 0xabc);
	CHECK(rd(info.rest, VPD_AU_GRAB_OFF) == 0x3ff && rd(info.rest, VPD_AU_RENDER_OFF) == 0x3ff);
	CHECK(nvt_chip_num() == 1);
	wr(b, 0, 3);
	CHECK(hd_chip_ioctl(3, VPD_UPDATE_PLATFORM_INFO, &info, 0) == 0);
	CHECK(last_cmd == 0x72105635UL && rd(last, 0) == 3 && rd(last, 12700) == 0xabc);

	memset(mi, 0, sizeof(*mi));
	mi->pool_info[0].ddr_id = 0;
	mi->pool_info[0].type = VPD_POOL_COMMON;
	mi->pool_info[0].attr = 1;
	mi->pool_info[0].size = 0x100000;
	mi->pool_info[0].start_addr = 0x12000000;
	mi->pool_info[0].blk_size = 0x100000;
	mi->pool_info[0].blk_cnt = 1;
	mi->pool_info[0].shared_pool[0] = VPD_POOL_END;
	mi->pool_info[0].add_to_ms = 1;
	CHECK(hd_chip_ioctl(3, VPD_SET_MEM_INIT, mi, 0) == 0);
	CHECK(last_cmd == 0x5000564aUL);
	CHECK(rd(last, 4) == VPD_POOL_COMMON && rd(last, 8) == 0x100000 && rd(last, 12) == 0x12000000);
	CHECK(rd(last, 24) == VPD_POOL_END && rd(last, 28) == 1 && rd(last, 32 + 8) == 0);
	free(mi);

	memset(answer, 0, 32);
	wr(answer, 4, VPD_POOL_DISP_IN(0));
	wr(answer, 8, 0x400000);
	wr(answer, 12, 0x13000000);
	wr(answer, 16, 0x400000);
	wr(answer, 20, 1);
	wr(answer, 24, VPD_POOL_END);
	answer_len = 32;
	memset(&q, 0, sizeof(q));
	q.type = VPD_POOL_DISP_IN(0);
	CHECK(hd_chip_ioctl(3, VPD_GET_POOL_INFO, &q, 0) == 0);
	CHECK(last_cmd == 0xc020564cUL && rd(last, 4) == VPD_POOL_DISP_IN(0));
	CHECK(q.size == 0x400000 && q.start_addr == 0x13000000 && q.blk_cnt == 1 && q.shared_pool[0] == VPD_POOL_END);

	memset(answer, 0, 64);
	wr(answer, 0, 0x12000000);
	wr(answer, 32, 0xe000000);
	answer_len = 64;
	CHECK(hd_chip_ioctl(4, NVTMEM_GET_DTS_HDAL_BASE, &hb, 0) == 0);
	CHECK(last_cmd == 0x80404d08UL && hb.base[0] == 0x12000000 && hb.size[0] == 0xe000000 && hb.ddr_id[1] == 1);
}

static void test_renumbered(void)
{
	ms_alloc_info_t a;
	uintptr_t t = NVTMEM_ALLOC_CACHEABLE | NVTMEM_ALLOC_MAP_ONLY;
	unsigned char spec[0xa0];
	int z = 0;

	memset(&a, 0, sizeof(a));
	strcpy(a.info.pool_name, "common_ddr0");
	CHECK(hd_chip_ioctl(3, USR_MS_ALLOC_BUFFER, &a, 0) == 0 && last_cmd == 0xc0404d01UL);
	CHECK(hd_chip_ioctl(3, USR_MS_FREE_BUFFER, &a, 0) == 0 && last_cmd == 0xc0404d02UL);
	CHECK(hd_chip_ioctl(3, VPD_CLEAR_ALL_BLK, &z, 0) == 0 && last_cmd == 0xc004564eUL);
	CHECK(hd_chip_ioctl(4, NVTMEM_ALLOC_TYPE, &t, 0) == 0 && last_cmd == 0x40044d04UL && rd(last, 0) == 1);
	t = NVTMEM_ALLOC_BUFFERABLE | NVTMEM_ALLOC_MAP_ONLY;
	CHECK(hd_chip_ioctl(4, NVTMEM_ALLOC_TYPE, &t, 0) == 0 && rd(last, 0) == 3);
	/* the decoder's HW spec: the codec blocks two words shorter */
	memset(answer, 0, 0x90);
	wr(answer, 16, 64);		/* H.264 first_align.w */
	wr(answer, 0x34 + 16, 32);	/* H.265 first_align.w */
	wr(answer, 0x6c + 16, 16);	/* JPEG align.w */
	answer_len = 0x90;
	CHECK(hd_chip_ioctl(3, _IOC(_IOC_READ | _IOC_WRITE, 'd', 102, 160), spec, 0) == 0);
	CHECK(last_cmd == 0xc0906466UL && rd(spec, 16) == 64 && rd(spec, 60 + 16) == 32 && rd(spec, 140) == 16);
}

static void test_display(void)
{
	static unsigned char u[sizeof(vpd_update_entity_t) + 268];
	vpd_update_entity_t h;
	vpd_clr_win_t cw;

	memset(&cw, 0, sizeof(cw));
	cw.in_width = 64;
	cw.in_height = 32;
	cw.in_fmt = 0x10;
	cw.in_buf = 0x40000;
	cw.out_x = 960;
	cw.out_h = 540;
	cw.mode = 1;
	CHECK(hd_chip_ioctl(3, VPD_CLEAR_WINDOW, &cw, 0) == 0 && last_cmd == 0x40505628UL);
	CHECK(rd(last, 0) == 64 && rd(last, 8) == 0x10 && rd(last, 12) == 0x40000 && rd(last, 20) == 960);
	CHECK(rd(last, 32) == 540 && rd(last, 36) == 1);

	/* a vpe's new crop: the graph id before the channel, the data 264 bytes */
	memset(&h, 0, sizeof(h));
	h.magic = VPD_ENTITY_MAGIC;
	h.len = sizeof(u);
	h.channel_fd.line_idx = 2;
	h.channel_fd.id = 1;
	h.channel_fd.gs_ver_id = 0x40000002;
	h.id = 1;
	h.entity.type = VPD_VPE_1_ENTITY;
	h.entity_offs = sizeof(h);
	memcpy(u, &h, sizeof(h));
	wr(u, sizeof(h) + 264, 0x12345678);
	CHECK(hd_chip_ioctl(3, VPD_UPDATE_ENTITY_SETTING, u, sizeof(u)) == 0 && last_cmd == VPD_UPDATE_ENTITY_SETTING);
	CHECK(rd(last, 4) == sizeof(h) + 264 && rd(last, 8) == 1 && rd(last, 12) == 2 && rd(last, 16) == 1);
	CHECK(rd(last, 20) == 0 && rd(last, 24) == 0 && rd(last, sizeof(h) - 4) == sizeof(h));
}

static void test_encoder(void)
{
	static usr_trigger_enc_t e;
	static vpd_multi_dout_t md[2];
	static vpd_pull_t pl;
	vpd_poll_obj_t po[2];
	vpd_poll_t p;
	vpd_get_copy_multi_bs_t h;
	unsigned int k;

	memset(&e, 0, sizeof(e));
	e.fd = 0x31000000;
	e.in.addr_pa = 0x12000000;
	e.out.addr_pa = 0x13000000;
	e.enc_type = 1;
	e.src_frame_rate = 30;
	e.fps_ratio = 0x10001;
	for (k = 0; k < sizeof(e.param); k += 4)
		wr(e.param, k, k / 4);
	e.queue_handle = 0x44;
	CHECK(hd_chip_ioctl(3, USR_PROC_TRIGGER_ADV_ENCODE, &e, 0) == 0 && last_cmd == 0xc2c05511UL);
	CHECK(rd(last, 4 + 4) == 0x12000000 && rd(last, 64 + 4) == 0x13000000 && rd(last, 224) == 1);
	CHECK(rd(last, 228) == 30 && rd(last, 232) == 0x10001 && rd(last, 696) == 0x44);
	/* the set: the rate control's last 16 bytes (words 39..42) left out */
	CHECK(rd(last, 236 + 4 * 38) == 38 && rd(last, 236 + 4 * 39) == 43 && rd(last, 236 + 448) == 116);

	memset(po, 0, sizeof(po));
	po[1].channel_fd.line_idx = 64;
	po[1].channel_fd.id = 1;
	po[1].event = 1;
	memset(&p, 0, sizeof(p));
	p.timeout_ms = 500;
	p.nr_poll = 2;
	p.poll_objs = (kulong)(uintptr_t)po;
	CHECK(hd_chip_ioctl(3, VPD_POLL, &p, 0) == 0 && last_cmd == VPD_POLL && rd(last, 4) == 2);

	memset(md, 0, sizeof(md));
	md[1].dout.channel_fd.line_idx = 64;
	md[1].dout.bs_buf_len = 4096;
	md[1].dout.bs_buf = 0x1000;
	memset(&h, 0, sizeof(h));
	h.nr_bs = 2;
	h.multi_bs = (kulong)(uintptr_t)md;
	CHECK(hd_chip_ioctl(3, VPD_GET_COPY_MULTI_DOUT, &h, 0) == 0 && last_cmd == VPD_GET_COPY_MULTI_DOUT);

	memset(answer, 0, 456);
	wr(answer, 44 + 12, 2761);	/* bs.bs_len */
	wr(answer, 44 + 20, 1);		/* bs.codec */
	wr(answer, 44 + 24, 3);		/* bs.slice_type */
	wr(answer, 44 + 64, 7);		/* bs.sps_offset */
	wr(answer, 208, 0x15000000);	/* buf_pa */
	wr(answer, 212, 2761);
	answer_len = 456;
	memset(&pl, 0, sizeof(pl));
	pl.channel_fd.line_idx = 64;
	pl.timeout_ms = 500;
	CHECK(hd_chip_ioctl(3, VPD_PULL_OUT_BUFFER, &pl, sizeof(pl)) == 0 && last_cmd == 0xc0e05618UL);
	CHECK(rd(last, 24) == 64 && rd(last, 216) == 500);
	CHECK(pl.bs_pa == 0x15000000 && pl.bs_len == 2761 && rd(pl.bs, 20) == 2761 && rd(pl.bs, 44) == 3);
	CHECK(rd(pl.bs, 88) == 7 && pl.dout.channel_fd.line_idx == 64);
	CHECK(hd_chip_ioctl(3, VPD_RELEASE_OUT_BUFFER, &pl.dout, sizeof(pl.dout)) == 0 && last_cmd == 0xc0e05619UL);
	CHECK(rd(last, 168) == 64);	/* the channel after the description */
}

#endif

static void test_refused(void)
{
	vpd_hdal_module_info_t m;
	int n = nr_ioctl;

	memset(&m, 0, sizeof(m));
	errno = 0;
	CHECK(hd_chip_ioctl(3, VPD_SET_HDAL_MODULE_INFO, &m, 0) < 0 && errno == ENOTTY);
	CHECK(hd_chip_ioctl(3, KFLOW_VIDEOENC_IOC_GET_HW_SPEC, &m, 0) < 0 && errno == ENOTTY);
	CHECK(nr_ioctl == n);
}

int main(void)
{
#if !KAPI_LP64
	test_dec_frame_size();
	test_triggers();
	test_osg();
	test_graph();
	test_platform();
	test_renumbered();
	test_display();
	test_encoder();
#endif
	test_refused();
	printf("abi68_test: %s (%d failures)\n", failures ? "FAILED" : "ok", failures);
	return failures != 0;
}
