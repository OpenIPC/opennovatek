/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_log: fd <-> name/bindfd/vch/pch bookkeeping of the videograph
 * entities (shown in /proc/videograph/bindfd_all). Same prototypes as the
 * HDAL SDK's info.h.
 *
 * An item exists per fd (fd 0 is invalid). A set_* call on an unknown fd
 * creates it (returns 0), on a known fd updates it (returns 1); setting
 * the value 0xfefefefe or an empty name is refused (-1). Lookups return
 * -1 (NULL for names, 0 for util_get_fd_by_bindfd) when nothing matches.
 * Returned names point into the item and stay valid until it is deleted.
 * Process context (items are allocated with GFP_KERNEL); lookups may run
 * in any context.
 */
#ifndef _COMM_UTIL_INFO_H_
#define _COMM_UTIL_INFO_H_

#include <kwrap/list.h>

#define VG_INFO_STRUCT_MAGIC	0x321C361
#define INFO_MAX_NAME_LEN	31
#define VG_INFO_UNSET		0xfefefefe	/* "leave unchanged" value */

typedef struct vg_info_item_tag {
	struct vos_list_head list;
	int fd;
	int graph_type;		/* TYPE_* */
	int bindfd;		/* HDAL path id: 0xDDDDIIOO, see bindfd_all */
	char name[INFO_MAX_NAME_LEN + 1];
	int vch;
	int pch;
	unsigned long struct_magic;
} vg_info_item_t;

#define TYPE_DISPLAY	0
#define TYPE_ENCODE	1
#define TYPE_AUDIO	2
#define TYPE_IV		3

/* not exported by the vendor module either */
int util_del_vg_info_item(vg_info_item_t *p_vg_info_item);

int util_del_info_by_fd(int fd);
/* 0 if an item for fd exists, else -1 */
int util_find_vg_info_item_by_fd(int fd);
int util_get_fd_by_name(char *name);
int util_get_graph_type_by_name(char *name);
int util_get_bindfd_by_name(char *name);
int util_get_vch_by_name(char *name);
int util_get_pch_by_name(char *name);
int util_get_graph_type_by_fd(int fd);
int util_get_bindfd_by_fd(int fd);
int util_get_vch_by_fd(int fd);
int util_get_pch_by_fd(int fd);
char *util_get_name_by_fd(int fd);
char *util_get_name_by_bindfd(int bindfd);
char *util_get_name_by_vch(int vch);
char *util_get_name_by_pch(int pch);
int util_set_graph_type_by_fd(int fd, int graph_type);
int util_set_bindfd_by_fd(int fd, int bindfd);
int util_set_name_by_fd(int fd, char *name);
int util_set_vch_by_fd(int fd, int vch);
int util_set_pch_by_fd(int fd, int pch);
/* 1 if the path exists and is not a directory */
int util_is_file_exist(char *full_pathname);
/* fd whose bindfd matches and whose top byte (fd >> 24) is type, else 0 */
unsigned int util_get_fd_by_bindfd(int bindfd, int type);

#endif /* _COMM_UTIL_INFO_H_ */
