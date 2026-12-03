// SPDX-License-Identifier: GPL-2.0
/*
 * vdec68_e2e.ko: on-target test of the NA51068 decode path end to end --
 * usr_proc's decode trigger (what /dev/vpd's USR_PROC_TRIGGER_DECODE
 * runs), em, open_kflow_videodec's NA51068 layer, open_h26xdec -- with
 * the streams of ../../../na51103/tests/h26xdec_data.h: the 176x144
 * H.264 IDR + 5 P and the x265 IDR + 5 P, each picture into its own
 * buffer at DST_BG_DIM 192x192 (16-aligned is enough on NA51068). Checked:
 * the trigger's result (decoded size and vpd type: 0x10 for H.264, 0x13,
 * 16x2 tiles, for H.265) and every picture against ffmpeg's (FNV-1a of Y
 * and of UV). With kdrv_jpg68_stub.ko (or a kdrv_jpg) loaded, a JPEG job
 * too: 64x48, type 0x14 (the stub fills the picture with a pattern). Every
 * check is logged; "vdec68_e2e: PASS" at the end. Test only.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <kwrap/cpu.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>
#include "h26xdec_data.h"

#define W	176
#define H	144
#define BG	192
#define OUT_SZ	(BG * BG * 3 / 2 + BG * BG * 5 / 16 + 64)

static int checks, failures;

#define E2E_CHECK(cond, fmt, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("vdec68_e2e: FAIL line %d: %s: " fmt "\n", __LINE__, #cond, ##__VA_ARGS__); \
	} \
} while (0)

static void buf(usr_buffer_info_t *b, void *va, int size)
{
	memset(b, 0, sizeof(*b));
	b->addr_va = (unsigned int)(uintptr_t)va;
	b->addr_pa = va ? (unsigned int)virt_to_phys(va) : 0;
	b->size = size;
}

static u32 fnv(const u8 *p, int rows, int w, int stride, int tiled)
{
	u32 h = 0x811c9dc5;
	int r, x;

	for (r = 0; r < rows; r++)
		for (x = 0; x < w; x++) {
			u8 v = tiled ? p[(r / 2) * 2 * stride + (x / 16) * 32 + (r & 1) * 16 + x % 16] :
				       p[r * stride + x];

			h = (h ^ v) * 0x01000193;
		}
	return h;
}

static void test_h26x(int h265, u8 *bs, u8 **out)
{
	const char *name = h265 ? "H.265" : "H.264";
	const unsigned char *const *aus = h265 ? hevc_aus : bp_aus;
	const unsigned int *lens = h265 ? hevc_lens : bp_lens;
	const u32 *yh = h265 ? hevc_y_fnv : bp_y_fnv, *uvh = h265 ? hevc_uv_fnv : bp_uv_fnv;
	usr_buffer_info_t in, o, none;
	usr_video_frame_info_t info;
	unsigned int fd, i;
	int r, ok = 0;

	fd = usr_alloc_fd(USR_ENTITY_TYPE_DECODER, 0, 0, h265 ? 3 : 2);
	E2E_CHECK(fd, "%s: no fd", name);
	if (!fd)
		return;
	buf(&none, NULL, 0);
	for (i = 0; i < 6; i++) {
		u32 y, uv;

		memcpy(bs, aus[i], lens[i]);
		vos_cpu_dcache_sync((VOS_ADDR)bs, ALIGN(lens[i], 64), VOS_DMA_TO_DEVICE);
		memset(out[i], 0, OUT_SZ);
		vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SZ, VOS_DMA_BIDIRECTIONAL);
		buf(&in, bs, lens[i]);
		buf(&o, out[i], OUT_SZ);
		memset(&info, 0, sizeof(info));
		info.dim.w = BG;
		info.dim.h = BG;
		info.src_fmt = h265 ? 0x93 : 0x92;
		info.max_ref_num = 3;
		r = usr_trigger_video_decode(fd, &in, &o, &none, &none, &none, &none, &info, NULL, NULL);
		E2E_CHECK(r == 0, "%s picture %u: trigger returned %d", name, i, r);
		if (r)
			break;
		vos_cpu_dcache_sync((VOS_ADDR)out[i], OUT_SZ, VOS_DMA_FROM_DEVICE);
		y = fnv(out[i], H, W, BG, h265);
		uv = fnv(out[i] + BG * BG, H / 2, W, BG, h265);
		pr_info("vdec68_e2e: %s picture %u: %ux%u type %#x y %08x/%08x uv %08x/%08x\n", name, i,
			info.dim.w, info.dim.h, info.type, y, yh[i], uv, uvh[i]);
		E2E_CHECK(info.dim.w == W && info.dim.h == H, "%s picture %u: %ux%u", name, i,
			  info.dim.w, info.dim.h);
		E2E_CHECK(info.type == (h265 ? VPD_BUFTYPE_YUV420_16x2 : VPD_BUFTYPE_YUV420_SP),
			  "%s picture %u: type %#x", name, i, info.type);
		E2E_CHECK(y == yh[i] && uv == uvh[i], "%s picture %u: not ffmpeg's", name, i);
		ok += y == yh[i] && uv == uvh[i];
	}
	pr_info("vdec68_e2e: %s: %d/6 pictures match ffmpeg\n", name, ok);
	usr_stop_fd(fd);
	usr_free_fd(fd);
}

/* SOI, SOF0 64x48 4:2:0, EOI: enough for kdrv_jpg68_stub */
static const u8 tiny_jpeg[] = {
	0xff, 0xd8,
	0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x30, 0x00, 0x40, 0x03,
	0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
	0xff, 0xd9,
};

static void test_jpeg(u8 *bs, u8 *out)
{
	usr_buffer_info_t in, o, none;
	usr_video_frame_info_t info;
	unsigned int fd;
	int r;

	if (!__symbol_get("kdrv_videodec_jpeg_trigger")) {
		pr_info("vdec68_e2e: no kdrv_jpg: JPEG not tested\n");
		return;
	}
	__symbol_put("kdrv_videodec_jpeg_trigger");
	fd = usr_alloc_fd(USR_ENTITY_TYPE_DECODER, 0, 0, 4);
	E2E_CHECK(fd, "JPEG: no fd");
	if (!fd)
		return;
	memcpy(bs, tiny_jpeg, sizeof(tiny_jpeg));
	memset(out, 0, OUT_SZ);
	buf(&none, NULL, 0);
	buf(&in, bs, sizeof(tiny_jpeg));
	buf(&o, out, OUT_SZ);
	memset(&info, 0, sizeof(info));
	info.dim.w = 64;
	info.dim.h = 48;
	info.src_fmt = 0x91;
	r = usr_trigger_video_decode(fd, &in, &o, &none, &none, &none, &none, &info, NULL, NULL);
	pr_info("vdec68_e2e: JPEG: trigger %d, %ux%u type %#x, Y %*ph\n", r, info.dim.w, info.dim.h,
		info.type, 8, out + 64 * 3);
	E2E_CHECK(r == 0, "JPEG: trigger returned %d", r);
	E2E_CHECK(info.dim.w == 64 && info.dim.h == 48 && info.type == 0x14,
		  "JPEG: %ux%u type %#x", info.dim.w, info.dim.h, info.type);
	/* the stub's pattern, through the kernel virtual address kflow passed */
	E2E_CHECK(out[64 * 3 + 5] == 8 && out[64 * 48] == 0x80, "JPEG: picture not written");
	usr_stop_fd(fd);
	usr_free_fd(fd);
}

static int __init e2e_init(void)
{
	u8 *bs = kmalloc(65536, GFP_KERNEL), *out[6] = { 0 };
	int i;

	for (i = 0; i < 6; i++)
		out[i] = bs ? kmalloc(OUT_SZ, GFP_KERNEL) : NULL;
	if (!bs || !out[5]) {
		pr_err("vdec68_e2e: no memory\n");
		failures++;
		goto out;
	}
	test_h26x(0, bs, out);
	test_h26x(1, bs, out);
	test_jpeg(bs, out[0]);
out:
	for (i = 0; i < 6; i++)
		kfree(out[i]);
	kfree(bs);
	pr_info("vdec68_e2e: %s (%d checks, %d failed)\n", failures ? "FAIL" : "PASS", checks,
		failures);
	return 0;
}

static void __exit e2e_exit(void)
{
}

module_init(e2e_init);
module_exit(e2e_exit);
MODULE_LICENSE("GPL");
