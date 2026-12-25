/* SPDX-License-Identifier: GPL-2.0 */
/* Circular doubly linked lists for code shared between OSes (vos_ prefix). */
#ifndef _VOS_LIST_H_
#define _VOS_LIST_H_

#define VOS_LIST_POISON1	((void *)0x100)
#define VOS_LIST_POISON2	((void *)0x200)

#define vos_offsetof(type, member)	((unsigned long)&((type *)0)->member)
#define vos_container_of(ptr, type, member) \
	((type *)((char *)(ptr) - vos_offsetof(type, member)))

struct vos_list_head {
	struct vos_list_head *next, *prev;
};

#define VOS_LIST_HEAD_INIT(name)	{ &(name), &(name) }
#define VOS_LIST_HEAD(name)		struct vos_list_head name = VOS_LIST_HEAD_INIT(name)

static inline void VOS_INIT_LIST_HEAD(struct vos_list_head *list)
{
	list->next = list;
	list->prev = list;
}

static inline void __vos_list_link(struct vos_list_head *item,
				   struct vos_list_head *prev,
				   struct vos_list_head *next)
{
	next->prev = item;
	item->next = next;
	item->prev = prev;
	prev->next = item;
}

static inline void vos_list_add(struct vos_list_head *item, struct vos_list_head *head)
{
	__vos_list_link(item, head, head->next);
}

static inline void vos_list_add_tail(struct vos_list_head *item, struct vos_list_head *head)
{
	__vos_list_link(item, head->prev, head);
}

static inline void __vos_list_unlink(struct vos_list_head *item)
{
	item->next->prev = item->prev;
	item->prev->next = item->next;
}

static inline void vos_list_del(struct vos_list_head *entry)
{
	__vos_list_unlink(entry);
	entry->next = (struct vos_list_head *)VOS_LIST_POISON1;
	entry->prev = (struct vos_list_head *)VOS_LIST_POISON2;
}

static inline void vos_list_del_init(struct vos_list_head *entry)
{
	__vos_list_unlink(entry);
	VOS_INIT_LIST_HEAD(entry);
}

static inline void vos_list_move_tail(struct vos_list_head *item, struct vos_list_head *head)
{
	__vos_list_unlink(item);
	vos_list_add_tail(item, head);
}

static inline int vos_list_empty(const struct vos_list_head *head)
{
	return head->next == head;
}

#define vos_list_entry(ptr, type, member)	vos_container_of(ptr, type, member)
#define vos_list_first_entry(ptr, type, member)	vos_list_entry((ptr)->next, type, member)

#define vos_list_for_each(pos, head) \
	for (pos = (head)->next; pos != (head); pos = pos->next)

#define vos_list_for_each_safe(pos, n, head) \
	for (pos = (head)->next, n = pos->next; pos != (head); pos = n, n = pos->next)

#define vos_list_for_each_entry(pos, head, member) \
	for (pos = vos_list_entry((head)->next, __typeof__(*pos), member); \
	     &pos->member != (head); \
	     pos = vos_list_entry(pos->member.next, __typeof__(*pos), member))

#define vos_list_for_each_entry_safe(pos, n, head, member) \
	for (pos = vos_list_entry((head)->next, __typeof__(*pos), member), \
	     n = vos_list_entry(pos->member.next, __typeof__(*pos), member); \
	     &pos->member != (head); \
	     pos = n, n = vos_list_entry(n->member.next, __typeof__(*n), member))

#endif /* _VOS_LIST_H_ */
