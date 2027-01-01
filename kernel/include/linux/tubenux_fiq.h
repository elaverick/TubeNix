/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_TUBENUX_FIQ_H
#define _LINUX_TUBENUX_FIQ_H

#include <linux/types.h>
#include <linux/wait.h>

/* Tube register numbers are one-based (R1..R4). */
struct tubenux_fiq_stats {
	u32 events;
	u32 overflows;
	u32 unexpected;
	u32 last_event;
	u32 consumed;
	u32 pending;
	u32 reset_generation;
	u8 selected_coprocessor;
	bool enabled;
	bool selected;
};

int tubenux_fiq_start(void);
void tubenux_fiq_stop(void);
bool tubenux_fiq_pop_event(u32 *event);
bool tubenux_fiq_has_events(void);
wait_queue_head_t *tubenux_fiq_waitqueue(void);
void tubenux_fiq_get_stats(struct tubenux_fiq_stats *stats);

/* Parasite-side accessors. These are process-context interfaces. */
u8 tubenux_fiq_status(unsigned int reg);
bool tubenux_fiq_read_byte(unsigned int reg, u8 *value);
int tubenux_fiq_write_byte(unsigned int reg, u8 value);
bool tubenux_fiq_is_selected(void);
bool tubenux_fiq_is_reset_active(void);
u32 tubenux_fiq_reset_generation(void);
u32 tubenux_fiq_tx_pending(unsigned int reg);

#endif /* _LINUX_TUBENUX_FIQ_H */
