/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /proc/xm/xminfo's content: what Xiongmai's U-Boot passes in the device
 * tree's /chosen xm_bootargs, parsed and printed as their 4.19 kernel does
 * (init/main.c there). No kernel dependencies: the host tests build this too.
 */
#ifndef XM_INFO_TEXT_H
#define XM_INFO_TEXT_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

#define XM_INFO_ARGS_MAX	256	/* xm_bootargs is cut there */
#define XM_INFO_WRITE_MAX	64	/* a longer write is refused */
#define XM_INFO_NKEYS		5	/* slots of the writable table */
#define XM_INFO_KEY_LEN		40

struct xm_info {
	u8 xmauto, xmuart;
	char mac0[18], mac1[18];	/* 17 characters kept, as the vendor's */
	char id[32], hwid[32];		/* 31 */
	u8 sys_index, romfs_index, corrupt_flag, backup_count;
	/* written as "name=value": xmkenv and sdcd */
	struct {
		char name[XM_INFO_KEY_LEN];
		u32 value;
	} keys[XM_INFO_NKEYS];
};

void xm_info_init(struct xm_info *xi);
void xm_info_parse(struct xm_info *xi, const char *args);
/* the proc file's text into buf (NUL-terminated, cut at size); its length */
int xm_info_format(const struct xm_info *xi, char *buf, int size);
/* a write of len bytes; 0, or -1 when it is too long */
int xm_info_write(struct xm_info *xi, const char *buf, int len);
/* a writable key's value, -1 when there is no such key */
int xm_info_key(const struct xm_info *xi, const char *name);

#endif
