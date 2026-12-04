// SPDX-License-Identifier: GPL-2.0
/*
 * venc_e2e.ko: on-target test of the whole encode path -- usr_proc's
 * trigger API, em, open_kflow_videoenc, open_kdrv_venc / open_kdrv_jpg
 * (and open_nvt_vencrc if loaded) -- the way HDAL's user triggers use it.
 *
 * It encodes a 320x240 NV12 gradient: H.264 and H.265 (five pictures each,
 * synchronous, then two with a callback), both again from a YUV420 SCE
 * buffer (three pictures each) and JPEG (two pictures), and
 * checks what comes back: a bitstream length, the slice type (the first
 * picture I), Annex-B start codes, the parameter set NAL units on the
 * IDR, JPEG SOI/EOI. Every check is logged ("venc_e2e: ... PASS/FAIL");
 * insmod fails (-EINVAL) if one does not hold. Test only.
 * With dump_bs=1 (the default) the H.264 / H.265 pictures also go to the
 * log for venc_psnr.py, which decodes them on the host (../venc_bs_dump.h).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/completion.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <kwrap/cpu.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>
#include "../venc_bs_dump.h"

#define W		320
#define H		240
#define FRAME_SZ	(W * H * 3 / 2)
#define SCE_N		(((W + 31) & ~31) * 3 / 4)	/* a stand-in line's bytes */
#define SCE_LOFS	((SCE_N + 15) & ~15)		/* HDAL's SCE line offset */
#define BS_SZ		(256 * 1024)

static int checks, failures;
static int dump_bs = 1;
module_param(dump_bs, int, 0444);
MODULE_PARM_DESC(dump_bs, "log the H.26x bitstreams for venc_psnr.py (default 1)");

#define E2E_CHECK(cond, fmt, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("venc_e2e: FAIL line %d: %s: " fmt "\n", __LINE__, #cond, ##__VA_ARGS__); \
	} \
} while (0)

static u8 *frame, *sce_frame, *bs;

static void buf(usr_buffer_info_t *b, void *va, int size)
{
	memset(b, 0, sizeof(*b));
	b->addr_va = (unsigned int)(uintptr_t)va;
	b->addr_pa = va ? (unsigned int)virt_to_phys(va) : 0;
	b->size = size;
}

/* the NAL unit type at the first start code at or after off */
static int nal_at(const u8 *p, unsigned int len, unsigned int off, int h265, unsigned int *next)
{
	unsigned int i;

	for (i = off; i + 4 < len; i++)
		if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
			*next = i + 3;
			return h265 ? (p[i + 3] >> 1) & 0x3f : p[i + 3] & 0x1f;
		}
	return -1;
}

struct cb_wait {
	struct completion done;
	usr_enc_cb_info info;
};

static int enc_cb(void *cb_info, void *user_data)
{
	struct cb_wait *w = user_data;

	w->info = *(usr_enc_cb_info *)cb_info;
	complete(&w->done);
	return 0;
}

/*
 * sce: the frame as a YUV420 SCE buffer (VPD_BUFTYPE_YUV420_SCE): kflow
 * gives kdrv a compressed source with HDAL's SCE line offsets (240 for
 * 320 pixels); the buffer holds the diagonal in qemu-bench's nvt-sce.h
 * stand-in, what both chips' captures write for an SCE output and the
 * encoder reads back (venc_psnr.py's "diag_sce").
 */
static void test_h26x(int h265, int sce)
{
	const char *name = sce ? (h265 ? "H.265 SCE" : "H.264 SCE") : h265 ? "H.265" : "H.264";
	const char *stream = sce ? (h265 ? "e2e265s" : "e2e264s") : h265 ? "e2e265" : "e2e264";
	unsigned int pics = sce ? 3 : 5;
	usr_video_adv_h26xenc_param_t p;
	VG_H26XENC_FEATURE feat;
	VG_H26XENC_RATE_CONTROL rc;
	usr_buffer_info_t in, out, ref;
	usr_rc_enc_out res;
	usr_callback_func_t cbf = { .callback = enc_cb };
	struct cb_wait cw;
	unsigned int fd, i, next;
	int r, t, sps = h265 ? 33 : 7;

	fd = usr_alloc_fd(USR_ENTITY_TYPE_H26X_ENC, 0, 0, h265 ? 1 : 0);
	E2E_CHECK(fd, "%s: no fd", name);
	if (!fd)
		return;
	memset(&p, 0, sizeof(p));
	memset(&feat, 0, sizeof(feat));
	memset(&rc, 0, sizeof(rc));
	p.in_frame_info.type = sce ? VPD_BUFTYPE_YUV420_SCE : VPD_BUFTYPE_YUV420_SP;
	p.in_frame_info.dim.w = W;
	p.in_frame_info.dim.h = H;
	p.enc_type = h265 ? VPUSR_ENC_TYPE_H265 : VPUSR_ENC_TYPE_H264;
	p.slice_type = VPUSR_SLICE_TYPE_AUTO;
	feat.gop_num = 30;
	feat.profile = h265 ? 1 : 100;
	feat.level_idc = h265 ? 123 : 41;	/* 4.1: VG_VDOENC_H264E_LEVEL_4_1, VG_VDOENC_H265E_LEVEL_4_1 */
	feat.entropy_mode = 1;
	rc.rc_mode = 1;				/* CBR */
	rc.rc_param.cbr.bitrate = 512000;
	rc.rc_param.cbr.frame_rate_base = 30;
	rc.rc_param.cbr.frame_rate_incr = 1;
	rc.rc_param.cbr.init_i_qp = 30;
	rc.rc_param.cbr.max_i_qp = 51;
	rc.rc_param.cbr.min_i_qp = 10;
	rc.rc_param.cbr.init_p_qp = 30;
	rc.rc_param.cbr.max_p_qp = 51;
	rc.rc_param.cbr.min_p_qp = 10;
	p.params.p_enc_feature = &feat;
	p.params.p_rate_control = &rc;
	p.param_ver = 1;
	buf(&in, sce ? sce_frame : frame, FRAME_SZ);
	buf(&ref, NULL, 0);

	for (i = 0; i < pics; i++) {
		memset(bs, 0xa5, 64);
		vos_cpu_dcache_sync((VOS_ADDR)bs, 64, VOS_DMA_TO_DEVICE);
		buf(&out, bs, BS_SZ);
		memset(&res, 0, sizeof(res));
		r = usr_trigger_video_adv_h26x_encode(fd, &in, &out, &ref, &p, &res, NULL, NULL);
		E2E_CHECK(r == 0, "%s picture %u: trigger returned %d", name, i, r);
		if (r)
			break;
		E2E_CHECK(res.out_bs_length > 0 && res.out_bs_length <= BS_SZ,
			  "%s picture %u: length %d", name, i, res.out_bs_length);
		if (i == 0)
			E2E_CHECK(res.slice_type == VPUSR_SLICE_TYPE_I, "%s: first picture type %d",
				  name, res.slice_type);
		t = nal_at(bs, min_t(int, res.out_bs_length, BS_SZ), 0, h265, &next);
		E2E_CHECK(t > 0, "%s picture %u: no start code: %*ph", name, i, 16, bs);
		if (i == 0)
			E2E_CHECK(t == sps || (h265 && t == 32), "%s: IDR starts with NAL %d", name, t);
		pr_info("venc_e2e: %s picture %u: %d bytes, slice type %d, first NAL %d: %*ph\n",
			name, i, res.out_bs_length, res.slice_type, t, 16, bs);
		if (dump_bs && res.out_bs_length > 0 && res.out_bs_length <= BS_SZ) {
			vos_cpu_dcache_sync((VOS_ADDR)bs, res.out_bs_length, VOS_DMA_FROM_DEVICE);
			venc_bs_dump("venc_e2e", stream, h265, sce ? "diag_sce" : "diag", W, H, i, bs,
				     res.out_bs_length);
		}
	}

	/* with a callback */
	for (i = 0; !sce && i < 2; i++) {
		init_completion(&cw.done);
		buf(&out, bs, BS_SZ);
		memset(&res, 0, sizeof(res));
		r = usr_trigger_video_adv_h26x_encode(fd, &in, &out, &ref, &p, &res, &cbf, &cw);
		E2E_CHECK(r == 0, "%s async %u: trigger returned %d", name, i, r);
		if (r)
			break;
		r = wait_for_completion_timeout(&cw.done, 3 * HZ);
		E2E_CHECK(r > 0, "%s async %u: no callback", name, i);
		if (r <= 0)
			break;
		E2E_CHECK(cw.info.status >= 0 && cw.info.bs_len > 0, "%s async %u: status %d len %u",
			  name, i, cw.info.status, cw.info.bs_len);
		pr_info("venc_e2e: %s async %u: %u bytes, slice type %u, qp %u, status %d\n", name, i,
			cw.info.bs_len, cw.info.slice_type, cw.info.qp, cw.info.status);
		if (dump_bs && cw.info.bs_len <= BS_SZ) {
			vos_cpu_dcache_sync((VOS_ADDR)bs, cw.info.bs_len, VOS_DMA_FROM_DEVICE);
			venc_bs_dump("venc_e2e", stream, h265, sce ? "diag_sce" : "diag", W, H, pics + i, bs,
				     cw.info.bs_len);
		}
	}
	usr_stop_fd(fd);
	usr_free_fd(fd);
}

static void test_jpeg(void)
{
	usr_video_jpeg_encode_param_t p;
	usr_buffer_info_t in, out, ref;
	usr_rc_enc_out res;
	unsigned int fd, i;
	int r, len;

	fd = usr_alloc_fd(USR_ENTITY_TYPE_JPEG_ENC, 0, 0, 0);
	E2E_CHECK(fd, "JPEG: no fd");
	if (!fd)
		return;
	memset(&p, 0, sizeof(p));
#ifdef VENC_E2E_JPEG_MB
	/* NA51068's JPEG takes YUV420 MB only (the picture: its tiles, unchecked) */
	p.in_frame_info.type = VPD_BUFTYPE_YUV420_MB;
#else
	p.in_frame_info.type = VPD_BUFTYPE_YUV420_SP;
#endif
	p.in_frame_info.dim.w = W;
	p.in_frame_info.dim.h = H;
	p.enc_type = VPUSR_ENC_TYPE_JPEG;
	p.src_framerate = 30;
	p.jpeg.image_quality = 70;
	p.jpeg.src_dim.w = W;
	p.jpeg.src_dim.h = H;
	buf(&in, frame, FRAME_SZ);
	buf(&ref, NULL, 0);
	for (i = 0; i < 2; i++) {
		memset(bs, 0, 64);
		vos_cpu_dcache_sync((VOS_ADDR)bs, 64, VOS_DMA_TO_DEVICE);
		buf(&out, bs, BS_SZ);
		memset(&res, 0, sizeof(res));
		r = usr_trigger_video_jpeg_encode(fd, &in, &out, &ref, &p, &res, NULL, NULL);
		E2E_CHECK(r == 0, "JPEG picture %u: trigger returned %d", i, r);
		if (r)
			break;
		len = res.out_bs_length;
		E2E_CHECK(len > 4 && len <= BS_SZ, "JPEG picture %u: length %d", i, len);
		if (len <= 4 || len > BS_SZ)
			break;
		E2E_CHECK(bs[0] == 0xff && bs[1] == 0xd8, "JPEG: no SOI: %*ph", 4, bs);
		E2E_CHECK(bs[len - 2] == 0xff && bs[len - 1] == 0xd9, "JPEG: no EOI: %*ph", 4,
			  bs + len - 4);
		pr_info("venc_e2e: JPEG picture %u: %d bytes: %*ph ... %*ph\n", i, len, 8, bs, 4,
			bs + len - 4);
	}
	usr_stop_fd(fd);
	usr_free_fd(fd);
}

static int run_h264 = 1, run_h265 = 1, run_jpeg = 1, run_sce = 1;
module_param(run_h264, int, 0444);
module_param(run_sce, int, 0444);
module_param(run_h265, int, 0444);
module_param(run_jpeg, int, 0444);

static int __init venc_e2e_init(void)
{
	unsigned int x, y;

	frame = alloc_pages_exact(PAGE_ALIGN(FRAME_SZ), GFP_KERNEL);
	sce_frame = alloc_pages_exact(PAGE_ALIGN(FRAME_SZ), GFP_KERNEL);
	bs = alloc_pages_exact(BS_SZ, GFP_KERNEL);
	if (!frame || !sce_frame || !bs) {
		if (frame)
			free_pages_exact(frame, PAGE_ALIGN(FRAME_SZ));
		if (sce_frame)
			free_pages_exact(sce_frame, PAGE_ALIGN(FRAME_SZ));
		if (bs)
			free_pages_exact(bs, BS_SZ);
		return -ENOMEM;
	}
	for (y = 0; y < H; y++)
		for (x = 0; x < W; x++)
			frame[y * W + x] = (x + y) & 0xff;
	memset(frame + W * H, 0x80, W * H / 2);
	vos_cpu_dcache_sync((VOS_ADDR)frame, FRAME_SZ, VOS_DMA_TO_DEVICE);
	/*
	 * The stand-in: lines of SCE_N bytes at the SCE line offset (240 for
	 * 320), byte i holding pixel ceil(i * W / SCE_N); the CbCr lines (all
	 * 0x80) H lines on
	 */
	memset(sce_frame, 0x80, FRAME_SZ);
	for (y = 0; y < H; y++)
		for (x = 0; x < SCE_N; x++)
			sce_frame[y * SCE_LOFS + x] = ((x * W + SCE_N - 1) / SCE_N + y) & 0xff;
	vos_cpu_dcache_sync((VOS_ADDR)sce_frame, FRAME_SZ, VOS_DMA_TO_DEVICE);

	if (run_h264)
		test_h26x(0, 0);
	if (run_h265)
		test_h26x(1, 0);
	if (run_sce && run_h264)
		test_h26x(0, 1);
	if (run_sce && run_h265)
		test_h26x(1, 1);
	if (run_jpeg)
		test_jpeg();

	free_pages_exact(frame, PAGE_ALIGN(FRAME_SZ));
	free_pages_exact(sce_frame, PAGE_ALIGN(FRAME_SZ));
	free_pages_exact(bs, BS_SZ);
	pr_info("venc_e2e: %d checks, %d failed: %s\n", checks, failures,
		failures ? "FAIL" : "PASS");
	return failures ? -EINVAL : 0;
}

static void __exit venc_e2e_exit(void)
{
}

module_init(venc_e2e_init);
module_exit(venc_e2e_exit);
MODULE_DESCRIPTION("encode path test through usr_proc, em, kflow_videoenc and the kdrv drivers");
MODULE_LICENSE("GPL");
