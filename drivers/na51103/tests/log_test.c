// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_log: printm ring, mmap-area rings, /proc/hdal/flow
 * keywords, the util_* entity table.
 */
#include "host.h"
#include "../log/log_logic.c"
#include "../log/vg_info_core.c"

static char joined[256];

static u32 join(const struct log_ring *r)
{
	struct log_seg s[2];
	u32 n = log_ring_segments(r, s);

	memcpy(joined, s[0].p, s[0].len);
	memcpy(joined + s[0].len, s[1].p, s[1].len);
	joined[s[0].len + s[1].len] = '\0';
	CHECK_EQ(s[0].len + s[1].len, n);
	return n;
}

static void test_ring(void)
{
	char buf[16];
	struct log_ring r;

	log_ring_init(&r, buf, sizeof(buf));
	CHECK_EQ(join(&r), 0);
	log_ring_put(&r, "abc\n", 4);
	log_ring_put(&r, "de\n", 3);
	CHECK_EQ(join(&r), 7);
	CHECK(!strcmp(joined, "abc\nde\n"));

	/* wrap: 7 + 12 = 19 > 16, the partial first line is dropped */
	log_ring_put(&r, "fghij\nklmno\n", 12);
	CHECK_EQ(r.used, 16);
	CHECK_EQ(r.wr, 3);
	join(&r);
	CHECK(!strcmp(joined, "de\nfghij\nklmno\n"));

	/* a write longer than the ring keeps its tail */
	log_ring_put(&r, "0123456789ABCDEFGHIJ\n", 21);
	join(&r);
	CHECK(!strcmp(joined, ""));	/* no newline before the end: one partial line */
	log_ring_put(&r, "x\n", 2);
	join(&r);
	CHECK(!strcmp(joined, "x\n"));

	log_ring_reset(&r);
	CHECK_EQ(join(&r), 0);
}

static void test_shm_ring(void)
{
	union {
		u32 w[4 + 8];
		char c[48];
	} m;
	char out[64];

	memset(&m, 0, sizeof(m));
	memcpy(m.c + 16, "HELLO", 5);
	m.w[0] = 5;
	CHECK_EQ(log_shm_ring_read(&m, 32, out), 5);
	CHECK(!memcmp(out, "HELLO", 5));

	/* wrapped at 2: "LLO" is the oldest part */
	m.w[2] = 2;
	CHECK_EQ(log_shm_ring_read(&m, 32, out), 5);
	CHECK(!memcmp(out, "LLOHE", 5));

	m.w[2] = 5;		/* wrap beyond len */
	CHECK_EQ(log_shm_ring_read(&m, 32, out), -1);
	m.w[2] = 0;
	m.w[0] = 33;		/* len beyond capacity */
	CHECK_EQ(log_shm_ring_read(&m, 32, out), -1);
}

static void test_flow(void)
{
	u32 f = FLOW_ERR_FLAG;	/* module default */
	char s[256];

	log_flow_describe(f, s, sizeof(s));
	CHECK(!strcmp(s, "\"err\""));
	CHECK_EQ(log_flow_apply(&f, "videocap"), 0);
	CHECK_EQ(f, FLOW_ERR_FLAG | FLOW_CAP_FLAG);
	CHECK_EQ(log_flow_apply(&f, "err"), 0);		/* toggles */
	CHECK_EQ(f, FLOW_CAP_FLAG);
	CHECK_EQ(log_flow_apply(&f, "dis"), 1);
	CHECK_EQ(f, FLOW_DISABLE_FLAG);
	CHECK_EQ(log_flow_apply(&f, "chkmem"), 0);	/* does not re-enable */
	CHECK_EQ(f, FLOW_DISABLE_FLAG | (1u << FLOW_CHKMEM_BIT));
	CHECK_EQ(log_flow_apply(&f, "vendor"), 0);
	CHECK_EQ(f, (1u << FLOW_CHKMEM_BIT) | FLOW_VENDOR_FLAG);
	CHECK_EQ(log_flow_apply(&f, "nonsense"), -1);
	CHECK_EQ(log_flow_apply(&f, "all"), 1);
	CHECK_EQ(f, 0xfffffffe);

	f = FLOW_ERR_FLAG | FLOW_COMMON_FLAG | FLOW_CAP_FLAG | FLOW_LV_FLAG;
	log_flow_describe(f, s, sizeof(s));
	CHECK(!strcmp(s, "\"err\"\"common\"\"videocap\"\"lv\""));
	/* truncated, never overflowing */
	CHECK_EQ(log_flow_describe(f, s, 12), 5);
	CHECK(!strcmp(s, "\"err\""));
}

static void test_hms(void)
{
	unsigned long h, m, s;

	log_hms(86400 * 3 + 13 * 3600 + 5 * 60 + 9, &h, &m, &s);
	CHECK_EQ(h, 13);
	CHECK_EQ(m, 5);
	CHECK_EQ(s, 9);
	log_hms(-5, &h, &m, &s);
	CHECK_EQ(h + m + s, 0);
}

static void test_pa_in_bank(void)
{
	CHECK(log_pa_in_bank(0x10000000, 0x100000, 0x10000000));
	CHECK(log_pa_in_bank(0x10000000, 0x100000, 0x100fffff));	/* last byte */
	CHECK(!log_pa_in_bank(0x10000000, 0x100000, 0x10100000));
	CHECK(!log_pa_in_bank(0x10000000, 0x100000, 0x0fffffff));
	CHECK(log_pa_in_bank(0xf0000000, 0x10000000, 0xffffffff));	/* top of 4 GiB */
	CHECK(!log_pa_in_bank(0x10000000, 0, 0x10000000));
}

static void test_vg_info(void)
{
	VOS_LIST_HEAD(head);
	vg_info_item_t a, b, c;
	vg_info_item_t *it;
	char line[96];

	/* a set on an unknown fd makes the item */
	CHECK_EQ(vgi_set(&head, 0x31000001, VGI_SET_NAME, 0, "enc0", &a), 0);
	CHECK_EQ(vgi_set(&head, 0x31000001, VGI_SET_BINDFD, 0x21000901, NULL, NULL), 1);
	CHECK_EQ(vgi_set(&head, 0x31000001, VGI_SET_VCH, 3, NULL, NULL), 1);
	CHECK_EQ(vgi_set(&head, 0x31000001, VGI_SET_GRAPH_TYPE, TYPE_ENCODE, NULL, NULL), 1);
	CHECK_EQ(vgi_set(&head, 0x10000002, VGI_SET_PCH, 7, NULL, &b), 0);
	/* refused values; no spare for a new fd */
	CHECK_EQ(vgi_set(&head, 0x31000001, VGI_SET_VCH, (int)VG_INFO_UNSET, NULL, NULL), -1);
	CHECK_EQ(vgi_set(&head, 0x31000001, VGI_SET_NAME, 0, "", NULL), -1);
	CHECK_EQ(vgi_set(&head, 0x55, VGI_SET_VCH, 1, NULL, NULL), -1);

	it = vgi_find(&head, VGI_FD, 0x31000001, NULL);
	CHECK(it == &a);
	CHECK_EQ(it->vch, 3);
	CHECK_EQ(it->pch, 0);
	CHECK(vgi_find(&head, VGI_NAME, 0, "enc0") == &a);
	CHECK(vgi_find(&head, VGI_NAME, 0, "enc1") == NULL);
	CHECK(vgi_find(&head, VGI_BINDFD, 0x21000901, NULL) == &a);
	CHECK(vgi_find(&head, VGI_PCH, 7, NULL) == &b);
	CHECK_EQ(b.name[0], '\0');

	/* bindfd + fd type (top byte) */
	CHECK_EQ(vgi_fd_by_bindfd(&head, 0x21000901, 0x31), 0x31000001);
	CHECK_EQ(vgi_fd_by_bindfd(&head, 0x21000901, 0x10), 0);

	/* name truncation */
	CHECK_EQ(vgi_set(&head, 0x40000003, VGI_SET_NAME, 0,
			 "a_very_long_entity_name_that_goes_on_and_on", &c), 0);
	CHECK_EQ(strlen(c.name), INFO_MAX_NAME_LEN);

	vgi_format(&a, line, sizeof(line));
	CHECK(!strcmp(line, "0x21000901(8_0)      enc0                0x31000001  3  \n"));

	CHECK_EQ(vgi_unlink(&b), 0);
	CHECK(vgi_find(&head, VGI_PCH, 7, NULL) == NULL);
	CHECK_EQ(vgi_unlink(&b), -1);	/* magic cleared */
	CHECK_EQ(vgi_unlink(&a), 0);
	CHECK_EQ(vgi_unlink(&c), 0);
	CHECK(vos_list_empty(&head));
}

int main(void)
{
	test_ring();
	test_shm_ring();
	test_flow();
	test_hms();
	test_pa_in_bank();
	test_vg_info();
	TEST_DONE();
}
