// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: the result queues of user triggers (exported as the vendor's
 * vg_*_queue functions).
 *
 * A queue counts the jobs that will put a result (todo: raised before a
 * trigger, lowered when its callback puts or skips) and holds the results
 * not yet taken (done). Results are (type, data) pairs; data is kmalloc'd
 * by the producer and kfree'd by whoever takes it, or by clear/destroy.
 * Producers may run in atomic context.
 */
#include <linux/jiffies.h>
#include <linux/list.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/export.h>
#include "vpd_int.h"

#define VG_QUEUE_MAGIC	0x36502610	/* the vendor's value */

struct vg_queue {
	unsigned int magic;
	spinlock_t lock;
	struct list_head items;
	wait_queue_head_t wait;		/* a result arrived */
	wait_queue_head_t wait_todo;	/* todo reached 0 */
	int todo;
	int done;
	struct list_head node;		/* all_queues */
};

struct vg_queue_item {
	struct list_head node;
	int type;
	void *data;
};

static LIST_HEAD(all_queues);
static DEFINE_SPINLOCK(all_lock);

/* handles come from user space: only queues on our list are dereferenced */
static struct vg_queue *lookup(void *h)
{
	struct vg_queue *q, *found = NULL;
	unsigned long flags;

	if (!h)
		return NULL;
	spin_lock_irqsave(&all_lock, flags);
	list_for_each_entry(q, &all_queues, node)
		if (q == h) {
			found = q;
			break;
		}
	spin_unlock_irqrestore(&all_lock, flags);
	if (!found)
		printm("VQ", "wrong vg_queue handle(%p)\n", h);
	return found;
}

int vpd_queue_valid(void *h)
{
	return lookup(h) != NULL;
}

void *vg_create_queue(void)
{
	struct vg_queue *q = kzalloc(sizeof(*q), GFP_KERNEL);
	unsigned long flags;

	if (!q) {
		printm("VQ", "vg_create_queue: alloc failed\n");
		return NULL;
	}
	q->magic = VG_QUEUE_MAGIC;
	spin_lock_init(&q->lock);
	INIT_LIST_HEAD(&q->items);
	init_waitqueue_head(&q->wait);
	init_waitqueue_head(&q->wait_todo);
	spin_lock_irqsave(&all_lock, flags);
	list_add(&q->node, &all_queues);
	spin_unlock_irqrestore(&all_lock, flags);
	if (debug_user)
		printm("VQ", "vg_create_queue: %p\n", q);
	return q;
}
EXPORT_SYMBOL(vg_create_queue);

static void todo_dec(struct vg_queue *q)
{
	q->todo--;
	if (q->todo <= 0)
		wake_up(&q->wait_todo);
}

int vg_put_to_queue(void *h, int type, void *data)
{
	struct vg_queue *q = lookup(h);
	struct vg_queue_item *it;
	unsigned long flags;

	if (!q)
		return -1;
	it = kmalloc(sizeof(*it), GFP_ATOMIC);
	if (!it)
		return -2;
	it->type = type;
	it->data = data;
	spin_lock_irqsave(&q->lock, flags);
	list_add_tail(&it->node, &q->items);
	q->done++;
	todo_dec(q);
	spin_unlock_irqrestore(&q->lock, flags);
	wake_up(&q->wait);
	if (debug_user)
		printm("VQ", "put %p type %d todo %d done %d\n", q, type, q->todo, q->done);
	return 0;
}
EXPORT_SYMBOL(vg_put_to_queue);

int vg_skip_to_queue(void *h, int type)
{
	struct vg_queue *q = lookup(h);
	unsigned long flags;

	if (!q)
		return -1;
	spin_lock_irqsave(&q->lock, flags);
	todo_dec(q);
	spin_unlock_irqrestore(&q->lock, flags);
	return 0;
}
EXPORT_SYMBOL(vg_skip_to_queue);

static int take(struct vg_queue *q, int *type, void **data)
{
	struct vg_queue_item *it;
	unsigned long flags;

	spin_lock_irqsave(&q->lock, flags);
	if (list_empty(&q->items)) {
		spin_unlock_irqrestore(&q->lock, flags);
		return 1;
	}
	it = list_first_entry(&q->items, struct vg_queue_item, node);
	list_del(&it->node);
	q->done--;
	spin_unlock_irqrestore(&q->lock, flags);
	if (type)
		*type = it->type;
	if (data)
		*data = it->data;
	else
		kfree(it->data);
	kfree(it);
	return 0;
}

/*
 * 0 and the oldest result; 1 when there is none and wait_ms <= 0; -2
 * after waiting wait_ms (or on a signal) without one; -1 bad handle.
 */
int vg_get_from_queue(void *h, int *type, void **data, int wait_ms)
{
	struct vg_queue *q = lookup(h);
	long left;

	if (!q)
		return -1;
	if (wait_ms > 0) {
		left = wait_event_interruptible_timeout(q->wait, !list_empty(&q->items),
							msecs_to_jiffies(wait_ms));
		if (left <= 0 && list_empty(&q->items))
			return -2;
	}
	return take(q, type, data);
}
EXPORT_SYMBOL(vg_get_from_queue);

static int add_count(void *h, int n)
{
	struct vg_queue *q = lookup(h);
	unsigned long flags;

	if (!q)
		return -1;
	spin_lock_irqsave(&q->lock, flags);
	q->todo += n;
	spin_unlock_irqrestore(&q->lock, flags);
	return 0;
}

int vg_add_count_to_queue(void *h)
{
	return add_count(h, 1);
}
EXPORT_SYMBOL(vg_add_count_to_queue);

int vg_del_count_to_queue(void *h)
{
	return add_count(h, -1);
}
EXPORT_SYMBOL(vg_del_count_to_queue);

int vg_get_count_of_queue(void *h, unsigned int *todo, unsigned int *done)
{
	struct vg_queue *q = lookup(h);
	unsigned long flags;

	if (!q)
		return -1;
	spin_lock_irqsave(&q->lock, flags);
	*todo = q->todo;
	*done = q->done;
	spin_unlock_irqrestore(&q->lock, flags);
	return 0;
}
EXPORT_SYMBOL(vg_get_count_of_queue);

int is_vg_queue_empty(void *h)
{
	struct vg_queue *q = lookup(h);

	return q ? list_empty(&q->items) : 1;
}
EXPORT_SYMBOL(is_vg_queue_empty);

int vg_clear_queue(void *h)
{
	struct vg_queue *q = lookup(h);

	if (!q)
		return -1;
	while (!take(q, NULL, NULL))
		;
	return 0;
}
EXPORT_SYMBOL(vg_clear_queue);

/*
 * Waits up to destroy_timeout ms for the outstanding jobs (-ETIME and the
 * queue kept if they do not finish), then frees the queue and its results.
 */
int vg_destroy_queue(void *h)
{
	struct vg_queue *q = lookup(h);
	unsigned long flags;

	if (!q)
		return -EFAULT;
	if (!wait_event_timeout(q->wait_todo, q->todo <= 0, msecs_to_jiffies(destroy_timeout))) {
		vpd_err("vg_destroy_queue: %p timeout, %d jobs outstanding\n", q, q->todo);
		return -ETIME;
	}
	spin_lock_irqsave(&all_lock, flags);
	list_del(&q->node);
	spin_unlock_irqrestore(&all_lock, flags);
	while (!take(q, NULL, NULL))
		;
	q->magic = 0;
	kfree(q);
	return 0;
}
EXPORT_SYMBOL(vg_destroy_queue);

/* module exit: queues left by user space (no callbacks can be pending then) */
void vpd_queue_exit(void)
{
	struct vg_queue *q, *n;

	list_for_each_entry_safe(q, n, &all_queues, node) {
		list_del(&q->node);
		while (!take(q, NULL, NULL))
			;
		kfree(q);
	}
}
