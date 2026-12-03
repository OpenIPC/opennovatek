// SPDX-License-Identifier: GPL-2.0
/*
 * vpd68: exercise /dev/vpd, /dev/ms and /dev/gs through the NA51068 user
 * ABI (include/kflow_common/vpd68.h), as the NT98321/NT98323 App does.
 *
 *	vpd68 [all]	info, mem, graph and queue tests
 *	vpd68 info	platform information (the whole 12816-byte block round
 *			trip), spec table, time, unknown NA51068-only calls
 *	vpd68 mem	VPD_SET_MEM_INIT with the SDK's 44-byte pool entries,
 *			pool information, uninit
 *	vpd68 graph	a datain (24-byte SDK data) -> dataout graph: set, apply,
 *			query, get fd, release; GS_IOC_GET_LEFT_FRAMES on it
 *	vpd68 queue	result queue: status, an empty VPE receive, a refused trigger
 *	vpd68 cap	capture -> mjpege (64-byte SDK data) over a capture pool
 *			(needs entities for capture 0x10 engine 1 and jpeg 0x33
 *			minor 2, e.g. em_selftest.ko), 2 s, released
 *
 * Pools go at POOL_PA (0x10800000): the boards' HDAL area, above the 256 MiB
 * the qemu smoke test gives Linux. Exits non-zero if a check fails.
 */
#include <errno.h>
#include <stddef.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_common/vpd68.h>
#include <kflow_common/em.h>

#define POOL_PA		0x10800000

static int fd = -1;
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
	static unsigned char si[VPD68_SYS_INFO_SIZE];
	vpd68_sys_spec_info_t spec;
	vpd68_adjust_timestamp_t at = { 1, 0, 10 };
	unsigned long long ms;
	unsigned int ts;

	CHECK(ioctl(fd, VPD68_GET_PLATFORM_INFO, si) == 0);
	strcpy((char *)si + offsetof(vpd_sys_info_t, graph_name), "vpd68 tool");
	si[VPD68_SYS_INFO_SIZE - 1] = 0x5a;	/* NA51068's tail (audio, dec/enc info) */
	si[VPD68_SYS_INFO_SHARED + 3] = 0xa5;
	CHECK(ioctl(fd, VPD68_UPDATE_PLATFORM_INFO, si) == 0);
	memset(si, 0, sizeof(si));
	CHECK(ioctl(fd, VPD68_GET_PLATFORM_INFO, si) == 0);
	CHECK(!strcmp((char *)si + offsetof(vpd_sys_info_t, graph_name), "vpd68 tool"));
	CHECK(si[VPD68_SYS_INFO_SIZE - 1] == 0x5a && si[VPD68_SYS_INFO_SHARED + 3] == 0xa5);

	CHECK(ioctl(fd, VPD68_GET_SYS_SPEC_INFO, &spec) == 0);
	CHECK(spec.h264_qp_ratio_table[0].qp == 20 && spec.jpg_qp_ratio_table[0].qp == 100);

	CHECK(ioctl(fd, VPD_GET_TIMESTAMP, &ts) == 0);
	CHECK(ioctl(fd, VPD_GET_JIFFIES_U64, &ms) == 0);
	printf("nvt jiffies %u ms, u64 %llu ms\n", ts, ms);
	CHECK(ms >= ts && ms - ts < 1000);
	CHECK(ioctl(fd, VPD68_ADJUST_TIMESTAMP, &at) == 0);
}

static void mem_init(unsigned int type, unsigned int size)
{
	static vpd68_mem_init_t m;
	int i;

	memset(&m, 0, sizeof(m));
	m.pool_info[0].type = type;
	m.pool_info[0].size = size;
	m.pool_info[0].start_addr = POOL_PA;
	m.pool_info[0].add_to_ms = 1;
	for (i = 0; i < VPD68_SHARED_POOL_NUM; i++)
		m.pool_info[0].shared_pool[i] = VPD_END_POOL;
	CHECK(ioctl(fd, VPD68_SET_MEM_INIT, &m) == 0);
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

static void test_mem(void)
{
	vpd68_pool_size_info_t pi;
	int v = 0;

	mem_init(VPD_COMMON_POOL, 0x100000);
	CHECK(ioctl(fd, VPD_GET_MEM_INIT_STATE, &v) == 0 && v == 1);
	memset(&pi, 0, sizeof(pi));
	pi.type = VPD_COMMON_POOL;
	CHECK(ioctl(fd, VPD68_GET_POOL_INFO, &pi) == 0);
	printf("pool %u: %#x bytes at %#x\n", pi.type, pi.size, pi.start_addr);
	CHECK(pi.size == 0x100000 && pi.start_addr == POOL_PA);
	CHECK(mem_uninit_wait() == 0);
	CHECK(ioctl(fd, VPD_GET_MEM_INIT_STATE, &v) == 0 && v == 0);
}

/* ---- graphs in the SDK layout ---- */

static unsigned char g[4096];

/* entity data sizes in the SDK layout */
static unsigned int ent_size(unsigned int type)
{
	switch (type) {
	case VPD_DIN_ENTITY_TYPE:	return sizeof(vpd68_din_entity_t);
	case VPD_DOUT_ENTITY_TYPE:	return sizeof(vpd_dout_entity_t);
	case VPD_CAP_ENTITY_TYPE:	return sizeof(vpd_cap_entity_t);
	case VPD_MJPEGE_ENTITY_TYPE:	return sizeof(vpd68_mjpege_entity_t);
	}
	return 0;
}

/* an entity's sn as the NA51068 HDAL gives it: chip [19:16], engine [15:8], minor [7:0] */
#define SN68(type, chip, engine, minor) \
	((unsigned int)(type) << 24 | (chip) << 16 | (engine) << 8 | (minor))

static unsigned int add_entity(unsigned int *len, unsigned int *prev, unsigned int type,
			       unsigned int sn)
{
	unsigned int head = *len;
	vpd_entity_t *e = (vpd_entity_t *)(g + head + VPD_ENTITY_HEAD_LEN);
	unsigned int magic = VPD_ENTITY_MAGIC_NUM;

	memcpy(g + head, &magic, 4);
	e->type = type;
	e->sn = sn;
	e->group_id = VPLIB_NULL_VALUE;
	e->pool[0].type = VPD_END_POOL;
	if (*prev)
		memcpy(g + *prev + 4, &head, 4);
	else
		((vpd_graph_t *)g)->entity_offs = head;
	*prev = head;
	*len = head + VPD_ENTITY_HEAD_LEN + sizeof(*e) + ent_size(type);
	return head;
}

static void *edata(unsigned int head)
{
	return g + head + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t);
}

static void add_line(unsigned int *len, unsigned int idx, unsigned int a, unsigned int b)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	unsigned int line[6] = { VPD_LINE_MAGIC_NUM, 0, idx, 1, a, b };

	h->line_offs = *len;
	memcpy(g + *len, line, sizeof(line));
	*len += sizeof(line);
	h->line_nr = 1;
	h->len = *len;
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
}

static void test_graph(void)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd68_din_entity_t *din;
	vpd_dout_entity_t *dout;
	vpd_entity_t *e;
	vpd_graph_list_t list;
	vpd_query_graph_t q;
	vpd_get_fd_t gf;
	gs68_left_frames_t lf;
	int ids[VPD_MAX_GRAPH_ID + 1], id, gs;
	unsigned int len = sizeof(*h), prev = 0, a, b;

	mem_init(VPD_COMMON_POOL, 0x100000);
	memset(g, 0, sizeof(g));
	strcpy(h->name, "vpd68");
	h->type = GRAPH_FILE_ENC;
	a = add_entity(&len, &prev, VPD_DIN_ENTITY_TYPE, SN68(TYPE_DATAIN, 0, 0, 1));
	e = (vpd_entity_t *)(g + a + VPD_ENTITY_HEAD_LEN);
	e->pool[0].enable = 1;
	e->pool[0].type = VPD_COMMON_POOL;
	strcpy(e->pool[0].name, "vpd68_buf");
	e->pool[0].dst_fmt = VPD_BUFTYPE_DATA;
	e->pool[0].size = 4096;
	e->pool[0].count_decuple = 20;
	din = edata(a);
	din->fmt = VPD_BUFTYPE_DATA;
	din->buf_dim.w = 64;
	din->buf_dim.h = 64;
	b = add_entity(&len, &prev, VPD_DOUT_ENTITY_TYPE, SN68(TYPE_DATAOUT, 0, 0, 1));
	dout = edata(b);
	dout->id = 1;
	h->entity_nr = 2;
	add_line(&len, 3, a, b);

	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	id = h->id;
	printf("graph id %#x\n", id);
	CHECK(VPD_GRAPH_ID(id) >= 1 && VPD_GRAPH_ID(id) <= VPD_MAX_GRAPH_ID);
	list.array[0] = 1 << VPD_GRAPH_ID(id);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	memset(ids, 0, sizeof(ids));
	q.id = 0;
	q.g_array = (unsigned int)(unsigned long)ids;
	CHECK(ioctl(fd, VPD_QUERY_GRAPH, &q) == 0);
	CHECK((unsigned int)ids[VPD_GRAPH_ID(id)] == VPD_GRAPH_ID(id));
	memset(&gf, 0, sizeof(gf));
	gf.channel_fd.id = id;
	gf.channel_fd.line_idx = 3;
	gf.type = VPD_DIN_ENTITY_TYPE;
	CHECK(ioctl(fd, VPD_GET_FD, &gf) == 0 && EM_FD_TYPE(gf.get_fd) == TYPE_DATAIN);

	/*
	 * The dataout's counts: what waits on its input and how many buffers
	 * the line's head (the datain) has. It has no output, so the call
	 * reports a failure (as the vendor's does) after filling the rest in.
	 */
	gf.type = VPD_DOUT_ENTITY_TYPE;
	CHECK(ioctl(fd, VPD_GET_FD, &gf) == 0 && EM_FD_TYPE(gf.get_fd) == TYPE_DATAOUT);
	gs = open("/dev/gs", O_RDWR);
	CHECK(gs >= 0);
	if (gs >= 0) {
		lf.entity_fd = gf.get_fd;
		lf.number_of_frames = lf.done_frames = lf.dti_buf_cnt = 0x12345;
		ioctl(gs, GS68_IOC_GET_LEFT_FRAMES, &lf);
		printf("dataout: %u left, %u buffers at the head\n", lf.number_of_frames,
		       lf.dti_buf_cnt);
		CHECK(lf.number_of_frames != 0x12345 && lf.dti_buf_cnt != 0x12345);
		close(gs);
	}
	release(id);
	memset(ids, 0, sizeof(ids));
	CHECK(ioctl(fd, VPD_QUERY_GRAPH, &q) == 0 && ids[VPD_GRAPH_ID(id)] == 0);
	CHECK(mem_uninit_wait() == 0);

	/* a description whose length does not match is refused */
	h->len = sizeof(*h) + 4;
	h->entity_offs = sizeof(*h);
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) < 0);
}

static void test_queue(void)
{
	usr_proc_queue_info_t qi;
	usr_proc_queue_status_t st;
	usr68_proc_vpe_cb_info_t vi;
	usr68_proc_trigger_capture_t tc;

	CHECK(ioctl(fd, USR_PROC_CREATE_CB_QUEUE, &qi) == 0 && qi.queue_handle);
	memset(&st, 0, sizeof(st));
	st.usr_proc_fd.fd = 1;
	st.queue_handle = qi.queue_handle;
	CHECK(ioctl(fd, USR_PROC_QUERY_STATUS, &st) == 0);
	memset(&vi, 0, sizeof(vi));
	vi.queue_handle = qi.queue_handle;
	vi.wait_ms = 20;
	vi.p_user_data = 0x1234;
	CHECK(ioctl(fd, USR68_PROC_RECV_DATA_VPE, &vi) < 0);	/* nothing queued */
	memset(&tc, 0, sizeof(tc));
	tc.queue_handle = 0x1234;
	CHECK(ioctl(fd, USR68_PROC_TRIGGER_CAPTURE, &tc) < 0);	/* bad queue */
	CHECK(ioctl(fd, USR_PROC_DESTROY_CB_QUEUE, &qi) == 0);
}

static void test_cap(void)
{
	vpd_graph_t *h = (vpd_graph_t *)g;
	vpd_cap_entity_t *cap;
	vpd68_mjpege_entity_t *jpg;
	vpd_entity_t *e;
	vpd_graph_list_t list;
	unsigned int len = sizeof(*h), prev = 0, a, b;
	int id;

	mem_init(VPD_ENC_CAP_OUT_POOL, 0x400000);
	memset(g, 0, sizeof(g));
	h->type = GRAPH_ENCODE;
	a = add_entity(&len, &prev, VPD_CAP_ENTITY_TYPE, SN68(TYPE_CAPTURE, 0, 1, 0));
	e = (vpd_entity_t *)(g + a + VPD_ENTITY_HEAD_LEN);
	e->pool[0].enable = 1;
	e->pool[0].type = VPD_ENC_CAP_OUT_POOL;
	strcpy(e->pool[0].name, "cap0_out");
	e->pool[0].width = 1280;
	e->pool[0].height = 720;
	e->pool[0].dst_fmt = VPD_BUFTYPE_YUV420_SP;
	e->pool[0].size = 1280 * 720 * 3 / 2;
	e->pool[0].count_decuple = 20;
	cap = edata(a);
	memset(cap, 0xfe, sizeof(*cap));
	cap->pch = cap->cap_vch = 0;
	cap->dst_fmt = VPD_BUFTYPE_YUV420_SP;
	cap->src_bg_dim.w = cap->dst_bg_dim.w = cap->dst_rect.w = cap->crop_rect.w = 1280;
	cap->src_bg_dim.h = cap->dst_bg_dim.h = cap->dst_rect.h = cap->crop_rect.h = 720;
	cap->dst_rect.x = cap->dst_rect.y = cap->crop_rect.x = cap->crop_rect.y = 0;
	cap->target_fps = 25;
	cap->method = cap->dma_number = cap->auto_aspect_ratio = cap->is_right_extend = 0;
	cap->flip_mode = 0;
	b = add_entity(&len, &prev, VPD_MJPEGE_ENTITY_TYPE, SN68(TYPE_JPEG_ENC, 0, 0, 2));
	jpg = edata(b);
	memset(jpg, 0xfe, sizeof(*jpg));
	jpg->pch = 0;
	jpg->src_fmt = VPD_BUFTYPE_YUV420_SP;
	jpg->src_bg_dim.w = jpg->src_rect.w = 1280;
	jpg->src_bg_dim.h = jpg->src_rect.h = 720;
	jpg->src_rect.x = jpg->src_rect.y = 0;
	jpg->rc.mode = VPUSR_RC_MODE_CBR68;
	jpg->rc.quality = 80;
	jpg->rc.src_frame_rate = 25;
	jpg->rc.fps_ratio = 0x00010001;
	h->entity_nr = 2;
	add_line(&len, 0, a, b);
	CHECK(ioctl(fd, VPD_SET_GRAPH, g) == 0);
	id = h->id;
	list.array[0] = 1 << VPD_GRAPH_ID(id);
	CHECK(ioctl(fd, VPD_APPLY, &list) == 0);
	sleep(2);
	if (system("cat /proc/videograph/graph /proc/videograph/gs/stat 2>/dev/null") < 0)
		failures++;
	release(id);
	sleep(1);
	printf("mem uninit: %d\n", mem_uninit_wait());
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "all";
	int all = !strcmp(what, "all");

	fd = open("/dev/vpd", O_RDWR);
	if (fd < 0) {
		perror("/dev/vpd");
		return 2;
	}
	if (all || !strcmp(what, "info"))
		test_info();
	if (all || !strcmp(what, "mem"))
		test_mem();
	if (all || !strcmp(what, "graph"))
		test_graph();
	if (all || !strcmp(what, "queue"))
		test_queue();
	if (!strcmp(what, "cap"))
		test_cap();
	close(fd);
	printf("%s: %d failure(s)\n", what, failures);
	return failures ? 1 : 0;
}
