/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Memory service (vendor ms.ko, kflow_common/ms; open_ms.ko here).
 *
 * Two parts:
 *  - object caches (ms_cache_*) and small allocations (ms_zalloc/ms_free),
 *    used by em, usr_proc and the kflow modules for their job structures;
 *  - the video buffer pools of the graph service: fixed-size and
 *    variable-length pools laid over the DDR areas vpd configures, with
 *    reference-counted buffers that gs and the entities pass along.
 *
 * Prototypes and types follow the NA51068 SDK's ms_core.h and ms_ioctl.h,
 * which match the symbols of the Xiongmai NA51103 build (v2.58). Plain C
 * types: the header also builds on the host.
 */
#ifndef _KFLOW_COMMON_MS_H_
#define _KFLOW_COMMON_MS_H_

/* ---- object caches ---- */

/*
 * A cache of size-byte objects with reserve_count preallocated, growing on
 * demand when can_extend (never for objects of 32 KiB and more); name
 * shows up in /proc/videograph/ms/cache. NULL on error.
 */
void *ms_cache_create(int size, int reserve_count, int can_extend, char *name);
/*
 * Extension policy of a can_extend cache: once its free objects drop below
 * reserve * (100 - threshold_percent) / 100 (at least 1), reserve *
 * extend_percent / 100 objects (at least 1) are added in the background.
 * Defaults 90 and 20.
 */
void ms_cache_config(void *p_cache, int threshold_percent, int extend_percent);
int ms_cache_destroy(void *p_cache);
/* size must be the size the cache was created with; contents not cleared */
void *ms_cache_alloc(void *p_cache, int size);
/* 1 when freed, 0 on a bad cache or object */
int ms_cache_free(void *p_cache, void *buffer);
/*
 * Shared objects: an object in use with the same key is returned again
 * (its access count raised, *access_cnt set to it); otherwise a new one,
 * passed to fn_constructor. ms_cache_free_with_key() drops one reference
 * and frees the object (after fn_destructor) when it was the last; it
 * returns what ms_cache_free() returns then, else 0.
 */
void *ms_cache_alloc_with_key(void *p_cache, unsigned long long key, int *access_cnt,
			      void (*fn_constructor)(void *user_buffer), int size);
int ms_cache_free_with_key(void *p_cache, void *buffer,
			   void (*fn_destructor)(void *user_buffer));

/* zeroed kernel memory, counted in /proc/videograph/ms/cache */
void *ms_zalloc(unsigned int size);
void ms_free(void *p_buf);

/* ---- buffer pools ---- */

#define MS_MAX_NAME_LENGTH	31
#define MS_MAX_POOL_NAME_LEN	(MS_MAX_NAME_LENGTH + 1)
#define MS_BUF_ALIGNMENT	256
#define MS_USR_FD		0xFEFEFEFE

typedef unsigned long long user_token_t;
#define MS_USER_TOKEN(job_id, buf_id) \
	((user_token_t)(((unsigned long long)(job_id) << 32) | (unsigned long long)(buf_id)))

typedef enum MS_CHECK_FIXED_BUF_RESULT {
	MS_OK = 1,
	MS_LARGE_FAIL = -1,
	MS_SMALL_FAIL = -2,
	MS_ALL_FAIL = -3
} ms_check_result_t;

enum MS_BUF_TYPE {
	MS_FIXED_BUF = 0x78,
	MS_VARLEN_BUF = 0x87,
};

enum MS_TAG {
	MS_GS = (1 << 0),
	MS_JPG = (1 << 1),
	MS_USR = (1 << 2),
	MS_PUSH = (1 << 3),
	MS_DUMP = (1 << 4),
	MS_LIB = (1 << 5),
	MS_TRIG = (1 << 6),
	MS_EM = (1 << 7),	/* bits 7..24: one per em entity type */
};

struct ms_pool;
typedef struct ms_pool ms_pool_t;

typedef struct {
	char *name;
	int ddr_no;
	enum MS_BUF_TYPE type;
	unsigned int size;
} ms_pool_attribute_t;

/* a fixed pool's buffer (gs_get_pool_fragment_entry): 16 bytes, 24 in AArch64 */
typedef struct fragment_tag {
	int is_used;
	unsigned int ddr_id;
	unsigned long start_va;		/* kernel address: pointer-sized */
	unsigned int start_pa;
} fragment_t;

typedef struct {
	unsigned int size;
	unsigned int nr;
	unsigned int range;
} ms_fixed_buf_des_t;

typedef struct {
	ms_fixed_buf_des_t *fbds;
	char user_layout;		/* 1 from the user, 0 from gs */
} ms_fixed_pool_layout_t;

typedef struct {
	unsigned int size;
	unsigned int window_size;
	unsigned int slot_id;
} ms_varlen_buf_des_t;

typedef struct {
	ms_varlen_buf_des_t *vbds;
} ms_varlen_pool_layout_t;

typedef struct {
	ms_pool_t *layout_pool;
	void *layout_attr;
} ms_hybrid_pool_info_t;

/*
 * /dev/ms ioctls (ms_ioctl.h). Addresses and user pointers are unsigned
 * long, as in the vendor's builds: the structures grow in AArch64 (sizes
 * AArch32 / AArch64 below, from the aarch64 ms.ko v2.63's handlers).
 */
#define MAX_POOL_NAME_LEN	31
typedef struct {
	int ddr_id;
	unsigned long addr_pa;
	unsigned long addr_va;
	int size;
	unsigned long addr_pa2;
	unsigned long addr_va2;
	int size2;
	char pool_name[MAX_POOL_NAME_LEN + 1];
	enum MS_TAG alloc_tag;
} ms_usr_buffer_info_t;

typedef struct {
	unsigned long addr_pa;
	unsigned int ddr_id;
	char pool_name[MAX_POOL_NAME_LEN + 1];
	unsigned int free_size;
} ms_usr_query_size_t;			/* 44 / 48 bytes */

typedef struct {
	unsigned int size;
	unsigned int nr;
	unsigned int range;
} ms_user_layout_attr_t;

typedef struct {
	unsigned long phy_addr;
	unsigned int buf_size;
} ms_user_buf_info_t;			/* 8 / 16 bytes */

typedef struct {
	int buf_info_nr;
	ms_user_buf_info_t *buf_info;
	char pool_name[MAX_POOL_NAME_LEN + 1];
} ms_user_pool_buf_info_t;		/* 40 / 48 bytes */

typedef struct {
	ms_user_layout_attr_t *layout_attr;
	int layout_attr_nr;
	int user_del_layout;		/* 1: drop the user layout, gs's applies again */
	char pool_name[MAX_POOL_NAME_LEN + 1];
} ms_user_fixed_pool_layout_t;		/* 44 / 48 bytes */

/*
 * USR_MS_GET_POOL_LAYOUT (AArch64 vendor build only, served in both): the
 * current fixed layout of pool_name, at most layout_nr entries of 16 bytes
 * into layout; the count back in layout_nr.
 */
typedef struct {
	unsigned int size;
	unsigned int nr;
	unsigned int range;
	unsigned int reserved;
} ms_user_layout_info_t;

typedef struct {
	int layout_nr;
	ms_user_layout_info_t *layout;
	char pool_name[MAX_POOL_NAME_LEN + 1];
} ms_user_get_pool_layout_t;		/* 40 / 48 bytes */

#define USR_MS_IOC_MAGIC	'M'
/*
 * The XM build's alloc/free struct has the owner's name after the SDK's
 * ms_usr_buffer_info_t (0x60 bytes); a name of "" means the pool's.
 */
typedef struct {
	ms_usr_buffer_info_t info;
	char user_name[32];
} ms_usr_alloc_info_t;			/* 96 / 120 bytes */

typedef struct {
	int state;			/* 1: variable buffers may wrap (two fragments) */
	char pool_name[MAX_POOL_NAME_LEN + 1];	/* matched without its last 2 chars */
} ms_usr_ringbuf_state_t;

/* the numbers the vendor modules compare: AArch32 0xC0604D01 ..., AArch64 0xC0784D01 ... */
#define USR_MS_ALLOC_BUFFER		_IOWR(USR_MS_IOC_MAGIC, 1, ms_usr_alloc_info_t)
#define USR_MS_FREE_BUFFER		_IOWR(USR_MS_IOC_MAGIC, 2, ms_usr_alloc_info_t)
#define USR_MS_GET_BUFFER_SZ		_IOWR(USR_MS_IOC_MAGIC, 3, ms_usr_query_size_t)
#define USR_MS_POOL_LAYOUT		_IOWR(USR_MS_IOC_MAGIC, 4, ms_user_fixed_pool_layout_t)
#define USR_MS_GET_POOL_BUF_INFO	_IOWR(USR_MS_IOC_MAGIC, 5, ms_user_pool_buf_info_t)
/* pool's total size into free_size (by pool_name and ddr_id) */
#define USR_MS_GET_POOL_SIZE		_IOWR(USR_MS_IOC_MAGIC, 6, ms_usr_query_size_t)
#define USR_MS_GET_POOL_LAYOUT		_IOWR(USR_MS_IOC_MAGIC, 7, ms_user_get_pool_layout_t)
/* AHB AArch32 build (v2.57) only; served in both widths */
#define USR_MS_SET_RINGBUF_STATE	_IOWR(USR_MS_IOC_MAGIC, 8, ms_usr_ringbuf_state_t)

#ifdef __KERNEL__
int ms_mgr_create(void);
void ms_mgr_destroy(void);
int ms_pool_create(unsigned long ms_pool_point_array[], int pool_nr, ms_pool_attribute_t *attr_array,
		   int flag_array[], unsigned int start_pa);
int ms_pool_destroy(ms_pool_t **pool);
void *ms_fixed_buf_alloc(ms_pool_t *pool, unsigned int size, const user_token_t user, char *name,
			 enum MS_TAG alloc_tag, unsigned int alloc_fd);
void *ms_varlen_buf_alloc(ms_pool_t *ms_pool, unsigned int slot_id, unsigned int size,
			  unsigned char *need_realloc, const user_token_t user, int can_from_free,
			  enum MS_TAG alloc_tag);
int ms_buf_free(void *buf, enum MS_TAG free_tag);
int ms_reserve_buffer(void *buf, enum MS_TAG caller, unsigned int ddr_id, unsigned int fd);
int ms_release_buffer(void *buf, enum MS_TAG caller, unsigned int ddr_id);
int ms_varlen_pool_layout_change(ms_pool_t *pool, const ms_varlen_pool_layout_t *layout, int ver);
int ms_fixed_pool_layout_change(ms_hybrid_pool_info_t ms_pool_array[], int ms_pool_nr, int ver);
int ms_clear_fixed_pool_layout(ms_hybrid_pool_info_t ms_pool_array[], int ms_pool_nr, int ver);
int ms_clear_varlen_pool_layout(ms_pool_t *ms_pool, const ms_varlen_pool_layout_t *layout,
				int ver);
void ms_notify_fromGs(ms_pool_t *ms_pool, int ver);
int ms_two_fixed_buf_cancel_wait(ms_pool_t *ms_pool, ms_pool_t *sub_ms_pool,
				 const user_token_t user);
int ms_fixed_buf_start_to_wait(ms_pool_t *ms_pool[], unsigned int size[], void *priv,
			       const user_token_t user, void *cb);
int ms_check_job_buf_id(ms_pool_t *ms_pool, unsigned int max_bid, unsigned int min_bid);
int ms_varlen_buf_complete(ms_pool_t *pool, unsigned int slot_id, void *buf,
			   unsigned int used_size);
int ms_get_fixed_pool_usage_in_order(ms_pool_t *ms_pool, int *count, fragment_t *fragment_ary);
/* the vendor build returns va unchanged; so does this one */
void *ms_phy_address(void *va);
ms_check_result_t ms_check_fixed_buf(ms_pool_t *ms_pool[], unsigned int size[],
				     const user_token_t user, char *name);
ms_check_result_t ms_get_fixed_buf_nr(ms_pool_t *ms_pool[], unsigned int size[],
				      unsigned int *pool_nr[], const user_token_t user, char *name);
unsigned int ms_get_buf_pa(void *header);
/* kernel virtual addresses: unsigned long (they were 32 bits in the AArch32 prototypes) */
unsigned long ms_get_buf_va(void *header);
unsigned long ms_user_pa_to_va(unsigned int user_pa, unsigned int ddrid);
unsigned int ms_get_ddr_id(void *header);
unsigned int ms_fixed_buf_query_wait(ms_pool_t *ms_pool);
int ms_reserve_varlen_buffer(void *buf, enum MS_TAG caller);
int ms_release_varlen_buffer(void *buf, enum MS_TAG caller);
int ms_check_user_buffer(void *paddr, int ddr_id);
int ms_varlen_get_usedbuf_counter(ms_pool_t *ms_pool, unsigned int slot_id);
void ms_get_pool_size(ms_pool_t *ms_pool, unsigned int *pool_size);
unsigned int ms_get_alloc_fixedbuf_cnt_by_fd(ms_pool_t *ms_pool, unsigned int size,
					     unsigned int alloc_fd);
unsigned int ms_get_fixedpool_unused_size(ms_pool_t *ms_pool);
int ms_clear_all_blk(unsigned long arg);
int ms_clear_pool_blk(char *pool_name, int ddr_id);
int ms_query_reserve_buf_fd(int fd_arry_nr, unsigned int *fd_result);
int ms_query_reserve_buf_fd_by_pool(int fd_arry_nr, unsigned int *fd_result, char *pool_name,
				    unsigned int ddr_id);
int ms_get_varbuf_size(void *header, unsigned int index);
int ms_set_varlen_pool_ringbuf_state(ms_pool_t *ms_pool, int state);
int ms_ioctl_user_get_pool_size(unsigned long arg);
int ms_print_memory_status(char *buf);

/*
 * Additions of open_ms (not in the SDK headers). The vendor's gs passes
 * arguments the SDK prototypes above lack; these variants take them:
 *  - ms_fixed_buf_alloc_ver(): ver, the gs layout version the job was
 *    built with; a job of an older version may get a buffer of the old
 *    layout. ms_fixed_buf_alloc() behaves as if ver were the pool's
 *    current one.
 *  - ms_get_buf_pa_idx()/ms_get_buf_va_idx(): fragment 0 or 1 of a
 *    variable buffer that wraps around its ring (1: 0 when there is no
 *    second fragment). ms_get_buf_pa()/ms_get_buf_va() return fragment 0.
 */
void *ms_fixed_buf_alloc_ver(ms_pool_t *pool, unsigned int size, const user_token_t user,
			     char *name, enum MS_TAG alloc_tag, unsigned int alloc_fd, int ver);
unsigned int ms_get_buf_pa_idx(void *header, unsigned int index);
/*
 * The vendor's ms_varlen_buf_complete() takes a pointer to two sizes (one
 * per fragment) where ms.h has used_size; this is that form. The ms.h one
 * spreads used_size over the fragments in order.
 */
int ms_varlen_buf_complete_sz(ms_pool_t *pool, unsigned int slot_id, void *buf,
			      const unsigned int complete_sz[2]);
unsigned long ms_get_buf_va_idx(void *header, unsigned int index);
#endif /* __KERNEL__ */

#endif /* _KFLOW_COMMON_MS_H_ */
