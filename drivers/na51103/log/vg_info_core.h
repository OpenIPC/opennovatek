/* SPDX-License-Identifier: GPL-2.0 */
/* Entity table operations of vg_info_core.c (see there). */
#ifndef LOG_VG_INFO_CORE_H
#define LOG_VG_INFO_CORE_H

#include <kwrap/list.h>
#include <comm/util/info.h>

enum vgi_key { VGI_FD, VGI_BINDFD, VGI_VCH, VGI_PCH, VGI_NAME };
enum vgi_field {
	VGI_SET_GRAPH_TYPE, VGI_SET_BINDFD, VGI_SET_VCH, VGI_SET_PCH, VGI_SET_NAME
};

void vgi_item_init(vg_info_item_t *it, int fd);
/* first item whose key equals v (or name, for VGI_NAME) */
vg_info_item_t *vgi_find(struct vos_list_head *head, enum vgi_key key, int v,
			 const char *name);
unsigned int vgi_fd_by_bindfd(struct vos_list_head *head, int bindfd, int type);
/*
 * Set a field of fd's item: 1 updated, 0 a new item made from spare (now
 * owned by the list), -1 refused (VG_INFO_UNSET / empty name / no spare).
 */
int vgi_set(struct vos_list_head *head, int fd, enum vgi_field f, int v,
	    const char *name, vg_info_item_t *spare);
/* unlink a valid item: 0, or -1 if its magic is wrong */
int vgi_unlink(vg_info_item_t *it);
/* the /proc and kernel log line of an item */
int vgi_format(const vg_info_item_t *it, char *buf, int size);

#endif
