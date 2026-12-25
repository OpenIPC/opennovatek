/* SPDX-License-Identifier: GPL-2.0 */
/* VOS file access from kernel code (kernel buffers only). */
#ifndef _VOS_FILE_H_
#define _VOS_FILE_H_

#include <kwrap/nvt_type.h>

#if defined(__KERNEL__)
#include <asm/fcntl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

/*
 * a struct file pointer in kernel space; (VOS_FILE)-1 on failure. int in
 * the AArch32 build, unsigned long in AArch64 (pointer-sized either way).
 */
#if VOS_LEGACY_ARCH32
typedef int VOS_FILE;
#else
typedef unsigned long VOS_FILE;
#endif
typedef unsigned int vos_mode_t;
typedef unsigned long vos_size_t;
typedef unsigned long vos_off_t;

#define VOS_FILE_INVALID	((VOS_FILE)-1)

struct vos_stat {
	vos_mode_t st_mode;
	vos_size_t st_size;
};

VOS_FILE vos_file_open(const char *pathname, int flags, vos_mode_t mode);
/* bytes transferred or a negative errno */
int vos_file_read(VOS_FILE vos_file, void *p_buf, vos_size_t count);
int vos_file_write(VOS_FILE vos_file, const void *p_buf, vos_size_t count);
vos_off_t vos_file_lseek(VOS_FILE vos_file, vos_off_t offset, int whence);
int vos_file_fsync(VOS_FILE vos_file);
/* 0 or -1 */
int vos_file_fstat(VOS_FILE vos_file, struct vos_stat *p_stat);
int vos_file_close(VOS_FILE vos_file);
int vos_file_stat(const char *pathname, struct vos_stat *p_stat);

#endif /* _VOS_FILE_H_ */
