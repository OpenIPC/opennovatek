// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videoenc (vendor hdal/kflow_videoenc/kflow_videoenc.ko): the
 * encode flow. Registers the H.26x ("h26xenc") and JPEG ("mje") entities
 * with em, runs their jobs on open_kdrv_venc and open_kdrv_jpg, and gives
 * HDAL /dev/videoenc and /proc/videograph/kflow_videoenc.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <comm/log.h>
#include <nvt_compat.h>
#include "venc_int.h"
#include "venc_compat.h"

int kflow_venc_dbg_bs;
module_param(kflow_venc_dbg_bs, int, 0644);
MODULE_PARM_DESC(kflow_venc_dbg_bs, "kflow_venc_dbg_bs");

#define KFLOW_VENC_VER_MAJOR	1
#define KFLOW_VENC_VER_MINOR	0
#define KFLOW_VENC_VER_PATCH	0

/* ---- /dev/videoenc ---- */

static long fd_open_close(void __user *arg, int open)
{
	KFLOW_VIDEOENC_FD_INFO fi;
	struct venc_chn *c;
	long r = 0;

	if (copy_from_user(&fi, arg, sizeof(fi)))
		return -EFAULT;
	if (fi.h26x_fd) {
		c = EM_FD_TYPE(fi.h26x_fd) == TYPE_H26X_ENC ? venc_chn_of(&venc_h26x, fi.h26x_fd) : NULL;
		if (!c)
			return -EINVAL;
		mutex_lock(&venc_h26x.cfg_lock);
		if (open) {
			c->stopping = 0;
			r = venc_chn_open(c, fi.h26x_fd);
		} else {
			venc_chn_close(c);
		}
		mutex_unlock(&venc_h26x.cfg_lock);
	}
	if (!r && fi.jpeg_fd) {
		c = EM_FD_TYPE(fi.jpeg_fd) == TYPE_JPEG_ENC ? venc_chn_of(&venc_jpeg, fi.jpeg_fd) : NULL;
		if (!c)
			return -EINVAL;
		mutex_lock(&venc_jpeg.cfg_lock);
		if (open)
			r = venc_chn_open(c, fi.jpeg_fd);
		else
			venc_chn_close(c);
		mutex_unlock(&venc_jpeg.cfg_lock);
	}
	if (r < 0)
		pr_err("kflow_videoenc: KFLOW_VIDEOENC_IOC_FD_%s fail, result(%#lx)\n",
		       open ? "OPEN" : "CLOSE", r);
	return r < 0 ? -EIO : 0;
}

#ifdef CHIP_NA51068
/*
 * NA51068's (kflow_videoenc.ko of the AHB80N16T-LM-V2's
 * firmware, 0xcc bytes, the SDK's KFLOW_VIDEOENC_HW_SPEC_INFO): H.264 and
 * H.265 320x240..4096x4096, 16x8 aligned (32x8 compressed); H.26x input
 * types 16 and 17, buffers 4 / bitstreams 8 aligned, QP map unit 16, 10
 * ROI and 8 OSG windows, 8 palettes, 3 motion buffers; JPEG input type 18,
 * 64x64..4096x4096, 16x16 aligned. libhdal checks a path's size against
 * these: with NA51103's a 960x1080 (1080N) channel was refused.
 */
static const u32 venc_hw_spec[0xcc / 4] = {
	[0] = 320, 240, 4096, 4096, 16, 8, 32, 8,
	[8] = 320, 240, 4096, 4096, 16, 8, 32, 8,
	[16] = 0x30000,
	[21] = 4, 8, 16, 10, 8, 8, 3,
	[28] = 0x40000,
	[33] = 64, 64, 4096, 4096, 16, 16,
};
#else
/*
 * The vendor's KFLOW_VIDEOENC_IOC_GET_HW_SPEC_INFO answer, word for word
 * (0x104 bytes, kflow_videoenc.ko of the AHB80N04R-MH-V3 firmware): H.264
 * and H.265 sizes 208x144..4096x4096, alignment 16x8 (32x8 compressed);
 * the H.26x block with the input buffer types it takes (word 16: types
 * 16 and 17, the NV12 and YUV420 SCE buffers libhdal checks the
 * encoder's input against), address alignments 4 / 8, QP map unit 16,
 * 10 ROI and 8 OSG windows, 8 palettes; the JPEG block (word 34: the same
 * types, 16x16..0xfff0x0xfff0, alignment 16x8). The SDK's structure only
 * covers part of it, so it is kept as words.
 */
static const u32 venc_hw_spec[0x104 / 4] = {
	[0] = 208, 144, 4096, 4096, 16, 8, 32, 8,
	[8] = 208, 144, 4096, 4096, 16, 8, 32, 8,
	[16] = 0x30000,
	[21] = 4, 8, 16, 10, 8, 8,
	[28] = 2, 2, 2, 2, 4, 125,
	[34] = 0x30000,
	[39] = 16, 16, 0xfff0, 0xfff0, 16, 8,
	[49] = 2, 2, 2, 2, 4,
};

/*
 * The AArch64 release's answer (0x120 bytes, kflow_videoenc.ko 0x01001900
 * of the NBD80N36RA-KL-V3 firmware): the same limits with five more words
 * in the H.26x block (34..38: 8, 2, 2, 2, 2) before the JPEG one, whose
 * input types move to word 39, its sizes and alignment (16x2 there) to
 * 44..49 followed by 32x8, and the trailing 2, 2, 2, 2, 4 to 56..60. All
 * words are 32-bit; the size is the newer HDAL's, not the width's, so
 * the answer is picked by the size the caller's command asks for.
 */
static const u32 venc_hw_spec_v2[0x120 / 4] = {
	[0] = 208, 144, 4096, 4096, 16, 8, 32, 8,
	[8] = 208, 144, 4096, 4096, 16, 8, 32, 8,
	[16] = 0x30000,
	[21] = 4, 8, 16, 10, 8, 8,
	[28] = 2, 2, 2, 2, 4, 125, 8, 2, 2, 2, 2,
	[39] = 0x30000,
	[44] = 16, 16, 0xfff0, 0xfff0, 16, 2, 32, 8,
	[56] = 2, 2, 2, 2, 4,
};
#endif

static long get_hw_spec(void __user *arg, unsigned int size)
{
	const u32 *spec = venc_hw_spec;
	size_t spec_size = sizeof(venc_hw_spec);
	u8 *s;
	long r = 0;

#ifndef CHIP_NA51068
	if (size >= sizeof(venc_hw_spec_v2)) {
		spec = venc_hw_spec_v2;
		spec_size = sizeof(venc_hw_spec_v2);
	}
#endif
	s = kzalloc(max_t(size_t, spec_size, size), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	memcpy(s, spec, spec_size);
	if (copy_to_user(arg, s, size))
		r = -EFAULT;
	kfree(s);
	return r;
}

/* the block p->param_id names of p->fd's parameter set in use, into p */
static long h26x_param_get(KFLOW_VIDEOENC_H26X_PARAM *p)
{
	struct venc_chn *c;
	const h26x_param_set *ps;

	c = EM_FD_TYPE(p->fd) == TYPE_H26X_ENC ? venc_chn_of(&venc_h26x, p->fd) : NULL;
	if (!c || !c->cfg.have_ps)
		return -EINVAL;
	ps = &c->cfg.ps;
	switch (p->param_id) {
	case VDOENC_ENC_PARAM:		p->enc_buf_param = ps->enc_buf_param; break;
	case VDOENC_H26X_FEATURE:	p->enc_feature = ps->enc_feature; break;
	case VDOENC_VUI_PARAM:		p->vui = ps->vui; break;
	case VDOENC_DEBLOCK_PARAM:	p->deblock = ps->deblock; break;
	case VDOENC_RATE_CONTROL:	p->rate_control = ps->rate_control; break;
	case VDOENC_USR_QP_CONFIG:	p->usr_qp = ps->usr_qp; break;
	case VDOENC_SLICE_SPLIT_CONFIG:	p->slice_split = ps->slice_split; break;
	case VDOENC_ENC_GDR_CONFIG:	p->gdr = ps->gdr; break;
	case VDOENC_ROI_CONFIG:		p->roi = ps->roi; break;
	case VDOENC_ROW_RC_CONFIG:	p->row_rc = ps->row_rc; break;
	case VDOENC_AQ_CONFIG:		p->aq = ps->aq; break;
	case VDOENC_LPM_CONFIG:		p->lpm = ps->lpm; break;
	case VDOENC_RND_CONFIG:		p->rnd = ps->rnd; break;
	case VDOENC_MOTION_AQ_CONFIG:	p->motion_aq = ps->motion_aq; break;
	default:
		pr_warn_ratelimited("kflow_videoenc: h26xenc_get_kdrv_h26xe_param, Doesn't implement for param_id(%#x).\n",
				    p->param_id);
		return -EINVAL;
	}
	return 0;
}

/* compat: an AArch32 caller's VG_H26XENC_USR_QP block (u32 address) */
static long get_h26x_param(void __user *arg, unsigned int size, bool compat)
{
	KFLOW_VIDEOENC_H26X_PARAM *p;
	long r;

	if (size < offsetof(KFLOW_VIDEOENC_H26X_PARAM, param_union))
		return -EINVAL;
	p = kzalloc(max_t(size_t, sizeof(*p), size), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	if (copy_from_user(p, arg, offsetof(KFLOW_VIDEOENC_H26X_PARAM, param_union))) {
		r = -EFAULT;
		goto out;
	}
	r = h26x_param_get(p);
	if (r)
		goto out;
	/*
	 * a 32-bit caller's layout holds 32-bit addresses: one above 4 GiB
	 * (set by a native caller) is refused, not cut down
	 */
	if (compat && p->param_id == VDOENC_USR_QP_CONFIG && p->usr_qp.qp_map_addr > U32_MAX) {
		r = -EOVERFLOW;
		goto out;
	}
	if (compat && p->param_id == VDOENC_USR_QP_CONFIG) {
		VG_H26XENC_USR_QP32 q = {
			.enable = p->usr_qp.enable,
			.qp_map_addr = (uint32_t)p->usr_qp.qp_map_addr,
		};

		memset(&p->param_union, 0, sizeof(p->usr_qp));
		memcpy(&p->param_union, &q, sizeof(q));
	}
	if (copy_to_user(arg, p, min_t(size_t, size, sizeof(*p))))
		r = -EFAULT;
out:
	kfree(p);
	return r;
}

/* 140 / 141 on a structure in the kernel; a GET fills *b */
static long ref_buffer_do(unsigned int cmd, H26XENC_REF_BUFFER_INFO *b)
{
	KDRV_VDOENC_SET_PARAM_ID id;
	int r;

	BUILD_BUG_ON(sizeof(*b) != sizeof(KDRV_VDOENC_REF_BUF_INFO));
	if (_IOC_NR(cmd) == 141) {
		id = VDOENC_SET_RELEASE_REF_BUF;
	} else if (_IOC_DIR(cmd) == _IOC_WRITE) {
		id = VDOENC_SET_REF_BUF;
	} else {
		r = kdrv_videoenc_get(0, VDOENC_GET_REF_BUF, b);
		return r < 0 ? -EIO : 0;
	}
	r = kdrv_videoenc_set(0, id, b);
	if (r < 0) {
		pr_err_ratelimited("kflow_videoenc: reference buffer %u: kdrv refuses (%d)\n",
				   b->buf_id, r);
		return -EIO;
	}
	return 0;
}

static long ref_buffer(unsigned int cmd, void __user *arg)
{
	H26XENC_REF_BUFFER_INFO b;
	long r;

	if (copy_from_user(&b, arg, sizeof(b)))
		return -EFAULT;
	r = ref_buffer_do(cmd, &b);
	if (!r && _IOC_DIR(cmd) != _IOC_WRITE && copy_to_user(arg, &b, sizeof(b)))
		r = -EFAULT;
	return r;
}

static long info_buffer_do(const H26XENC_INFO_BUFFER_INFO *ib)
{
	KDRV_VDOENC_INFO_BUF_INFO k;
	int r;

	k.addr_pa = ib->addr_pa;
	k.size = ib->size;
	r = kdrv_videoenc_set(ib->chip_id, VDOENC_SET_INFO_BUF, &k);
	if (r < 0) {
		pr_err_ratelimited("kflow_videoenc: info buffer %#lx+%#x: kdrv refuses (%d)\n",
				   ib->addr_pa, ib->size, r);
		return -EIO;
	}
	return 0;
}

/* 150 with the info buffer's size: the info buffer pool; 150 / 151 with an OSG window's: JPEG OSG */
static long ioctl_150_151(unsigned int cmd, void __user *arg)
{
	H26XENC_INFO_BUFFER_INFO ib;

	if (_IOC_NR(cmd) == 150 && _IOC_SIZE(cmd) == sizeof(ib)) {
		if (copy_from_user(&ib, arg, sizeof(ib))) {
			pr_err("kflow_videoenc: H26X_ENC_IOC_SET_INFO_BUFFER_INFO copy_from_user error\n");
			return -EFAULT;
		}
		return info_buffer_do(&ib);
	}
	pr_warn_ratelimited("kflow_videoenc: jpeg osg not support\n");
	return -EINVAL;
}

static long videoenc_ioctl(struct file *file, unsigned int cmd, unsigned long a)
{
	void __user *arg = (void __user *)a;
	long r;

	if (_IOC_TYPE(cmd) != H26X_ENC_MAGIC)
		goto unknown;
	switch (_IOC_NR(cmd)) {
	case 100:
		return fd_open_close(arg, 1);
	case 101:
		return fd_open_close(arg, 0);
	case 102:
		return get_hw_spec(arg, _IOC_SIZE(cmd));
	case 104:
		return get_h26x_param(arg, _IOC_SIZE(cmd), false);
	case 140:
	case 141:
		return ref_buffer(cmd, arg);
	case 150:
	case 151:
		return ioctl_150_151(cmd, arg);
	}
	r = venc_h26x_ioctl(cmd, arg);
	if (r != -ENOIOCTLCMD)
		return r;
unknown:
	pr_warn_ratelimited("kflow_videoenc: Unknow venc command(%#x)\n", cmd);
	return -ENOTTY;
}

#if NVT_HAVE_COMPAT
NVT_COMPAT_SIZE(FD_H26XENC_OSG_WIN32, 0x30);
NVT_COMPAT_OFFSET(FD_H26XENC_OSG_WIN32, st_osg_win.st_grap.pa_addr, 0x14);
NVT_COMPAT_OFFSET(FD_H26XENC_OSG_WIN32, st_osg_win.st_disp, 0x1c);
NVT_COMPAT_SIZE(H26XENC_REF_BUFFER_INFO32, 0x14);
NVT_COMPAT_SIZE(H26XENC_INFO_BUFFER_INFO32, 0x0c);
static_assert(H26X_ENC_IOC_SET_OSG_WIN32 == 0x40306583);
static_assert(H26X_ENC_IOC_SET_BUFFER_INFO32 == 0x4014658c);
static_assert(H26X_ENC_IOC_SET_INFO_BUFFER_INFO32 == 0x400c6596);

static void osg_win_from32(const FD_H26XENC_OSG_WIN32 *s, FD_H26XENC_OSG_WIN *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	d->st_osg_win.osg_idx = s->st_osg_win.osg_idx;
	d->st_osg_win.enable = s->st_osg_win.enable;
	d->st_osg_win.st_grap.type = s->st_osg_win.st_grap.type;
	d->st_osg_win.st_grap.width = s->st_osg_win.st_grap.width;
	d->st_osg_win.st_grap.height = s->st_osg_win.st_grap.height;
	d->st_osg_win.st_grap.pa_addr = s->st_osg_win.st_grap.pa_addr;
	d->st_osg_win.st_grap.line_offset = s->st_osg_win.st_grap.line_offset;
	d->st_osg_win.st_disp = s->st_osg_win.st_disp;
	d->st_osg_win.st_gcac = s->st_osg_win.st_gcac;
}

static void osg_win_to32(const FD_H26XENC_OSG_WIN *s, FD_H26XENC_OSG_WIN32 *d)
{
	memset(d, 0, sizeof(*d));
	d->fd = s->fd;
	d->st_osg_win.osg_idx = s->st_osg_win.osg_idx;
	d->st_osg_win.enable = s->st_osg_win.enable;
	d->st_osg_win.st_grap.type = s->st_osg_win.st_grap.type;
	d->st_osg_win.st_grap.width = s->st_osg_win.st_grap.width;
	d->st_osg_win.st_grap.height = s->st_osg_win.st_grap.height;
	d->st_osg_win.st_grap.pa_addr = (uint32_t)s->st_osg_win.st_grap.pa_addr;
	d->st_osg_win.st_grap.line_offset = s->st_osg_win.st_grap.line_offset;
	d->st_osg_win.st_disp = s->st_osg_win.st_disp;
	d->st_osg_win.st_gcac = s->st_osg_win.st_gcac;
}

/*
 * AArch32 callers: the numbers and layouts of the AArch32 build. The OSG
 * window, reference buffer and info buffer structures are converted, the
 * parameter set's QP map block on the way out; everything else is laid
 * out alike and goes to the native handler.
 */
static long videoenc_compat_ioctl(struct file *file, unsigned int cmd, unsigned long a)
{
	void __user *arg = compat_ptr(a);
	long r;

	if (_IOC_TYPE(cmd) != H26X_ENC_MAGIC)
		return videoenc_ioctl(file, cmd, (unsigned long)arg);
	switch (cmd) {
	case H26X_ENC_IOC_SET_OSG_WIN32:
	case H26X_ENC_IOC_GET_OSG_WIN32: {
		FD_H26XENC_OSG_WIN32 w32;
		FD_H26XENC_OSG_WIN w;
		int set = _IOC_DIR(cmd) == _IOC_WRITE;

		if (copy_from_user(&w32, arg, sizeof(w32)))
			return -EFAULT;
		osg_win_from32(&w32, &w);
		r = venc_h26x_osg_win(set, &w);
		/* 32-bit addresses in this layout: one above 4 GiB is refused, not cut down */
		if (!r && !set && w.st_osg_win.st_grap.pa_addr > U32_MAX)
			r = -EOVERFLOW;
		if (!r && !set) {
			osg_win_to32(&w, &w32);
			if (copy_to_user(arg, &w32, sizeof(w32)))
				r = -EFAULT;
		}
		return r;
	}
	case H26X_ENC_IOC_SET_BUFFER_INFO32:
	case H26X_ENC_IOC_GET_BUFFER_INFO32:
	case H26X_ENC_IOC_RELEASE_BUFFER32: {
		H26XENC_REF_BUFFER_INFO32 b32;
		H26XENC_REF_BUFFER_INFO b;

		if (copy_from_user(&b32, arg, sizeof(b32)))
			return -EFAULT;
		memset(&b, 0, sizeof(b));
		b.buf_id = b32.buf_id;
		b.chip_id = b32.chip_id;
		b.addr_pa = b32.addr_pa;
		b.size = b32.size;
		b.ddr_no = b32.ddr_no;
		r = ref_buffer_do(cmd, &b);
		if (!r && _IOC_DIR(cmd) != _IOC_WRITE && b.addr_pa > U32_MAX)
			r = -EOVERFLOW;		/* not cut down to 32 bits */
		if (!r && _IOC_DIR(cmd) != _IOC_WRITE) {
			b32.buf_id = b.buf_id;
			b32.chip_id = b.chip_id;
			b32.addr_pa = (uint32_t)b.addr_pa;
			b32.size = b.size;
			b32.ddr_no = b.ddr_no;
			if (copy_to_user(arg, &b32, sizeof(b32)))
				r = -EFAULT;
		}
		return r;
	}
	case H26X_ENC_IOC_SET_INFO_BUFFER_INFO32: {
		H26XENC_INFO_BUFFER_INFO32 ib32;
		H26XENC_INFO_BUFFER_INFO ib;

		if (copy_from_user(&ib32, arg, sizeof(ib32))) {
			pr_err("kflow_videoenc: H26X_ENC_IOC_SET_INFO_BUFFER_INFO copy_from_user error\n");
			return -EFAULT;
		}
		ib.chip_id = ib32.chip_id;
		ib.addr_pa = ib32.addr_pa;
		ib.size = ib32.size;
		return info_buffer_do(&ib);
	}
	}
	if (_IOC_NR(cmd) == 104)
		return get_h26x_param(arg, _IOC_SIZE(cmd), true);
	/* 150 / 151 with 0x30 (JPEG OSG) are refused by the native handler as they are */
	return videoenc_ioctl(file, cmd, (unsigned long)arg);
}
#endif

static int videoenc_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int videoenc_release(struct inode *inode, struct file *file)
{
	return 0;
}

static const struct file_operations videoenc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = videoenc_ioctl,
	NVT_COMPAT_IOCTL(videoenc_compat_ioctl)
	.open = videoenc_open,
	.release = videoenc_release,
};

static struct miscdevice videoenc_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "videoenc",
	.fops = &videoenc_fops,
};

/* ---- module ---- */

static int registered_misc;

static void engine_down(struct venc_engine *e)
{
	unsigned int i;
	int t;

	if (!e->chns)
		return;
	if (e->registered)
		video_entity_deregister(&e->entity);
	e->registered = 0;
	flush_work(&e->work);
	/* jobs still with the hardware complete through kdrv: wait for them */
	for (t = 0; t < 300; t++) {
		unsigned long flags;
		int idle;

		spin_lock_irqsave(&e->lock, flags);
		idle = list_empty(&e->active) && list_empty(&e->queue);
		spin_unlock_irqrestore(&e->lock, flags);
		if (idle)
			break;
		msleep(10);
	}
	flush_work(&e->work);
	mutex_lock(&e->cfg_lock);
	for (i = 0; i < e->max_chip * e->max_chn; i++)
		venc_chn_close(&e->chns[i]);
	mutex_unlock(&e->cfg_lock);
	venc_engine_exit(e);
}

static int engine_up(struct venc_engine *e, int (*setup)(void))
{
	int r = setup();

	if (r) {
		pr_err("kflow_videoenc: Fail to do %s init. ret(%d)\n", e->name, r);
		return r;
	}
	r = video_entity_register(&e->entity);
	if (r) {
		pr_err("kflow_videoenc: %s entity register failed (%d)\n", e->name, r);
		venc_engine_exit(e);
		return r;
	}
	e->registered = 1;
	return 0;
}

static void kflow_videoenc_cleanup(void)
{
	if (registered_misc)
		misc_deregister(&videoenc_misc);
	registered_misc = 0;
	venc_proc_exit();
	engine_down(&venc_jpeg);
	engine_down(&venc_h26x);
	if (venc_wq)
		destroy_workqueue(venc_wq);
	venc_wq = NULL;
}

static int __init kflow_videoenc_init(void)
{
	int r;

	venc_wq = alloc_workqueue("kflow_venc", WQ_HIGHPRI | WQ_UNBOUND, 0);
	if (!venc_wq)
		return -ENOMEM;
	r = engine_up(&venc_h26x, venc_h26x_setup);
	if (!r)
		r = engine_up(&venc_jpeg, venc_jpeg_setup);
	if (!r)
		r = venc_proc_init();
	if (!r) {
		r = misc_register(&videoenc_misc);
		if (r)
			pr_err("kflow_videoenc: encoder dev misc-register fail, ret(%d)\n", r);
		else
			registered_misc = 1;
	}
	if (r) {
		kflow_videoenc_cleanup();
		return r;
	}
	pr_info("[VE]Encoder flow v%d.%d.%d (open_kflow_videoenc), h26x %ux%u, jpeg %ux%u channels\n",
		KFLOW_VENC_VER_MAJOR, KFLOW_VENC_VER_MINOR, KFLOW_VENC_VER_PATCH,
		venc_h26x.max_chip, venc_h26x.max_chn, venc_jpeg.max_chip, venc_jpeg.max_chn);
	return 0;
}

static void __exit kflow_videoenc_exit(void)
{
	kflow_videoenc_cleanup();
}

module_init(kflow_videoenc_init);
module_exit(kflow_videoenc_exit);

MODULE_DESCRIPTION("HDAL encode flow: em entities for open_kdrv_venc and open_kdrv_jpg");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0.0");
