// SPDX-License-Identifier: GPL-2.0
/*
 * TubeNix ARM64 FIQ feasibility probe for Raspberry Pi 4.
 *
 * PiTubeDirect's RPi4 path enables Doorbell 1 through the legacy ARM
 * interrupt controller's Enable_Basic_FIQs register. This component installs
 * an ARM64 root FIQ handler and captures the associated PWM_DAT1 payloads in
 * a bounded single-producer/single-consumer ring.
 *
 * This is deliberately a transport probe, not the final Tube implementation:
 * it does not update Tube ULA status/FIFO state and must not be used as a
 * functional co-processor transport yet.
 */

#include <linux/debugfs.h>
#include <linux/init.h>
#include <linux/irq_work.h>
#include <linux/module.h>
#include <linux/export.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include <asm/barrier.h>
#include <asm/exception.h>
#include <asm/irq.h>
#include <asm/ptrace.h>

#include <linux/tubenux_fiq.h>

#define TUBENUX_IRQ_CONTROLLER_BASE	0xfe00b200
#define TUBENUX_IRQ_CONTROLLER_SIZE	0x12c
#define TUBENUX_FIQ_BASIC_PENDING	0x108
#define TUBENUX_DISABLE_BASIC_IRQS	0x028
#define TUBENUX_ENABLE_BASIC_FIQS	0x118
#define TUBENUX_DISABLE_BASIC_FIQS	0x128

#define TUBENUX_DOORBELL1_BIT		BIT(3)
#define TUBENUX_DOORBELL1		0xfe00b844
#define TUBENUX_PWM_DAT1		0xfe20c014

#define TUBENUX_RING_ORDER		8
#define TUBENUX_RING_SIZE		(1U << TUBENUX_RING_ORDER)
#define TUBENUX_RING_MASK		(TUBENUX_RING_SIZE - 1)

struct tubenux_fiq_state {
	void __iomem *irq_controller;
	void __iomem *doorbell;
	void __iomem *doorbell_data;
	u32 events;
	u32 overflows;
	u32 unexpected;
	u32 last_event;
	u32 consumed;
	u32 head;
	u32 tail;
	u32 ring[TUBENUX_RING_SIZE];
	bool handler_ready;
	bool enabled;
	struct irq_work notify_work;
	wait_queue_head_t waitq;
};

static struct tubenux_fiq_state tubenux_fiq;

static void tubenux_fiq_notify(struct irq_work *work)
{
	wake_up_interruptible(&tubenux_fiq.waitq);
}

/*
 * The VPU's Doorbell 1 source is the only source TubeNix enables for FIQ.
 * Read the interrupt controller pending bit defensively, then acknowledge
 * Doorbell 1 before consuming the payload, matching PiTubeDirect's order.
 */
static void __exception_irq_entry tubenux_root_fiq_handler(struct pt_regs *regs)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 pending, mail, head, next, tail;

	(void)regs;

	pending = readl_relaxed(state->irq_controller +
				TUBENUX_FIQ_BASIC_PENDING);
	if (!(pending & TUBENUX_DOORBELL1_BIT)) {
		WRITE_ONCE(state->unexpected, READ_ONCE(state->unexpected) + 1);
		return;
	}

	(void)readl_relaxed(state->doorbell);
	mail = readl_relaxed(state->doorbell_data);

	head = READ_ONCE(state->head);
	tail = smp_load_acquire(&state->tail);
	next = (head + 1) & TUBENUX_RING_MASK;

	if (next == tail) {
		WRITE_ONCE(state->overflows, READ_ONCE(state->overflows) + 1);
	} else {
		WRITE_ONCE(state->ring[head], mail);
		smp_store_release(&state->head, next);
	}

	WRITE_ONCE(state->last_event, mail);
	WRITE_ONCE(state->events, READ_ONCE(state->events) + 1);

	/* Coalesces notifications while the consumer is already being woken. */
	irq_work_queue(&state->notify_work);
}

int tubenux_fiq_start(void)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;

	if (!state->handler_ready || !state->irq_controller)
		return -ENODEV;

	if (READ_ONCE(state->enabled))
		return 0;

	/* Do not deliver the same source through both the legacy IRQ and FIQ path. */
	writel_relaxed(TUBENUX_DOORBELL1_BIT,
		       state->irq_controller + TUBENUX_DISABLE_BASIC_IRQS);
	writel_relaxed(TUBENUX_DOORBELL1_BIT,
		       state->irq_controller + TUBENUX_ENABLE_BASIC_FIQS);
	dsb(sy);
	WRITE_ONCE(state->enabled, true);

	pr_info("tubenux-fiq: Doorbell 1 routed to ARM64 FIQ\n");
	return 0;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_start);

void tubenux_fiq_stop(void)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;

	if (!state->irq_controller || !READ_ONCE(state->enabled))
		return;

	writel_relaxed(TUBENUX_DOORBELL1_BIT,
		       state->irq_controller + TUBENUX_DISABLE_BASIC_FIQS);
	dsb(sy);
	WRITE_ONCE(state->enabled, false);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_stop);

bool tubenux_fiq_pop_event(u32 *event)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 tail, head;

	if (!event)
		return false;

	tail = READ_ONCE(state->tail);
	head = smp_load_acquire(&state->head);
	if (tail == head)
		return false;

	*event = READ_ONCE(state->ring[tail]);
	smp_store_release(&state->tail, (tail + 1) & TUBENUX_RING_MASK);
	WRITE_ONCE(state->consumed, READ_ONCE(state->consumed) + 1);
	return true;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_pop_event);

bool tubenux_fiq_has_events(void)
{
	return READ_ONCE(tubenux_fiq.head) != READ_ONCE(tubenux_fiq.tail);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_has_events);

wait_queue_head_t *tubenux_fiq_waitqueue(void)
{
	return &tubenux_fiq.waitq;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_waitqueue);

void tubenux_fiq_get_stats(struct tubenux_fiq_stats *stats)
{
	if (!stats)
		return;

	stats->events = READ_ONCE(tubenux_fiq.events);
	stats->overflows = READ_ONCE(tubenux_fiq.overflows);
	stats->unexpected = READ_ONCE(tubenux_fiq.unexpected);
	stats->last_event = READ_ONCE(tubenux_fiq.last_event);
	stats->consumed = READ_ONCE(tubenux_fiq.consumed);
	stats->pending = (READ_ONCE(tubenux_fiq.head) -
			  READ_ONCE(tubenux_fiq.tail)) & TUBENUX_RING_MASK;
	stats->enabled = READ_ONCE(tubenux_fiq.enabled);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_get_stats);

static int tubenux_fiq_stats_show(struct seq_file *seq, void *unused)
{
	struct tubenux_fiq_stats stats;

	tubenux_fiq_get_stats(&stats);
	seq_printf(seq, "handler_ready: %u\n", tubenux_fiq.handler_ready);
	seq_printf(seq, "enabled: %u\n", stats.enabled);
	seq_printf(seq, "events: %u\n", stats.events);
	seq_printf(seq, "consumed: %u\n", stats.consumed);
	seq_printf(seq, "pending: %u\n", stats.pending);
	seq_printf(seq, "overflows: %u\n", stats.overflows);
	seq_printf(seq, "unexpected: %u\n", stats.unexpected);
	seq_printf(seq, "last_event: 0x%08x\n", stats.last_event);
	return 0;
}

static int tubenux_fiq_stats_open(struct inode *inode, struct file *file)
{
	return single_open(file, tubenux_fiq_stats_show, inode->i_private);
}

static const struct file_operations tubenux_fiq_stats_fops = {
	.owner = THIS_MODULE,
	.open = tubenux_fiq_stats_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init tubenux_fiq_init(void)
{
	int ret;

	init_waitqueue_head(&tubenux_fiq.waitq);
	init_irq_work(&tubenux_fiq.notify_work, tubenux_fiq_notify);

	tubenux_fiq.irq_controller =
		ioremap(TUBENUX_IRQ_CONTROLLER_BASE,
			TUBENUX_IRQ_CONTROLLER_SIZE);
	tubenux_fiq.doorbell = ioremap(TUBENUX_DOORBELL1, sizeof(u32));
	tubenux_fiq.doorbell_data = ioremap(TUBENUX_PWM_DAT1, sizeof(u32));

	if (!tubenux_fiq.irq_controller || !tubenux_fiq.doorbell ||
	    !tubenux_fiq.doorbell_data) {
		pr_err("tubenux-fiq: unable to map BCM2711 FIQ registers\n");
		return -ENOMEM;
	}

	/*
	 * set_handle_fiq() is an init-time ARM64 interface. The real-time root
	 * handler is therefore built into the kernel, not a loadable module.
	 */
	ret = set_handle_fiq(tubenux_root_fiq_handler);
	if (ret) {
		pr_err("tubenux-fiq: unable to install root FIQ handler: %d\n",
		       ret);
		return ret;
	}

	tubenux_fiq.handler_ready = true;
	pr_info("tubenux-fiq: ARM64 root FIQ handler installed; source not enabled\n");
	return 0;
}
early_initcall(tubenux_fiq_init);

static int __init tubenux_fiq_debugfs_init(void)
{
	debugfs_create_file("tubenux_fiq", 0444, NULL, NULL,
			    &tubenux_fiq_stats_fops);
	return 0;
}
late_initcall(tubenux_fiq_debugfs_init);
