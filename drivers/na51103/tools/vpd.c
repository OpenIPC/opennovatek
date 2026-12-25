// SPDX-License-Identifier: GPL-2.0
/*
 * vpd: exercise /dev/vpd (open_vpd).
 *
 *	vpd [all]	info, graph and queue tests
 *	vpd info	version, debug mode, spec/platform info, time, limits, notifications
 *	vpd graph	a datain -> dataout graph: set, apply, query, get fd, release
 *	vpd queue	user-trigger result queue: create, status, receive, destroy
 *	vpd ptr		pointers inside the structures that name kernel memory
 *			(KADDR, an AArch32 kernel's text) are refused with EFAULT:
 *			datain / dataout copies (before any channel is looked
 *			up), flush, VA info, log, QP table
 *	vpd mem		VPD_SET_MEM_INIT with one pool (needs gs), state, info, uninit;
 *			mmap: the HDAL area only, other memory needs CAP_SYS_RAWIO
 *	vpd pipe	the pool, then the graph over it (a gs link), released, uninit
 *	vpd cap		capture -> jpeg over a capture pool (needs entities registered
 *			for capture 0x10 engine 1 and jpeg 0x33 minor 2, e.g. em_selftest.ko),
 *			runs 2 s, then released; pools at the start of the HDAL area
 *	vpd dout	capture -> dataout (raw pictures): poll, copy 5 frames out, drops
 *	vpd din		datain -> jpeg: poll for write, put 5 bitstreams
 *	vpd trig	user-triggered jpeg encode and decode through a result queue
 *			(needs jpeg 0x33 and decoder 0x20 entities)
 *
 * The graph and mem tests need open_em and open_gs (gs_* calls); without
 * gs, open_vpd does not load. The pools go at the start of the board
 * tree's HDAL area (/hdal-memory/media, read from /proc/device-tree;
 * 0x06e00000 + 18 MiB, the AHB80N04R-MH-V3's, if the tree has none).
 * Exits non-zero if a check fails.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <linux/capability.h>
#include <kflow_common/vpd.h>
#include <kflow_common/em.h>

static int fd = -1;
/* a kernel address in the AArch32 build (2G/2G split): the kernel's text */
#define KADDR		0x80008000u
static unsigned int hdal_base = 0x06e00000, hdal_size = 0x1200000;

/* the tree's /hdal-memory/media: reg = <hi lo size>, big endian */
static void read_hdal_area(void)
{
	unsigned char c[12];
	FILE *f = fopen("/proc/device-tree/hdal-memory/media/reg", "rb");

	if (!f)
		return;
	if (fread(c, 1, sizeof(c), f) == sizeof(c)) {
		hdal_base = (unsigned int)c[4] << 24 | c[5] << 16 | c[6] << 8 | c[7];
		hdal_size = (unsigned int)c[8] << 24 | c[9] << 16 | c[10] << 8 | c[11];
	}
	fclose(f);
}
static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s (errno %d %s)\n", __func__, __LINE__, \
			#cond, errno, strerror(errno)); \
		failures++; \
	} \
} while (0)

static void test_info(void)
{
	vpd_version_t ver;
	vpd_gmlib_dbg_t dbg;
	static vpd_sys_info_t si;
	vpd_sys_spec_info_t spec;
	vpd_sig_info_t sig;
	vpd_hdal_max_fps_t mf;
	vpd_chk_trigger_buf_t cb;
	vpd_send_log_t lg;
	unsigned int ts, ts2[2];
	unsigned long long us;
	int v;
	char buf[64];

	CHECK(ioctl(fd, VPD_GET_PLATFORM_VERSION, &ver) == 0);
	printf("version %#x (%s %s)\n", ver.version, ver.compiler_date, ver.compiler_time);
	CHECK(ver.version == 0x10e);	/* "1.14" as libhdal reads it */
	CHECK(ioctl(fd, VPD_GET_GMLIB_DBG_MODE, &dbg) == 0);
	printf("gmlib dbg level %u mode %u quiet %u\n", dbg.dbg_level, dbg.dbg_mode, dbg.dbg_quiet);
	CHECK(ioctl(fd, VPD_GET_SYS_SPEC_INFO, &spec) == 0);
	CHECK(spec.h264_qp_ratio_table[0].qp == 20 && spec.h264_qp_ratio_table[0].ratio == 21);
	CHECK(spec.jpg_qp_ratio_table[0].qp == 100 && spec.jpg_qp_ratio_table[99].ratio == 12);
	CHECK(ioctl(fd, VPD_GET_PLATFORM_INFO, &si) == 0);
	/* unused entries read -1, or libhdal lists all 128 capture channels */
	CHECK((si.cap_info[127].word[0] & 0x1ff) == 0x1ff && (si.lcd_info[5].word[0] & 0xf) == 0xf);
	strcpy(si.graph_name, "vpd tool");
	si.lcd_info[1].lcd_fmt = 0x20;
	CHECK(ioctl(fd, VPD_UPDATE_PLATFORM_INFO, &si) == 0);
	memset(&si, 0, sizeof(si));
	CHECK(ioctl(fd, VPD_GET_PLATFORM_INFO, &si) == 0);
	CHECK(!strcmp(si.graph_name, "vpd tool") && si.lcd_info[1].lcd_fmt == 0x20);
	CHECK(ioctl(fd, VPD_ENV_UPDATE, buf) == 0);

	CHECK(ioctl(fd, VPD_GET_TIMESTAMP, &ts) == 0);
	CHECK(ioctl(fd, VPD_GET_TIMESTAMP2, ts2) == 0);
	CHECK(ioctl(fd, VPD_GET_JIFFIES_U64, &us) == 0);
	printf("nvt jiffies %u / %u, jiffies %u, hwclock %llu us\n", ts, ts2[0], ts2[1], us);
	CHECK(ts2[0] >= ts);

	mf.lcd_idx = 2;
	CHECK(ioctl(fd, VPD_GET_HDAL_MAX_FPS, &mf) == 0 && mf.fps == 30);
	mf.fps = 50;
	CHECK(ioctl(fd, VPD_SET_HDAL_MAX_FPS, &mf) == 0);
	mf.fps = 0;
	CHECK(ioctl(fd, VPD_GET_HDAL_MAX_FPS, &mf) == 0 && mf.fps == 50);
	mf.fps = 61;
	CHECK(ioctl(fd, VPD_SET_HDAL_MAX_FPS, &mf) < 0);
	mf.fps = 30;
	ioctl(fd, VPD_SET_HDAL_MAX_FPS, &mf);

	cb.type = 3;
	CHECK(ioctl(fd, VPD_GET_CHK_TRI_BUF_INFO, &cb) == 0 && cb.chk_in_buf == 1);
	cb.chk_in_buf = 0;
	CHECK(ioctl(fd, VPD_SET_CHK_TRI_BUF_INFO, &cb) == 0);
	cb.chk_in_buf = 1;
	CHECK(ioctl(fd, VPD_GET_CHK_TRI_BUF_INFO, &cb) == 0 && cb.chk_in_buf == 0);
	cb.chk_in_buf = 1;
	ioctl(fd, VPD_SET_CHK_TRI_BUF_INFO, &cb);

	v = 7;
	CHECK(ioctl(fd, VPD_SET_SIG_NR, &v) == 0);
	v = 0;
	CHECK(ioctl(fd, VPD_GET_SIG_NR, &v) == 0 && v == 7);
	CHECK(ioctl(fd, VPD_GET_SIG_INFO, &sig) == 0);
	CHECK(read(fd, &sig, sizeof(sig)) == 0);	/* no notification pending */

	lg.str = (unsigned int)(unsigned long)"vpd tool says hello\n";
	lg.length = strlen("vpd tool says hello\n");
	CHECK(ioctl(fd, VPD_SEND_LOGMSG, &lg) == 0);
	v = 0;
	CHECK(ioctl(fd, VPD_GET_MEM_INIT_STATE, &v) == 0);
	printf("mem init state %d\n", v);
	/* not implemented: fails, as the vendor fails an unknown entity */
	CHECK(ioctl(fd, VPD_POLL, buf) < 0);
}

/* ---- graph ---- */

static unsigned char g[4096];

static unsigned int add_entity(unsigned int *len, unsigned int *prev, unsigned int type,
			       unsigned int sn, unsigned int data_size, int pool)
{
	unsigned int head = *len;
	vpd_entity_t *e = (vpd_entity_t *)(g + head + VPD_ENTITY_HEAD_LEN);
	unsigned int magic = VPD_ENTITY_MAGIC_NUM;

	memcpy(g + head, &magic, 4);
	e->type = type;
	e->sn = sn;
	e->group_id = VPLIB_NULL_VALUE;
	e->pool[0].type = VPD_END_POOL;
	if (pool) {
		e->pool[0].enable = 1;
		e->pool[0].type = VPD_COMMON_POOL;
		strcpy(e->pool[0].name, "vpd_tool_buf");
		e->pool[0].dst_fmt = VPD_BUFTYPE_DATA;
		e->pool[0].size = 4096;
		e->pool[0].count_decuple = 20;
	}
	if (*prev)
		memcpy(g + *prev + 4, &head, 4);
	else
		((vpd_graph_t *)g)->entity_offs = head;
	*prev = head;
	*len = head + VPD_ENTITY_HEAD_LEN + sizeof(*e) + data_size;
	return head;
}

static int build_graph(void)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_din_entity_t *din;
	vpd_dout_entity_t *dout;
	unsigned int len = sizeof(*h), prev = 0, a, b, line[6];

	memset(g, 0, sizeof(g));
	strcpy(h->name, "vpd_tool");
	h->type = GRAPH_FILE_ENC;
	a = add_entity(&len, &prev, VPD_DIN_ENTITY_TYPE, EM_FD(TYPE_DATAIN, 0, 0, 1),
		       sizeof(*din), 1);
	din = (vpd_din_entity_t *)(g + a + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t));
	din->pch = 0;
	din->fmt = VPD_BUFTYPE_DATA;
	b = add_entity(&len, &prev, VPD_DOUT_ENTITY_TYPE, EM_FD(TYPE_DATAOUT, 0, 0, 1),
		       sizeof(*dout), 0);
	dout = (vpd_dout_entity_t *)(g + b + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t));
	dout->id = 1;
	h->entity_nr = 2;
	h->line_offs = len;
	line[0] = VPD_LINE_MAGIC_NUM;
	line[1] = 0;
	line[2] = 3;		/* line_idx */
	line[3] = 1;		/* links */
	line[4] = a;
	line[5] = b;
	memcpy(g + len, line, sizeof(line));
	len += sizeof(line);
	h->line_nr = 1;
	h->len = len;
	return len;
}

static void test_graph(void)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_graph_list_t list;
	vpd_query_graph_t q;
	vpd_get_fd_t gf;
	vpd_usr_proc_fd_t uf;
	int ids[VPD_MAX_GRAPH_ID + 1], id, r;

	build_graph();
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	id = h->id;
	printf("graph id %#x\n", id);
	CHECK(VPD_GRAPH_ID(id) >= 1 && VPD_GRAPH_ID(id) <= VPD_MAX_GRAPH_ID);

	list.array[0] = 1 << VPD_GRAPH_ID(id);
	r = ioctl(fd, VPD_APPLY, &list);
	printf("apply: %d\n", r);
	CHECK(r == 0);

	memset(ids, 0, sizeof(ids));
	q.id = 0;
	q.g_array = (unsigned int)(unsigned long)ids;
	CHECK(ioctl(fd, VPD_QUERY_GRAPH, &q) == 0);
	CHECK((unsigned int)ids[VPD_GRAPH_ID(id)] == VPD_GRAPH_ID(id));

	memset(&gf, 0, sizeof(gf));
	gf.channel_fd.id = id;
	gf.channel_fd.line_idx = 3;
	gf.type = VPD_DOUT_ENTITY_TYPE;
	CHECK(ioctl(fd, VPD_GET_FD, &gf) == 0);
	printf("dataout fd %#x\n", gf.get_fd);
	CHECK(EM_FD_TYPE(gf.get_fd) == TYPE_DATAOUT);
	gf.channel_fd.line_idx = 4;
	CHECK(ioctl(fd, VPD_GET_FD, &gf) == 0 && gf.get_fd == 0);

	memset(&uf, 0, sizeof(uf));
	uf.type = TYPE_DATAOUT;
	uf.minor = 1;
	r = ioctl(fd, VPD_ALLOC_USR_PROC_FD, &uf);
	CHECK(r > 0 && (unsigned int)r == (unsigned int)uf.fd);
	CHECK(EM_FD_TYPE(uf.fd) == TYPE_DATAOUT && EM_FD_MINOR(uf.fd) == 1);

	/* release: an empty graph in the same slot, applied */
	memset(g, 0, sizeof(vpd_graph_t));
	h->len = sizeof(vpd_graph_t);
	h->id = id;
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	memset(ids, 0, sizeof(ids));
	CHECK(ioctl(fd, VPD_QUERY_GRAPH, &q) == 0);
	CHECK(ids[VPD_GRAPH_ID(id)] == 0);

	/* a broken description is refused */
	build_graph();
	h->len -= 4;
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) < 0);
}

static void test_queue(void)
{
	usr_proc_queue_info_t qi;
	usr_proc_queue_status_t st;
	usr_proc_cap_cb_info_t ci;
	usr_proc_trigger_capture_t tc;
	int r;

	CHECK(ioctl(fd, USR_PROC_CREATE_CB_QUEUE, &qi) == 0 && qi.queue_handle);
	memset(&st, 0, sizeof(st));
	st.usr_proc_fd.fd = 1;
	st.queue_handle = qi.queue_handle;
	CHECK(ioctl(fd, USR_PROC_QUERY_STATUS, &st) == 0);
	CHECK(st.left_frames == 0 && st.done_frames == 0);
	memset(&ci, 0, sizeof(ci));
	ci.queue_handle = qi.queue_handle;
	ci.wait_ms = 20;
	r = ioctl(fd, USR_PROC_RECV_DATA_CAPTURE, &ci);
	CHECK(r < 0);	/* nothing queued: -15 after the wait */
	/* a trigger on a bad queue handle is refused before reaching usr_proc */
	memset(&tc, 0, sizeof(tc));
	tc.queue_handle = 0x1234;
	CHECK(ioctl(fd, USR_PROC_TRIGGER_CAPTURE, &tc) < 0);
	st.queue_handle = 0x1234;
	CHECK(ioctl(fd, USR_PROC_QUERY_STATUS, &st) < 0);
	CHECK(ioctl(fd, USR_PROC_DESTROY_CB_QUEUE, &qi) == 0);
	CHECK(ioctl(fd, USR_PROC_DESTROY_CB_QUEUE, &qi) < 0);
}

static void mem_init(void)
{
	static vpd_mem_init_t m;
	int i;

	memset(&m, 0, sizeof(m));
	m.pool_info[0].ddr_id = 0;
	m.pool_info[0].type = VPD_COMMON_POOL;
	m.pool_info[0].size = 0x100000;
	m.pool_info[0].start_addr = hdal_base;
	m.pool_info[0].add_to_ms = 1;
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		m.pool_info[0].shared_pool[i] = VPD_END_POOL;
	CHECK(ioctl(fd, VPD_SET_MEM_INIT, &m) == 0);
}

static void test_pipe(void)
{
	int v = 0;

	mem_init();
	test_graph();
	sleep(1);
	printf("mem uninit: %d\n", ioctl(fd, VPD_SET_MEM_UNINIT, &v));
}

/* VPD_SET_MEM_UNINIT fails while an old graph version still uses a pool */
static int mem_uninit_wait(void)
{
	int i, v = 0;

	for (i = 0; i < 50; i++) {
		if (!ioctl(fd, VPD_SET_MEM_UNINIT, &v))
			return 0;
		usleep(100000);
	}
	return -1;
}

static void test_cap(void)
{
	static vpd_mem_init_t m;
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_cap_entity_t *cap;
	vpd_mjpege_entity_t *jpg;
	vpd_entity_t *e;
	vpd_graph_list_t list;
	unsigned int len = sizeof(*h), prev = 0, a, b, line[6];
	int i, id;

	memset(&m, 0, sizeof(m));
	m.pool_info[0].type = VPD_ENC_CAP_OUT_POOL;
	m.pool_info[0].size = 0x400000;
	m.pool_info[0].start_addr = hdal_base;
	m.pool_info[0].add_to_ms = 1;
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		m.pool_info[0].shared_pool[i] = VPD_END_POOL;
	CHECK(ioctl(fd, VPD_SET_MEM_INIT, &m) == 0);

	memset(g, 0, sizeof(g));
	h->type = GRAPH_ENCODE;
	a = add_entity(&len, &prev, VPD_CAP_ENTITY_TYPE, EM_FD(TYPE_CAPTURE, 0, 1, 0),
		       sizeof(*cap), 0);
	e = (vpd_entity_t *)(g + a + VPD_ENTITY_HEAD_LEN);
	e->pool[0].enable = 1;
	e->pool[0].type = VPD_ENC_CAP_OUT_POOL;
	strcpy(e->pool[0].name, "cap0_out");
	e->pool[0].width = 1280;
	e->pool[0].height = 720;
	e->pool[0].dst_fmt = VPD_BUFTYPE_YUV420_SP;
	e->pool[0].size = 1280 * 720 * 3 / 2;
	e->pool[0].count_decuple = 20;
	cap = (vpd_cap_entity_t *)(e + 1);
	memset(cap, 0xfe, sizeof(*cap));
	cap->pch = 0;
	cap->cap_vch = 0;
	cap->dst_fmt = VPD_BUFTYPE_YUV420_SP;
	cap->src_bg_dim.w = cap->dst_bg_dim.w = cap->dst_rect.w = cap->crop_rect.w = 1280;
	cap->src_bg_dim.h = cap->dst_bg_dim.h = cap->dst_rect.h = cap->crop_rect.h = 720;
	cap->dst_rect.x = cap->dst_rect.y = cap->crop_rect.x = cap->crop_rect.y = 0;
	cap->target_fps = 25;
	cap->method = 0;
	cap->dma_number = 0;
	cap->auto_aspect_ratio = 0;
	cap->is_right_extend = 0;
	cap->flip_mode = 0;
	b = add_entity(&len, &prev, VPD_MJPEGE_ENTITY_TYPE, EM_FD(TYPE_JPEG_ENC, 0, 0, 2),
		       sizeof(*jpg), 0);
	jpg = (vpd_mjpege_entity_t *)(g + b + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t));
	memset(jpg, 0xfe, sizeof(*jpg));
	jpg->pch = 0;
	jpg->src_fmt = VPD_BUFTYPE_YUV420_SP;
	jpg->src_bg_dim.w = jpg->src_rect.w = 1280;
	jpg->src_bg_dim.h = jpg->src_rect.h = 720;
	jpg->src_rect.x = jpg->src_rect.y = 0;
	jpg->rc.quality = 80;
	h->entity_nr = 2;
	h->line_offs = len;
	line[0] = VPD_LINE_MAGIC_NUM;
	line[1] = 0;
	line[2] = 0;
	line[3] = 1;
	line[4] = a;
	line[5] = b;
	memcpy(g + len, line, sizeof(line));
	len += sizeof(line);
	h->line_nr = 1;
	h->len = len;
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	id = h->id;
	list.array[0] = 1 << VPD_GRAPH_ID(id);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	sleep(2);
	system("cat /proc/videograph/graph /proc/videograph/vpd/graph /proc/videograph/gs/stat 2>/dev/null");
	memset(g, 0, sizeof(vpd_graph_t));
	h->len = sizeof(vpd_graph_t);
	h->id = id;
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	sleep(1);
	system("cat /proc/videograph/graph");
	printf("mem uninit: %d\n", mem_uninit_wait());
}

static void pool_init(unsigned int type)
{
	static vpd_mem_init_t m;
	int i;

	memset(&m, 0, sizeof(m));
	m.pool_info[0].type = type;
	m.pool_info[0].size = 0x400000;
	m.pool_info[0].start_addr = hdal_base;
	m.pool_info[0].add_to_ms = 1;
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		m.pool_info[0].shared_pool[i] = VPD_END_POOL;
	CHECK(ioctl(fd, VPD_SET_MEM_INIT, &m) == 0);
}

static void release(int id)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_graph_list_t list;

	memset(g, 0, sizeof(vpd_graph_t));
	h->len = sizeof(vpd_graph_t);
	h->id = id;
	list.array[0] = 1 << VPD_GRAPH_ID(id);
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	CHECK(mem_uninit_wait() == 0);
}

/* two entities on line 0; returns the graph id */
static int two_entity_graph(unsigned int t1, unsigned int sn1, unsigned int sz1,
			    unsigned int t2, unsigned int sn2, unsigned int sz2,
			    unsigned int pool_type, unsigned int pool_size, void **d1, void **d2)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_entity_t *e;
	unsigned int len = sizeof(*h), prev = 0, a, b, line[6];

	memset(g, 0, sizeof(g));
	h->type = GRAPH_ENCODE;
	a = add_entity(&len, &prev, t1, sn1, sz1, 0);
	e = (vpd_entity_t *)(g + a + VPD_ENTITY_HEAD_LEN);
	e->pool[0].enable = 1;
	e->pool[0].type = pool_type;
	strcpy(e->pool[0].name, "tool_out");
	e->pool[0].width = 320;
	e->pool[0].height = 240;
	e->pool[0].dst_fmt = VPD_BUFTYPE_YUV420_SP;
	e->pool[0].size = pool_size;
	e->pool[0].count_decuple = 30;
	e->pool[0].win_size = pool_size;	/* variable pools */
	*d1 = e + 1;
	b = add_entity(&len, &prev, t2, sn2, sz2, 0);
	*d2 = g + b + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t);
	h->entity_nr = 2;
	h->line_offs = len;
	line[0] = VPD_LINE_MAGIC_NUM;
	line[1] = 0;
	line[2] = 0;
	line[3] = 1;
	line[4] = a;
	line[5] = b;
	memcpy(g + len, line, sizeof(line));
	len += sizeof(line);
	h->line_nr = 1;
	h->len = len;
	return len;
}

static void fill_cap(vpd_cap_entity_t *cap, unsigned int w, unsigned int h)
{
	memset(cap, 0xfe, sizeof(*cap));
	cap->pch = 0;
	cap->cap_vch = 0;
	cap->dst_fmt = VPD_BUFTYPE_YUV420_SP;
	cap->src_bg_dim.w = cap->dst_bg_dim.w = cap->dst_rect.w = cap->crop_rect.w = w;
	cap->src_bg_dim.h = cap->dst_bg_dim.h = cap->dst_rect.h = cap->crop_rect.h = h;
	cap->dst_rect.x = cap->dst_rect.y = cap->crop_rect.x = cap->crop_rect.y = 0;
	cap->target_fps = 25;
	cap->method = cap->dma_number = cap->auto_aspect_ratio = cap->is_right_extend = 0;
	cap->flip_mode = 0;
}

static void test_dout(void)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_graph_list_t list;
	vpd_cap_entity_t *cap;
	vpd_dout_entity_t *dout;
	static vpd_multi_dout_t md[2];
	static unsigned char frame[320 * 240 * 3 / 2];
	vpd_poll_obj_t po;
	vpd_poll_t pl;
	vpd_get_copy_multi_bs_t gc;
	unsigned int fsize = sizeof(frame);
	int id, i, r, got = 0;

	pool_init(VPD_ENC_CAP_OUT_POOL);
	two_entity_graph(VPD_CAP_ENTITY_TYPE, EM_FD(TYPE_CAPTURE, 0, 2, 0), sizeof(*cap),
			 VPD_DOUT_ENTITY_TYPE, EM_FD(TYPE_DATAOUT, 0, 0, 3), sizeof(*dout),
			 VPD_ENC_CAP_OUT_POOL, fsize, (void **)&cap, (void **)&dout);
	fill_cap(cap, 320, 240);
	dout->id = 3;
	dout->is_raw_out = 1;
	dout->raw_out_size = fsize;
	dout->src_frame_rate = 25;
	dout->fps_ratio = (1 << 16) | 1;
	dout->md_offset = 0;
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	id = h->id;
	list.array[0] = 1 << VPD_GRAPH_ID(id);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);

	for (i = 0; i < 5; i++) {
		memset(&po, 0, sizeof(po));
		po.channel_fd.id = id;
		po.channel_fd.line_idx = 0;
		po.event = VPD_POLL_READ;
		pl.timeout_ms = 1000;
		pl.nr_poll = 1;
		pl.poll_objs = (unsigned int)(unsigned long)&po;
		r = ioctl(fd, VPD_POLL, &pl);
		CHECK(r == 0 && po.revent.event == VPD_POLL_READ);
		if (i == 0)
			printf("poll: %d event %u bs_len %u extra %u dataout fd %#x\n", r,
			       po.revent.event, po.revent.bs_len, po.revent.extra_len,
			       po.channel_fd.gs_ver_id);
		memset(md, 0, sizeof(md));
		md[0].dout.channel_fd.id = id;
		md[0].dout.bs_buf = (unsigned int)(unsigned long)frame;
		md[0].dout.bs_buf_len = fsize;
		gc.nr_bs = 2;	/* the second entry has no graph id: skipped */
		gc.multi_bs = (unsigned int)(unsigned long)md;
		r = ioctl(fd, VPD_GET_COPY_MULTI_DOUT, &gc);
		CHECK(r == 1 && md[0].dout.retval == 0);
		CHECK(md[0].dout.bs.bitstream_type == 6 && md[0].dout.bs.bs_len == fsize);
		if (r == 1)
			got++;
		if (i == 0)
			printf("getcp: %d retval %d len %u type %u ts %llu new_bs %#x\n", r,
			       md[0].dout.retval, md[0].dout.bs.bs_len, md[0].dout.bs.bitstream_type,
			       (unsigned long long)md[0].dout.bs.timestamp, md[0].dout.bs.new_bs);
	}
	/* a captured picture by address (the capture's output buffer) */
	{
		static vpd_vg_buffer_t vb;
		static vpd_pull_t pu;
		vpd_get_fd_t gf;

		memset(&gf, 0, sizeof(gf));
		gf.channel_fd.id = id;
		gf.type = VPD_CAP_ENTITY_TYPE;
		CHECK(ioctl(fd, VPD_GET_FD, &gf) == 0 && gf.get_fd);
		memset(&vb, 0, sizeof(vb));
		vb.entity_fd = gf.get_fd;
		vb.post_handling = 1;
		vb.timeout_ms = 1000;
		r = ioctl(fd, VPD_GET_VG_BUFFER, &vb);
		printf("get vg buffer: %d pa %#lx size %u ddr %d %ux%u\n", r,
		       (unsigned long)vb.buffer_info.addr_pa,
		       vb.buffer_info.size, vb.buffer_info.ddr_id, vb.frame_info.dim.w,
		       vb.frame_info.dim.h);
		CHECK(r == 1 && vb.buffer_info.addr_pa && vb.frame_info.dim.w == 320);
		CHECK(ioctl(fd, VPD_RELEASE_VG_BUFFER, &vb) == 0);

		memset(&pu, 0, sizeof(pu));
		pu.channel_fd.id = id;
		pu.timeout_ms = 1000;
		r = ioctl(fd, VPD_PULL_OUT_BUFFER, &pu);
		printf("pull out: %d pa %#lx len %u ddr %u\n", r, (unsigned long)pu.bs_pa, pu.bs_len,
		       pu.ddr_id);
		CHECK(r == 0 && pu.bs_pa && pu.bs_len == fsize);
		pu.dout.channel_fd.id = id;
		CHECK(ioctl(fd, VPD_RELEASE_OUT_BUFFER, &pu.dout) == 0);
	}
	/* too small a buffer */
	md[0].dout.bs_buf_len = 100;
	usleep(100000);
	r = ioctl(fd, VPD_GET_COPY_MULTI_DOUT, &gc);
	CHECK(r == 0 && md[0].dout.retval == -2);
	printf("dout: %d frames copied; waiting 1 s without reading\n", got);
	sleep(1);
	system("cat /proc/videograph/vpd/dataout");
	release(id);
}

static void test_din(void)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_graph_list_t list;
	vpd_din_entity_t *din;
	vpd_mjpege_entity_t *jpg;
	static vpd_multi_din_t mi[1];
	static unsigned char bs[1000];
	vpd_poll_obj_t po;
	vpd_poll_t pl;
	vpd_put_copy_multi_bs_t pc;
	int id, i, r;

	pool_init(VPD_DISP_DEC_IN_POOL);
	two_entity_graph(VPD_DIN_ENTITY_TYPE, EM_FD(TYPE_DATAIN, 0, 0, 4), sizeof(*din),
			 VPD_MJPEGE_ENTITY_TYPE, EM_FD(TYPE_JPEG_ENC, 0, 0, 3), sizeof(*jpg),
			 VPD_DISP_DEC_IN_POOL, 0x10000, (void **)&din, (void **)&jpg);
	memset(din, 0, sizeof(*din));
	din->fmt = VPD_BUFTYPE_DATA;
	din->buf_dim.w = din->dim.w = 320;
	din->buf_dim.h = din->dim.h = 240;
	memset(jpg, 0xfe, sizeof(*jpg));
	jpg->pch = 0;
	jpg->src_fmt = VPD_BUFTYPE_YUV420_SP;
	jpg->src_bg_dim.w = jpg->src_rect.w = 320;
	jpg->src_bg_dim.h = jpg->src_rect.h = 240;
	jpg->src_rect.x = jpg->src_rect.y = 0;
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	id = h->id;
	list.array[0] = 1 << VPD_GRAPH_ID(id);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	for (i = 0; i < 5; i++) {
		memset(&po, 0, sizeof(po));
		po.channel_fd.id = id;
		po.event = VPD_POLL_WRITE;
		pl.timeout_ms = 1000;
		pl.nr_poll = 1;
		pl.poll_objs = (unsigned int)(unsigned long)&po;
		r = ioctl(fd, VPD_POLL, &pl);
		CHECK(r == 0 && po.revent.event == VPD_POLL_WRITE && po.revent.bs_len >= sizeof(bs));
		if (i == 0)
			printf("poll write: %d buffer %u datain fd %#x\n", r, po.revent.bs_len,
			       po.channel_fd.gs_ver_id);
		memset(mi, 0, sizeof(mi));
		memset(bs, i, sizeof(bs));
		mi[0].din.channel_fd.id = id;
		mi[0].din.bs_len = sizeof(bs);
		mi[0].din.bs_buf = (unsigned int)(unsigned long)bs;
		pc.nr_bs = 1;
		pc.timeout_ms = 1000;
		pc.multi_bs = (unsigned int)(unsigned long)mi;
		r = ioctl(fd, VPD_PUT_COPY_MULTI_DIN, &pc);
		CHECK(r == 0);
	}
	printf("din: 5 bitstreams put\n");
	system("cat /proc/videograph/vpd/dataout /proc/videograph/gs/stat 2>/dev/null | head -20");
	release(id);
}

static void test_trig(void)
{
	static usr_proc_trigger_adv_encode_t te;
	static usr_proc_trigger_decode_t td;
	usr_proc_queue_info_t qi;
	usr_proc_adv_enc_cb_info_t er;
	usr_proc_dec_cb_info_t dr;
	vpd_usr_proc_fd_t uf;
	unsigned int jfd, dfd;
	int r;

	pool_init(VPD_COMMON_POOL);
	memset(&uf, 0, sizeof(uf));
	uf.type = TYPE_JPEG_ENC;
	uf.minor = 5;
	jfd = ioctl(fd, VPD_ALLOC_USR_PROC_FD, &uf);
	uf.type = TYPE_DECODER;
	uf.minor = 1;
	dfd = ioctl(fd, VPD_ALLOC_USR_PROC_FD, &uf);
	printf("jpeg fd %#x decoder fd %#x\n", jfd, dfd);
	CHECK(ioctl(fd, USR_PROC_CREATE_CB_QUEUE, &qi) == 0);

	memset(&te, 0, sizeof(te));
	te.fd = jfd;
	te.in_frame_buffer.addr_pa = hdal_base;
	te.in_frame_buffer.size = 320 * 240 * 3 / 2;
	te.max_out_bs_buffer.addr_pa = hdal_base + 0x100000;
	te.max_out_bs_buffer.size = 0x10000;
	te.in_frame_info.type = VPD_BUFTYPE_YUV420_SP;
	te.in_frame_info.dim.w = 320;
	te.in_frame_info.dim.h = 240;
	te.enc_type = 0;
	te.jpeg.param.image_quality = 80;
	te.jpeg.param.src_dim.w = 320;
	te.jpeg.param.src_dim.h = 240;
	te.queue_handle = qi.queue_handle;
	te.p_user_data = 0x1234;
	r = ioctl(fd, USR_PROC_TRIGGER_ADV_ENCODE, &te);
	printf("trigger jpeg encode: %d\n", r);
	CHECK(r == 0);
	memset(&er, 0, sizeof(er));
	er.queue_handle = qi.queue_handle;
	er.wait_ms = 1000;
	r = ioctl(fd, USR_PROC_RECV_DATA_ADV_ENC, &er);
	printf("recv encode: %d fd %#x status %d user %#lx\n", r, er.fd, er.status,
	       (unsigned long)er.p_user_data);
	CHECK(r == 0 && er.p_user_data == 0x1234 && er.fd == jfd);

	memset(&td, 0, sizeof(td));
	td.fd = dfd;
	td.in_bs_buffer.addr_pa = hdal_base;
	td.in_bs_buffer.size = 4096;
	td.out_frame_buffer.addr_pa = hdal_base + 0x100000;
	td.out_frame_buffer.size = 320 * 240 * 3 / 2;
	td.decoded_out_frame_info.type = VPD_BUFTYPE_YUV420_SP;
	td.decoded_out_frame_info.dim.w = 320;
	td.decoded_out_frame_info.dim.h = 240;
	td.decoded_out_frame_info.src_fmt = 2;	/* h265 */
	td.queue_handle = qi.queue_handle;
	td.p_user_data = 0x5678;
	r = ioctl(fd, USR_PROC_TRIGGER_DECODE, &td);
	printf("trigger decode: %d\n", r);
	CHECK(r == 0);
	memset(&dr, 0, sizeof(dr));
	dr.queue_handle = qi.queue_handle;
	dr.wait_ms = 1000;
	r = ioctl(fd, USR_PROC_RECV_DATA_DEC, &dr);
	printf("recv decode: %d fd %#x status %d user %#lx\n", r, dr.fd, dr.status,
	       (unsigned long)dr.p_user_data);
	CHECK(r == 0 && dr.p_user_data == 0x5678 && dr.fd == dfd);
	CHECK(ioctl(fd, USR_PROC_DESTROY_CB_QUEUE, &qi) == 0);
	CHECK(mem_uninit_wait() == 0);
}

/* drops CAP_SYS_RAWIO from the effective set (root keeps the others) */
static int drop_rawio(void)
{
	struct __user_cap_header_struct h = { _LINUX_CAPABILITY_VERSION_3, 0 };
	struct __user_cap_data_struct d[2];

	if (syscall(SYS_capget, &h, d))
		return -1;
	d[CAP_SYS_RAWIO / 32].effective &= ~(1u << (CAP_SYS_RAWIO % 32));
	return (int)syscall(SYS_capset, &h, d);
}

/* mmap of /dev/vpd: the HDAL area always, kernel memory not */
static void test_mmap(void)
{
	void *m;

	m = mmap(NULL, 0x2000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, hdal_base);
	CHECK(m != MAP_FAILED);
	if (m != MAP_FAILED)
		munmap(m, 0x2000);
	if (drop_rawio()) {
		printf("mmap: cannot drop CAP_SYS_RAWIO, restriction not checked\n");
		return;
	}
	errno = 0;
	m = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x00008000);	/* kernel text */
	CHECK(m == MAP_FAILED && errno == EPERM);
	if (m != MAP_FAILED)
		munmap(m, 0x1000);
	/* across the area's end */
	m = mmap(NULL, 0x2000, PROT_READ, MAP_SHARED, fd,
		 hdal_base + hdal_size - 0x1000);
	CHECK(m == MAP_FAILED);
	m = mmap(NULL, 0x2000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, hdal_base | 0x80000000);
	CHECK(m != MAP_FAILED);		/* uncached (NONCACHE_FLAG) */
	if (m != MAP_FAILED)
		munmap(m, 0x2000);
}

static void test_mem(void)
{
	static vpd_mem_init_t m;
	vpd_pool_size_info_t pi;
	int i, v;

	memset(&m, 0, sizeof(m));
	m.pool_info[0].ddr_id = 0;
	m.pool_info[0].type = VPD_COMMON_POOL;
	m.pool_info[0].size = 0x100000;
	m.pool_info[0].start_addr = hdal_base;
	m.pool_info[0].add_to_ms = 1;
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		m.pool_info[0].shared_pool[i] = VPD_END_POOL;
	m.ddr_info[0] = hdal_base;
	printf("mem init: %d\n", ioctl(fd, VPD_SET_MEM_INIT, &m));
	CHECK(ioctl(fd, VPD_GET_MEM_INIT_STATE, &v) == 0 && v == 1);
	memset(&pi, 0, sizeof(pi));
	pi.type = VPD_COMMON_POOL;
	CHECK(ioctl(fd, VPD_GET_POOL_INFO, &pi) == 0 && pi.size == 0x100000);
	CHECK(ioctl(fd, VPD_SET_MEM_INIT, &m) < 0);	/* twice */
	{
		unsigned int ddr[32];

		memset(ddr, 0xff, sizeof(ddr));
		CHECK(ioctl(fd, VPD_GET_HDAL_DDR_INFO, ddr) == 0 && ddr[0] == m.ddr_info[0]);
	}
	v = 0;
	CHECK(ioctl(fd, VPD_SET_MEM_UNINIT, &v) == 0);
	CHECK(ioctl(fd, VPD_GET_MEM_INIT_STATE, &v) == 0 && v == 0);
	test_mmap();	/* last: it drops CAP_SYS_RAWIO */
}

/* ioctl(cmd, arg) is refused with EFAULT */
static int efault(unsigned long cmd, void *arg)
{
	errno = 0;
	return ioctl(fd, cmd, arg) == -1 && errno == EFAULT;
}

static void test_ptr(void)
{
	static vpd_multi_dout_t md;
	static vpd_multi_din_t mi;
	static unsigned char buf[4096];
	vpd_get_copy_multi_bs_t gc;
	vpd_put_copy_multi_bs_t pc;
	vpd_flush_data_t fl = { VPD_FLUSH_DIR_DMA_FROM_DEVICE, KADDR, 4096 };
	vpd_get_usr_va_info_t va = { KADDR, 0, 0 };
	vpd_send_log_t lg = { 16, KADDR };
	vpd_codec_qp_ratio_t qp = { 1, KADDR };

	/*
	 * KADDR is the kernel's only under an AArch32 kernel's 2G/2G split,
	 * where the stack lies below it; a 32-bit caller on the AArch64
	 * kernel (stack near 4 GiB) or a 64-bit one has it in user range
	 */
	if ((unsigned long)&gc >= KADDR || sizeof(long) != 4) {
		printf("ptr: skipped (no AArch32 kernel with a 2G/2G split)\n");
		return;
	}
	memset(&md, 0, sizeof(md));
	md.dout.channel_fd.id = 0x10001;	/* no such graph: the buffer is checked first */
	md.dout.bs_buf = KADDR;
	md.dout.bs_buf_len = 4096;
	gc.nr_bs = 1;
	gc.multi_bs = (unsigned long)&md;
	CHECK(efault(VPD_GET_COPY_MULTI_DOUT, &gc) && md.dout.retval == -EFAULT);
	memset(&mi, 0, sizeof(mi));
	mi.din.channel_fd.id = 0x10001;
	mi.din.bs_buf = KADDR;
	mi.din.bs_len = 64;
	pc.nr_bs = 1;
	pc.timeout_ms = 0;
	pc.multi_bs = (unsigned long)&mi;
	CHECK(efault(VPD_PUT_COPY_MULTI_DIN, &pc));
	CHECK(efault(VPD_FLUSH, &fl));
	fl.addr_va = (unsigned long)buf;
	CHECK(ioctl(fd, VPD_FLUSH, &fl) == 0);	/* the caller's own memory */
	CHECK(efault(VPD_GET_USR_VA_INFO, &va) && va.pa == 0);
	CHECK(efault(VPD_SEND_LOGMSG, &lg));
	CHECK(efault(VPD_SET_ENC_QP_RATIO, &qp));
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "all";
	int all = !strcmp(what, "all");

	read_hdal_area();
	fd = open("/dev/vpd", O_RDWR);
	if (fd < 0) {
		perror("/dev/vpd");
		return 2;
	}
	if (all || !strcmp(what, "info"))
		test_info();
	if (all || !strcmp(what, "graph"))
		test_graph();
	if (all || !strcmp(what, "queue"))
		test_queue();
	if (all || !strcmp(what, "ptr"))
		test_ptr();
	if (!strcmp(what, "mem"))
		test_mem();
	if (!strcmp(what, "pipe"))
		test_pipe();
	if (!strcmp(what, "cap"))
		test_cap();
	if (!strcmp(what, "dout"))
		test_dout();
	if (!strcmp(what, "din"))
		test_din();
	if (!strcmp(what, "trig"))
		test_trig();
	close(fd);
	printf("%s: %d failure(s)\n", what, failures);
	return failures ? 1 : 0;
}
