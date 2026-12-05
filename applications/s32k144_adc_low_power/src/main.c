/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr port of the NXP S32DS bare-metal demo "adc_low_power_s32k144".
 *
 * Stage 3: LPIT0 channel 0 generates a 100 ms trigger that TRGMUX routes
 * to ADC0. ADC0 converts external channel 12 (expected ADC0_SE12 on PTC14)
 * with hardware compare enabled, so only a result greater than Vref/2
 * raises the ADC interrupt. The ADC interrupt wakes the core from STOP1;
 * the ISR saves the result and the main loop prints a bar graph.
 *
 * LPIT0 no longer raises an interrupt: its channel 0 is only the TRGMUX
 * trigger source (MIER = 0). ADC0 and LPIT0 are both clocked from SIRC,
 * the only S32K1 oscillator that can stay alive in STOP1; SIRCSTEN and
 * SIRCLPEN are set for that reason.
 *
 * Stage 4: after the ADC auto-calibration, Vref is measured with the
 * internal bandgap channel (falling back to VREFSH/VREFSL when the bandgap
 * saturates). The measured value replaces the devicetree Vref in the Vin
 * calculation; the hardware trigger and compare are configured afterwards.
 *
 * The MCUX ADC12 driver (CONFIG_ADC_MCUX_ADC12) cannot be used on S32K1:
 * fsl_adc12.c expects ADC_Type.CV1/CV2 while the S32K1 RTD header declares
 * CV[2]. The ADC is therefore driven through its registers, following the
 * same approach as the nxp,s32k1-lpit port in hello_clocks. The devicetree
 * node still uses the standard nxp,adc12 binding as the source of the
 * sample time, reference voltage and pin control.
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/irq.h>

#include "S32K144.h"

#define ADC_NODE DT_NODELABEL(adc0)
#define ADC_BASE ((ADC_Type *)DT_REG_ADDR(ADC_NODE))
#define ADC_CHANNEL 12U
#define ADC_VREF_MV DT_PROP(ADC_NODE, vref_mv)
#define ADC_SAMPLE_TIME DT_PROP(ADC_NODE, sample_time)

#define ADC_IRQ DT_IRQN(ADC_NODE)
#define ADC_RESOLUTION_BITS 12U
#define ADC_MAX_VALUE ((1U << ADC_RESOLUTION_BITS) - 1U)
#define ADC_COMPARE_VALUE 2048U

/* Internal channel codes from the S32K1 RTD adc_driver.h. */
#define ADC_CHANNEL_BANDGAP 27U
#define ADC_CHANNEL_VREFSH 29U
#define ADC_CHANNEL_VREFSL 30U
#define ADC_VBG_MV 1000U
#define ADC_VREF_MIN_MV 2500U
#define ADC_VREF_MAX_MV 3600U

/*
 * TRGMUX target encoding on S32K1: a target is split into a register
 * index (target / 4) and a 6-bit SEL field (target % 4, 8 bits apart).
 * LPIT channel 0 is source 17; ADC0 ADHWT TLA0 is target 12, i.e.
 * TRGMUXn[3].SEL0.
 */
#define TRGMUX_LPIT_CH0 17U
#define TRGMUX_ADC0_ADHWT_TLA0 12U
#define TRGMUX_SEL_MASK 0x3FU
#define TRGMUX_REG_IDX (TRGMUX_ADC0_ADHWT_TLA0 / 4U)
#define TRGMUX_SEL_SHIFT ((TRGMUX_ADC0_ADHWT_TLA0 % 4U) * 8U)

/* SIM_ADCOPT trigger/pretrigger select: 1 = TRGMUX. */
#define ADC_SIM_SEL_TRGMUX 1U

/*
 * S32K1 PCC PCS encoding (Clock_Ip_au8SelectorEntryPcsHardwareValue):
 * 1 = SOSC_DIV2, 2 = SIRC_DIV2, 3 = FIRC_DIV2, 6 = SPLL_DIV2.
 */
#define ADC_PCC_PCS_SIRC_DIV2 2U

/* SCG asynchronous divider encoding: 0 = off, 1 = /1, 2 = /2, ... */
#define SCG_DIV2_MASK 0x700U
#define SCG_DIV2_SHIFT 8U

/* CALF is bit 6 of SC3; the S32K1 RTD register header does not name it. */
#define ADC_SC3_CALF_MASK (1U << 6)

/*
 * LPUART1 on SIRC_DIV2: 8 MHz / (23 * 3) = 115942 baud. The S32DS demo
 * clocks LPUART1 from SIRC_DIV2 for the same reason the ADC uses it: the
 * console has to keep working in STOP1, and SPLL is off in STOP1.
 */
#define LPUART_PCS_SIRC_DIV2 2U
#define LPUART_OSR_FIELD_FOR_23 22U /* OSR register field is OSR - 1 */
#define LPUART_SBR_FOR_115200 3U

#define BAR_LENGTH 32U

#define LPIT_NODE DT_NODELABEL(lpit0)
#define LPIT_BASE ((LPIT_Type *)DT_REG_ADDR(LPIT_NODE))

#define LPIT_PCC_INDEX DT_PROP(LPIT_NODE, nxp_pcc_index)
#define LPIT_PERIOD_US DT_PROP(LPIT_NODE, period_us)
#define LPIT_SOURCE_HZ DT_PROP(LPIT_NODE, nxp_source_frequency)
#define LPIT_DIVIDER DT_PROP(LPIT_NODE, nxp_clock_divider)
#define LPIT_KEEP_STOP DT_PROP(LPIT_NODE, nxp_keep_clock_in_stop)
#define LPIT_RUN_DOZE DT_PROP(LPIT_NODE, enable_run_in_doze)
#define LPIT_RUN_DEBUG DT_PROP(LPIT_NODE, enable_run_in_debug)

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
#define LPIT_SLEEP ((enum lpit_sleep_mode)DT_ENUM_IDX(LPIT_NODE, nxp_sleep_mode))

#define LPIT_INPUT_HZ (LPIT_SOURCE_HZ / LPIT_DIVIDER)
#define LPIT_TICKS ((uint32_t)(((uint64_t)LPIT_INPUT_HZ * LPIT_PERIOD_US) / 1000000U))

BUILD_ASSERT(LPIT_DIVIDER >= 1 && (LPIT_DIVIDER & (LPIT_DIVIDER - 1)) == 0,
	     "nxp,clock-divider must be a power of two");
BUILD_ASSERT(LPIT_DIVIDER <= 64, "nxp,clock-divider must not exceed 64");
BUILD_ASSERT(LPIT_TICKS > 0, "LPIT period is shorter than one timer tick");
BUILD_ASSERT(!LPIT_KEEP_STOP || LPIT_SOURCE == LPIT_CLK_SIRC,
	     "nxp,keep-clock-in-stop is only supported for SIRC");
BUILD_ASSERT(LPIT_SOURCE != LPIT_CLK_SIRC || LPIT_DIVIDER == 1,
	     "SIRCDIV2 is shared with ADC0 and fixed at /1");

/* PCC PCS encoding on S32K1 */
static const uint8_t lpit_pcs[] = { 1U, 2U, 3U, 6U };

PINCTRL_DT_DEFINE(ADC_NODE);

static volatile uint16_t adc_raw;
static volatile bool adc_event;

/* DT value until the bandgap measurement replaces it. */
static uint32_t vref_mv = ADC_VREF_MV;

static uint32_t lpit_div_field(uint32_t divider)
{
	uint32_t field = 1U;

	while (divider > 1U) {
		divider >>= 1U;
		field++;
	}

	return field;
}

static int sirc_init(void)
{
	uint32_t timeout;

	/*
	 * High-range SIRC is 8 MHz. Keep it enabled in STOP1 and divide it
	 * by one for SIRCDIV2, the clock shared by ADC0 and LPIT0.
	 */
	IP_SCG->SIRCCSR &= ~SCG_SIRCCSR_LK_MASK;
	IP_SCG->SIRCCSR |= SCG_SIRCCSR_SIRCEN_MASK |
			   SCG_SIRCCSR_SIRCSTEN_MASK |
			   SCG_SIRCCSR_SIRCLPEN_MASK;

	for (timeout = 0U; timeout < 100000U; timeout++) {
		if ((IP_SCG->SIRCCSR & SCG_SIRCCSR_SIRCVLD_MASK) != 0U) {
			break;
		}
	}

	if ((IP_SCG->SIRCCSR & SCG_SIRCCSR_SIRCVLD_MASK) == 0U) {
		return -EIO;
	}

	IP_SCG->SIRCDIV = (IP_SCG->SIRCDIV & ~SCG_DIV2_MASK) |
			  (1U << SCG_DIV2_SHIFT);
	__DSB();

	return 0;
}

static int lpit_setup_clock(void)
{
	volatile uint32_t *pcc = &IP_PCC->PCCn[LPIT_PCC_INDEX];
	volatile uint32_t *div;
	uint32_t reg;

	if (LPIT_SOURCE != LPIT_CLK_SIRC) {
		switch (LPIT_SOURCE) {
		case LPIT_CLK_SOSC:
			div = &IP_SCG->SOSCDIV;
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
	}

	/*
	 * PCS may only change while CGC is 0, and the gate-off and PCS
	 * updates must be separate writes: a combined write is ignored by
	 * the PCC and later shows up as an imprecise bus fault.
	 */
	*pcc &= ~PCC_PCCn_CGC_MASK;
	__DSB();

	reg = *pcc & ~(PCC_PCCn_PCS_MASK | PCC_PCCn_PCD_MASK |
		       PCC_PCCn_FRAC_MASK);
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
	/* LPIT is only the TRGMUX trigger source; the ADC IRQ wakes the core. */
	LPIT_BASE->MIER = 0U;
	LPIT_BASE->TMR[0].TCTRL = LPIT_TMR_TCTRL_T_EN_MASK;
}

static int trgmux_route(void)
{
	uint32_t sel = TRGMUX_LPIT_CH0 << TRGMUX_SEL_SHIFT;
	uint32_t reg = IP_TRGMUX->TRGMUXn[TRGMUX_REG_IDX];

	reg &= ~(TRGMUX_SEL_MASK << TRGMUX_SEL_SHIFT);
	reg |= sel;
	IP_TRGMUX->TRGMUXn[TRGMUX_REG_IDX] = reg;
	__DSB();

	if ((IP_TRGMUX->TRGMUXn[TRGMUX_REG_IDX] &
	     (TRGMUX_SEL_MASK << TRGMUX_SEL_SHIFT)) != sel) {
		return -EIO;
	}

	return 0;
}

static void adc_isr(const void *arg)
{
	ARG_UNUSED(arg);

	/* Reading R[0] clears COCO. The compare gate filtered the interrupt. */
	adc_raw = (uint16_t)(ADC_BASE->R[0] & ADC_R_D_MASK);
	adc_event = true;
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

static int adc_setup_clock(void)
{
	volatile uint32_t *pcc = &IP_PCC->PCCn[PCC_ADC0_INDEX];
	uint32_t reg;

	/* SIRCDIV2 and SIRCSTEN/SIRCLPEN are programmed once in sirc_init(). */
	/*
	 * PCS may only change while CGC is 0, and the gate-off and PCS
	 * updates must be separate writes: a combined write is ignored by
	 * the PCC and later shows up as an imprecise bus fault.
	 */
	*pcc &= ~PCC_PCCn_CGC_MASK;
	__DSB();

	reg = *pcc & ~(PCC_PCCn_PCS_MASK | PCC_PCCn_PCD_MASK |
		       PCC_PCCn_FRAC_MASK);
	reg |= PCC_PCCn_PCS(ADC_PCC_PCS_SIRC_DIV2) | PCC_PCCn_PCD(0U);
	*pcc = reg;
	__DSB();

	*pcc |= PCC_PCCn_CGC_MASK;
	__DSB();

	if ((*pcc & PCC_PCCn_PCS_MASK) != PCC_PCCn_PCS(ADC_PCC_PCS_SIRC_DIV2)) {
		return -EIO;
	}

	return 0;
}

static int lpuart_setup_clock(void)
{
	volatile uint32_t *pcc = &IP_PCC->PCCn[PCC_LPUART1_INDEX];
	uint32_t ctrl;
	uint32_t reg;

	/* Let the last console character leave the shifter. */
	while ((IP_LPUART1->STAT & LPUART_STAT_TC_MASK) == 0U) {
	}

	*pcc &= ~PCC_PCCn_CGC_MASK;
	__DSB();

	reg = *pcc & ~(PCC_PCCn_PCS_MASK | PCC_PCCn_PCD_MASK |
		       PCC_PCCn_FRAC_MASK);
	reg |= PCC_PCCn_PCS(LPUART_PCS_SIRC_DIV2) | PCC_PCCn_PCD(0U);
	*pcc = reg;
	__DSB();

	*pcc |= PCC_PCCn_CGC_MASK;
	__DSB();

	if ((*pcc & PCC_PCCn_PCS_MASK) != PCC_PCCn_PCS(LPUART_PCS_SIRC_DIV2)) {
		return -EIO;
	}

	/*
	 * Change BAUD with the transmitter and receiver disabled, then
	 * restore them, following LPUART_SetBaudRate() in fsl_lpuart.c.
	 */
	ctrl = IP_LPUART1->CTRL;
	IP_LPUART1->CTRL = ctrl & ~(LPUART_CTRL_TE_MASK | LPUART_CTRL_RE_MASK);
	__DSB();

	reg = IP_LPUART1->BAUD;
	reg &= ~(LPUART_BAUD_OSR_MASK | LPUART_BAUD_SBR_MASK |
		 LPUART_BAUD_BOTHEDGE_MASK);
	reg |= LPUART_BAUD_OSR(LPUART_OSR_FIELD_FOR_23) |
	       LPUART_BAUD_SBR(LPUART_SBR_FOR_115200);
	IP_LPUART1->BAUD = reg;
	__DSB();

	IP_LPUART1->CTRL = ctrl;
	__DSB();

	return 0;
}

static int adc_calibrate(void)
{
	ADC_Type *adc = ADC_BASE;
	uint32_t cfg1 = adc->CFG1;
	int64_t deadline;

	/*
	 * ADCK to half of the maximum calibration frequency, maximum
	 * hardware averaging, software trigger. Same sequence as the MCUX
	 * ADC12 driver's calibration routine.
	 */
	adc->CFG1 = (cfg1 & ~ADC_CFG1_ADIV_MASK) | ADC_CFG1_ADIV(1U);
	adc->SC3 = ADC_SC3_AVGE_MASK | ADC_SC3_AVGS(3U);

	(void)adc->R[0]; /* clear COCO */

	adc->SC3 |= ADC_SC3_CAL_MASK;

	deadline = k_uptime_get() + 100;
	while (((adc->SC3 & ADC_SC3_CAL_MASK) != 0U) &&
	       (k_uptime_get() < deadline)) {
	}

	if ((adc->SC3 & ADC_SC3_CAL_MASK) != 0U) {
		return -ETIMEDOUT;
	}

	if ((adc->SC3 & ADC_SC3_CALF_MASK) != 0U) {
		return -EIO;
	}

	adc->SC3 = 0U;
	adc->CFG1 = cfg1;

	return 0;
}

static int adc_read_channel(uint8_t channel, uint16_t *raw)
{
	ADC_Type *adc = ADC_BASE;
	int64_t deadline;

	adc->SC1[0] = ADC_SC1_ADCH(channel);

	deadline = k_uptime_get() + 10;
	while ((adc->SC1[0] & ADC_SC1_COCO_MASK) == 0U) {
		if (k_uptime_get() >= deadline) {
			return -ETIMEDOUT;
		}
	}

	*raw = (uint16_t)(adc->R[0] & ADC_R_D_MASK);

	return 0;
}

static uint32_t adc_measure_vref(void)
{
	ADC_Type *adc = ADC_BASE;
	uint16_t bg_raw = 0U;
	uint16_t sh_raw = 0U;
	uint16_t sl_raw = 0U;
	uint32_t vref = ADC_VREF_MV;
	bool valid = false;

	/*
	 * Software trigger, VREFH/VREFL reference, no compare, no interrupt.
	 * The ADC is not reset: that would discard the calibration above.
	 */
	adc->SC2 = 0U;

	/* Raw values are read for the banner; SH/SL are only used if BG saturates. */
	(void)adc_read_channel(ADC_CHANNEL_BANDGAP, &bg_raw);
	(void)adc_read_channel(ADC_CHANNEL_VREFSH, &sh_raw);
	(void)adc_read_channel(ADC_CHANNEL_VREFSL, &sl_raw);

	if ((bg_raw > 0U) && (bg_raw < ADC_MAX_VALUE)) {
		vref = (ADC_MAX_VALUE * ADC_VBG_MV) / bg_raw;
		valid = (vref >= ADC_VREF_MIN_MV) && (vref <= ADC_VREF_MAX_MV);
	} else if ((sh_raw > 0U) && (sl_raw > 0U)) {
		uint32_t vref_h = (ADC_MAX_VALUE * ADC_VBG_MV) / sh_raw;
		uint32_t vref_l = (ADC_MAX_VALUE * ADC_VBG_MV) / sl_raw;

		if (vref_h > vref_l) {
			vref = vref_h - vref_l;
			valid = (vref >= ADC_VREF_MIN_MV) &&
				(vref <= ADC_VREF_MAX_MV);
		}
	}

	printk("Vref raw: BG=%u SH=%u SL=%u -> Vref=%u mV (DT=%u)%s\n",
	       bg_raw, sh_raw, sl_raw, valid ? vref : ADC_VREF_MV,
	       ADC_VREF_MV, valid ? "" : " [fallback]");

	return valid ? vref : ADC_VREF_MV;
}

static int adc_init(void)
{
	ADC_Type *adc = ADC_BASE;
	uint32_t reg;
	int ret;

	/*
	 * Calibration phase: software trigger, VREFH/VREFL, no compare, no
	 * DMA, no interrupt. The hardware trigger and compare are enabled
	 * after calibration.
	 */
	adc->SC2 = 0U;

	/*
	 * 12-bit, divider 1. The S32DS demo selects ADC_CLK_ALT_1, which the
	 * SDK encodes as ADICLK = 0; the actual clock source is the one
	 * selected by PCC PCS (SIRC_DIV2 here).
	 */
	adc->CFG1 = ADC_CFG1_ADICLK(0U) |
		    ADC_CFG1_MODE(1U) |
		    ADC_CFG1_ADIV(0U);
	adc->CFG2 = ADC_CFG2_SMPLTS(ADC_SAMPLE_TIME);
	adc->SC3 = 0U;

	(void)adc->R[0];

	ret = adc_calibrate();
	if (ret < 0) {
		return ret;
	}

	/* Calibration touches R/COCO; start conversions from a clean state. */
	(void)adc->R[0];

	/* Measure Vref before switching to the hardware trigger path. */
	vref_mv = adc_measure_vref();

	/*
	 * The ADC trigger mux lives in SIM, not in TRGMUX: select TRGMUX as
	 * both the trigger and the pretrigger source before arming channel 0.
	 */
	reg = IP_SIM->ADCOPT &
	      ~(SIM_ADCOPT_ADC0TRGSEL_MASK | SIM_ADCOPT_ADC0PRETRGSEL_MASK);
	reg |= SIM_ADCOPT_ADC0TRGSEL(ADC_SIM_SEL_TRGMUX) |
	       SIM_ADCOPT_ADC0PRETRGSEL(ADC_SIM_SEL_TRGMUX);
	IP_SIM->ADCOPT = reg;
	__DSB();

	/*
	 * Hardware trigger from TRGMUX. The compare function raises the
	 * interrupt only when the result is greater than CV[0].
	 */
	adc->CV[0] = ADC_CV_CV(ADC_COMPARE_VALUE);
	adc->SC2 = ADC_SC2_ADTRG_MASK |
		   ADC_SC2_ACFE_MASK |
		   ADC_SC2_ACFGT_MASK;
	adc->SC1[0] = ADC_SC1_AIEN_MASK | ADC_SC1_ADCH(ADC_CHANNEL);

	return 0;
}

static void make_bar(uint16_t raw, char *bar)
{
	uint32_t dots = ((uint32_t)raw * BAR_LENGTH) / ADC_MAX_VALUE;
	uint32_t i;

	for (i = 0U; i < BAR_LENGTH; i++) {
		bar[i] = (i < dots) ? '#' : '-';
	}

	bar[BAR_LENGTH] = '\0';
}

static void print_sample(uint16_t raw, uint32_t sample)
{
	char bar[BAR_LENGTH + 1U];
	uint32_t mv = ((uint32_t)raw * vref_mv) / ADC_MAX_VALUE;

	make_bar(raw, bar);
	printk("sample=%u uptime_awake=%u ms ADC0-CH%02u [%s] "
	       "Vin=%4u mV Raw=%4u\n",
	       sample, (uint32_t)k_uptime_get(), ADC_CHANNEL, bar, mv, raw);
}

int main(void)
{
	const struct pinctrl_dev_config *pincfg =
		PINCTRL_DT_DEV_CONFIG_GET(ADC_NODE);
	uint32_t sample_count = 0U;
	int ret;

	printk("\n*** S32K144 ADC low-power demo (Stage 4) ***\n");

	ret = pinctrl_apply_state(pincfg, PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		printk("ADC pin control failed (%d)\n", ret);
		return 0;
	}

	ret = sirc_init();
	if (ret < 0) {
		printk("SIRC setup failed (%d)\n", ret);
		return 0;
	}

	ret = adc_setup_clock();
	if (ret < 0) {
		printk("ADC clock setup failed (%d)\n", ret);
		return 0;
	}

	ret = adc_init();
	if (ret < 0) {
		printk("ADC calibration failed (%d)\n", ret);
		return 0;
	}

	ret = lpit_setup_clock();
	if (ret < 0) {
		printk("LPIT clock setup failed (%d)\n", ret);
		return 0;
	}

	ret = trgmux_route();
	if (ret < 0) {
		printk("TRGMUX routing failed (%d)\n", ret);
		return 0;
	}

	printk("ADC0: 12-bit, channel %u (expected ADC0_SE12/PTC14), "
	       "Vref=%u mV, sample time=%u\n",
	       ADC_CHANNEL, vref_mv, ADC_SAMPLE_TIME);
	printk("SCG SIRCCSR=%08x SIRCDIV=%08x PCC[ADC0]=%08x PCC[LPIT]=%08x\n",
	       (uint32_t)IP_SCG->SIRCCSR, (uint32_t)IP_SCG->SIRCDIV,
	       (uint32_t)IP_PCC->PCCn[PCC_ADC0_INDEX],
	       (uint32_t)IP_PCC->PCCn[LPIT_PCC_INDEX]);
	printk("ADC CFG1=%08x CFG2=%08x SC2=%08x SC3=%08x CV[0]=%08x\n",
	       (uint32_t)ADC_BASE->CFG1, (uint32_t)ADC_BASE->CFG2,
	       (uint32_t)ADC_BASE->SC2, (uint32_t)ADC_BASE->SC3,
	       (uint32_t)ADC_BASE->CV[0]);
	printk("TRGMUXn[%u]=%08x (LPIT CH0 -> ADC0 ADHWT TLA0)\n",
	       TRGMUX_REG_IDX, (uint32_t)IP_TRGMUX->TRGMUXn[TRGMUX_REG_IDX]);
	printk("LPIT0: %u Hz, %u us, %u ticks, %s sleep\n",
	       (uint32_t)LPIT_INPUT_HZ, (uint32_t)LPIT_PERIOD_US,
	       (uint32_t)LPIT_TICKS, DT_PROP(LPIT_NODE, nxp_sleep_mode));

	ret = lpuart_setup_clock();
	if (ret < 0) {
		printk("LPUART clock setup failed (%d)\n", ret);
		return 0;
	}

	printk("LPUART1: PCS=SIRC_DIV2 BAUD=%08x (115942 baud)\n",
	       (uint32_t)IP_LPUART1->BAUD);

	IRQ_CONNECT(ADC_IRQ, 0, adc_isr, NULL, 0);
	irq_enable(ADC_IRQ);
	lpit_start();

	printk("LPIT triggers ADC0 every 100 ms; ADC IRQ wakes STOP1\n\n");

	for (;;) {
		if (adc_event) {
			adc_event = false;
			sample_count++;
			print_sample(adc_raw, sample_count);
		}

		if (LPIT_SLEEP == LPIT_SLEEP_STOP1) {
			enter_stop1();
		} else {
			k_sleep(K_FOREVER);
		}
	}

	return 0;
}
