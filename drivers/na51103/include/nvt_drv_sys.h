/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_nvt_drv_sys: SoC timer block API, the microsecond system counter
 * (hwclock) and nvt_jiffies.
 *
 * Timer 0 is the system timer: free running, 1 MHz, never handed out.
 * timer_open() hands out timers 1..15.
 */
#ifndef _NVT_DRV_SYS_H_
#define _NVT_DRV_SYS_H_

#include <kwrap/nvt_type.h>

typedef enum {
	TIMER_0, TIMER_1, TIMER_2, TIMER_3, TIMER_4, TIMER_5, TIMER_6, TIMER_7,
	TIMER_8, TIMER_9, TIMER_10, TIMER_11, TIMER_12, TIMER_13, TIMER_14,
	TIMER_15, TIMER_16, TIMER_17, TIMER_18, TIMER_19,
	TIMER_NUM,
	ENUM_DUMMY4WORD(TIMER_ID)
} TIMER_ID, *PTIMER_ID;

#define TIMER_INVALID		0xFFFFFFFF
#define TIMER_SYSTIMER_ID	0

/* timer_cfg() mode bits */
typedef enum {
	TIMER_MODE_CLKSRC_DIV0 = 0x00000000,	/* 1 MHz */
	TIMER_MODE_CLKSRC_DIV1 = 0x00000001,	/* TIMER_CONFIG_ID_DIV1_CLK */
	TIMER_MODE_ONE_SHOT    = 0x00000010,
	TIMER_MODE_FREE_RUN    = 0x00000020,	/* reload at target, repeat */
	TIMER_MODE_ENABLE_INT  = 0x00000040,	/* interrupt: callback and waits */
	ENUM_DUMMY4WORD(TIMER_MODE)
} TIMER_MODE, *PTIMER_MODE;

typedef enum {
	TIMER_STATE_PAUSE,
	TIMER_STATE_PLAY,
	ENUM_DUMMY4WORD(TIMER_STATE)
} TIMER_STATE, *PTIMER_STATE;

typedef enum {
	/* divider 1 clock in Hz, 11719..3000000: 3 MHz / (div + 1) */
	TIMER_CONFIG_ID_DIV1_CLK = 1,
	ENUM_DUMMY4WORD(TIMER_CONFIG_ID)
} TIMER_CONFIG_ID;

/* called from a kernel thread with the timer id */
typedef void (*TIMER_CB)(UINT32 event);
typedef TIMER_CB DRV_CB;

/*
 * All ER-returning calls give E_OK, E_PAR (id outside 1..15 or bad
 * argument) or E_SYS (timer not opened, none free, reload busy).
 */
ER timer_open(PTIMER_ID p_id, TIMER_CB callback);
/* closed automatically after its first expiry */
ER timer_open_auto_close(PTIMER_ID p_id, TIMER_CB callback);
ER timer_close(TIMER_ID id);
/* interval in ticks of the selected clock (us for DIV0) */
ER timer_cfg(TIMER_ID id, UINT32 interval, TIMER_MODE mode, TIMER_STATE state);
ER timer_pause_play(TIMER_ID id, TIMER_STATE state);
/* sleeps (interrupt mode) or polls until the next expiry */
ER timer_wait_timeup(TIMER_ID id);
ER timer_check_timeup(TIMER_ID id, BOOL *p_check);
/* new interval, taken at the next expiry */
ER timer_reload(TIMER_ID id, UINT32 interval);

void timer_set_config(TIMER_CONFIG_ID id, UINT32 config);
UINT32 timer_get_config(TIMER_CONFIG_ID id);
TIMER_ID timer_get_sys_timer_id(void);
UINT32 timer_get_current_count(TIMER_ID id);
UINT32 timer_get_target_count(TIMER_ID id);

/* system counter in us; wraps after 71.58 min */
UINT32 hwclock_get_counter(void);
/* the same extended to 64 bits */
UINT64 hwclock_get_longcounter(void);
UINT64 hwclock_diff_longcounter(UINT64 time_start, UINT64 time_end);
BOOL hwclock_is_longcounter_ready(void);

/*
 * nvt_jiffies: time since the system timer started, from the same counter.
 * 0 means the timer is not available yet. The prototypes are those of the
 * kernel's <plat/nvt_jiffies.h>.
 */
unsigned long get_nvt_jiffies(void);		/* ms, 32 bits */
unsigned long get_nvt_jiffies_us(void);		/* us, 32 bits */
UINT64 get_nvt_jiffies_u64(void);		/* ms, 64 bits */

#endif /* _NVT_DRV_SYS_H_ */
