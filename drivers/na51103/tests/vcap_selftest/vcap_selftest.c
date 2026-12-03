// SPDX-License-Identifier: GPL-2.0
/*
 * vcap_selftest.ko: on-target test that frames flow from open_vcap316
 * through open_em to a consumer. It plays the App and HDAL: builds the
 * capture device (vcap_kdrv_host_init, VI0 1CH), registers VI0 as a
 * BT.1120 input (vcap_kdrv_vi_register) with a 320x240 progressive norm,
 * then puts capture jobs into em as user (trigger) jobs, the way
 * usr_proc does, and checks what lands in the buffers. In qemu-bench's
 * nt98331 machine the nvt-vcap316 model writes a test pattern for each
 * frame: Y = (x + y) & 0xff, Cb = 0x40 + ch * 8 + path * 2, Cr = the
 * channel's frame counter (low byte).
 *
 *  1. path 0: YUV422 320x240 into a 320x240 buffer: every pixel;
 *  2. path 0 again: a newer frame (Cr moved on);
 *  3. path 1: YUV420 160x120 (scaled 2:1) at (8, 4) of a 176x128 buffer:
 *     the Y and CbCr planes, and the bytes around the picture untouched;
 *  4. a job em hands over with an unsupported dst_fmt fails;
 *  5. motion detection: MD_CTRL before the channel runs (driver buffers),
 *     the MD region at the channel's start, the EVT map of the model's
 *     moving square read through MD_GET_INFO's address on the next frames,
 *     its square in the frames, MB levels into LVL, parameters, tamper
 *     state, MD_CTRL off;
 *  6. border extension in a palette colour (manual cap_extend_h/v);
 *  7. with updummy=1 (the shell set repeat_dummy): frame-rate
 *     up-conversion, a group of four jobs at 50 fps from a 25 fps input:
 *     frame, dummy, frame, dummy;
 *  8. the device goes down (HOST_UNINIT) and up again with an interlaced
 *     input, captured into one YUV420 frame.
 * With dup=1 (common loaded with vi_dup=1) only: a job on minor 5 of VI0
 * ch0 is captured by the twin VI1 ch0, path 1. With fatal=1: a capture,
 * the device kept; the shell resets it (dbg_mode 99); rmmod captures again
 * and logs "after fatal reset: ok".
 *
 * With ahd=1 the source is a DVR board's AHD decoder instead: VI0 is a
 * BT.656 input on XCAP0, which qemu-bench's AHB boards wire to their first
 * NVP6158C (port ahd_port, on I2C bus ahd_bus at ahd_addr). The selftest
 * programs that port as the boards' Sofia does (4-mux, slots 0..3 = the
 * decoder's inputs 0..3), so VI0 ch0 is the camera on input 0, whose
 * picture is the same pattern (camera 0: Cb 0x40); and then, in
 * test_ahd(), puts input 1 (no camera) in slot 0: black (Y 0x10, Cb / Cr
 * 0x80), and back. dup=1 has nothing to test then (no twin VI for a
 * single-port BT.656 input) and says so.
 *
 * Every check is logged; insmod fails (-EINVAL) if one does not hold.
 * Load after open_vcap316_common/_host0 (sys_mode=1, the default) with
 * no other capture user. Not one of the open_*.ko replacements.
 */
#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <asm/memory.h>
#include <kflow_common/em.h>
#include <kflow_videocapture/vcap316.h>
#include <kwrap/cpu.h>

static int failures, checks;

static int dup;
module_param(dup, int, 0444);
MODULE_PARM_DESC(dup, "1: test VI duplication only (open_vcap316_common loaded with vi_dup=1)");

static int updummy;
module_param(updummy, int, 0444);
MODULE_PARM_DESC(updummy, "1: /proc/videograph/vcap0/repeat_dummy is 1, test up-conversion");

static int ahd;
module_param(ahd, int, 0444);
MODULE_PARM_DESC(ahd, "1: VI0 is BT.656 on XCAP0, fed by the board's AHD decoder (see ahd_bus)");

static int ahd_bus;
module_param(ahd_bus, int, 0444);
MODULE_PARM_DESC(ahd_bus, "I2C bus of the decoder (NT98323 boards 0, NT98321 1)");

static int ahd_addr = 0x30;
module_param(ahd_addr, int, 0444);
MODULE_PARM_DESC(ahd_addr, "its 7-bit address (0x30)");

static int ahd_port = 1;
module_param(ahd_port, int, 0444);
MODULE_PARM_DESC(ahd_port, "its video port on XCAP0 (1: VPORT B, as the AHB boards' Sofia enables)");

static int fatal;
module_param(fatal, int, 0444);
MODULE_PARM_DESC(fatal, "1: capture and keep the device; after a fatal reset (dbg_mode 99), rmmod captures again");

/* extra job parameters for the next capture() */
static struct {
	const char *name;
	u32 value;
} xparam[4];
static int nxparam;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("vcap_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("vcap_selftest: line %d: %s = %lld (%#llx), expected %lld (%#llx)\n", \
		       __LINE__, #a, _a, _a, _b, _b); \
	} \
} while (0)

#define FILL	0xee
/* MD_*_PARAM id of the luma difference threshold in the chip's ABI (13 on NA51103) */
#define LUMA_DIFF	VCAP_IOC_MD_PID_OUT(13)

struct buf {
	u8 *va;
	u32 pa, size;
};

static int buf_alloc(struct buf *b, u32 size)
{
	b->va = kmalloc(size, GFP_KERNEL);
	if (!b->va)
		return -ENOMEM;
	b->size = size;
	b->pa = virt_to_phys(b->va);
	memset(b->va, FILL, size);
	vos_cpu_dcache_sync((VOS_ADDR)b->va, size, VOS_DMA_BIDIRECTIONAL_NON_ALIGN);
	return 0;
}

static void buf_fetch(struct buf *b)
{
	vos_cpu_dcache_sync((VOS_ADDR)b->va, b->size, VOS_DMA_FROM_DEVICE_NON_ALIGN);
}

static void param(struct video_user_work_t *w, int i, const char *name, u32 v)
{
	strscpy(w->in_param[i].name, name, sizeof(w->in_param[i].name));
	w->in_param[i].value = v;
}

/* one synchronous capture job through em, as usr_proc puts it */
static int capture(int path, u32 fmt, u32 w, u32 h, u32 bgw, u32 bgh, u32 x, u32 y,
		   struct buf *b, u64 *root_time)
{
	struct video_user_work_t *wk = kzalloc(sizeof(*wk), GFP_KERNEL);
	int r;

	if (!wk)
		return -ENOMEM;
	wk->type = TYPE_CAPTURE;
	wk->engine = 0;				/* vi 0 ch 0 */
	wk->minor = path;
	wk->out_addr_pa = b->pa;
	wk->out_addr_va = (u32)(unsigned long)b->va;
	wk->out_size = b->size;
	param(wk, 0, "dst_fmt", fmt);
	param(wk, 1, "dst_dim", w << 16 | h);
	param(wk, 2, "dst_bg_dim", bgw << 16 | bgh);
	param(wk, 3, "dst_xy", x << 16 | y);
	param(wk, 4, "src_dim", 320 << 16 | 240);
	for (r = 0; r < nxparam; r++)
		param(wk, 5 + r, xparam[r].name, xparam[r].value);
	nxparam = 0;
	r = em_user_putjob(wk);
	if (root_time)
		*root_time = wk->root_time;
	kfree(wk);
	return r;
}

/* YUV422 UYVY over the whole buffer; the frame's Cr, or -1 */
static int check_422(struct buf *b, u32 w, u32 h, u8 cb)
{
	u32 x, y, bad = 0;
	u8 cr = b->va[2];

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x += 2) {
			u8 *px = b->va + (y * w + x) * 2;

			if (px[0] != cb || px[1] != (u8)(x + y) || px[2] != cr ||
			    px[3] != (u8)(x + 1 + y)) {
				if (!bad++)
					pr_err("vcap_selftest: (%u,%u): %02x %02x %02x %02x\n", x, y,
					       px[0], px[1], px[2], px[3]);
			}
		}
	ST_EQ(bad, 0);
	return bad ? -1 : cr;
}

static void test_422(void)
{
	struct buf b;
	u64 t0 = 0, t1 = 0;
	int cr0, cr1;

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, &t0), 0);
	buf_fetch(&b);
	cr0 = check_422(&b, 320, 240, 0x40);
	ST_CHECK(t0 != 0);
	pr_info("vcap_selftest: path 0 YUV422 320x240: frame %d, time %llu\n", cr0, t0);

	memset(b.va, FILL, b.size);
	vos_cpu_dcache_sync((VOS_ADDR)b.va, b.size, VOS_DMA_BIDIRECTIONAL_NON_ALIGN);
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, &t1), 0);
	buf_fetch(&b);
	cr1 = check_422(&b, 320, 240, 0x40);
	ST_CHECK(cr1 >= 0 && cr1 != cr0);
	ST_CHECK(t1 > t0);
	pr_info("vcap_selftest: path 0 again: frame %d, time %llu\n", cr1, t1);
	kfree(b.va);
}

static void test_420(void)
{
	const u32 bw = 176, bh = 128, w = 160, h = 120, x0 = 8, y0 = 4;
	u32 x, y, bad = 0, outside = 0;
	struct buf b;
	u8 *uv, cr;

	if (buf_alloc(&b, bw * bh * 3 / 2))
		return;
	ST_EQ(capture(1, 0x10, w, h, bw, bh, x0, y0, &b, NULL), 0);
	buf_fetch(&b);
	for (y = 0; y < bh; y++)
		for (x = 0; x < bw; x++) {
			u8 v = b.va[y * bw + x];
			bool in = x >= x0 && x < x0 + w && y >= y0 && y < y0 + h;

			if (in && v != (u8)(x - x0 + y - y0) && !bad++)
				pr_err("vcap_selftest: Y(%u,%u) = %02x\n", x, y, v);
			if (!in && v != FILL)
				outside++;
		}
	ST_EQ(bad, 0);
	ST_EQ(outside, 0);
	/* CbCr after the Y plane, a line for two, from line y0 / 2 */
	uv = b.va + bw * bh;
	cr = uv[(y0 / 2) * bw + x0 + 1];
	bad = outside = 0;
	for (y = 0; y < bh / 2; y++)
		for (x = 0; x < bw; x++) {
			u8 v = uv[y * bw + x];
			bool in = x >= x0 && x < x0 + w && y >= y0 / 2 && y < y0 / 2 + h / 2;

			if (in && v != ((x - x0) & 1 ? cr : 0x42) && !bad++)
				pr_err("vcap_selftest: UV(%u,%u) = %02x\n", x, y, v);
			if (!in && v != FILL)
				outside++;
		}
	ST_EQ(bad, 0);
	ST_EQ(outside, 0);
	pr_info("vcap_selftest: path 1 YUV420 160x120 at (8,4) of 176x128: frame %u\n", cr);
	kfree(b.va);
}

static void test_bad_job(void)
{
	struct buf b;

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	/* MB-scan output is not supported: the job comes back failed */
	ST_CHECK(capture(2, 0x22, 320, 240, 320, 240, 0, 0, &b, NULL) < 0);
	buf_fetch(&b);
	ST_EQ(b.va[0], FILL);
	kfree(b.va);
}

/* the MBs of a 20 x 15 map with an event, as a bit set of (y * 20 + x) */
static u32 evt_scan(const u8 *evt, u32 *rows, u32 *mbs)
{
	u32 x, y, odd = 0;

	*rows = 0;
	*mbs = 0;
	for (y = 0; y < 15; y++)
		for (x = 0; x < 20; x++) {
			u32 v = (evt[y * 64 + (x / 4)] >> ((x % 4) * 2)) & 3;

			if (v == 3) {
				*rows |= BIT(y);
				(*mbs)++;
			} else if (v) {
				odd++;
			}
		}
	return odd;
}

static void test_md(void)
{
	struct vcap_ioc_md_mb_level_t lvl;
	struct vcap_ioc_md_ctrl_t ctrl;
	struct vcap_ioc_md_info_t info;
	struct vcap_ioc_md_param_t mp;
	struct vcap_ioc_td_param_t tp;
	struct vcap_ioc_td_info_t ti;
	u32 rows, mbs, odd, inv, y, x;
	struct buf b;
	u8 *evt;

	memset(&ctrl, 0, sizeof(ctrl));
	ctrl.version = VCAP_IOC_VERSION;
	ctrl.enable = 1;
	ST_EQ(vcap_kdrv_set_md_ctrl(0, 0, 0, 0, &ctrl), 0);
	memset(&info, 0, sizeof(info));
	ST_EQ(vcap_kdrv_get_md_info(0, 0, 0, 0, &info), 0);
	ST_CHECK(info.event_pa != 0 && info.event_va != 0 && info.level_va != 0);
	ST_EQ(info.event_size, 128 * 64);

	memset(&mp, 0, sizeof(mp));
	mp.level = 1;
	mp.value = 77;
	ST_EQ(vcap_kdrv_set_md_param(0, 0, 0, 0, LUMA_DIFF, &mp), 0);
	mp.value = 0;
	ST_EQ(vcap_kdrv_get_md_param(0, 0, 0, 0, LUMA_DIFF, &mp), 0);
	ST_EQ(mp.value, 77);
	mp.level = 0;
	ST_EQ(vcap_kdrv_get_md_param(0, 0, 0, 0, LUMA_DIFF, &mp), 0);
	ST_EQ(mp.value, 0);
	memset(&tp, 0, sizeof(tp));
	ST_EQ(vcap_kdrv_get_td_param(0, 0, 0, 0, 3, &tp), 0);
	ST_EQ(tp.value, 70);

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	/* the channel starts: MD runs on it */
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	ST_EQ(vcap_kdrv_get_md_info(0, 0, 0, 0, &info), 0);
	ST_EQ(info.enable, 1);
	ST_EQ(info.mb_x_num, 20);
	ST_EQ(info.mb_y_num, 15);
	ST_EQ(info.mb_x_size, 16);
	evt = (u8 *)(unsigned long)info.event_va;

	/* a newer frame: the moving square's MBs, now and before */
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	odd = evt_scan(evt, &rows, &mbs);
	ST_EQ(odd, 0);
	ST_EQ(rows, BIT(1) | BIT(2));		/* the square is at y 16..47 */
	ST_CHECK(mbs >= 4 && mbs <= 8);
	pr_info("vcap_selftest: MD: %u MBs with events in rows %#x\n", mbs, rows);
	/* and in the frame: inverted luma at y 16..47 only */
	for (inv = 0, y = 0; y < 240; y++)
		for (x = 0; x < 320; x++)
			if (b.va[(y * 320 + x) * 2 + 1] != (u8)(x + y)) {
				inv++;
				if (y < 16 || y >= 48)
					inv += 100000;
			}
	ST_EQ(inv, 32 * 32);

	/* MB levels into LVL */
	memset(&lvl, 0, sizeof(lvl));
	lvl.x_start = 3;
	lvl.y_start = 1;
	lvl.x_num = 2;
	lvl.y_num = 2;
	lvl.level = 2;
	ST_EQ(vcap_kdrv_set_md_mb_level(0, 0, 0, 0, &lvl), 0);
	evt = (u8 *)(unsigned long)info.level_va;
	ST_EQ(evt[64 + 0] , 2 << 6);		/* MB 3 of row 1 */
	ST_EQ(evt[64 + 1] & 3, 2);		/* MB 4 */
	ST_EQ(evt[3 * 64], 0);
	lvl.level = 4;
	ST_CHECK(vcap_kdrv_set_md_mb_level(0, 0, 0, 0, &lvl) < 0);

	memset(&ti, 0, sizeof(ti));
	ST_EQ(vcap_kdrv_get_td_info(0, 0, 0, 0, &ti), 0);
	ST_EQ(ti.alarm, 0);
	ctrl.enable = 0;
	ST_EQ(vcap_kdrv_set_md_ctrl(0, 0, 0, 0, &ctrl), 0);
	ST_EQ(vcap_kdrv_get_md_info(0, 0, 0, 0, &info), 0);
	ST_EQ(info.enable, 0);
	kfree(b.va);
}

/* a 4-pixel border all round in palette 3 (0x6EF029), the picture inside */
static void test_border(void)
{
	const u8 py = 0x29, pcb = 0xf0, pcr = 0x6e;
	u32 x, y, bad = 0;
	struct buf b;

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	xparam[0].name = "cap_feat";
	xparam[0].value = 1 << 20 | 3u << 28;	/* manual extension, palette 3 */
	xparam[1].name = "cap_ext_h";
	xparam[1].value = 8 << 16 | 8;
	xparam[2].name = "cap_ext_v";
	xparam[2].value = 4 << 8 | 4;
	nxparam = 3;
	ST_EQ(capture(2, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	for (y = 0; y < 240; y++)
		for (x = 0; x < 320; x++) {
			u8 *px = b.va + (y * 320 + (x & ~1u)) * 2;
			bool border = y < 4 || y >= 236 || x < 8 || x >= 312;
			u8 yv = px[x & 1 ? 3 : 1];

			if (border ? (yv != py || px[0] != pcb || px[2] != pcr) :
				     (yv != (u8)(x - 8 + y - 4) || px[0] != 0x44)) {
				if (!bad++)
					pr_err("vcap_selftest: border (%u,%u): %02x %02x %02x\n", x, y,
					       px[0], yv, px[2]);
			}
		}
	ST_EQ(bad, 0);
	pr_info("vcap_selftest: border 8/8/4/4 in palette 3 around 304x232\n");
	kfree(b.va);
}

/* up-conversion: 50 fps wanted from 25, every second job is a dummy */
static DECLARE_COMPLETION(chain_done);
static int chain_status;

static int chain_cb(int status, void *user_work)
{
	chain_status = status;
	complete(&chain_done);
	return 0;
}

static void test_upconv(void)
{
	struct video_user_work_t *wk = kcalloc(4, sizeof(*wk), GFP_KERNEL);
	struct buf b[4];
	int i, ok = 0;

	if (!wk)
		return;
	for (i = 0; i < 4; i++) {
		if (buf_alloc(&b[i], 320 * 240 * 2))
			goto out;
		ok++;
		wk[i].type = TYPE_CAPTURE;
		wk[i].engine = i ? (unsigned int)ALLOC_AUTO : 0;
		wk[i].minor = 1;
		wk[i].out_addr_pa = b[i].pa;
		wk[i].out_size = b[i].size;
		/* em keeps the callback per fd: every work of the group carries it */
		wk[i].em_cb_func.callback_job = chain_cb;
		param(&wk[i], 0, "dst_fmt", 0x20);
		param(&wk[i], 1, "dst_dim", 320 << 16 | 240);
		param(&wk[i], 2, "dst_bg_dim", 320 << 16 | 240);
		param(&wk[i], 3, "tar_frm_rate", 50);
		if (i)
			wk[i - 1].next = &wk[i];
	}
	reinit_completion(&chain_done);
	ST_EQ(em_user_putjob(&wk[0]), 0);
	ST_CHECK(wait_for_completion_timeout(&chain_done, msecs_to_jiffies(3000)) > 0);
	ST_EQ(chain_status, JOB_STATUS_FINISH);
	em_free_fd(wk[0].fd);			/* em keeps an asynchronous job's fd */
	for (i = 0; i < 4; i++) {
		buf_fetch(&b[i]);
		/* jobs 0 and 2 hold frames, 1 and 3 repeat them: not written */
		if (i & 1)
			ST_EQ(b[i].va[1], FILL);
		else
			ST_CHECK(check_422(&b[i], 320, 240, 0x42) >= 0);
	}
	pr_info("vcap_selftest: up-conversion 25 -> 50 fps: frame, dummy, frame, dummy\n");
out:
	for (i = 0; i < ok; i++)
		kfree(b[i].va);
	kfree(wk);
}

/* after a fatal reset (fatal=1, dbg_mode 99 from the shell): capture goes on */
static void test_after_fatal(void)
{
	struct buf b;

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	ST_CHECK(check_422(&b, 320, 240, 0x40) >= 0);
	kfree(b.va);
}

/* interlaced input into one YUV420 frame: fields interleave, CbCr too */
static void test_420_interlaced(void)
{
	u32 x, y, bad = 0;
	struct buf b;
	u8 *uv, cr;

	if (buf_alloc(&b, 320 * 240 * 3 / 2))
		return;
	ST_EQ(capture(3, 0x10, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	for (y = 0; y < 240; y++)
		for (x = 0; x < 320; x++)
			if (b.va[y * 320 + x] != (u8)(x + y) && !bad++)
				pr_err("vcap_selftest: Y(%u,%u) = %02x\n", x, y, b.va[y * 320 + x]);
	ST_EQ(bad, 0);
	uv = b.va + 320 * 240;
	cr = uv[1];
	for (bad = 0, y = 0; y < 120; y++)
		for (x = 0; x < 320; x += 2)
			if (uv[y * 320 + x] != 0x46 || uv[y * 320 + x + 1] != cr)
				bad++;
	ST_EQ(bad, 0);
	pr_info("vcap_selftest: interlaced 320x240 into a YUV420 frame\n");
	kfree(b.va);
}

/* vi_dup: paths 4..7 of VI0 ch0 are VI1 ch0's (channel 4) */
/* the decoder: bank select, then one register */
static int ahd_write(struct i2c_adapter *a, u8 bank, u8 reg, u8 val)
{
	u8 b0[2] = { 0xff, bank }, b1[2] = { reg, val };
	struct i2c_msg m0 = { .addr = ahd_addr, .len = 2, .buf = b0 };
	struct i2c_msg m1 = { .addr = ahd_addr, .len = 2, .buf = b1 };

	if (i2c_transfer(a, &m0, 1) != 1 || i2c_transfer(a, &m1, 1) != 1)
		return -EIO;
	return 0;
}

/* the port's four time slots: inputs s0..s3 (the 1080N 4-mux codes, 8 + input) */
static int ahd_slots(u8 s0, u8 s1, u8 s2, u8 s3)
{
	struct i2c_adapter *a = i2c_get_adapter(ahd_bus);
	int r;

	if (!a) {
		pr_err("vcap_selftest: no I2C bus %d\n", ahd_bus);
		return -ENODEV;
	}
	r = ahd_write(a, 1, 0xc0 + 2 * ahd_port, (8 + s1) << 4 | (8 + s0));
	if (!r)
		r = ahd_write(a, 1, 0xc1 + 2 * ahd_port, (8 + s3) << 4 | (8 + s2));
	if (!r)
		r = ahd_write(a, 1, 0xca, 0x11 << ahd_port);	/* the port's clock and data */
	i2c_put_adapter(a);
	return r;
}

/* VI0 ch0 follows the decoder's slot 0: input 1 (no camera) is black */
static void test_ahd(void)
{
	struct buf b;
	u32 i, bad = 0;

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	ST_EQ(ahd_slots(1, 0, 2, 3), 0);
	/* a frame in flight when the slots changed may still be the camera's */
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	for (i = 0; i < 320 * 240 * 2; i += 2)
		if (b.va[i] != 0x80 || b.va[i + 1] != 0x10)
			bad++;
	ST_EQ(bad, 0);
	pr_info("vcap_selftest: ahd: slot 0 = input 1 (no camera): black\n");

	ST_EQ(ahd_slots(0, 1, 2, 3), 0);
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	ST_EQ(capture(0, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	ST_CHECK(check_422(&b, 320, 240, 0x40) >= 0);
	pr_info("vcap_selftest: ahd: slot 0 = input 0: the camera again\n");
	kfree(b.va);
}

static void test_dup(void)
{
	struct vcap_ioc_vg_info_t info;
	struct buf b;

	if (buf_alloc(&b, 320 * 240 * 2))
		return;
	ST_EQ(capture(5, 0x20, 320, 240, 320, 240, 0, 0, &b, NULL), 0);
	buf_fetch(&b);
	ST_CHECK(check_422(&b, 320, 240, 0x40 + 4 * 8 + 1 * 2) >= 0);
	memset(&info, 0, sizeof(info));
	ST_EQ(vcap_kdrv_vg_get_info(0, &info), 0);
	ST_EQ(info.nr_of_vch, 1);			/* the twin is not listed */
	pr_info("vcap_selftest: vi_dup: minor 5 of VI0 ch0 captured by VI1 ch0 path 1\n");
	kfree(b.va);
}

static int setup_norm(int prog);

static int setup(void)
{
	return setup_norm(1);
}

static int setup_norm(int prog)
{
	struct vcap_ioc_vi_ch_norm_t norm;
	struct vcap_ioc_host_t host;
	struct vcap_ioc_vi_t vi;

	memset(&host, 0, sizeof(host));
	host.version = VCAP_IOC_VERSION;
	host.nr_of_vi = 1;
	host.vi[0].mode = VCAP_IOC_VI_MODE_1CH;
	host.md = 1 | 128 << 1 | 128 << 13;	/* MD on, 128 x 128 MBs, driver buffers */
	ST_EQ(vcap_kdrv_host_init(0, &host), 0);
	ST_CHECK(vcap_kdrv_host_init(0, &host) < 0);	/* only once */

	memset(&vi, 0, sizeof(vi));
	vi.version = VCAP_IOC_VERSION;
	if (ahd) {
		/* the decoder's 4-mux BT.656 stream, channel 0 of it */
		ST_EQ(ahd_slots(0, 1, 2, 3), 0);
		vi.src = VCAP_IOC_VI_SRC_XCAP0;
		vi.format = VCAP_IOC_VI_FMT_BT656;
	} else {
		vi.src = VCAP_IOC_VI_SRC_XCAP0_1;
		vi.format = VCAP_IOC_VI_FMT_BT1120;
	}
	vi.tdm = VCAP_IOC_VI_TDM_1CH_BYPASS;
	vi.id_extract = VCAP_IOC_VI_CHID_NONE;
	ST_EQ(vcap_kdrv_vi_register(0, 0, 0, &vi), 0);

	memset(&norm, 0, sizeof(norm));
	norm.version = VCAP_IOC_VERSION;
	ST_EQ(vcap_kdrv_get_vi_ch_norm(0, 0, 0, 0, &norm), 0);
	ST_EQ(norm.cap_width, 1280);			/* the VI_REGISTER default */
	norm.cap_width = norm.org_width = 320;
	norm.cap_height = norm.org_height = 240;
	norm.fps = 25;
	norm.format = ahd ? VCAP_IOC_VI_CH_FMT_BT656 : VCAP_IOC_VI_CH_FMT_BT1120;
	norm.prog = prog;
	ST_EQ(vcap_kdrv_set_vi_ch_norm(0, 0, 0, 0, &norm), 0);
	ST_EQ(vcap_kdrv_get_vi_ch_norm(0, 0, 0, 0, &norm), 0);
	ST_EQ(norm.cap_width, 320);
	ST_EQ(norm.format, ahd ? 0 : 1);		/* internal BT656 / BT1120 */
	return failures ? -1 : 0;
}

static void teardown(void)
{
	vcap_kdrv_vi_deregister(0, 0, 0);
	vcap_kdrv_host_uninit(0);
}

static int __init vcap_selftest_init(void)
{
	if (dup && ahd) {
		/* the driver pairs a twin for BT.1120 or a two-port BT.656 mode only */
		pr_info("vcap_selftest: vi_dup: no twin for the decoder's single-port BT.656 input, skipped\n");
		goto done;
	}
	if (dup) {
		if (setup() == 0)
			test_dup();
		teardown();
		goto done;
	}
	if (fatal) {
		if (setup() == 0)
			test_after_fatal();	/* the channel runs; the device stays */
		if (failures)
			teardown();
		goto done;
	}
	if (setup()) {
		teardown();
		return -EINVAL;
	}
	test_422();
	test_420();
	test_bad_job();
	test_md();
	test_border();
	if (updummy)
		test_upconv();
	if (ahd)
		test_ahd();
	teardown();

	/* down and up again, interlaced this time: a fresh device, frames flow */
	if (setup_norm(0) == 0)
		test_420_interlaced();
	teardown();
done:
	pr_info("vcap_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit vcap_selftest_exit(void)
{
	if (!fatal || failures)
		return;
	test_after_fatal();
	teardown();
	pr_info("vcap_selftest: after fatal reset: %s\n", failures ? "FAILED" : "ok");
}

module_init(vcap_selftest_init);
module_exit(vcap_selftest_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("open_vcap316 -> open_em frame flow self test");
