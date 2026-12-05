/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sleep-safe LPIT demo for the NXP S32K144 EVB.
 *
 * LPIT0 channel 0 is clocked from SIRCDIV2 and generates a periodic
 * interrupt while the CPU is in STOP1 (or WAIT). SIRC is the only S32K1
 * oscillator that can be kept alive in STOP/VLP mode.
 *
 * The hardware configuration (PCC slot, clock source and divider, period
 * and sleep mode) comes from devicetree:
 *
 *   dts/bindings/timer/nxp,s32k1-lpit.yaml
 *   dts/arm/nxp/s32/nxp_s32k144.dtsi
 *   boards/s32k144_evb.overlay
 */

#include <inttypes.h>

#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/dt-bindings/clock/nxp_s32k146_clock.h>
#include <zephyr/sys/util.h>

#include "S32K144.h"

#define LED_NODE DT_ALIAS(led2)

#define LPIT_NODE DT_NODELABEL(lpit0)
#define LPIT_BASE ((LPIT_Type *)DT_REG_ADDR(LPIT_NODE))
#define LPIT_IRQ  DT_IRQN(LPIT_NODE)

#define LPIT_PCC_INDEX  DT_PROP(LPIT_NODE, nxp_pcc_index)
#define LPIT_PERIOD_US  DT_PROP(LPIT_NODE, period_us)
#define LPIT_SOURCE_HZ  DT_PROP(LPIT_NODE, nxp_source_frequency)
#define LPIT_DIVIDER    DT_PROP(LPIT_NODE, nxp_clock_divider)
#define LPIT_KEEP_STOP  DT_PROP(LPIT_NODE, nxp_keep_clock_in_stop)
#define LPIT_RUN_DOZE   DT_PROP(LPIT_NODE, enable_run_in_doze)
#define LPIT_RUN_DEBUG  DT_PROP(LPIT_NODE, enable_run_in_debug)

enum lpit_clock_source {
	LPIT_CLK_SOSC,
	LPIT_CLK_SIRC,
	LPIT_CLK_FIRC,
	LPIT_CLK_SPLL,
};

enum lpit_sleep_mode {
	LPIT_SLEEP_WAIT,
	LPIT_SLEEP_STOP1,
};

#define LPIT_SOURCE ((enum lpit_clock_source)DT_ENUM_IDX(LPIT_NODE, nxp_clock_source))
#define LPIT_SLEEP  ((enum lpit_sleep_mode)DT_ENUM_IDX(LPIT_NODE, nxp_sleep_mode))

#define LPIT_INPUT_HZ (LPIT_SOURCE_HZ / LPIT_DIVIDER)
#define LPIT_TICKS    ((uint32_t)(((uint64_t)LPIT_INPUT_HZ * LPIT_PERIOD_US) / 1000000U))

BUILD_ASSERT(LPIT_DIVIDER >= 1 && (LPIT_DIVIDER & (LPIT_DIVIDER - 1)) == 0,
	     "nxp,clock-divider must be a power of two");
BUILD_ASSERT(LPIT_DIVIDER <= 64, "nxp,clock-divider must not exceed 64");
BUILD_ASSERT(LPIT_TICKS > 0, "LPIT period is shorter than one timer tick");
BUILD_ASSERT(!LPIT_KEEP_STOP || LPIT_SOURCE == LPIT_CLK_SIRC,
	     "nxp,keep-clock-in-stop is only supported for SIRC");

/* PCC PCS encoding on S32K1 */
static const uint8_t lpit_pcs[] = { 1U, 2U, 3U, 6U };

/* SCG asynchronous divider encoding: 0 = off, 1 = /1, 2 = /2, 3 = /4, ... */
#define SCG_DIV2_MASK  0x700U
#define SCG_DIV2_SHIFT 8U

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED_NODE, gpios);
static volatile uint32_t tick_count;

static void dump_clock_state(const char *tag)
{
	const struct device *clk = DEVICE_DT_GET(DT_NODELABEL(clock));
	uint32_t lpuart_hz = 0U;
	uint32_t lpit_hz = 0U;

	(void)clock_control_get_rate(clk,
				     (clock_control_subsys_t)NXP_S32_LPUART1_CLK,
				     &lpuart_hz);
	(void)clock_control_get_rate(clk,
				     (clock_control_subsys_t)NXP_S32_LPIT0_CLK,
				     &lpit_hz);

	printk("%s RCCR=%08x SPLLCSR=%08x SPLLDIV=%08x SPLLCFG=%08x\n",
	       tag, (uint32_t)IP_SCG->RCCR, (uint32_t)IP_SCG->SPLLCSR,
	       (uint32_t)IP_SCG->SPLLDIV, (uint32_t)IP_SCG->SPLLCFG);
	printk("%s SIRCCSR=%08x SIRCDIV=%08x PCC[LUART1]=%08x PCC[LPIT]=%08x\n",
	       tag, (uint32_t)IP_SCG->SIRCCSR, (uint32_t)IP_SCG->SIRCDIV,
	       (uint32_t)IP_PCC->PCCn[PCC_LPUART1_INDEX],
	       (uint32_t)IP_PCC->PCCn[PCC_LPIT_INDEX]);
	printk("%s HAL: LPUART1=%" PRIu32 " Hz LPIT0=%" PRIu32
	       " Hz LPUART_BAUD=%08x\n",
	       tag, lpuart_hz, lpit_hz, (uint32_t)IP_LPUART1->BAUD);
}

static uint32_t lpit_div_field(uint32_t divider)
{
	uint32_t field = 1U;

	while (divider > 1U) {
		divider >>= 1U;
		field++;
	}

	return field;
}

static int lpit_setup_clock(void)
{
	volatile uint32_t *pcc = &IP_PCC->PCCn[LPIT_PCC_INDEX];
	volatile uint32_t *div;
	uint32_t reg;

	if (LPIT_SOURCE == LPIT_CLK_SIRC && LPIT_KEEP_STOP) {
		IP_SCG->SIRCCSR &= ~SCG_SIRCCSR_LK_MASK;
		IP_SCG->SIRCCSR |= SCG_SIRCCSR_SIRCEN_MASK |
				   SCG_SIRCCSR_SIRCSTEN_MASK |
				   SCG_SIRCCSR_SIRCLPEN_MASK;

		for (uint32_t i = 0U; i < 100000U; i++) {
			if ((IP_SCG->SIRCCSR & SCG_SIRCCSR_SIRCVLD_MASK) != 0U) {
				break;
			}
		}

		if ((IP_SCG->SIRCCSR & SCG_SIRCCSR_SIRCVLD_MASK) == 0U) {
			return -EIO;
		}
	}

	switch (LPIT_SOURCE) {
	case LPIT_CLK_SOSC:
		div = &IP_SCG->SOSCDIV;
		break;
	case LPIT_CLK_SIRC:
		div = &IP_SCG->SIRCDIV;
		break;
	case LPIT_CLK_FIRC:
		div = &IP_SCG->FIRCDIV;
		break;
	case LPIT_CLK_SPLL:
	default:
		div = &IP_SCG->SPLLDIV;
		break;
	}

	reg = *div & ~SCG_DIV2_MASK;
	reg |= lpit_div_field(LPIT_DIVIDER) << SCG_DIV2_SHIFT;
	*div = reg;
	__DSB();

	/* PCS may only change while CGC is 0, and the gate-off and PCS
	 * updates must be separate writes: a combined write is ignored by
	 * the PCC and later shows up as an imprecise bus fault.
	 */
	*pcc &= ~PCC_PCCn_CGC_MASK;
	__DSB();

	reg = *pcc & ~(PCC_PCCn_PCS_MASK | PCC_PCCn_PCD_MASK);
	reg |= PCC_PCCn_PCS(lpit_pcs[LPIT_SOURCE]) | PCC_PCCn_PCD(0U);
	*pcc = reg;
	__DSB();

	*pcc |= PCC_PCCn_CGC_MASK;
	__DSB();

	if ((*pcc & PCC_PCCn_PCS_MASK) != PCC_PCCn_PCS(lpit_pcs[LPIT_SOURCE])) {
		return -EIO;
	}

	return 0;
}

static void lpit_start(void)
{
	/* MCR must be programmed before the channel registers are accessed. */
	LPIT_BASE->MCR = LPIT_MCR_M_CEN_MASK |
			 (LPIT_RUN_DOZE ? LPIT_MCR_DOZE_EN_MASK : 0U) |
			 (LPIT_RUN_DEBUG ? LPIT_MCR_DBG_EN_MASK : 0U);

	LPIT_BASE->TMR[0].TCTRL = 0U;
	LPIT_BASE->TMR[0].TVAL = LPIT_TICKS;
	LPIT_BASE->MSR = LPIT_MSR_TIF0_MASK;
	LPIT_BASE->MIER = LPIT_MIER_TIE0_MASK;
	LPIT_BASE->TMR[0].TCTRL = LPIT_TMR_TCTRL_T_EN_MASK;
}

static void lpit_isr(const void *arg)
{
	ARG_UNUSED(arg);

	if ((LPIT_BASE->MSR & LPIT_MSR_TIF0_MASK) != 0U) {
		LPIT_BASE->MSR = LPIT_MSR_TIF0_MASK;
		tick_count++;
		gpio_pin_toggle_dt(&led);
	}
}

static void enter_stop1(void)
{
	IP_SMC->PMCTRL = (IP_SMC->PMCTRL & ~SMC_PMCTRL_STOPM_MASK) |
			 SMC_PMCTRL_STOPM(0U);
	IP_SMC->STOPCTRL = (IP_SMC->STOPCTRL & ~SMC_STOPCTRL_STOPO_MASK) |
			   SMC_STOPCTRL_STOPO(1U);

	SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
	__DSB();
	__WFI();
	SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
}

int main(void)
{
	int ret;

	if (!gpio_is_ready_dt(&led)) {
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
	if (ret < 0) {
		return ret;
	}

	dump_clock_state("[before]");

	ret = lpit_setup_clock();
	if (ret < 0) {
		printk("LPIT clock setup failed (%d)\n", ret);
		return ret;
	}

	dump_clock_state("[after] ");

	IRQ_CONNECT(LPIT_IRQ, 0, lpit_isr, NULL, 0);
	irq_enable(LPIT_IRQ);
	lpit_start();

	printk("LPIT0: %" PRIu32 " Hz, %" PRIu32 " us, %s sleep\n",
	       (uint32_t)LPIT_INPUT_HZ, (uint32_t)LPIT_PERIOD_US,
	       DT_PROP(LPIT_NODE, nxp_sleep_mode));

	for (;;) {
		if (LPIT_SLEEP == LPIT_SLEEP_STOP1) {
			enter_stop1();
		} else {
			k_sleep(K_FOREVER);
		}
	}
}
