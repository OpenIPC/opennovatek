// SPDX-License-Identifier: GPL-2.0
/*
 * osg68: exercise /dev/kflow_osg on NA51068 (open_kflow_osg, or the
 * vendor's kflow_osg.ko 0.0.009 for comparison) the way the HDAL in
 * Sofia does: colour tables, graphic and mask windows of a channel,
 * hardware limits, and the NA51068 init command. Exits non-zero if a
 * check fails.
 *
 *   osg68             run the checks
 *   osg68 spec        print the hardware limits for every operation,
 *                     target type, mosaic size and window y (one line
 *                     each, to compare two modules' answers)
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_common/em.h>
#include <kflow_videoosg/osg_ioctl68.h>

static int fails, checks;

#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		fails++; \
		fprintf(stderr, "osg68: line %d: %s failed (errno %d)\n", __LINE__, #cond, \
			errno); \
	} \
} while (0)

static int spec_all(int fd)
{
	static const unsigned int types[] = { 0x00, 0x10, 0x11, 0x12, 0x13, 0x20, 0x21, 0x22,
					      0x23, 0x30, 0x40, 0x110, 0x120 };
	static const unsigned int msc[] = { 0, 4, 8, 16, 32, 64 };
	static const unsigned int ys[] = { 0, 4, 8, 16, 24 };
	KFLOW_OSG_HW_SPEC_INFO s;
	KFLOW_OSG_HW_SPEC_ROT r;
	unsigned int op, t, m, y;
	int ret, rr;

	for (op = 0; op < 4; op++)
		for (t = 0; t < sizeof(types) / sizeof(types[0]); t++)
			for (m = 0; m < (op == OSG_OP_MOSAIC ? 6u : 1u); m++)
				for (y = 0; y < (op == OSG_OP_MOSAIC ? 5u : 1u); y++) {
					memset(&s, 0, sizeof(s));
					s.op = op;
					s.tar_type = types[t];
					s.src_msc_sz = msc[m];
					s.src_y = ys[y];
					ret = ioctl(fd, IOCTL_OSG_GET_HW_SPEC_INFO, &s);
					memset(&r, 0, sizeof(r));
					r.op = op;
					r.tar_type = types[t];
					rr = ioctl(fd, IOCTL_OSG_GET_HW_SPEC_ROT, &r);
					printf("op %u type 0x%x msc %u y %u: %d tar %ux%u/%ux%u "
					       "src %ux%u/%u,%u,%u,%u | rot %d %u\n",
					       op, types[t], msc[m], ys[y], ret < 0 ? -errno : ret,
					       s.tar_max_dim.w, s.tar_max_dim.h, s.tar_align_lv.w,
					       s.tar_align_lv.h, s.src_max_dim.w, s.src_max_dim.h,
					       s.src_align_lv.x, s.src_align_lv.y, s.src_align_lv.w,
					       s.src_align_lv.h, rr < 0 ? -errno : rr,
					       r.src_rot_supt);
				}
	return 0;
}

int main(int argc, char **argv)
{
	struct osg_graph_palette_table_t pal, pal2;
	struct osg_graph_colorkey_table_t ck, ck2;
	struct osg_mask_palette_table_t mp, mp2;
	struct osg_window_info_t w[3], w2[3];
	struct osg_mask_mosaic_win_t m[2], m2[2];
	struct multi_osg_window_info_t wi;
	struct multi_osg_mask_mosaic_win_info_t mi;
	struct osg_init_drv_parameter_t ip;
	KFLOW_OSG_HW_SPEC_INFO s;
	unsigned int chfd = EM_FD(TYPE_OSG, 0, 0, 3);
	int fd, i;

	fd = open("/dev/kflow_osg", O_RDWR);
	if (fd < 0) {
		perror("/dev/kflow_osg");
		return 1;
	}
	if (argc >= 2 && !strcmp(argv[1], "spec"))
		return spec_all(fd);

	/* init: already done at load, so 0 whatever the parameters */
	memset(&ip, 0, sizeof(ip));
	ip.parameter_size = sizeof(ip);
	ip.osg_driver_parameter.max_minor = 4;
	ip.osg_driver_parameter.max_win = 16;
	CHECK(ioctl(fd, IOCTL_OSG_INIT_DRIVER, &ip) == 0);
	/* NA51103's init / uninit commands are unknown here */
	CHECK(ioctl(fd, 0x40044bcb, &i) < 0 && errno == EFAULT);
	CHECK(ioctl(fd, 0x4bcc, 0) < 0 && errno == EFAULT);
	CHECK(ioctl(fd, _IOWR('K', 77, int), &s) < 0 && errno == EFAULT);

	for (i = 0; i < 16; i++) {
		pal.tbl[i] = (osg_color_argb_t){ 0xff, i, 2 * i, 3 * i };
		ck.tbl[i] = (osg_color_argb_t){ 0, 0x10 + i, 0x20, 0x30 };
		mp.tbl[i] = (osg_color_ycbcr_t){ 0x10, 0x10, 0x80 + i, 0x80 };
	}
	CHECK(ioctl(fd, IOCTL_OSG_SET_GRAPH_PALETTE_TABLE, &pal) == 0);
	CHECK(ioctl(fd, IOCTL_OSG_SET_GRAPH_COLORKEY_TABLE, &ck) == 0);
	CHECK(ioctl(fd, IOCTL_OSG_SET_MASK_PALETTE_TABLE, &mp) == 0);
	memset(&pal2, 0, sizeof(pal2));
	memset(&ck2, 0, sizeof(ck2));
	memset(&mp2, 0, sizeof(mp2));
	CHECK(ioctl(fd, IOCTL_OSG_GET_GRAPH_PALETTE_TABLE, &pal2) == 0);
	CHECK(ioctl(fd, IOCTL_OSG_GET_GRAPH_COLORKEY_TABLE, &ck2) == 0);
	CHECK(ioctl(fd, IOCTL_OSG_GET_MASK_PALETTE_TABLE, &mp2) == 0);
	CHECK(!memcmp(&pal, &pal2, sizeof(pal)));
	CHECK(!memcmp(&ck, &ck2, sizeof(ck)));
	CHECK(!memcmp(&mp, &mp2, sizeof(mp)));

	memset(w, 0, sizeof(w));
	for (i = 0; i < 3; i++) {
		w[i].enable = i != 1;
		w[i].osg_idx = 2 - i;
		w[i].st_grap.type = i;
		w[i].st_grap.width = 64;
		w[i].st_grap.height = 32;
		w[i].st_grap.pa_addr = 0x09700000 + i * 0x10000;
		w[i].st_disp.pos_x = 16 * i;
		w[i].st_disp.fg_alpha = 7;
		w[i].st_disp.align_type = OSG_ALIGN_TOP_LEFT;
	}
	wi = (struct multi_osg_window_info_t){ chfd, 3, w };
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_WINDOW, &wi) == 0);
	memset(w2, 0, sizeof(w2));
	wi.osg_window_info = w2;
	CHECK(ioctl(fd, IOCTL_OSG_GET_MULTI_WINDOW, &wi) == 0);
	CHECK(!memcmp(w, w2, sizeof(w)));
	wi.num_osg_window = 0;
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_WINDOW, &wi) < 0 && errno == EFAULT);
	wi = (struct multi_osg_window_info_t){ EM_FD(TYPE_VPE, 0, 0, 3), 3, w };
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_WINDOW, &wi) < 0);
	w[2].st_grap.pa_addr = 0;	/* enabled without a graphic: stored */
	wi.fd = chfd;
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_WINDOW, &wi) == 0);
	w[2].osg_idx = 128;		/* past max_win: stored, never drawn */
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_WINDOW, &wi) == 0);

	memset(m, 0, sizeof(m));
	m[0].enable = 1;
	m[0].mask_idx = 0;
	m[0].st_pos[0].pos_x = 10;
	m[0].st_pos[2].pos_x = 50;
	m[0].st_pos[2].pos_y = 20;
	m[0].alpha = 128;
	m[0].pal_sel = 4;
	m[1] = m[0];
	m[1].mask_idx = 1;
	m[1].mosaic_en = 1;
	m[1].mosaic_blk_sz.w = m[1].mosaic_blk_sz.h = 16;
	mi = (struct multi_osg_mask_mosaic_win_info_t){ chfd, 2, m };
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_MASK, &mi) == 0);
	memset(m2, 0, sizeof(m2));
	mi.st_mask_mosaic_win = m2;
	CHECK(ioctl(fd, IOCTL_OSG_GET_MULTI_MASK, &mi) == 0);
	CHECK(!memcmp(m, m2, sizeof(m)));
	mi.num_osg_mask_mosaic = 30000;
	CHECK(ioctl(fd, IOCTL_OSG_GET_MULTI_MASK, &mi) < 0);

	memset(&s, 0, sizeof(s));
	s.op = OSG_OP_GRAPH;
	s.tar_type = 0x10;	/* YUV420 */
	CHECK(ioctl(fd, IOCTL_OSG_GET_HW_SPEC_INFO, &s) == 0);
	CHECK(s.tar_max_dim.w == 4096 && s.src_align_lv.w == 4 && s.src_align_lv.y == 2);
	s.op = 5;
	CHECK(ioctl(fd, IOCTL_OSG_GET_HW_SPEC_INFO, &s) < 0);

	/* leave the channel empty again */
	memset(w, 0, sizeof(w));
	wi = (struct multi_osg_window_info_t){ chfd, 1, w };
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_WINDOW, &wi) == 0);
	memset(m, 0, sizeof(m));
	mi = (struct multi_osg_mask_mosaic_win_info_t){ chfd, 1, m };
	CHECK(ioctl(fd, IOCTL_OSG_SET_MULTI_MASK, &mi) == 0);
	close(fd);
	printf("osg68: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
