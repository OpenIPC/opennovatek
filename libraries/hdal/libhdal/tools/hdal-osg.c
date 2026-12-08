// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-osg: stamps and masks on a virtual display (videoout device 2..5),
 * which has no screen: a frame pushed to one of its windows comes back
 * from pull_out_buf with the display's started stamps and masks drawn
 * into it by the OSG. Every result printed, the frames printed base64 for
 * a host check.
 *
 *   hdal-osg [-i] [-d DEV]
 *
 *   -i      lay the memory pools first (as a board's module_init does)
 *   -d DEV  the virtual display (default 2)
 *
 * A 320x240 YUV420 frame (Y = (x + 2y) & 0xff; Cr = x, Cb = y of the pixel pair,
 * NV21) is pushed three times: with an ARGB1555 stamp (64x32 at (16, 16),
 * left half red, right half green, an 8-pixel transparent stripe in the
 * middle; alpha 7), a solid mask in mask palette colour 1 at (96, 16)-(160,
 * 64), a hollow one in colour 2 at (176, 16)-(240, 64) and a 16x16 mosaic
 * at (16, 96)-(112, 192) started ("on"); with the masks stopped ("stamp");
 * with everything stopped ("off"). Frames: "=== osg <name> fmt <pxlfmt>
 * <w>x<h> <bytes> crc <crc32>", base64 lines "B ...", "=== end".
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "hdal.h"
#include "hdal-base.h"

#define R(what, r, fmt, ...)	printf("R %-28s = %d" fmt "\n", what, (int)(r), ##__VA_ARGS__)
#define FW	320
#define FH	240


static int init_pools(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	struct nvtmem_hdal_base hb;
	HD_RESULT r;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || hdal_base_ioctl(fd, &hb) < 0) {
		printf("hdal-osg: no HDAL memory base: %s\n", strerror(errno));
		return -1;
	}
	close(fd);
	memset(&cfg, 0, sizeof(cfg));
	cfg.pool_info[0].type = HD_COMMON_MEM_COMMON_POOL;
	cfg.pool_info[0].blk_size = 256 * 1024;
	cfg.pool_info[0].blk_cnt = 4;
	cfg.pool_info[0].ddr_id = DDR_ID0;
	cfg.pool_info[0].start_addr = hb.base[0];
	cfg.pool_info[1].type = HD_COMMON_MEM_OSG_POOL;
	cfg.pool_info[1].blk_size = 64 * 1024;
	cfg.pool_info[1].blk_cnt = 1;
	cfg.pool_info[1].ddr_id = DDR_ID0;
	cfg.pool_info[1].start_addr = hb.base[0] + 4 * 256 * 1024;
	r = hd_common_mem_init(&cfg);
	R("hd_common_mem_init", r, "");
	return r == HD_OK ? 0 : -1;
}

struct buf {
	HD_COMMON_MEM_VB_BLK blk;
	UINTPTR pa;
	unsigned char *va;
	UINT32 size;
};

static int get_buf(struct buf *b, HD_COMMON_MEM_POOL_TYPE pool, UINT32 size)
{
	b->size = size;
	b->blk = hd_common_mem_get_block(pool, size, DDR_ID0);
	if (b->blk == HD_COMMON_MEM_VB_INVALID_BLK)
		return -1;
	b->pa = hd_common_mem_blk2pa(b->blk);
	b->va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, b->pa, size);
	return b->va ? 0 : -1;
}

static void dump(const char *name, const unsigned char *p, unsigned int n)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned int crc = 0xffffffffu, i, k, l = 0;
	char line[80];

	for (i = 0; i < n; i++)
		for (crc ^= p[i], k = 0; k < 8; k++)
			crc = crc >> 1 ^ (0xedb88320u & -(crc & 1));
	printf("=== osg %s fmt %08x %ux%u %u crc %08x\n", name, (unsigned int)HD_VIDEO_PXLFMT_YUV420, FW, FH, n, ~crc);
	for (i = 0; i < n; i += 3) {
		unsigned int v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);

		line[l++] = t[v >> 18];
		line[l++] = t[(v >> 12) & 63];
		line[l++] = i + 1 < n ? t[(v >> 6) & 63] : '=';
		line[l++] = i + 2 < n ? t[v & 63] : '=';
		if (l == 76 || i + 3 >= n) {
			line[l] = 0;
			printf("B %s\n", line);
			l = 0;
		}
	}
	printf("=== end\n");
}

static void fill_frame(unsigned char *p)
{
	unsigned int x, y;

	for (y = 0; y < FH; y++)
		for (x = 0; x < FW; x++)
			p[y * FW + x] = (unsigned char)(x + 2 * y);
	for (y = 0; y < FH / 2; y++)
		for (x = 0; x < FW; x += 2) {
			p[FW * FH + y * FW + x] = (unsigned char)x;		/* Cr */
			p[FW * FH + y * FW + x + 1] = (unsigned char)(2 * y);	/* Cb */
		}
}

static HD_PATH_ID win, osg[4];
static struct buf frame, stamp;

static void push_pull(const char *name)
{
	HD_VIDEO_FRAME f, o;
	HD_RESULT r;

	fill_frame(frame.va);
	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.ddr_id = DDR_ID0;
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.dim.w = FW;
	f.dim.h = FH;
	f.phy_addr[0] = frame.pa;
	f.phy_addr[1] = frame.pa + FW * FH;
	f.loff[0] = f.loff[1] = FW;
	f.blk = frame.blk;
	r = hd_videoout_push_in_buf(win, &f, NULL, 500);
	R("push_in_buf", r, " (%s)", name);
	memset(&o, 0, sizeof(o));
	r = hd_videoout_pull_out_buf(win, &o, 1000);
	R("pull_out_buf", r, " pa %#lx (frame %#lx)", (unsigned long)o.phy_addr[0], (unsigned long)frame.pa);
	/*
	 * the OSG draws into the pushed frame: a result without an address
	 * (the NT9832x SDK's library leaves it 0 on NA51068) is that frame too
	 */
	if (r == HD_OK && (o.phy_addr[0] == frame.pa || !o.phy_addr[0]))
		dump(name, frame.va, FW * FH * 3 / 2);
}

#define R1555(r, g, b)	(0x8000 | (r) << 10 | (g) << 5 | (b))

static void mask_rect(HD_UPOINT *p, UINT32 x0, UINT32 y0, UINT32 x1, UINT32 y1)
{
	p[0].x = x0; p[0].y = y0;
	p[1].x = x1; p[1].y = y0;
	p[2].x = x1; p[2].y = y1;
	p[3].x = x0; p[3].y = y1;
}

int main(int argc, char **argv)
{
	int init = 0, o;
	unsigned int dev = 2, x, y, k;
	HD_OSG_STAMP_IMG img;
	HD_OSG_STAMP_ATTR at;
	HD_OSG_MASK_ATTR m;
	HD_OSG_MOSAIC_ATTR z;
	HD_PALETTE_TBL pal;
	UINT32 tbl[3] = { 0, 0xa0a03050u, 0x5050c040u };
	uint16_t *px;
	HD_RESULT r;

	while ((o = getopt(argc, argv, "id:")) != -1) {
		if (o == 'i')
			init = 1;
		else if (o == 'd')
			dev = atoi(optarg);
		else
			return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	r = hd_common_init(0);
	R("hd_common_init", r, "");
	if (init && init_pools() < 0)
		return 1;
	r = hd_videoout_init();
	R("hd_videoout_init", r, "");
	if (get_buf(&frame, HD_COMMON_MEM_COMMON_POOL, FW * FH * 3 / 2) < 0 ||
	    get_buf(&stamp, HD_COMMON_MEM_OSG_POOL, 64 * 32 * 2) < 0) {
		printf("hdal-osg: no blocks\n");
		return 1;
	}
	px = (uint16_t *)stamp.va;
	for (y = 0; y < 32; y++)
		for (x = 0; x < 64; x++)
			px[y * 64 + x] = x >= 28 && x < 36 ? 0 : x < 32 ? R1555(31, 0, 0) : R1555(0, 31, 0);
	r = hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, 0), &win);
	R("open window", r, " %#x", (unsigned)win);
	r = hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, HD_STAMP_EX(0)), &osg[0]);
	R("open stamp 0", r, " %#x", (unsigned)osg[0]);
	for (k = 0; k < 3; k++) {
		r = hd_videoout_open(HD_VIDEOOUT_IN(dev, 0), HD_VIDEOOUT_OUT(dev, HD_MASK_EX(k)), &osg[1 + k]);
		R("open mask", r, " %u %#x", k, (unsigned)osg[1 + k]);
	}
	memset(&img, 0, sizeof(img));
	img.fmt = HD_VIDEO_PXLFMT_ARGB1555;
	img.dim.w = 64;
	img.dim.h = 32;
	img.p_addr = stamp.pa;
	img.ddr_id = DDR_ID0;
	R("set OUT_STAMP_IMG", hd_videoout_set(osg[0], HD_VIDEOOUT_PARAM_OUT_STAMP_IMG, &img), "");
	memset(&at, 0, sizeof(at));
	at.alpha = 7;
	at.position.x = 16;
	at.position.y = 16;
	R("set OUT_STAMP_ATTR", hd_videoout_set(osg[0], HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR, &at), "");
	memset(&pal, 0, sizeof(pal));
	pal.table_size = 3;
	pal.p_table = tbl;
	R("set OUT_PALETTE_TABLE (mask)", hd_videoout_set(osg[1], HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE, &pal), "");
	memset(&m, 0, sizeof(m));
	m.type = HD_OSG_MASK_TYPE_SOLID;
	m.color = 1;
	m.alpha = 255;
	mask_rect(m.position, 96, 16, 160, 64);
	R("set OUT_MASK_ATTR solid", hd_videoout_set(osg[1], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &m), "");
	m.type = HD_OSG_MASK_TYPE_HOLLOW;
	m.color = 2;
	mask_rect(m.position, 176, 16, 240, 64);
	R("set OUT_MASK_ATTR hollow", hd_videoout_set(osg[2], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &m), "");
	mask_rect(m.position, 176, 16, 180, 64);
	R("set OUT_MASK_ATTR too narrow", hd_videoout_set(osg[2], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &m), "");
	m.position[1].y = 17;
	R("set OUT_MASK_ATTR not a rectangle", hd_videoout_set(osg[2], HD_VIDEOOUT_PARAM_OUT_MASK_ATTR, &m), "");
	memset(&z, 0, sizeof(z));
	z.type = HD_OSG_MASK_TYPE_SOLID;
	z.alpha = 255;
	z.mosaic_blk_w = z.mosaic_blk_h = 16;
	mask_rect(z.position, 16, 96, 112, 192);
	R("set OUT_MOSAIC_ATTR", hd_videoout_set(osg[3], HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR, &z), "");
	z.type = HD_OSG_MASK_TYPE_HOLLOW;
	R("set OUT_MOSAIC_ATTR hollow", hd_videoout_set(osg[3], HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR, &z), "");
	R("set OUT_STAMP_BUF", hd_videoout_set(osg[0], HD_VIDEOOUT_PARAM_OUT_STAMP_BUF, &img), "");
	R("start stamp and masks", hd_videoout_start_list(osg, 4), "");
	push_pull("on");
	R("stop masks", hd_videoout_stop_list(osg + 1, 3), "");
	push_pull("stamp");
	R("stop stamp", hd_videoout_stop(osg[0]), "");
	push_pull("off");
	for (k = 0; k < 4; k++)
		R("close osg", hd_videoout_close(osg[k]), " %u", k);
	R("close window", hd_videoout_close(win), "");
	R("hd_videoout_uninit", hd_videoout_uninit(), "");
	hd_common_mem_munmap(frame.va, frame.size);
	hd_common_mem_munmap(stamp.va, stamp.size);
	hd_common_mem_release_block(frame.blk);
	hd_common_mem_release_block(stamp.blk);
	hd_common_uninit();
	return 0;
}
