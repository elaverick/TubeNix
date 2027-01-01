// SPDX-License-Identifier: GPL-2.0
/*
 * TubeNix Raspberry Pi 4 VPU1 launcher and Linux TTY bridge.
 *
 * The built-in ARM64 FIQ component implements the Tube register state
 * machine. This driver launches the PiTubeDirect-derived VPU1 sampler and
 * presents /dev/ttyTUBE0 to Linux. The session thread performs the minimal
 * Native ARM startup handshake and services OS_ReadC requests on R2; normal
 * Linux TTY line discipline, login and Bash handle the user session.
 */

#include <linux/dma-direct.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/jiffies.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/tty.h>
#include <linux/tty_driver.h>
#include <linux/tty_flip.h>
#include <linux/tty_port.h>
#include <linux/wait.h>

#include <linux/tubenux_fiq.h>

#include <soc/bcm2835/raspberrypi-firmware.h>

#define TUBENUX_LAUNCH_VPU1_TAG	0x00030013

#define TUBE_GPU_TUBE_REG_ADDR	0x7e0000a0
#define TUBE_PI4_LED_TYPE	4
#define TUBE_PI4_TEST_PIN	21
#define TUBE_PI4_A2_PIN		3
#define TUBE_PI4_A1_PIN		2
#define TUBE_PI4_A0_PIN		27

#define TUBENUX_TTY_NAME	"ttyTUBE"
#define TUBENUX_TTY_LINES	1
#define TUBENUX_NATIVE_ARM_ID	15

struct tubenux {
	struct device *dev;
	struct rpi_firmware *firmware;
	struct task_struct *session_thread;
	struct tty_driver *tty_driver;
	struct tty_port tty_port;
	wait_queue_head_t session_wait;
	void *vpu_code;
	dma_addr_t vpu_code_dma;
	size_t vpu_code_size;
	u32 session_generation;
	bool session_active;
	bool tty_port_ready;
	bool tty_driver_ready;
	bool tty_device_ready;
	bool stopping;
};

static int tubenux_session_valid(struct tubenux *tn, u32 generation)
{
	return !READ_ONCE(tn->stopping) &&
	       tubenux_fiq_is_ready() &&
	       tubenux_fiq_reset_generation() == generation;
}

static int tubenux_wait_for_tx(struct tubenux *tn, unsigned int reg,
			       u32 generation, u8 value)
{
	int ret;

	while (tubenux_session_valid(tn, generation)) {
		ret = tubenux_fiq_write_byte(reg, value, generation);
		if (!ret)
			return 0;
		if (ret != -EAGAIN)
			return ret;

		ret = wait_event_interruptible_timeout(
			*tubenux_fiq_waitqueue(),
			!tubenux_session_valid(tn, generation) ||
			(tubenux_fiq_status(reg) & 0x40),
			1);
		if (ret < 0)
			return ret;
	}

	return -ECANCELED;
}

static int tubenux_wait_for_rx(struct tubenux *tn, unsigned int reg,
			       u32 generation, u8 *value)
{
	int ret;

	while (tubenux_session_valid(tn, generation)) {
		if (tubenux_fiq_read_byte(reg, value, generation))
			return 0;

		ret = wait_event_interruptible_timeout(
			*tubenux_fiq_waitqueue(),
			!tubenux_session_valid(tn, generation) ||
			tubenux_fiq_rx_ready(reg),
			1);
		if (ret < 0)
			return ret;
	}

	return -ECANCELED;
}

static void tubenux_publish_input(struct tubenux *tn, u8 value)
{
	struct tty_struct *tty;

	tty = tty_port_tty_get(&tn->tty_port);
	if (!tty)
		return;

	tty_insert_flip_char(&tn->tty_port, value, TTY_NORMAL);
	tty_flip_buffer_push(&tn->tty_port);
	tty_kref_put(tty);
}

static void tubenux_set_session(struct tubenux *tn, bool active)
{
	bool previous = READ_ONCE(tn->session_active);

	if (previous == active)
		return;

	WRITE_ONCE(tn->session_active, active);
	wake_up_all(&tn->session_wait);

	if (!active)
		tty_port_tty_hangup(&tn->tty_port, false);
	else
		dev_info(tn->dev, "BBC TubeNix co-processor session active\n");
}

static bool tubenux_tty_session_valid(struct tubenux *tn)
{
	return READ_ONCE(tn->session_active) &&
	       tubenux_fiq_is_selected() &&
	       !tubenux_fiq_is_reset_active() &&
	       tubenux_fiq_reset_generation() ==
			READ_ONCE(tn->session_generation);
}

static int tubenux_startup_handshake(struct tubenux *tn, u32 generation)
{
	static const u8 banner[] =
		"TubeNix Linux Co-Processor\r\n\n";
	u8 response;
	unsigned int i;
	int ret;

	for (i = 0; i < sizeof(banner) - 1; i++) {
		ret = tubenux_wait_for_tx(tn, 1, generation, banner[i]);
		if (ret)
			return ret;
	}

	/* The Native ARM parasite terminates its reset banner with NUL. */
	ret = tubenux_wait_for_tx(tn, 1, generation, 0);
	if (ret)
		return ret;

	/* The BBC MOS acknowledges parasite startup through R2. */
	ret = tubenux_wait_for_rx(tn, 2, generation, &response);
	if (ret)
		return ret;

	dev_info(tn->dev, "BBC MOS acknowledged TubeNix startup (0x%02x)\n",
		 response);
	return 0;
}

/*
 * Native ARM OS_ReadC wire protocol:
 *   parasite -> host, R2: 0x00
 *   host -> parasite, R2: carry/status byte, then character
 *
 * The Linux TTY line discipline provides canonical input, editing, echo and
 * signal generation after the returned byte enters the flip buffer.
 */
static int tubenux_read_character(struct tubenux *tn, u32 generation)
{
	u8 flags, value;
	int ret;

	ret = tubenux_wait_for_tx(tn, 2, generation, 0x00);
	if (ret)
		return ret;

	ret = tubenux_wait_for_rx(tn, 2, generation, &flags);
	if (ret)
		return ret;

	ret = tubenux_wait_for_rx(tn, 2, generation, &value);
	if (ret)
		return ret;

	/* A Native ARM OS_ReadC Escape return is delivered as an ESC key. */
	if (flags & 0x80)
		return 0x1b;
	return value;
}

static int tubenux_session_worker(void *data)
{
	struct tubenux *tn = data;
	u32 observed_generation = ~0U;

	while (!kthread_should_stop()) {
		u32 generation;
		int ret;

		if (!tubenux_fiq_is_selected()) {
			tubenux_set_session(tn, false);
			observed_generation = tubenux_fiq_reset_generation();
			wait_event_interruptible_timeout(
				*tubenux_fiq_waitqueue(),
				kthread_should_stop() ||
				tubenux_fiq_is_selected() ||
				tubenux_fiq_reset_generation() !=
					observed_generation,
				msecs_to_jiffies(10));
			continue;
		}

		/*
		 * Selection alone is not enough: wait for the BBC's Ctrl-Break
		 * reset pulse to assert and then release before starting the MOS
		 * parasite handshake.
		 */
		if (!tubenux_fiq_is_ready()) {
			tubenux_set_session(tn, false);
			observed_generation = tubenux_fiq_reset_generation();
			wait_event_interruptible_timeout(
				*tubenux_fiq_waitqueue(),
				kthread_should_stop() ||
				!tubenux_fiq_is_selected() ||
				tubenux_fiq_is_ready() ||
				tubenux_fiq_reset_generation() !=
					observed_generation,
				msecs_to_jiffies(10));
			continue;
		}

		generation = tubenux_fiq_reset_generation();
		if (!READ_ONCE(tn->session_active) ||
		    observed_generation != generation) {
			tubenux_set_session(tn, false);
			ret = tubenux_startup_handshake(tn, generation);
			if (ret) {
				observed_generation = generation;
				continue;
			}

			if (!tubenux_session_valid(tn, generation))
				continue;

			tn->session_generation = generation;
			observed_generation = generation;
			tubenux_set_session(tn, true);
		}

		ret = tubenux_read_character(tn, generation);
		if (ret >= 0) {
			tubenux_publish_input(tn, (u8)ret);
		} else if (ret != -ECANCELED && ret != -ERESTARTSYS) {
			dev_warn_ratelimited(tn->dev,
					     "Tube keyboard read failed: %d\n",
					     ret);
			wait_event_interruptible_timeout(
				*tubenux_fiq_waitqueue(),
				kthread_should_stop() ||
				!tubenux_session_valid(tn, generation),
				1);
		}
	}

	tubenux_set_session(tn, false);
	return 0;
}

static int tubenux_tty_activate(struct tty_port *port,
				struct tty_struct *tty)
{
	struct tubenux *tn = container_of(port, struct tubenux, tty_port);
	int ret;

	ret = wait_event_interruptible(tn->session_wait,
				       tubenux_tty_session_valid(tn) ||
				       READ_ONCE(tn->stopping));
	if (ret)
		return ret;
	return READ_ONCE(tn->stopping) ? -ENODEV : 0;
}

static bool tubenux_tty_carrier_raised(struct tty_port *port)
{
	struct tubenux *tn = container_of(port, struct tubenux, tty_port);

	return tubenux_tty_session_valid(tn);
}

static const struct tty_port_operations tubenux_tty_port_ops = {
	.activate = tubenux_tty_activate,
	.carrier_raised = tubenux_tty_carrier_raised,
};

static int tubenux_tty_install(struct tty_driver *driver,
				struct tty_struct *tty)
{
	struct tubenux *tn = driver->driver_state;

	return tty_port_install(&tn->tty_port, driver, tty);
}

static int tubenux_tty_open(struct tty_struct *tty, struct file *file)
{
	struct tubenux *tn = tty->driver->driver_state;

	return tty_port_open(&tn->tty_port, tty, file);
}

static void tubenux_tty_close(struct tty_struct *tty, struct file *file)
{
	struct tubenux *tn = tty->driver->driver_state;

	tty_port_close(&tn->tty_port, tty, file);
}

static ssize_t tubenux_tty_write(struct tty_struct *tty, const u8 *buf,
				 size_t count)
{
	struct tubenux *tn = tty->driver->driver_state;
	size_t written = 0;
	int ret;

	while (written < count) {
		if (!tubenux_tty_session_valid(tn))
			return written ? written : -EIO;

		ret = tubenux_fiq_write_byte(1, buf[written],
					    READ_ONCE(tn->session_generation));
		if (!ret) {
			written++;
			continue;
		}
		if (ret != -EAGAIN)
			return written ? written : ret;

		ret = wait_event_interruptible_timeout(
			*tubenux_fiq_waitqueue(),
			!tubenux_tty_session_valid(tn) ||
			(tubenux_fiq_status(1) & 0x40),
			1);
		/* A timeout only means "poll again"; it did not write a byte. */
		if (ret < 0)
			return written ? written : ret;
	}

	return written;
}

static unsigned int tubenux_tty_write_room(struct tty_struct *tty)
{
	u32 pending;

	if (!tubenux_tty_session_valid(tty->driver->driver_state))
		return 0;
	pending = tubenux_fiq_tx_pending(1);
	return pending >= 24 ? 0 : 24 - pending;
}

static unsigned int tubenux_tty_chars_in_buffer(struct tty_struct *tty)
{
	return tubenux_fiq_tx_pending(1);
}

static void tubenux_tty_hangup(struct tty_struct *tty)
{
	struct tubenux *tn = tty->driver->driver_state;

	tty_port_hangup(&tn->tty_port);
}

static void tubenux_tty_flush_buffer(struct tty_struct *tty)
{
	/* Tube output already published to the parasite FIFO cannot be recalled. */
}

static const struct tty_operations tubenux_tty_ops = {
	.install = tubenux_tty_install,
	.open = tubenux_tty_open,
	.close = tubenux_tty_close,
	.write = tubenux_tty_write,
	.write_room = tubenux_tty_write_room,
	.chars_in_buffer = tubenux_tty_chars_in_buffer,
	.hangup = tubenux_tty_hangup,
	.flush_buffer = tubenux_tty_flush_buffer,
};

static int tubenux_register_tty(struct tubenux *tn)
{
	struct tty_driver *driver;
	struct device *tty_dev;
	int ret;

	tty_port_init(&tn->tty_port);
	tn->tty_port.ops = &tubenux_tty_port_ops;
	tn->tty_port_ready = true;

	driver = tty_alloc_driver(TUBENUX_TTY_LINES, TTY_DRIVER_DYNAMIC_DEV);
	if (IS_ERR(driver))
		return PTR_ERR(driver);

	driver->driver_name = "tubenux";
	driver->name = TUBENUX_TTY_NAME;
	driver->major = 0;
	driver->minor_start = 0;
	driver->type = TTY_DRIVER_TYPE_SERIAL;
	driver->subtype = SERIAL_TYPE_NORMAL;
	driver->flags |= TTY_DRIVER_DYNAMIC_DEV;
	driver->init_termios = tty_std_termios;
	driver->init_termios.c_iflag = ICRNL;
	driver->init_termios.c_oflag = OPOST | ONLCR;
	driver->init_termios.c_cflag = B9600 | CS8 | CREAD | CLOCAL;
	driver->init_termios.c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK;
	driver->driver_state = tn;
	tty_set_operations(driver, &tubenux_tty_ops);

	ret = tty_register_driver(driver);
	if (ret) {
		tty_driver_kref_put(driver);
		return ret;
	}

	tn->tty_driver = driver;
	tn->tty_driver_ready = true;
	tty_dev = tty_port_register_device(&tn->tty_port, driver, 0, tn->dev);
	if (IS_ERR(tty_dev)) {
		ret = PTR_ERR(tty_dev);
		tty_unregister_driver(driver);
		tty_driver_kref_put(driver);
		tn->tty_driver = NULL;
		tn->tty_driver_ready = false;
		return ret;
	}

	tn->tty_device_ready = true;
	dev_info(tn->dev, "registered /dev/%s0 (login waits for Native ARM selection)\n",
		 TUBENUX_TTY_NAME);
	return 0;
}

static void tubenux_unregister_tty(struct tubenux *tn)
{
	if (tn->tty_device_ready) {
		tty_port_unregister_device(&tn->tty_port, tn->tty_driver, 0);
		tn->tty_device_ready = false;
	}
	if (tn->tty_driver_ready) {
		tty_unregister_driver(tn->tty_driver);
		tty_driver_kref_put(tn->tty_driver);
		tn->tty_driver_ready = false;
		tn->tty_driver = NULL;
	}
	if (tn->tty_port_ready) {
		tty_port_destroy(&tn->tty_port);
		tn->tty_port_ready = false;
	}
}

static int tubenux_launch_vpu1(struct tubenux *tn)
{
	const struct firmware *fw;
	phys_addr_t code_phys;
	u32 args[7];
	int ret;

	ret = request_firmware(&fw, "tubenux/tubenux-vpu1-doorbell.bin",
			       tn->dev);
	if (ret) {
		dev_err(tn->dev, "unable to load VPU1 firmware: %d\n", ret);
		return ret;
	}

	if (fw->size != 612) {
		dev_err(tn->dev, "unexpected VPU1 firmware size: %zu\n",
			fw->size);
		release_firmware(fw);
		return -EINVAL;
	}

	tn->vpu_code_size = fw->size;
	tn->vpu_code = dma_alloc_coherent(tn->dev, tn->vpu_code_size,
					  &tn->vpu_code_dma, GFP_KERNEL);
	if (!tn->vpu_code) {
		release_firmware(fw);
		return -ENOMEM;
	}

	memcpy(tn->vpu_code, fw->data, fw->size);
	dma_wmb();
	release_firmware(fw);

	/*
	 * The Raspberry Pi firmware launch property takes the ARM physical
	 * address of the VPU1 program followed by the VPU register/bus arguments.
	 */
	code_phys = dma_to_phys(tn->dev, tn->vpu_code_dma);
	if (upper_32_bits(code_phys)) {
		dev_err(tn->dev, "VPU1 code is outside firmware address range\n");
		ret = -ERANGE;
		goto err_free_code;
	}

	args[0] = lower_32_bits(code_phys);
	args[1] = TUBE_GPU_TUBE_REG_ADDR;
	args[2] = TUBE_PI4_LED_TYPE;
	args[3] = 0;
	args[4] = (TUBE_PI4_A2_PIN << 16) |
		  (TUBE_PI4_A1_PIN << 8) |
		  TUBE_PI4_A0_PIN;
	args[5] = 0;
	args[6] = BIT(TUBE_PI4_TEST_PIN);

	ret = rpi_firmware_property(tn->firmware, TUBENUX_LAUNCH_VPU1_TAG,
				    args, sizeof(args));
	if (ret) {
		dev_err(tn->dev, "firmware refused VPU1 launch: %d\n", ret);
		goto err_free_code;
	}

	dev_info(tn->dev, "PiTubeDirect VPU1 sampler launched at 0x%08x\n",
		 args[0]);
	return 0;

err_free_code:
	dma_free_coherent(tn->dev, tn->vpu_code_size,
			  tn->vpu_code, tn->vpu_code_dma);
	tn->vpu_code = NULL;
	tn->vpu_code_size = 0;
	return ret;
}

static int tubenux_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *fw_node;
	struct tubenux *tn;
	int ret;

	tn = devm_kzalloc(dev, sizeof(*tn), GFP_KERNEL);
	if (!tn)
		return -ENOMEM;

	tn->dev = dev;
	init_waitqueue_head(&tn->session_wait);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret) {
		dev_err(dev, "cannot set 32-bit VPU DMA mask: %d\n", ret);
		return ret;
	}

	fw_node = rpi_firmware_find_node();
	if (!fw_node) {
		dev_err(dev, "Raspberry Pi firmware node not found\n");
		return -EPROBE_DEFER;
	}
	tn->firmware = devm_rpi_firmware_get(dev, fw_node);
	of_node_put(fw_node);
	if (!tn->firmware)
		return -EPROBE_DEFER;

	ret = tubenux_register_tty(tn);
	if (ret) {
		dev_err(dev, "unable to register Tube TTY: %d\n", ret);
		tubenux_unregister_tty(tn);
		return ret;
	}

	tn->session_thread = kthread_run(tubenux_session_worker, tn,
					 "tubenux-session");
	if (IS_ERR(tn->session_thread)) {
		ret = PTR_ERR(tn->session_thread);
		tn->session_thread = NULL;
		goto err_unregister_tty;
	}

	ret = tubenux_fiq_start();
	if (ret) {
		dev_err(dev, "unable to enable Doorbell 1 FIQ: %d\n", ret);
		goto err_stop_thread;
	}

	ret = tubenux_launch_vpu1(tn);
	if (ret)
		goto err_stop_fiq;

	platform_set_drvdata(pdev, tn);
	dev_info(dev,
		 "TubeNix FIQ ULA and gated Linux TTY ready; select co-processor 15 and Ctrl-Break\n");
	return 0;

err_stop_fiq:
	tubenux_fiq_stop();
err_stop_thread:
	WRITE_ONCE(tn->stopping, true);
	wake_up_all(&tn->session_wait);
	kthread_stop(tn->session_thread);
err_unregister_tty:
	tubenux_unregister_tty(tn);
	return ret;
}

static const struct of_device_id tubenux_of_match[] = {
	{ .compatible = "tubenux,rpi4-pitube" },
	{ }
};
MODULE_DEVICE_TABLE(of, tubenux_of_match);

static struct platform_driver tubenux_platform_driver = {
	.probe = tubenux_probe,
	.driver = {
		.name = "tubenux",
		/* Keep the module resident while VPU1 executes its DMA buffer. */
		.owner = THIS_MODULE,
		.of_match_table = tubenux_of_match,
		/*
		 * VPU1 has no stop command. Prevent unbind/removal while it is
		 * executing code from the DMA buffer.
		 */
		.suppress_bind_attrs = true,
	},
};

static int __init tubenux_init(void)
{
	return platform_driver_register(&tubenux_platform_driver);
}
module_init(tubenux_init);

/*
 * Deliberately no module_exit: the VPU firmware is a resident sampler and
 * the driver has no supported way to stop it or safely release its code.
 */
MODULE_DESCRIPTION("TubeNix Tube ULA and native ARM MOS terminal bridge");
MODULE_AUTHOR("TubeNix contributors");
MODULE_FIRMWARE("tubenux/tubenux-vpu1-doorbell.bin");
MODULE_LICENSE("GPL");
