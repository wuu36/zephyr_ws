/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr port of the NXP S32DS bare-metal example "S32K144_Project_HelloClocks":
 *   - SOSC 8MHz -> SPLL 160MHz -> core 80MHz  (done by Zephyr/HAL at boot)
 *   - LPIT0 channel 0 periodic timer, TVAL = input clock (1 second)
 *   - toggle the blue LED (PTD0) on every LPIT timeout
 *
 * The LPIT resources (base address, IRQ, clock source) come from the
 * s32k144_evb.overlay device tree node. Zephyr's counter_mcux_lpit driver is
 * not used because its new-style register layout (CHANNEL[]) is incompatible
 * with the S32K1 HAL header (TMR[]).
 */

#include <stdio.h>
#include <inttypes.h>

#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/clock_control.h>

#include "S32K144.h"

/* PTD0 on this board = blue LED (aliases: led2) */
#define LED_NODE DT_ALIAS(led2)
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED_NODE, gpios);

#define LPIT_NODE DT_NODELABEL(lpit0)
#define LPIT_BASE ((LPIT_Type *)DT_REG_ADDR(LPIT_NODE))
#define LPIT_IRQ  DT_IRQN(LPIT_NODE)

/* LPIT0_CLK cell value (nxp_s32k146_clock.h; matches the dts clocks cell) */
#define LPIT0_CLK_CELL 72U

static volatile uint32_t timeout_count;

static void lpit_ch0_isr(const void *arg)
{
	ARG_UNUSED(arg);

	if ((LPIT_BASE->MSR & LPIT_MSR_TIF0_MASK) != 0U) {
		/* W1C: clear the channel-0 timeout flag */
		LPIT_BASE->MSR |= LPIT_MSR_TIF0_MASK;
		timeout_count++;
		gpio_pin_toggle_dt(&led);
		printk("LPIT 1s timeout (#%" PRIu32 "), LED toggled\n", timeout_count);
	}
}

int main(void)
{
	uint32_t freq = 0U;
	int ret;

	printk("HELLO_CLOCKS: main entered\n");

	if (!gpio_is_ready_dt(&led)) {
		printf("LED device not ready\n");
		return 0;
	}

	ret = clock_control_get_rate(DEVICE_DT_GET(DT_NODELABEL(clock)),
				     (clock_control_subsys_t)LPIT0_CLK_CELL, &freq);
	if (ret != 0 || freq == 0U) {
		printf("Failed to get LPIT0 clock: %d (freq=%" PRIu32 ")\n", ret, freq);
		return 0;
	}
	printf("LPIT0 input clock: %" PRIu32 " Hz\n", freq);

	/* Enable the LPIT0 peripheral clock (demo: PCC->PCCn[PCC_LPIT_INDEX] |= CGC) */
	ret = clock_control_on(DEVICE_DT_GET(DT_NODELABEL(clock)),
			       (clock_control_subsys_t)LPIT0_CLK_CELL);
	if (ret != 0) {
		printf("Failed to enable LPIT0 clock: %d\n", ret);
		return 0;
	}

	ret = gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
	if (ret < 0) {
		printf("Failed to configure LED: %d\n", ret);
		return 0;
	}

	/* Mirror the demo's LPIT0_init(): enable module clock, set TVAL for a
	 * 1-second period, enable channel 0 in 32-bit periodic mode.
	 *
	 * NOTE: the S32K1 HAL reports SPLLDIV2 (and therefore LPIT0_CLK) as
	 * half of its real frequency.  Measured: clock_control_get_rate() says
	 * 40MHz but LPIT actually ticks at 80MHz.  Compensate by x2 so the
	 * period is a true 1 second (the demo's raw register writes avoid this
	 * because they do not go through the HAL rate lookup).
	 */
	freq *= 2U;

	LPIT_BASE->MCR |= LPIT_MCR_M_CEN_MASK;

	LPIT_BASE->TMR[0].TCTRL &= ~LPIT_TMR_TCTRL_T_EN_MASK;
	LPIT_BASE->TMR[0].TVAL = freq;          /* 1 second */
	LPIT_BASE->MSR |= LPIT_MSR_TIF0_MASK;   /* clear any stale flag */
	/* S32K1 LPIT enables channel interrupts via MIER (not TCTRL) */
	LPIT_BASE->MIER |= LPIT_MIER_TIE0_MASK;
	LPIT_BASE->TMR[0].TCTRL |= LPIT_TMR_TCTRL_T_EN_MASK;

	/* arch_irq_connect_dynamic() returns the IRQ number on success (>= 0). */
	ret = irq_connect_dynamic(LPIT_IRQ, 0, lpit_ch0_isr, NULL, 0U);
	if (ret < 0) {
		printf("Failed to connect LPIT IRQ %d: %d\n", LPIT_IRQ, ret);
		return 0;
	}
	printf("LPIT IRQ %d connected\n", ret);
	irq_enable(LPIT_IRQ);

	printf("LPIT0 channel 0 started, TVAL=%" PRIu32 " (1s)\n", freq);

	/* Busy loop keeps the core in RUN mode (matching the bare-metal demo,
	 * which polls).  Allowing the CPU to idle (k_sleep/WFI) can cause the
	 * LPIT input clock to be effectively reduced on this platform in practice,
	 * breaking the 1-second period. */
	while (1) {
	}

	return 0;
}
