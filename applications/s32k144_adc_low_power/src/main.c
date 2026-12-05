/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr port of the NXP S32DS bare-metal demo "adc_low_power_s32k144".
 *
 * Stage 1: one-shot 12-bit conversions of ADC0 external channel 12
 * (PTC14, the on-board potentiometer), software triggered, VREF = 3.3 V,
 * printed as a bar graph on the LPUART console.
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

#include "S32K144.h"

#define ADC_NODE DT_NODELABEL(adc0)
#define ADC_BASE ((ADC_Type *)DT_REG_ADDR(ADC_NODE))
#define ADC_CHANNEL 12U
#define ADC_VREF_MV DT_PROP(ADC_NODE, vref_mv)
#define ADC_SAMPLE_TIME DT_PROP(ADC_NODE, sample_time)

#define ADC_RESOLUTION_BITS 12U
#define ADC_MAX_VALUE ((1U << ADC_RESOLUTION_BITS) - 1U)

/*
 * S32K1 PCC PCS encoding (Clock_Ip_au8SelectorEntryPcsHardwareValue):
 * 1 = SOSC_DIV2, 2 = SIRC_DIV2, 3 = FIRC_DIV2, 6 = SPLL_DIV2.
 * SIRC is the only S32K1 oscillator that can stay alive in STOP1, and the
 * S32DS demo also clocks ADC0 from SIRC_DIV2 for that reason.
 */
#define ADC_PCC_PCS_SIRC_DIV2 2U

/* SCG asynchronous divider encoding: 0 = off, 1 = /1, 2 = /2, ... */
#define SCG_DIV2_MASK 0x700U
#define SCG_DIV2_SHIFT 8U

/* CALF is bit 6 of SC3; the S32K1 RTD register header does not name it. */
#define ADC_SC3_CALF_MASK (1U << 6)

#define BAR_LENGTH 32U

PINCTRL_DT_DEFINE(ADC_NODE);

static int adc_setup_clock(void)
{
	volatile uint32_t *pcc = &IP_PCC->PCCn[PCC_ADC0_INDEX];
	uint32_t reg;
	uint32_t timeout;

	/* Keep SIRC enabled in STOP1 and divide it by one for SIRCDIV2. */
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

static int adc_init(void)
{
	ADC_Type *adc = ADC_BASE;
	int ret;

	/* Software trigger, VREFH/VREFL, no compare, no DMA, no interrupt. */
	adc->SC2 = 0U;

	/* ALTCLK1 = PCC-selected clock, 12-bit, divider 1. */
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

	return 0;
}

static int adc_read_single(uint16_t *raw)
{
	ADC_Type *adc = ADC_BASE;
	int64_t deadline;

	adc->SC1[0] = ADC_SC1_ADCH(ADC_CHANNEL);

	deadline = k_uptime_get() + 10;
	while ((adc->SC1[0] & ADC_SC1_COCO_MASK) == 0U) {
		if (k_uptime_get() >= deadline) {
			return -ETIMEDOUT;
		}
	}

	*raw = (uint16_t)(adc->R[0] & ADC_R_D_MASK);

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

int main(void)
{
	const struct pinctrl_dev_config *pincfg =
		PINCTRL_DT_DEV_CONFIG_GET(ADC_NODE);
	char bar[BAR_LENGTH + 1U];
	uint16_t raw;
	int ret;

	printk("\n*** S32K144 ADC low-power demo (Stage 1) ***\n");

	ret = pinctrl_apply_state(pincfg, PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		printk("ADC pin control failed (%d)\n", ret);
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

	printk("ADC0: 12-bit, channel %u (PTC14), Vref=%u mV, sample time=%u\n",
	       ADC_CHANNEL, ADC_VREF_MV, ADC_SAMPLE_TIME);
	printk("SCG SIRCCSR=%08x SIRCDIV=%08x PCC[ADC0]=%08x\n",
	       (uint32_t)IP_SCG->SIRCCSR, (uint32_t)IP_SCG->SIRCDIV,
	       (uint32_t)IP_PCC->PCCn[PCC_ADC0_INDEX]);
	printk("ADC CFG1=%08x CFG2=%08x SC2=%08x SC3=%08x\n",
	       (uint32_t)ADC_BASE->CFG1, (uint32_t)ADC_BASE->CFG2,
	       (uint32_t)ADC_BASE->SC2, (uint32_t)ADC_BASE->SC3);
	printk("Turn the potentiometer; one sample every 500 ms\n\n");

	for (;;) {
		ret = adc_read_single(&raw);
		if (ret < 0) {
			printk("ADC conversion timed out\n");
		} else {
			uint32_t mv = ((uint32_t)raw * ADC_VREF_MV) /
				      ADC_MAX_VALUE;

			make_bar(raw, bar);
			printk("ADC0-CH%02u [%s] Vin=%4u mV Raw=%4u\n",
			       ADC_CHANNEL, bar, mv, raw);
		}

		k_sleep(K_MSEC(500));
	}

	return 0;
}
