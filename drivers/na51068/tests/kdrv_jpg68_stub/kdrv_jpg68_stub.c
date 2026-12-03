// SPDX-License-Identifier: GPL-2.0
/*
 * Test only: a stand-in for NA51068's kdrv_jpg JPEG decoder interface, so
 * that vdec68_e2e can drive open_kflow_videodec's JPEG path where no
 * kdrv_jpg is loaded. It exports what the vendor kdrv_jpg.ko 1.00.022 does
 * and checks that kflow_videodec calls it that way:
 *
 *   kdrv_videodec_jpeg_open(chip, 0x3300) -> 0x00330001
 *   kdrv_videodec_jpeg_set(any, 4, KDRV_CALLBACK_FUNC *)
 *   kdrv_videodec_jpeg_trigger(handle, KDRV_VDODEC_PARAM *)   two arguments
 *   callback(param, NULL) later, from a work item
 *
 * It "decodes" a JPEG by reading the size from its SOF0 marker and filling
 * the picture (at the kernel virtual y_addr) with a pattern: Y = x + y,
 * then CbCr 0x80. Not one of the open_*.ko replacements.
 */
#include <linux/module.h>
#include <linux/workqueue.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kdrv_type.h>

typedef struct {			/* KDRV_VDODEC_PARAM, 48 bytes */
	UINT32 bs_addr, bs_size, y_addr, c_addr, raw_size, jpeg_hdr_addr;
	UINT32 uiWidth, uiHeight, yuv_fmt, errorcode, fd, job_id;
} stub_param;

struct stub_job {
	struct work_struct work;
	stub_param *p;
};

static KDRV_CALLBACK_FUNC *cb;
static int triggers;
static struct workqueue_struct *wq;

static void stub_decode(struct work_struct *w)
{
	struct stub_job *j = container_of(w, struct stub_job, work);
	stub_param *p = j->p;
	const u8 *b = (const u8 *)(uintptr_t)p->jpeg_hdr_addr;
	u8 *y = (u8 *)(uintptr_t)p->y_addr;
	u32 i, wd = 0, ht = 0, aw, ah, r, x;

	p->errorcode = 0xffff;
	for (i = 2; i + 9 < p->bs_size; i++)
		if (b[i] == 0xff && b[i + 1] == 0xc0) {
			ht = b[i + 5] << 8 | b[i + 6];
			wd = b[i + 7] << 8 | b[i + 8];
			break;
		}
	aw = (wd + 15) & ~15u;
	ah = (ht + 15) & ~15u;
	if (b[0] == 0xff && b[1] == 0xd8 && wd && ht && aw * ah * 3 / 2 <= p->raw_size) {
		for (r = 0; r < ah; r++)
			for (x = 0; x < aw; x++)
				y[r * aw + x] = (u8)(r + x);
		memset(y + aw * ah, 0x80, aw * ah / 2);
		p->bs_addr = p->jpeg_hdr_addr + i;
		p->uiWidth = wd;
		p->uiHeight = ht;
		p->yuv_fmt = 8;		/* the vendor's constant (YUV420, 16-aligned) */
		p->errorcode = 0;
	}
	pr_info("kdrv_jpg68_stub: job %u fd %#x: %ux%u error %#x\n", p->job_id, p->fd, wd, ht,
		p->errorcode);
	if (cb && cb->callback)
		cb->callback(p, NULL);
	kfree(j);
}

INT32 kdrv_videodec_jpeg_open(UINT32 chip, UINT32 engine)
{
	return engine == 0x3300 ? 0x00330001 : -2;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_open);

INT32 kdrv_videodec_jpeg_close(UINT32 handle)
{
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_close);

INT32 kdrv_videodec_jpeg_set(UINT32 handle, UINT32 id, VOID *param)
{
	if (id != 4)
		return -1;
	cb = param;		/* NULL: no callback any more */
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_set);

INT32 kdrv_videodec_jpeg_get(UINT32 handle, UINT32 id, VOID *param)
{
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_get);

INT32 kdrv_videodec_jpeg_trigger(UINT32 handle, VOID *param)
{
	stub_param *p = param;
	struct stub_job *j;

	if (handle != 0x00330001)
		return -2;
	if (!p || !p->jpeg_hdr_addr || !p->bs_size || !p->y_addr)
		return -1;
	j = kzalloc(sizeof(*j), GFP_KERNEL);
	if (!j)
		return -1;
	triggers++;
	j->p = p;
	INIT_WORK(&j->work, stub_decode);
	queue_work(wq, &j->work);
	return 0;
}
EXPORT_SYMBOL(kdrv_videodec_jpeg_trigger);

static int __init stub_init(void)
{
	wq = alloc_ordered_workqueue("jpg68_stub", 0);
	return wq ? 0 : -ENOMEM;
}

static void __exit stub_exit(void)
{
	destroy_workqueue(wq);
	pr_info("kdrv_jpg68_stub: %d pictures\n", triggers);
}

module_init(stub_init);
module_exit(stub_exit);
MODULE_LICENSE("GPL");
