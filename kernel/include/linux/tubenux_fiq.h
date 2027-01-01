/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_TUBENUX_FIQ_H
#define _LINUX_TUBENUX_FIQ_H

#include <linux/types.h>
#include <linux/wait.h>

/*
 * Temporary event transport exposed by the built-in ARM64 FIQ probe.
 *
 * This interface is for feasibility testing. It captures raw PiTubeDirect
 * VPU1 bus notifications; it does not yet implement the Tube ULA or MOS
 * co-processor protocol.
 */

struct tubenux_fiq_stats {
	u32 events;
	u32 overflows;
	u32 unexpected;
	u32 last_event;
	u32 consumed;
	u32 pending;
	bool enabled;
};

int tubenux_fiq_start(void);
void tubenux_fiq_stop(void);
bool tubenux_fiq_pop_event(u32 *event);
bool tubenux_fiq_has_events(void);
wait_queue_head_t *tubenux_fiq_waitqueue(void);
void tubenux_fiq_get_stats(struct tubenux_fiq_stats *stats);

#endif /* _LINUX_TUBENUX_FIQ_H */
