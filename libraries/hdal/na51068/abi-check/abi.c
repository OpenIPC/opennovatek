// SPDX-License-Identifier: GPL-2.0
/* offsetof()/sizeof() of the kernel structures the NT9832x HDAL objects use;
 * compiled, never loaded: abi-check.sh compares its .rodata. */
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/cdev.h>
#include <linux/miscdevice.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/interrupt.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include <linux/kthread.h>
#include <linux/dma-mapping.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/timer.h>
#define O(s,f) offsetof(struct s, f),
const unsigned long abi_off[] = {
 O(task_struct,pid) O(task_struct,tgid) O(task_struct,comm) O(task_struct,mm) O(task_struct,state) O(task_struct,flags) O(task_struct,files) O(task_struct,signal) O(task_struct,pending) O(task_struct,real_parent) O(task_struct,cred)
 sizeof(struct task_struct),
 O(inode,i_rdev) O(inode,i_private) O(inode,i_sb) O(inode,i_mapping) O(inode,i_size) O(inode,i_cdev) O(inode,i_fop) sizeof(struct inode),
 O(file,private_data) O(file,f_flags) O(file,f_mode) O(file,f_pos) O(file,f_inode) O(file,f_op) O(file,f_mapping) sizeof(struct file),
 O(vm_area_struct,vm_start) O(vm_area_struct,vm_end) O(vm_area_struct,vm_flags) O(vm_area_struct,vm_page_prot) O(vm_area_struct,vm_pgoff) O(vm_area_struct,vm_ops) O(vm_area_struct,vm_private_data) O(vm_area_struct,vm_file) sizeof(struct vm_area_struct),
 O(mm_struct,mmap_sem) O(mm_struct,pgd) sizeof(struct mm_struct),
 sizeof(struct page), O(page,flags) O(page,mapping) O(page,index) O(page,_refcount)
 sizeof(struct device), O(device,parent) O(device,of_node) O(device,driver_data) O(device,dma_mask) O(device,coherent_dma_mask) O(device,kobj) O(device,platform_data)
 sizeof(struct platform_device), O(platform_device,dev) O(platform_device,resource) O(platform_device,num_resources)
 sizeof(struct platform_driver), sizeof(struct device_driver), sizeof(struct file_operations), sizeof(struct cdev), sizeof(struct miscdevice),
 sizeof(struct seq_file), O(seq_file,private) sizeof(wait_queue_head_t), sizeof(struct work_struct), sizeof(struct delayed_work), sizeof(struct timer_list), sizeof(struct mutex), sizeof(spinlock_t), sizeof(struct semaphore), sizeof(struct completion), sizeof(struct tasklet_struct), sizeof(struct kobject), sizeof(struct list_head), sizeof(struct rw_semaphore),
 O(signal_struct,flags) sizeof(struct signal_struct), sizeof(struct super_block), O(super_block,s_fs_info) sizeof(struct address_space), sizeof(struct dentry), sizeof(struct module),
 O(device_node,name) O(device_node,properties) sizeof(struct device_node), sizeof(struct resource),
};
