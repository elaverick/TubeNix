// SPDX-License-Identifier: GPL-2.0
/*
 * TubeNix Raspberry Pi 4 VPU1 launcher and ARM64 FIQ event consumer.
 *
 * This is an intentionally limited feasibility stage. The built-in
 * irq-tubenux-fiq component owns the ARM64 root FIQ handler and records raw
 * PiTubeDirect VPU1 bus notifications in a bounded ring. This module:
 *
 *   1. loads and launches the existing PiTubeDirect VPU1 sampler;
 *   2. enables Doorbell 1 on the legacy interrupt controller's FIQ path;
 *   3. drains the event ring in normal Linux process context.
 *
 * It does not yet implement Tube ULA semantics, parasite startup, MOS
 * services, a TTY, or a Linux login over the BBC. In particular, it does
 * not process Tube events through a normal Linux IRQ.
 */

#include <linux/dma-direct.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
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

struct tubenux {
	struct device *dev;
	struct rpi_firmware *firmware;
	struct task_struct *event_thread;
	void *vpu_code;
	dma_addr_t vpu_code_dma;
	size_t vpu_code_size;
	u32 last_event;
};

static int tubenux_event_consumer(void *data)
{
	struct tubenux *tn = data;

	while (!kthread_should_stop()) {
		u32 mail;
		bool drained = false;

		while (tubenux_fiq_pop_event(&mail)) {
			WRITE_ONCE(tn->last_event, mail);
			drained = true;
		}

		if (!drained)
			wait_event_interruptible(*tubenux_fiq_waitqueue(),
				kthread_should_stop() ||
				tubenux_fiq_has_events());
	}

	return 0;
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
	 * PiTubeDirect's start_vc_ula() expects a physical ARM entry address,
	 * not the DMA bus address returned by dma_alloc_coherent().
	 */
	code_phys = dma_to_phys(tn->dev, tn->vpu_code_dma);
	if (upper_32_bits(code_phys)) {
		dev_err(tn->dev, "VPU1 code is outside firmware address range\n");
		ret = -ERANGE;
		goto err_free_code;
	}

	/*
	 * Preserve the PiTubeDirect start_vc_ula() argument contract:
	 * r0=Tube register block, r1=Pi 4 LED type, r2=bus delay,
	 * r3=address GPIO mapping, r4=reserved, r5=debug pin mask.
	 */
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

	/*
	 * Install the consumer before enabling FIQ, so the event ring is drained
	 * as soon as the VPU starts producing notifications.
	 */
	tn->event_thread = kthread_run(tubenux_event_consumer, tn,
				       "tubenux-fiq-rx");
	if (IS_ERR(tn->event_thread))
		return PTR_ERR(tn->event_thread);

	ret = tubenux_fiq_start();
	if (ret) {
		dev_err(dev, "unable to enable Doorbell 1 FIQ: %d\n", ret);
		kthread_stop(tn->event_thread);
		return ret;
	}

	ret = tubenux_launch_vpu1(tn);
	if (ret) {
		tubenux_fiq_stop();
		kthread_stop(tn->event_thread);
		return ret;
	}

	platform_set_drvdata(pdev, tn);
	dev_info(dev,
		 "TubeNix FIQ capture active; inspect /sys/kernel/debug/tubenux_fiq\n");
	return 0;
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
 * Deliberately no module_exit: the VPU firmware is a resident loop and the
 * driver has no supported way to stop it and safely release its code buffer.
 */
MODULE_DESCRIPTION("TubeNix PiTubeDirect VPU1 FIQ feasibility transport");
MODULE_AUTHOR("TubeNix contributors");
MODULE_FIRMWARE("tubenux/tubenux-vpu1-doorbell.bin");
MODULE_LICENSE("GPL");
