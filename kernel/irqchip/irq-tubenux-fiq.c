// SPDX-License-Identifier: GPL-2.0
/*
 * TubeNix ARM64 Tube ULA and FIQ transport for Raspberry Pi 4.
 *
 * The VPU1 firmware samples the physical Tube bus and raises Doorbell 1.
 * This built-in handler consumes each notification and updates the shared
 * Tube register window before returning to the BBC bus. Linux process
 * context only accesses the parasite-side queues through tubenux_fiq_*().
 *
 * This implementation is written for TubeNix from the documented Tube
 * register protocol. PiTubeDirect is used as a behavioural reference; no
 * PiTubeDirect GPL-3.0 implementation code is incorporated here.
 */

#include <linux/debugfs.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/preempt.h>
#include <linux/smp.h>
#include <linux/mutex.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/seq_file.h>
#include <linux/wait.h>

#include <asm/barrier.h>
#include <asm/daifflags.h>
#include <asm/exception.h>
#include <asm/irq.h>
#include <asm/ptrace.h>
#include <asm/sysreg.h>

#include <linux/tubenux_fiq.h>

/*
 * BCM2711 legacy ARM interrupt controller used by the PiTubeDirect RPi4
 * path. The base is 0x7e00b200 on the peripheral bus (ARM physical
 * 0xfe00b200). Doorbell 1 is bit 3 of FIQ_basic_pending (+0x108);
 * Enable_Basic_FIQs and Disable_Basic_FIQs are at +0x118 and +0x128.
 */
#define TUBENUX_IRQ_CONTROLLER_BASE		0xfe00b200
#define TUBENUX_IRQ_CONTROLLER_SIZE		0x12c
#define TUBENUX_FIQ_BASIC_PENDING		0x108
#define TUBENUX_ENABLE_BASIC_FIQS		0x118
#define TUBENUX_DISABLE_BASIC_FIQS		0x128
#define TUBENUX_DISABLE_BASIC_IRQS		0x028

#define TUBENUX_DOORBELL1_BIT		BIT(3)
#define TUBENUX_DOORBELL1		0xfe00b844
#define TUBENUX_PWM_DAT1		0xfe20c014
#define TUBENUX_TUBE_REGS		0xfe0000a0
#define TUBENUX_TUBE_REGS_SIZE		(8 * sizeof(u32))

#define TUBENUX_FIFO_ORDER		5
#define TUBENUX_FIFO_SIZE		(1U << TUBENUX_FIFO_ORDER)
#define TUBENUX_FIFO_MASK		(TUBENUX_FIFO_SIZE - 1)
#define TUBENUX_R1_FIFO_DEPTH		24
#define TUBENUX_R3_FIFO_DEPTH		2

#define TUBENUX_HBIT_0			BIT(8)
#define TUBENUX_HBIT_1			BIT(9)
#define TUBENUX_HBIT_2			BIT(10)
#define TUBENUX_HBIT_3			BIT(11)
#define TUBENUX_HBIT_4			BIT(22)
#define TUBENUX_HBIT_5			BIT(23)
#define TUBENUX_HBIT_6			BIT(24)
#define TUBENUX_HBIT_7			BIT(25)

#define TUBENUX_IRQ_BIT			BIT(0)
#define TUBENUX_NMI_BIT			BIT(1)
#define TUBENUX_RESET_BIT		BIT(2)
#define TUBENUX_ENABLE_BIT		BIT(3)
#define TUBENUX_NATIVE_ARM_ID		15

#define TUBENUX_BYTE_TO_WORD(v)		((((u32)(v) & 0x0f) << 8) | \
					 (((u32)(v) & 0xf0) << 18))
#define TUBENUX_WORD_TO_BYTE(v)		((((v) >> 8) & 0x0f) | \
					 (((v) >> 18) & 0xf0))

struct tubenux_fiq_state {
	void __iomem *irq_controller;
	void __iomem *doorbell;
	void __iomem *doorbell_data;
	void __iomem *tube_regs;

	u32 events;
	u32 overflows;
	u32 unexpected;
	u32 last_event;

	/* Linux-side producers are serialized; FIQ is the lock-free consumer. */
	struct mutex tx_lock[4];
	u32 tx_head[4];
	u32 tx_tail[4];
	u8 tx_fifo[4][TUBENUX_FIFO_SIZE];

	/* Host-to-parasite single/double-byte receive registers. */
	u8 rx_r1;
	u8 rx_r2;
	u8 rx_r3[2];
	u8 rx_r4;
	u8 rx_r3_count;
	bool rx_r3_ready;
	bool r3_tx_drained;
	u8 rx_status[4];

	/* Control/status state which is not represented in the MMIO window. */
	u8 copro_command;
	u8 selected_coprocessor;
	u8 tube_irq;
	u32 reset_generation;
	u64 fiq_last_cycles;
	u64 fiq_max_cycles;
	u64 counter_frequency;
	bool reset_active;
	bool reset_seen;

	bool handler_ready;
	bool enabled;
	wait_queue_head_t waitq;
};

static struct tubenux_fiq_state tubenux_fiq;

static u32 tubenux_hstat(unsigned int reg)
{
	return readl_relaxed(tubenux_fiq.tube_regs + ((reg - 1) * 2) * sizeof(u32));
}

static void tubenux_set_hstat(unsigned int reg, u32 value)
{
	writel_relaxed(value,
		       tubenux_fiq.tube_regs + ((reg - 1) * 2) * sizeof(u32));
}

static void tubenux_set_pstat(unsigned int reg, u8 value)
{
	WRITE_ONCE(tubenux_fiq.rx_status[reg - 1], value);
}

static u8 tubenux_get_pstat(unsigned int reg)
{
	return READ_ONCE(tubenux_fiq.rx_status[reg - 1]);
}

static void tubenux_reset_ula(void)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 hstat1, hstat2, r3_head;

	state->rx_r1 = 0;
	state->rx_r2 = 0;
	state->rx_r3[0] = 0;
	state->rx_r3[1] = 0;
	state->rx_r4 = 0;
	state->rx_r3_count = 0;
	state->rx_r3_ready = false;
	state->r3_tx_drained = false;
	state->copro_command = 0;
	state->tube_irq &= ~(TUBENUX_RESET_BIT | TUBENUX_NMI_BIT |
			     TUBENUX_IRQ_BIT);

	/*
	 * Flush output left over from the previous session. Match the Tube ULA
	 * reset state: R1/R2/R4 are empty, while R3 starts with one zero byte
	 * pending (PH3_0), as in the reference ULA's ph3pos = 1 reset state.
	 */
	smp_store_release(&state->tx_tail[0], READ_ONCE(state->tx_head[0]));
	smp_store_release(&state->tx_tail[1], READ_ONCE(state->tx_head[1]));
	smp_store_release(&state->tx_tail[3], READ_ONCE(state->tx_head[3]));
	r3_head = READ_ONCE(state->tx_head[2]);
	WRITE_ONCE(state->tx_fifo[2][r3_head & TUBENUX_FIFO_MASK], 0);
	writel_relaxed(0, state->tube_regs + 5 * sizeof(u32));
	smp_store_release(&state->tx_tail[2], r3_head);
	smp_store_release(&state->tx_head[2], r3_head + 1);

	tubenux_set_pstat(1, 0x40);
	tubenux_set_pstat(2, 0x7f);
	tubenux_set_pstat(3, 0x7f);
	tubenux_set_pstat(4, 0x7f);

	/* Tube reset leaves all R1 interrupt/NMI enables disabled. */
	hstat1 = TUBENUX_HBIT_6;
	hstat2 = TUBENUX_HBIT_6 | TUBENUX_HBIT_5 |
		 TUBENUX_HBIT_4 | TUBENUX_HBIT_3 |
		 TUBENUX_HBIT_2 | TUBENUX_HBIT_1 | TUBENUX_HBIT_0;
	tubenux_set_hstat(1, hstat1);
	tubenux_set_hstat(2, hstat2);
	tubenux_set_hstat(3, hstat2 | TUBENUX_HBIT_7);
	tubenux_set_hstat(4, hstat2);
}

static u32 tubenux_tx_depth(unsigned int reg)
{
	if (reg == 1)
		return TUBENUX_R1_FIFO_DEPTH;
	if (reg == 3)
		return (tubenux_hstat(1) & TUBENUX_HBIT_4) ?
			TUBENUX_R3_FIFO_DEPTH : 1;
	return 1;
}

/* Keep R3 host-to-parasite readiness separate from transmit FIFO credit. */
static void tubenux_update_r3_rx_status(bool mode_changed)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 capacity = tubenux_tx_depth(3);
	u32 hstat = tubenux_hstat(3);

	/*
	 * Once a complete R3 packet is available, keep it readable until the
	 * entire one- or two-byte packet has been consumed. In double-byte
	 * mode, reading byte one must not make byte two disappear.
	 */
	if (mode_changed)
		state->rx_r3_ready = state->rx_r3_count >= capacity;
	else if (!state->rx_r3_count)
		state->rx_r3_ready = false;
	else if (state->rx_r3_count >= capacity)
		state->rx_r3_ready = true;

	if (state->rx_r3_count >= capacity)
		hstat &= ~TUBENUX_HBIT_6;
	else if (mode_changed || !state->rx_r3_count)
		hstat |= TUBENUX_HBIT_6;
	tubenux_set_hstat(3, hstat);
}

static void tubenux_update_r3_nmi(void)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	bool pending = state->rx_r3_ready || state->r3_tx_drained;

	/* PSTAT3.7 reflects the R3 NMI/data-ready condition. */
	if (pending)
		tubenux_set_pstat(3, tubenux_get_pstat(3) | 0x80);
	else
		tubenux_set_pstat(3, tubenux_get_pstat(3) & ~0x80);

	if (pending && (tubenux_hstat(1) & TUBENUX_HBIT_3))
		state->tube_irq |= TUBENUX_NMI_BIT;
	else
		state->tube_irq &= ~TUBENUX_NMI_BIT;
}

/*
 * Complete a host read of one data register. The currently published word
 * is what the BBC has just consumed; preload the next byte before returning.
 */
static void tubenux_host_read(unsigned int reg)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 head, tail, next;
	u32 hstat;

	head = smp_load_acquire(&state->tx_head[reg - 1]);
	tail = READ_ONCE(state->tx_tail[reg - 1]);
	hstat = tubenux_hstat(reg);

	if (reg == 1) {
		if (tail != head) {
			next = tail + 1;
			smp_store_release(&state->tx_tail[0], next);
			if (next != head) {
				writel_relaxed(
					TUBENUX_BYTE_TO_WORD(
						READ_ONCE(state->tx_fifo[0][next & TUBENUX_FIFO_MASK])),
					state->tube_regs + sizeof(u32));
			} else {
				hstat &= ~TUBENUX_HBIT_7;
				tubenux_set_hstat(1, hstat);
			}
			tubenux_set_pstat(1, tubenux_get_pstat(1) | 0x40);
		}
		return;
	}

	if (reg == 2 || reg == 4) {
		if (tail != head) {
			next = tail + 1;
			smp_store_release(&state->tx_tail[reg - 1], next);
			if (next != head) {
				writel_relaxed(
					TUBENUX_BYTE_TO_WORD(
						READ_ONCE(state->tx_fifo[reg - 1][next & TUBENUX_FIFO_MASK])),
					state->tube_regs + (2 * reg - 1) * sizeof(u32));
			} else {
				hstat &= ~TUBENUX_HBIT_7;
				tubenux_set_hstat(reg, hstat);
			}
			tubenux_set_pstat(reg, tubenux_get_pstat(reg) | 0x40);
		}
		return;
	}

	/* R3 has a mode-selected one- or two-byte parasite-to-host FIFO. */
	if (tail != head) {
		next = tail + 1;
		smp_store_release(&state->tx_tail[2], next);
		tubenux_set_pstat(3, tubenux_get_pstat(3) | 0x40);
		if (next != head) {
			state->r3_tx_drained = false;
			writel_relaxed(
				TUBENUX_BYTE_TO_WORD(
					READ_ONCE(state->tx_fifo[2][next & TUBENUX_FIFO_MASK])),
				state->tube_regs + 5 * sizeof(u32));
		} else {
			state->r3_tx_drained = true;
			hstat &= ~TUBENUX_HBIT_7;
			tubenux_set_hstat(3, hstat);
		}
		tubenux_update_r3_nmi();
	}
}

static void tubenux_host_write(unsigned int reg, u8 value)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	unsigned int channel = (reg + 1) / 2;
	u32 hstat, capacity;

	/* Host writes are decoded by the odd Tube register address: 1/3/5/7. */
	if (reg != 1 && reg != 3 && reg != 5 && reg != 7)
		return;
	hstat = tubenux_hstat(channel);
	switch (reg) {
	case 1:
		if (tubenux_get_pstat(1) & 0x80)
			state->overflows++;
		state->rx_r1 = value;
		tubenux_set_pstat(1, tubenux_get_pstat(1) | 0x80);
		tubenux_set_hstat(1, hstat & ~TUBENUX_HBIT_6);
		if (hstat & TUBENUX_HBIT_1)
			state->tube_irq |= TUBENUX_IRQ_BIT;
		break;
	case 2:
		state->copro_command = value;
		break;
	case 3:
		if (tubenux_get_pstat(2) & 0x80)
			state->overflows++;
		state->rx_r2 = value;
		tubenux_set_pstat(2, tubenux_get_pstat(2) | 0x80);
		tubenux_set_hstat(2, hstat & ~TUBENUX_HBIT_6);
		break;
	case 4:
		/* Native ARM speed/VDU commands are not needed for a text TTY. */
		break;
	case 5:
		capacity = tubenux_tx_depth(3);
		if (state->rx_r3_count < capacity) {
			state->rx_r3[state->rx_r3_count++] = value;
			tubenux_update_r3_rx_status(false);
			tubenux_update_r3_nmi();
		} else {
			state->overflows++;
		}
		break;
	case 6:
		state->selected_coprocessor = value;
		break;
	case 7:
		if (tubenux_get_pstat(4) & 0x80)
			state->overflows++;
		state->rx_r4 = value;
		tubenux_set_pstat(4, tubenux_get_pstat(4) | 0x80);
		tubenux_set_hstat(4, hstat & ~TUBENUX_HBIT_6);
		if (tubenux_hstat(1) & TUBENUX_HBIT_2)
			state->tube_irq |= TUBENUX_IRQ_BIT;
		break;
	default:
		break;
	}
}

static void tubenux_host_control_write(u8 value)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 previous_hstat = tubenux_hstat(1);
	u32 hstat = previous_hstat;
	u32 mask = TUBENUX_BYTE_TO_WORD(value & 0x3f);

	if (!(state->tube_irq & TUBENUX_ENABLE_BIT))
		return;

	if (value & 0x80) {
		if (value & 0x40) {
			tubenux_reset_ula();
			state->reset_generation++;
			state->reset_seen =
				state->selected_coprocessor ==
				TUBENUX_NATIVE_ARM_ID;
			return;
		}
		hstat |= mask;
	} else {
		hstat &= ~mask;
	}
	tubenux_set_hstat(1, hstat);

	/* A control change can alter R3's one-/two-byte receive threshold. */
	tubenux_update_r3_rx_status(
		!!((hstat ^ previous_hstat) & TUBENUX_HBIT_4));
	if (hstat & TUBENUX_HBIT_5)
		state->tube_irq |= TUBENUX_RESET_BIT;
	else
		state->tube_irq &= ~TUBENUX_RESET_BIT;

	tubenux_update_r3_nmi();

	state->tube_irq &= ~TUBENUX_IRQ_BIT;
	if ((hstat & TUBENUX_HBIT_1) && (tubenux_get_pstat(1) & 0x80))
		state->tube_irq |= TUBENUX_IRQ_BIT;
	if ((hstat & TUBENUX_HBIT_2) && (tubenux_get_pstat(4) & 0x80))
		state->tube_irq |= TUBENUX_IRQ_BIT;
}
/* One notification contains the BBC host's Tube bus transaction. */
static void tubenux_tube_cycle(u32 mail)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	unsigned int reg;
	u8 value;

	/*
	 * Match the Tube reset lifecycle: hold reset while RST is asserted,
	 * then initialise the ULA on the falling edge. The Linux session is
	 * eligible only after a reset pulse has completed while ID 15 is selected.
	 */
	if (mail & BIT(12)) {
		if (!state->reset_active) {
			state->reset_active = true;
			state->reset_generation++;
		}
		state->tube_irq |= TUBENUX_RESET_BIT;
		return;
	}

	if (state->reset_active) {
		state->reset_active = false;
		state->tube_irq &= ~TUBENUX_RESET_BIT;
		tubenux_reset_ula();
		state->reset_seen =
			state->selected_coprocessor == TUBENUX_NATIVE_ARM_ID;
	}

	reg = (mail >> 8) & 7;
	value = (mail >> 16) & 0xff;

	/* MOS Tube detection probes toggle bit zero of the R1 control register. */
	if ((mail & 0x7f1f00) == 0x010000 &&
	    (state->tube_irq & TUBENUX_ENABLE_BIT)) {
		u32 hstat = tubenux_hstat(1);

		hstat = (hstat & ~TUBENUX_HBIT_0) |
			((mail & BIT(23)) ? TUBENUX_HBIT_0 : 0);
		tubenux_set_hstat(1, hstat);
	}

	if (mail & BIT(11)) {
		if (reg & 1)
			tubenux_host_read((reg + 1) / 2);
	} else if (!(reg & 1)) {
		if (reg == 0) {
			tubenux_host_control_write(value);
		} else if (reg == 6) {
			if (state->selected_coprocessor != value) {
				state->selected_coprocessor = value;
				state->tube_irq =
					(value == TUBENUX_NATIVE_ARM_ID) ?
					TUBENUX_ENABLE_BIT : 0;
				tubenux_reset_ula();
				if (state->reset_active)
					state->tube_irq |= TUBENUX_RESET_BIT;
				state->reset_seen =
					(value == TUBENUX_NATIVE_ARM_ID) &&
					state->reset_active;
				state->reset_generation++;
			}
		} else if (reg == 2) {
			state->copro_command = value;
		} else if (reg == 4) {
			/* Reserved MOS co-processor command: not needed by the TTY. */
		}
	} else {
		tubenux_host_write(reg, value);
	}
}
/*
 * The VPU Doorbell source is the only FIQ source TubeNix enables. The
 * handler performs the ULA state transition before publishing diagnostics.
 */
static void tubenux_fiq_record_duration(u64 start)
{
	u64 duration = read_sysreg(cntvct_el0) - start;
	u64 previous_max = READ_ONCE(tubenux_fiq.fiq_max_cycles);

	WRITE_ONCE(tubenux_fiq.fiq_last_cycles, duration);
	if (duration > previous_max)
		WRITE_ONCE(tubenux_fiq.fiq_max_cycles, duration);
}

static void __exception_irq_entry tubenux_root_fiq_handler(struct pt_regs *regs)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u64 start = read_sysreg(cntvct_el0);
	u32 pending, mail;

	(void)regs;
	pending = readl_relaxed(state->irq_controller +
				TUBENUX_FIQ_BASIC_PENDING);
	if (!(pending & TUBENUX_DOORBELL1_BIT)) {
		WRITE_ONCE(state->unexpected, READ_ONCE(state->unexpected) + 1);
		tubenux_fiq_record_duration(start);
		return;
	}

	(void)readl_relaxed(state->doorbell);
	mail = readl_relaxed(state->doorbell_data);
	tubenux_tube_cycle(mail);

	WRITE_ONCE(state->last_event, mail);
	WRITE_ONCE(state->events, READ_ONCE(state->events) + 1);

	/* No scheduler, irq_work or Linux wakeup path runs from this FIQ. */
	tubenux_fiq_record_duration(start);
}


/*
 * The Tube sampler is routed through the BCM2711 Core 0 FIQ bank.
 * Process-context transactions which update multi-field Tube state are
 * synchronously dispatched to Core 0 and run with its FIQ masked. The root
 * FIQ handler itself does not invoke Linux scheduling or wakeup primitives.
 */
bool tubenux_fiq_is_selected(void)
{
	return READ_ONCE(tubenux_fiq.selected_coprocessor) ==
	       TUBENUX_NATIVE_ARM_ID;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_is_selected);

bool tubenux_fiq_is_ready(void)
{
	return tubenux_fiq_is_selected() &&
	       READ_ONCE(tubenux_fiq.reset_seen) &&
	       !READ_ONCE(tubenux_fiq.reset_active);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_is_ready);

bool tubenux_fiq_is_reset_active(void)
{
	return READ_ONCE(tubenux_fiq.reset_active);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_is_reset_active);

u32 tubenux_fiq_reset_generation(void)
{
	return READ_ONCE(tubenux_fiq.reset_generation);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_reset_generation);

u32 tubenux_fiq_tx_pending(unsigned int reg)
{
	u32 head, tail;

	if (reg < 1 || reg > 4)
		return 0;
	head = smp_load_acquire(&tubenux_fiq.tx_head[reg - 1]);
	tail = smp_load_acquire(&tubenux_fiq.tx_tail[reg - 1]);
	return head - tail;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_tx_pending);

u8 tubenux_fiq_status(unsigned int reg)
{
	u8 status;

	if (reg < 1 || reg > 4)
		return 0;

	/*
	 * PStatus bit 6 is a Tube credit/consumption latch, not a generic
	 * "software queue has room" flag. Its transitions are maintained by
	 * the ULA paths: R1 clears it only at the 24-byte FIFO limit, while
	 * R2-R4 clear it on parasite writes and restore it on host reads.
	 */
	status = tubenux_get_pstat(reg);
	if (reg == 1)
		status |= TUBENUX_WORD_TO_BYTE(tubenux_hstat(1)) & 0x3f;
	return status;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_status);

bool tubenux_fiq_rx_ready(unsigned int reg)
{
	if (reg < 1 || reg > 4)
		return false;
	if (reg == 3)
		return READ_ONCE(tubenux_fiq.rx_r3_ready);
	return !!(tubenux_get_pstat(reg) & 0x80);
}
EXPORT_SYMBOL_GPL(tubenux_fiq_rx_ready);

static bool tubenux_fiq_read_byte_core0(unsigned int reg, u8 *value,
					       u32 generation)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	unsigned long flags;
	u8 status;
	bool available = true;

	flags = local_daif_save();
	if (READ_ONCE(state->reset_generation) != generation ||
	    READ_ONCE(state->reset_active) || !READ_ONCE(state->reset_seen) ||
	    READ_ONCE(state->selected_coprocessor) != TUBENUX_NATIVE_ARM_ID) {
		available = false;
		goto out_restore;
	}
	status = tubenux_get_pstat(reg);
	if (reg == 3 ? !state->rx_r3_ready : !(status & 0x80)) {
		available = false;
		goto out_restore;
	}

	switch (reg) {
	case 1:
		*value = READ_ONCE(state->rx_r1);
		tubenux_set_pstat(1, status & ~0x80);
		tubenux_set_hstat(1, tubenux_hstat(1) | TUBENUX_HBIT_6);
		if (!(tubenux_get_pstat(4) & 0x80))
			state->tube_irq &= ~TUBENUX_IRQ_BIT;
		break;
	case 2:
		*value = READ_ONCE(state->rx_r2);
		tubenux_set_pstat(2, status & ~0x80);
		tubenux_set_hstat(2, tubenux_hstat(2) | TUBENUX_HBIT_6);
		break;
	case 3:
		*value = READ_ONCE(state->rx_r3[0]);
		if (state->rx_r3_count) {
			state->rx_r3[0] = READ_ONCE(state->rx_r3[1]);
			state->rx_r3_count--;
		}
		tubenux_update_r3_rx_status(false);
		tubenux_update_r3_nmi();
		break;
	case 4:
		*value = READ_ONCE(state->rx_r4);
		tubenux_set_pstat(4, status & ~0x80);
		tubenux_set_hstat(4, tubenux_hstat(4) | TUBENUX_HBIT_6);
		if (!(tubenux_get_pstat(1) & 0x80))
			state->tube_irq &= ~TUBENUX_IRQ_BIT;
		break;
	default:
		available = false;
		break;
	}

out_restore:
	local_daif_restore(flags);
	return available;
}

struct tubenux_fiq_read_request {
	unsigned int reg;
	u32 generation;
	u8 value;
	bool available;
};

static void tubenux_fiq_read_on_core0(void *data)
{
	struct tubenux_fiq_read_request *request = data;

	request->available = tubenux_fiq_read_byte_core0(request->reg,
							 &request->value,
							 request->generation);
}

bool tubenux_fiq_read_byte(unsigned int reg, u8 *value, u32 generation)
{
	struct tubenux_fiq_read_request request = {
		.reg = reg,
		.generation = generation,
	};
	int cpu, ret;

	if (!value || reg < 1 || reg > 4)
		return false;

	cpu = get_cpu();
	if (cpu == 0) {
		request.available = tubenux_fiq_read_byte_core0(reg,
								&request.value,
								generation);
		put_cpu();
	} else {
		put_cpu();
		ret = smp_call_function_single(0, tubenux_fiq_read_on_core0,
					       &request, 1);
		if (ret)
			return false;
	}

	if (request.available)
		*value = request.value;
	return request.available;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_read_byte);

static int tubenux_fiq_write_byte_core0(unsigned int reg, u8 value,
					u32 generation)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	u32 head, tail, used, depth, hstat;
	unsigned long flags;
	int ret = 0;

	if (!state->tube_regs)
		return -ENODEV;

	flags = local_daif_save();
	if (READ_ONCE(state->reset_generation) != generation ||
	    READ_ONCE(state->reset_active) || !READ_ONCE(state->reset_seen) ||
	    READ_ONCE(state->selected_coprocessor) != TUBENUX_NATIVE_ARM_ID) {
		ret = -ECANCELED;
		goto out_restore;
	}
	depth = tubenux_tx_depth(reg);
	head = READ_ONCE(state->tx_head[reg - 1]);
	tail = smp_load_acquire(&state->tx_tail[reg - 1]);
	used = head - tail;
	if (used >= depth) {
		ret = -EAGAIN;
		goto out_restore;
	}

	WRITE_ONCE(state->tx_fifo[reg - 1][head & TUBENUX_FIFO_MASK], value);
	if (used == 0)
		writel_relaxed(TUBENUX_BYTE_TO_WORD(value),
			       state->tube_regs + (2 * reg - 1) * sizeof(u32));
	smp_store_release(&state->tx_head[reg - 1], head + 1);

	/*
	 * Mirror the Native ARM parasite-write status transitions. R1 only
	 * consumes its credit bit when the 24-byte FIFO becomes full. R2/R4
	 * consume their single-byte credit on every write. R3 consumes both
	 * status flags on a write; its NMI bit is recalculated below.
	 */
	if (reg == 1) {
		if (used + 1 >= depth)
			tubenux_set_pstat(1, tubenux_get_pstat(1) & ~0x40);
	} else if (reg == 3) {
		/* R3 consumes credit only when its selected 1/2-byte packet fills. */
		if (used + 1 >= depth)
			tubenux_set_pstat(3, tubenux_get_pstat(3) & ~0xc0);
	} else {
		tubenux_set_pstat(reg, tubenux_get_pstat(reg) & ~0x40);
	}

	hstat = tubenux_hstat(reg);
	if (reg == 3) {
		if (used + 1 >= depth)
			hstat |= TUBENUX_HBIT_7;
		else
			hstat &= ~TUBENUX_HBIT_7;
		tubenux_set_hstat(reg, hstat);
		state->r3_tx_drained = false;
		tubenux_update_r3_nmi();
	} else {
		tubenux_set_hstat(reg, hstat | TUBENUX_HBIT_7);
	}

out_restore:
	local_daif_restore(flags);
	return ret;
}

struct tubenux_fiq_write_request {
	unsigned int reg;
	u32 generation;
	u8 value;
	int result;
};

static void tubenux_fiq_write_on_core0(void *data)
{
	struct tubenux_fiq_write_request *request = data;

	request->result = tubenux_fiq_write_byte_core0(request->reg,
							request->value,
							request->generation);
}

int tubenux_fiq_write_byte(unsigned int reg, u8 value, u32 generation)
{
	struct tubenux_fiq_state *state = &tubenux_fiq;
	struct tubenux_fiq_write_request request = {
		.reg = reg,
		.generation = generation,
		.value = value,
		.result = -ENODEV,
	};
	int cpu, ret;

	if (reg < 1 || reg > 4)
		return -EINVAL;
	if (!state->tube_regs)
		return -ENODEV;

	mutex_lock(&state->tx_lock[reg - 1]);
	cpu = get_cpu();
	if (cpu == 0) {
		request.result = tubenux_fiq_write_byte_core0(reg, value, generation);
		put_cpu();
	} else {
		put_cpu();
		ret = smp_call_function_single(0, tubenux_fiq_write_on_core0,
					       &request, 1);
		if (ret)
			request.result = ret;
	}
	mutex_unlock(&state->tx_lock[reg - 1]);
	return request.result;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_write_byte);

static void tubenux_fiq_start_on_core0(void *unused)
{
	unsigned long flags;

	(void)unused;
	flags = local_daif_save();
	writel_relaxed(TUBENUX_DOORBELL1_BIT,
		       tubenux_fiq.irq_controller + TUBENUX_DISABLE_BASIC_IRQS);
	writel_relaxed(TUBENUX_DOORBELL1_BIT,
		       tubenux_fiq.irq_controller + TUBENUX_ENABLE_BASIC_FIQS);
	dsb(sy);
	WRITE_ONCE(tubenux_fiq.enabled, true);
	local_daif_restore(flags);
}

int tubenux_fiq_start(void)
{
	int cpu, ret = 0;

	if (!READ_ONCE(tubenux_fiq.handler_ready) ||
	    !tubenux_fiq.irq_controller)
		return -ENODEV;
	if (READ_ONCE(tubenux_fiq.enabled))
		return 0;

	cpu = get_cpu();
	if (cpu == 0) {
		tubenux_fiq_start_on_core0(NULL);
		put_cpu();
	} else {
		put_cpu();
		ret = smp_call_function_single(0, tubenux_fiq_start_on_core0,
					       NULL, 1);
	}
	if (!ret)
		pr_info("tubenux-fiq: Doorbell 1 enabled on Core 0 FIQ bank\n");
	return ret;
}
EXPORT_SYMBOL_GPL(tubenux_fiq_start);

static void tubenux_fiq_stop_on_core0(void *unused)
{
	unsigned long flags;

	(void)unused;
	flags = local_daif_save();
	writel_relaxed(TUBENUX_DOORBELL1_BIT,
		       tubenux_fiq.irq_controller + TUBENUX_DISABLE_BASIC_FIQS);
	dsb(sy);
	WRITE_ONCE(tubenux_fiq.enabled, false);
	local_daif_restore(flags);
}

void tubenux_fiq_stop(void)
{
	int cpu;

	if (!tubenux_fiq.irq_controller || !READ_ONCE(tubenux_fiq.enabled))
		return;

	cpu = get_cpu();
	if (cpu == 0) {
		tubenux_fiq_stop_on_core0(NULL);
		put_cpu();
	} else {
		put_cpu();
		(void)smp_call_function_single(0, tubenux_fiq_stop_on_core0,
					       NULL, 1);
	}
}
EXPORT_SYMBOL_GPL(tubenux_fiq_stop);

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
	stats->reset_generation = READ_ONCE(tubenux_fiq.reset_generation);
	stats->fiq_last_cycles = READ_ONCE(tubenux_fiq.fiq_last_cycles);
	stats->fiq_max_cycles = READ_ONCE(tubenux_fiq.fiq_max_cycles);
	stats->counter_frequency = READ_ONCE(tubenux_fiq.counter_frequency);
	stats->selected_coprocessor =
		READ_ONCE(tubenux_fiq.selected_coprocessor);
	stats->enabled = READ_ONCE(tubenux_fiq.enabled);
	stats->selected = tubenux_fiq_is_selected();
	stats->reset_seen = READ_ONCE(tubenux_fiq.reset_seen);
	stats->ready = tubenux_fiq_is_ready();
}
EXPORT_SYMBOL_GPL(tubenux_fiq_get_stats);

static int tubenux_fiq_stats_show(struct seq_file *seq, void *unused)
{
	struct tubenux_fiq_stats stats;

	(void)unused;
	tubenux_fiq_get_stats(&stats);
	seq_printf(seq, "handler_ready: %u\n",
		   READ_ONCE(tubenux_fiq.handler_ready));
	seq_printf(seq, "enabled: %u\n", stats.enabled);
	seq_printf(seq, "events: %u\n", stats.events);
	seq_printf(seq, "overflows: %u\n", stats.overflows);
	seq_printf(seq, "unexpected: %u\n", stats.unexpected);
	seq_printf(seq, "last_event: 0x%08x\n", stats.last_event);
	seq_printf(seq, "selected_coprocessor: %u\n",
		   stats.selected_coprocessor);
	seq_printf(seq, "native_arm_selected: %u\n", stats.selected);
	seq_printf(seq, "reset_seen: %u\n", stats.reset_seen);
	seq_printf(seq, "session_ready: %u\n", stats.ready);
	seq_printf(seq, "reset_generation: %u\n", stats.reset_generation);
	seq_printf(seq, "counter_frequency_hz: %llu\n",
		   (unsigned long long)stats.counter_frequency);
	seq_printf(seq, "fiq_last_cycles: %llu\n",
		   (unsigned long long)stats.fiq_last_cycles);
	seq_printf(seq, "fiq_max_cycles: %llu\n",
		   (unsigned long long)stats.fiq_max_cycles);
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

	unsigned int i;

	init_waitqueue_head(&tubenux_fiq.waitq);
	for (i = 0; i < ARRAY_SIZE(tubenux_fiq.tx_lock); i++)
		mutex_init(&tubenux_fiq.tx_lock[i]);

	tubenux_fiq.irq_controller =
		ioremap(TUBENUX_IRQ_CONTROLLER_BASE,
			TUBENUX_IRQ_CONTROLLER_SIZE);
	tubenux_fiq.doorbell = ioremap(TUBENUX_DOORBELL1, sizeof(u32));
	tubenux_fiq.doorbell_data = ioremap(TUBENUX_PWM_DAT1, sizeof(u32));
	tubenux_fiq.tube_regs = ioremap(TUBENUX_TUBE_REGS,
					TUBENUX_TUBE_REGS_SIZE);

	if (!tubenux_fiq.irq_controller || !tubenux_fiq.doorbell ||
	    !tubenux_fiq.doorbell_data || !tubenux_fiq.tube_regs) {
		pr_err("tubenux-fiq: unable to map BCM2711 Tube/FIQ registers\n");
		return -ENOMEM;
	}

	/* The ULA is enabled only when the BBC selects Native ARM ID 15. */
	tubenux_fiq.tube_irq = 0;
	tubenux_fiq.counter_frequency = read_sysreg(cntfrq_el0);
	tubenux_reset_ula();

	/*
	 * set_handle_fiq() installs the ARM64 root handler during kernel
	 * initialisation; it cannot be installed safely by the loadable module.
	 */
	ret = set_handle_fiq(tubenux_root_fiq_handler);
	if (ret) {
		pr_err("tubenux-fiq: unable to install root FIQ handler: %d\n",
		       ret);
		return ret;
	}

	tubenux_fiq.handler_ready = true;
	pr_info("tubenux-fiq: ARM64 root FIQ handler installed; Tube ULA ready\n");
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
