// SPDX-License-Identifier: GPL-2.0
/* open_kflow_videodec: /dev/vdodec_ioctl (see include/kflow_videodec/kflow_videodec.h) */
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include "vdodec_int.h"

static int buf_info_in(VDODEC_BUFFER_INFO *in, unsigned long arg)
{
	if (copy_from_user(in, (void __user *)arg, sizeof(*in))) {
		vd_err("copy_from_user error\n");
		return -EFAULT;
	}
	return 0;
}

static int cabac_buf(int set, const VDODEC_BUFFER_INFO *b)
{
	VDODEC_BUFFER_INFO in = *b;
	KDRV_VDODEC_H265_CABAC_BUF cb;
	int ret;

	memset(&cb, 0, sizeof(cb));
	cb.cabac_buffer.ddr_id = (int)in.ddr_no;
	cb.cabac_buffer.addr_pa = in.addr_pa;
	cb.cabac_buffer.size = (int)in.size;
	cb.chip_id = in.chip_id;
	cb.ddr_no = in.ddr_no;
	/* the vendor passes the chip id where a handle goes */
	if (set) {
		ret = kdrv_videodec_h26x_set(in.chip_id, H265D_SET_CABAC_BUF, &cb);
		if (ret < 0) {
			vd_err("set cabac buffer error\n");
			return -EFAULT;
		}
	} else {
		ret = kdrv_videodec_h26x_set(in.chip_id, H265D_RELEASE_CABAC_BUF, &cb);
		if (ret < 0) {
			vd_err("release cabac buffer fail\n");
			return -EFAULT;
		}
	}
	return 0;
}

#if defined(VDODEC_IOCTL_SET_JPEG_WK_BUF) && !VDODEC_CHIP_OWN_JPEG
/*
 * 133 / 134 (the AArch64 build's): the JPEG decoder's 4:2:2 work buffer,
 * to kdrv_jpg on chip 0 / engine 0 as the vendor passes it (chip_id in the
 * chip byte, ddr_no not passed).
 */
static int jpeg_wk_buf(int set, const VDODEC_BUFFER_INFO *b)
{
	const struct vdodec_jpeg_ops *j = vdodec_jpeg();
	VDODEC_BUFFER_INFO in = *b;
	KDRV_VDOJPGD_WORKBUF wb;

	memset(&wb, 0, sizeof(wb));
	wb.chip = (UINT8)in.chip_id;
	wb.engine = 0;
	wb.size = in.size;
	wb.addr_pa = in.addr_pa;
	if (!j || !j->set || j->set(0, set ? VDODEC_SET_YUV422_WORKBUF : VDODEC_RELEASE_YUV422_WORKBUF,
				   &wb) < 0) {
		vd_err("%s jpeg work buffer fail\n", set ? "set" : "release");
		return -EFAULT;
	}
	return 0;
}
#endif

static int user_info(unsigned long arg)
{
	VDODEC_USER_INFO u;
	struct vdodec_chn *c;

	if (copy_from_user(&u, (void __user *)arg, sizeof(u))) {
		vd_err("vdodec_get_user_info: copy_from_user error\n");
		return -EFAULT;
	}
	if (vdodec_user_info_check(u.fd)) {
		vd_err("vdodec_get_user_info: fd 0x%x out of range (chip %u, engine %u, chn %u)\n",
		       u.fd, EM_FD_CHIP(u.fd), EM_FD_ENGINE(u.fd), EM_FD_MINOR(u.fd));
		return -EFAULT;
	}
	c = vdodec_chn_of(EM_FD_CHIP(u.fd), EM_FD_MINOR(u.fd));
	if (!c) {
		vd_err("p_chn_data == NULL\n");
		return -EFAULT;
	}
	u.value = c->user_flag;
	u.fd = 0;
	if (copy_to_user((void __user *)arg, &u, sizeof(u))) {
		vd_err("vdodec_get_user_info: VDODEC_USER_INFO copy_to_user error\n");
		return -EFAULT;
	}
	return 0;
}

#ifdef VDODEC_IOC
NVT_ABI_SIZE(VDODEC_BUFFER_INFO, 16, 24);
NVT_ABI_VALUE(VDODEC_IOCTL_SET_H265D_CABAC_BUF, 0x40106482, 0x40186482);
NVT_ABI_VALUE(VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF, 0x40106483, 0x40186483);
NVT_ABI_VALUE(VDODEC_IOCTL_SET_JPEG_WK_BUF, 0x40106485, 0x40186485);
NVT_ABI_VALUE(VDODEC_IOCTL_RELEASE_JPEG_WK_BUF, 0x40106486, 0x40186486);
NVT_ABI_SIZE(VDODEC_USER_INFO, 8, 8);
NVT_ABI_SIZE(KFLOW_VIDEODEC_HW_SPEC_INFO, 0xa0, 0xa0);
#endif

static long vdodec_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	KFLOW_VIDEODEC_HW_SPEC_INFO spec;
	VDODEC_BUFFER_INFO in;
	int ret;

	switch (cmd) {
	case KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO:
		vdodec_fill_hw_spec(&spec);
		if (copy_to_user((void __user *)arg, &spec, sizeof(spec))) {
			vd_err("KFLOW_VIDEODEC_HW_SPEC_INFO copy_to_user error\n");
			return -EFAULT;
		}
		return 0;
	case VDODEC_IOCTL_SET_H265D_CABAC_BUF:
	case VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF:
		ret = buf_info_in(&in, arg);
		return ret ? ret : cabac_buf(cmd == VDODEC_IOCTL_SET_H265D_CABAC_BUF, &in);
	case VDODEC_IOCTL_GET_USER_INFO:
		return user_info(arg);
#if defined(VDODEC_IOCTL_SET_JPEG_WK_BUF) && !VDODEC_CHIP_OWN_JPEG
	case VDODEC_IOCTL_SET_JPEG_WK_BUF:
	case VDODEC_IOCTL_RELEASE_JPEG_WK_BUF:
		ret = buf_info_in(&in, arg);
		return ret ? ret : jpeg_wk_buf(cmd == VDODEC_IOCTL_SET_JPEG_WK_BUF, &in);
#endif
	}
	/* INIT/UNINIT_MODULE_PARAM and anything else: accepted, as the vendor does */
	return 0;
}

#if NVT_HAVE_COMPAT
/* an AArch32 caller's VDODEC_BUFFER_INFO, and the commands that carry it */
struct vdodec_buffer_info32 {
	u32 chip_id;
	u32 addr_pa;
	u32 size;
	u32 ddr_no;
};
NVT_COMPAT_SIZE(struct vdodec_buffer_info32, 16);
#define VDODEC_IOCTL_SET_H265D_CABAC_BUF32	VDODEC_IOC(1, 130, sizeof(struct vdodec_buffer_info32))
#define VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF32	VDODEC_IOC(1, 131, sizeof(struct vdodec_buffer_info32))
#define VDODEC_IOCTL_SET_JPEG_WK_BUF32		VDODEC_IOC(1, 133, sizeof(struct vdodec_buffer_info32))
#define VDODEC_IOCTL_RELEASE_JPEG_WK_BUF32	VDODEC_IOC(1, 134, sizeof(struct vdodec_buffer_info32))
static_assert(VDODEC_IOCTL_SET_H265D_CABAC_BUF32 == 0x40106482);
static_assert(VDODEC_IOCTL_RELEASE_JPEG_WK_BUF32 == 0x40106486);

/*
 * AArch32 callers: the buffer commands carry the 16-byte structure and
 * their AArch32 numbers; HW_SPEC_INFO, USER_INFO and the module-parameter
 * commands are laid out alike and go to the native handler.
 */
static long vdodec_compat_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct vdodec_buffer_info32 b32;
	VDODEC_BUFFER_INFO in;

	switch (cmd) {
	case VDODEC_IOCTL_SET_H265D_CABAC_BUF32:
	case VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF32:
#if defined(VDODEC_IOCTL_SET_JPEG_WK_BUF) && !VDODEC_CHIP_OWN_JPEG
	case VDODEC_IOCTL_SET_JPEG_WK_BUF32:
	case VDODEC_IOCTL_RELEASE_JPEG_WK_BUF32:
#endif
		if (copy_from_user(&b32, compat_ptr(arg), sizeof(b32))) {
			vd_err("copy_from_user error\n");
			return -EFAULT;
		}
		memset(&in, 0, sizeof(in));
		in.chip_id = b32.chip_id;
		in.addr_pa = b32.addr_pa;
		in.size = b32.size;
		in.ddr_no = b32.ddr_no;
		break;
	default:
		return vdodec_ioctl(f, cmd, (unsigned long)compat_ptr(arg));
	}
	switch (cmd) {
	case VDODEC_IOCTL_SET_H265D_CABAC_BUF32:
		return cabac_buf(1, &in);
	case VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF32:
		return cabac_buf(0, &in);
#if defined(VDODEC_IOCTL_SET_JPEG_WK_BUF) && !VDODEC_CHIP_OWN_JPEG
	case VDODEC_IOCTL_SET_JPEG_WK_BUF32:
		return jpeg_wk_buf(1, &in);
	default:
		return jpeg_wk_buf(0, &in);
#else
	default:
		return -EINVAL;
#endif
	}
}
#endif

static int vdodec_open(struct inode *inode, struct file *f)
{
	return 0;
}

static int vdodec_release(struct inode *inode, struct file *f)
{
	return 0;
}

static const struct file_operations vdodec_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = vdodec_ioctl,
	NVT_COMPAT_IOCTL(vdodec_compat_ioctl)
	.open = vdodec_open,
	.release = vdodec_release,
};

static struct miscdevice vdodec_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = VDODEC_DEV_NAME,
	.fops = &vdodec_fops,
};

static int registered;

int vdodec_ioctl_init(void)
{
	if (misc_register(&vdodec_dev) < 0) {
		vd_err("vdodec ioctl dev misc-register fail\n");
		return -1;
	}
	registered = 1;
	return 0;
}

void vdodec_ioctl_exit(void)
{
	if (registered)
		misc_deregister(&vdodec_dev);
	registered = 0;
}
