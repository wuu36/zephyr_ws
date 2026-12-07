/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr port of the NXP S32DS bare-metal example "S32K144_Project_EWM":
 *   - PTA2 is muxed to ALT4 (EWM_OUT_b)
 *   - EWM runs from the 128 kHz LPO, prescaler 127 -> 1 kHz
 *   - CMPL = 15, CMPH = 254; the application never feeds EWM
 *   - ~255 ms after wdt_setup() the EWM hardware asserts EWM_OUT_b and
 *     raises IRQ 22. The ISR only disables the interrupt; the output stays
 *     asserted until reset, exactly like the bare-metal demo.
 *
 * The EWM node (base, IRQ, clock, divider) comes from the board overlay and
 * is handled by Zephyr's nxp,ewm watchdog driver.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/watchdog.h>

#define EWM_NODE DT_NODELABEL(ewm0)
static const struct device *const ewm = DEVICE_DT_GET(EWM_NODE);

PINCTRL_DT_DEFINE(EWM_NODE);

static volatile bool ewm_asserted;

static void ewm_timeout_cb(const struct device *dev, int channel_id)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(channel_id);

	ewm_asserted = true;
}

int main(void)
{
	struct wdt_timeout_cfg cfg = {
		.window = {
			.min = 15U,  /* CMPL: refresh window opens at 15 ms */
			.max = 254U, /* CMPH: ~255 ms until EWM_OUT_b asserts */
		},
		.callback = ewm_timeout_cb,
		.flags = WDT_FLAG_RESET_NONE,
	};
	int ret;

	/*
	 * PTA2 ALT4 = EWM_OUT_b. The watchdog driver does not configure
	 * pinmux, so apply the pinctrl state from the board overlay.
	 */
	ret = pinctrl_apply_state(PINCTRL_DT_DEV_CONFIG_GET(EWM_NODE),
				  PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		printk("EWM pin control failed (%d)\n", ret);
		return 0;
	}

	if (!device_is_ready(ewm)) {
		printk("EWM device not ready\n");
		return 0;
	}

	ret = wdt_install_timeout(ewm, &cfg);
	if (ret != 0) {
		printk("wdt_install_timeout failed: %d\n", ret);
		return 0;
	}

	/* options must be 0: the EWM driver rejects pause/debug options. */
	ret = wdt_setup(ewm, 0);
	if (ret != 0) {
		printk("wdt_setup failed: %d\n", ret);
		return 0;
	}

	printk("EWM enabled: window %u..%u ms\n",
	       cfg.window.min, cfg.window.max);
	printk("Waiting for EWM_OUT_b on PTA2 (~255 ms)\n");

	while (!ewm_asserted) {
	}

	printk("EWM_OUT_b asserted (IRQ %d); output stays latched until reset\n",
	       DT_IRQN(EWM_NODE));

	while (1) {
	}

	return 0;
}
