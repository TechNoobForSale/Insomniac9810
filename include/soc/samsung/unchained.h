/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __UNCHAINED_H
#define __UNCHAINED_H

#include <linux/kobject.h>

/* did the last run end by itself: panic, watchdog, held keys, lost power? */
bool unchained_last_run_crashed(void);
const char *unchained_last_reset(void);

/* RAM and crossbar steps, in /sys/kernel/unchained */
int unchained_ram_init(struct kobject *kobj);

/* HeatGuard, see unchained_heat.c. The sensors' interrupts call the second one */
int unchained_heat_init(struct kobject *kobj);
#ifdef CONFIG_UNCHAINED
void unchained_heat_kick(void);
#else
static inline void unchained_heat_kick(void) {}
#endif

/* the GPU's steps, fastest first, in kHz (gpex_unchained.c) */
int unchained_gpu_levels(void);
int unchained_gpu_clock(int level);
int unchained_gpu_user_max(void);
int unchained_gpu_cur(void);		/* 0 while it is switched off */
int unchained_gpu_cap(int khz);		/* 0: no limit */

#endif
