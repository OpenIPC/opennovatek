// SPDX-License-Identifier: GPL-2.0
/*
 * The entity table behind util_*: a list of vg_info_item_t, one per fd.
 * No locking and no allocation here (vg_info.c does both), so that
 * tests/log_test.c can include this file.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#endif
#include "vg_info_core.h"

void vgi_item_init(vg_info_item_t *it, int fd)
{
	memset(it, 0, sizeof(*it));
	VOS_INIT_LIST_HEAD(&it->list);
	it->fd = fd;
	it->struct_magic = VG_INFO_STRUCT_MAGIC;
}

vg_info_item_t *vgi_find(struct vos_list_head *head, enum vgi_key key, int v,
			 const char *name)
{
	vg_info_item_t *it;

	vos_list_for_each_entry(it, head, list) {
		switch (key) {
		case VGI_FD:
			if (it->fd == v)
				return it;
			break;
		case VGI_BINDFD:
			if (it->bindfd == v)
				return it;
			break;
		case VGI_VCH:
			if (it->vch == v)
				return it;
			break;
		case VGI_PCH:
			if (it->pch == v)
				return it;
			break;
		case VGI_NAME:
			if (!strcmp(it->name, name))
				return it;
			break;
		}
	}
	return NULL;
}

unsigned int vgi_fd_by_bindfd(struct vos_list_head *head, int bindfd, int type)
{
	vg_info_item_t *it;

	vos_list_for_each_entry(it, head, list)
		if (it->bindfd == bindfd && (it->fd >> 24) == type)
			return it->fd;
	return 0;
}

static void vgi_store(vg_info_item_t *it, enum vgi_field f, int v, const char *name)
{
	switch (f) {
	case VGI_SET_GRAPH_TYPE:
		it->graph_type = v;
		break;
	case VGI_SET_BINDFD:
		it->bindfd = v;
		break;
	case VGI_SET_VCH:
		it->vch = v;
		break;
	case VGI_SET_PCH:
		it->pch = v;
		break;
	case VGI_SET_NAME:
		strncpy(it->name, name, INFO_MAX_NAME_LEN);
		it->name[INFO_MAX_NAME_LEN] = '\0';
		break;
	}
}

int vgi_set(struct vos_list_head *head, int fd, enum vgi_field f, int v,
	    const char *name, vg_info_item_t *spare)
{
	vg_info_item_t *it;

	if (f == VGI_SET_NAME ? (!name || !name[0]) : (unsigned int)v == VG_INFO_UNSET)
		return -1;
	it = vgi_find(head, VGI_FD, fd, NULL);
	if (it) {
		vgi_store(it, f, v, name);
		return 1;
	}
	if (!spare)
		return -1;
	vgi_item_init(spare, fd);
	vgi_store(spare, f, v, name);
	vos_list_add_tail(&spare->list, head);
	return 0;
}

int vgi_unlink(vg_info_item_t *it)
{
	if (it->struct_magic != VG_INFO_STRUCT_MAGIC)
		return -1;
	vos_list_del(&it->list);
	it->struct_magic = 0;
	return 0;
}

int vgi_format(const vg_info_item_t *it, char *buf, int size)
{
	char path[16];

	snprintf(path, sizeof(path), "(%d_%d)",
		 ((it->bindfd & 0xffff) >> 8) - 1, (it->bindfd & 0xff) - 1);
	return snprintf(buf, size, "%-#10x%-9s  %-18s  %-#10x  %-3d\n",
			it->bindfd, path, it->name, it->fd, it->vch);
}
