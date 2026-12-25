// SPDX-License-Identifier: GPL-2.0
/*
 * open_usr_proc: module setup for the HDAL user trigger (vendor usr_proc.ko).
 *
 *	/dev/usr_proc				misc device, no ioctls
 *	/proc/videograph/user_trigger/dbglevel	log level 0 none, 1 flow, 2 detail
 *
 * The jobs themselves come in through the exported usr_* functions
 * (usr_trigger.c); user space reaches them through vpd (/dev/vpd).
 */
#include <linux/kernel.h>
#include <linux/build_bug.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/stddef.h>
#include <linux/uaccess.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include "usr_int.h"

int user_trigger_log_level;

/*
 * The layouts the vendor's em and vpd were built against (Xiongmai NA51103,
 * 32-bit ARM). Kernel structures between modules: they only matter for
 * mixing with vendor modules, so they are pinned for AArch32 only; in
 * AArch64 they are ours (usr_param_vpe_t as the aarch64 vpd v2.136 fills
 * it: the pointers from 112, vpe_slice at 184).
 */
NVT_ABI_SIZE(usr_param_vpe_t, 0x9c, 0xc0);
NVT_ABI_OFFSET(usr_param_vpe_t, p_in_frame_buffer, 0x70, 0x70);
NVT_ABI_OFFSET(usr_param_vpe_t, side_info_ofs, 0x94, 0xb0);
NVT_ABI_SIZE(h26x_param_set, 0x1d4, 0x1e0);
#if !NVT_ABI_64
#define CHECK_OFF(type, member, off) static_assert(offsetof(type, member) == (off))
static_assert(sizeof(struct video_user_param_t) == 0x20);
CHECK_OFF(struct video_user_param_t, id, 0x16);
CHECK_OFF(struct video_user_param_t, value, 0x1c);
static_assert(sizeof(struct video_user_work_t) == USR_WORK_SIZE);
CHECK_OFF(struct video_user_work_t, in_ddr_id, 0x20);
CHECK_OFF(struct video_user_work_t, out_ddr_id2, 0x50);
CHECK_OFF(struct video_user_work_t, in_param, 0x60);
CHECK_OFF(struct video_user_work_t, out_param, 0x460);
CHECK_OFF(struct video_user_work_t, next, 0x864);
CHECK_OFF(struct video_user_work_t, root_time, 0x868);
CHECK_OFF(struct video_user_work_t, em_cb_func, 0x870);
CHECK_OFF(struct video_user_work_t, user_cb_func, 0x87c);
CHECK_OFF(struct video_user_work_t, user_data, 0x880);
CHECK_OFF(struct video_user_work_t, bypass_timestamp, 0x888);
CHECK_OFF(struct video_user_work_t, extra_in_data, 0x890);
static_assert(sizeof(h26x_param_set) == USR_H26X_PARAM_SIZE);
CHECK_OFF(h26x_param_set, enc_feature, 0x18);
CHECK_OFF(h26x_param_set, vui, 0x44);
CHECK_OFF(h26x_param_set, deblock, 0x58);
CHECK_OFF(h26x_param_set, rate_control, 0x5c);
/* the QP map address is pointer-sized: 12 bytes more from usr_qp on in AArch64 */
CHECK_OFF(h26x_param_set, usr_qp, NVT_ABI(0xac, 0xb0));
CHECK_OFF(h26x_param_set, slice_split, NVT_ABI(0xb4, 0xc0));
CHECK_OFF(h26x_param_set, gdr, NVT_ABI(0xbc, 0xc8));
CHECK_OFF(h26x_param_set, roi, NVT_ABI(0xc8, 0xd4));
CHECK_OFF(h26x_param_set, row_rc, NVT_ABI(0x168, 0x174));
CHECK_OFF(h26x_param_set, aq, NVT_ABI(0x174, 0x180));
CHECK_OFF(h26x_param_set, lpm, NVT_ABI(0x1bc, 0x1c8));
CHECK_OFF(h26x_param_set, rnd, NVT_ABI(0x1c0, 0x1cc));
CHECK_OFF(h26x_param_set, motion_aq, NVT_ABI(0x1c8, 0x1d4));
CHECK_OFF(h26x_param_set, param_ver, NVT_ABI(0x1d0, 0x1dc));
CHECK_OFF(usr_buffer_info_t, addr_pa2, 0x14);
CHECK_OFF(usr_buffer_info_t, size2, 0x1c);
static_assert(sizeof(usr_video_frame_info_t) == 0x40);
CHECK_OFF(usr_video_frame_info_t, poc_info, 0x14);
CHECK_OFF(usr_video_frame_info_t, timestamp, 0x20);
CHECK_OFF(usr_video_frame_info_t, max_ref_num, 0x34);
CHECK_OFF(usr_param_cap_dst_t, cap_method, 0x28);
static_assert(sizeof(usr_param_vpe_t) == 0x9c);
CHECK_OFF(usr_param_vpe_t, flip_mode, 0x54);
CHECK_OFF(usr_param_vpe_t, p_in_frame_buffer, 0x70);
CHECK_OFF(usr_param_vpe_t, p_cb_func, 0x80);
CHECK_OFF(usr_param_vpe_t, next, 0x88);
CHECK_OFF(usr_param_vpe_t, side_info_size, 0x98);
CHECK_OFF(usr_video_adv_h26xenc_param_t, enc_type, 0x40);
CHECK_OFF(usr_video_adv_h26xenc_param_t, force_keyframe, 0x48);
CHECK_OFF(usr_video_adv_h26xenc_param_t, params.p_motion_aq, 0x90);
CHECK_OFF(usr_video_adv_h26xenc_param_t, param_ver, 0x98);
CHECK_OFF(usr_video_jpeg_encode_param_t, jpeg.image_quality, 0x4c);
CHECK_OFF(usr_video_jpeg_encode_param_t, jpeg.vbr_mode, 0x74);
CHECK_OFF(usr_lcd_param_t, feature, 0x2c);
static_assert(sizeof(usr_cap_cb_info) == 0x20);
static_assert(sizeof(usr_enc_cb_info) == 0x88);
CHECK_OFF(usr_enc_cb_info, timestamp, 0x80);
static_assert(sizeof(usr_dec_cb_info) == 0x48);
CHECK_OFF(usr_dec_cb_info, out_addr_pa, 0x30);
static_assert(sizeof(usr_au_grab_cb_info) == 0x10c);
#endif

/* ---- /proc/videograph/user_trigger/dbglevel ---- */

static int dbglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "Log level = %d (%d: none, %d: flow, %d: detail)\n",
		   user_trigger_log_level, USR_LOG_NONE, USR_LOG_FLOW, USR_LOG_DETAIL);
	return 0;
}

static int dbglevel_open(struct inode *inode, struct file *file)
{
	return single_open(file, dbglevel_show, NULL);
}

static ssize_t dbglevel_write(struct file *file, const char __user *ubuf, size_t len, loff_t *ppos)
{
	char buf[32];
	int level;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	if (kstrtoint(strim(buf), 0, &level))
		return -EINVAL;
	user_trigger_log_level = level;
	return len;
}

static const struct proc_ops dbglevel_ops = {
	.proc_open = dbglevel_open,
	.proc_read = seq_read,
	.proc_write = dbglevel_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static struct proc_dir_entry *proc_dir;

/* ---- /dev/usr_proc ---- */

static long usr_proc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	pr_info("usr_proc: %s doesn't implement.\n", __func__);
	return 0;
}

static const struct file_operations usr_proc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = usr_proc_ioctl,
	NVT_COMPAT_PTR_IOCTL
	.llseek = noop_llseek,
};

static struct miscdevice usr_proc_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "usr_proc",
	.fops = &usr_proc_fops,
};

static int __init usr_proc_init(void)
{
	int ret;

	ret = usr_mem_init();
	if (ret)
		return ret;

	/* "videograph" belongs to open_log */
	proc_dir = proc_mkdir("videograph/user_trigger", NULL);
	if (!proc_dir || !proc_create("dbglevel", 0644, proc_dir, &dbglevel_ops))
		pr_err("usr_proc: cannot create /proc/videograph/user_trigger/dbglevel\n");

	ret = misc_register(&usr_proc_dev);
	if (ret) {
		proc_remove(proc_dir);
		usr_mem_exit();
		return ret;
	}
	pr_info("usr.ko v2.15 (open)\n");
	return 0;
}

static void __exit usr_proc_exit(void)
{
	misc_deregister(&usr_proc_dev);
	proc_remove(proc_dir);
	usr_mem_exit();
	pr_info("usr.ko exit.\n");
}

module_init(usr_proc_init);
module_exit(usr_proc_exit);

MODULE_DESCRIPTION("HDAL user trigger: vpd jobs into em (open usr_proc)");
MODULE_LICENSE("GPL");
MODULE_VERSION("v2.15");
