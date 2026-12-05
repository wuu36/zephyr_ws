ADC Low Power (S32K144)
=======================

Zephyr port of the NXP S32DS bare-metal example
``adc_low_power_s32k144``.

Implemented so far:

* Stage 1: one-shot 12-bit conversions of ADC0 external channel 12
  (expected ``ADC0_SE12`` on PTC14), software triggered, VREFH/VREFL
  reference, printed as a bar graph on the 115200 baud LPUART console.
* Stage 2: LPIT0 channel 0 wakes the core from STOP1 every 100 ms; one ADC
  sample is taken after each wake.
* Stage 3: LPIT0 triggers ADC0 through TRGMUX every 100 ms; the ADC
  hardware compare gates the interrupt to ``Vin > Vref/2``, and the ADC
  interrupt (IRQ 39) wakes the core from STOP1.
* Stage 4: Vref is measured from the internal bandgap (falling back to
  VREFSH/VREFSL) after calibration and used for the Vin calculation.

What the original demo does:

* LPIT0 channel 0 generates a 100 ms trigger
* TRGMUX routes it to ADC0, which converts ``ADC_INPUTCHAN_EXT12``
* ADC0 is 12-bit, clocked from SIRC_DIV2, sample time 12
* A hardware compare (``CV=2048``) raises an interrupt only when ``Vin >
  Vref/2``
* The main loop sleeps in STOP1 and is woken by the ADC interrupt
* LPUART prints a bar graph and waits for ``A`` before starting

Why the Zephyr ADC driver is not used:

* The in-tree ``adc_mcux_adc12`` driver (``CONFIG_ADC_MCUX_ADC12``) does not
  compile for S32K1. ``fsl_adc12.c`` writes ``ADC_Type.CV1``/``CV2``, while
  the S32K1 RTD header ``S32K144_ADC.h`` declares ``CV[ADC_CV_COUNT]`` as an
  array. The mismatch is in the MCUX driver source, not in the S32K1 header,
  so ``CONFIG_ADC`` is kept off (``# CONFIG_ADC is not set`` in
  ``.config``) and no ``adc_mcux_adc12.o`` is linked.
* The application therefore drives the ADC registers directly, the same way
  ``hello_clocks`` drives the S32K1 LPIT (see ``nxp,s32k1-lpit``). The
  ``adc0`` devicetree node keeps the standard ``nxp,adc12`` compatible and
  is used only as the source of the base address, ``sample-time``,
  ``vref-mv`` and the pin control state.

Devicetree configuration (``boards/s32k144_evb.overlay``):

* ``&adc0`` is enabled and gets ``sample-time = <12>`` and
  ``vref-mv = <3300>``. Both properties are required by
  ``nxp,adc12.yaml`` and are not present in the SoC ``adc0`` node, so the
  node cannot be enabled without them.
* ``adc0_default`` muxes ``ADC0_SE12_PTC14`` (from
  ``S32K144_LQFP100-pinctrl.h``) with low drive strength.
* Because no ADC driver is instantiated, nothing applies the pin control
  state automatically: ``main()`` calls ``pinctrl_apply_state()`` on the
  ``adc0`` node before touching the peripheral.
* ``&lpit0`` is enabled with a 100 ms period, ``sirc`` clock, divider 1,
  ``nxp,keep-clock-in-stop`` and ``nxp,sleep-mode = "stop1"``, matching
  ``hello_clocks``.

ADC clock path (verified against the S32DS project, not assumed):

* ``Generated_Code/clockMan1.c`` configures ``ADC0_CLK`` with
  ``clkGate = true``, ``clkSrc = CLK_SRC_SIRC_DIV2``, ``frac =
  MULTIPLY_BY_ONE``, ``divider = DIVIDE_BY_ONE``, and configures SIRC with
  ``enableInStop = true`` (SIRCSTEN), ``enableInLowPower = true``
  (SIRCLPEN), high range (8 MHz), ``SIRCDIV2 = /1``.
* ``CLK_SRC_SIRC_DIV2`` is ``0x02`` in the S32DS clock driver, and
  ``PCC_SetPeripheralClockControl()`` (``pcc_hw_access.h``) writes
  ``PCC_PCCn_PCS(clockSource)`` directly, so the PCC ``PCS`` field is 2.
  ``Clock_Ip_au8SelectorEntryPcsHardwareValue[]`` in the Zephyr RTD HAL
  carries the same SIRCDIV2 -> 2 mapping.
* ``Generated_Code/adConv1.c`` selects ``ADC_CLK_ALT_1`` for every
  converter configuration. The SDK encodes ``ADC_CLK_ALT_1`` as
  ``CFG1[ADICLK] = 0`` (``adc_input_clock_t``); the clock that reaches the
  ADC is the one selected by the PCC PCS field.
* ``main()`` initialises SIRC once (SIRCEN/SIRCSTEN/SIRCLPEN, waits for
  ``SIRCVLD``, sets ``SIRCDIV2 = /1``) and then only changes the PCC PCS of
  each peripheral: ``PCC[ADC0]`` and ``PCC[LPIT0]`` are both set to
  ``PCS = 2`` (SIRC_DIV2), with the gate off during the PCS update, exactly
  like the LPIT clock setup in ``hello_clocks``.
* The Zephyr clock configuration clocks LPUART1 from SPLLDIV2, but SPLL is
  off in STOP1. Matching ``clockMan1.c``, ``main()`` waits for the last
  character to leave the shifter, moves ``PCC[LPUART1]`` to ``PCS = 2``
  (SIRC_DIV2) and reprograms ``BAUD`` for 8 MHz with ``TE`` and ``RE``
  disabled, following ``LPUART_SetBaudRate()`` in ``fsl_lpuart.c``:
  OSR field = 22 (ratio 23), SBR = 3, i.e. 115942 baud (+0.6% from 115200).
  The console therefore keeps working after every STOP1 wake-up.

Register programming:

* ``CFG1``: ``ADICLK = 0`` (ALTCLK1), ``MODE = 1`` (12-bit), ``ADIV = 0``
  (divide by one)
* ``CFG2``: ``SMPLTS = 12``
* ``SC3``: automatic calibration with maximum hardware averaging, then
  restored to zero; ``CALF`` (SC3 bit 6, not named in the RTD header) is
  checked
* ``SIM->ADCOPT``: ``ADC0TRGSEL = 1`` and ``ADC0PRETRGSEL = 1`` (TRGMUX).
  This mux is in SIM, not in TRGMUX, and is required for hardware
  triggering.
* ``CV[0] = ADC_CV_CV(2048)``: compare against Vref/2
* ``SC2``: ``ADTRG = 1`` (hardware trigger), ``ACFE = 1`` and
  ``ACFGT = 1`` (interrupt only when the result is greater than CV[0]);
  ``ACREN = 0``, ``REFSEL = 0``, no DMA
* ``SC1[0] = AIEN | ADCH(12)`` arms channel 0; the conversion starts on the
  next TRGMUX trigger, and the ISR reads ``R[0]`` (which clears ``COCO``)

Vref calibration (stage 4):

* After the auto-calibration and before the hardware trigger is armed,
  ``adc_measure_vref()`` switches back to software trigger
  (``SC2 = 0``, ``AIEN = 0``) and reads three internal channels:
  BANDGAP = 27, VREFSH = 29 and VREFSL = 30. The ADC is not reset, so
  the calibration is kept.
* If ``0 < BG < 4095``: ``Vref = 4095 * 1000 / BG``. Otherwise the
  VREFSH/VREFSL branch is used: ``VrefH = 4095 * 1000 / SH``,
  ``VrefL = 4095 * 1000 / SL``, ``Vref = VrefH - VrefL``. Every divisor
  is guarded.
* A result outside 2500-3600 mV falls back to the devicetree value
  (3300 mV) and prints ``[fallback]``.
* The measured value replaces the devicetree Vref in the Vin conversion.
  The banner prints BG/SH/SL raw, the measured Vref and the DT value.
* Measured on the EVB: ``BG=1249 SH=4095 SL=0 -> Vref=3278 mV
  (DT=3300)``, so Vin uses 3278 mV. A second boot measured
  ``BG=1250 -> 3276 mV``, i.e. about 2 mV of run-to-run variation.

TRGMUX and the ADC interrupt:

* LPIT0 channel 0 is TRGMUX source 17; ADC0 ADHWT TLA0 is target 12, which
  maps to ``TRGMUXn[3]`` SEL0 (6 bits, no shift). ``main()`` writes and
  reads back ``TRGMUXn[3] = 0x11``.
* ``LPIT0->MIER = 0``: the LPIT no longer raises an interrupt. It only
  generates the 100 ms trigger, which keeps running in STOP1 because SIRC
  is kept enabled (SIRCSTEN/SIRCLPEN).
* The ADC interrupt (IRQ 39) is the only wake source. Its ISR saves ``R[0]``
  and sets ``adc_event``; the main loop prints one line per event and goes
  back to STOP1. When ``Vin <= CV[0]`` the compare gates the interrupt, so
  the core stays in STOP1 and nothing is printed, matching the original
  demo.

STOP1 and output:

* ``enter_stop1()`` selects STOP1 through ``SMC_PMCTRL``/``SMC_STOPCTRL``,
  sets ``SCB_SCR_SLEEPDEEP`` and executes ``WFI``.
* The serial line prints ``sample`` and ``uptime_awake`` (Zephyr
  millisecond clock). ``uptime_awake`` stops while the core is in STOP1
  because SysTick stops, so it is not wall-clock time and must not be used
  to measure the period. The 100 ms cadence is verified from the host-side
  line timestamps and from consecutive ``sample`` values, which increase by
  one per ADC interrupt.

Build and flash::

    .\build.ps1 -Pristine
    .\build.ps1 -Flash

Serial console: COM3 @115200 8N1 (JLink CDC UART). Expected output
(values depend on the voltage on ADC0_SE12)::

    *** Booting Zephyr OS build v4.5.0 ***

    *** S32K144 ADC low-power demo (Stage 4) ***
    Vref raw: BG=1249 SH=4095 SL=0 -> Vref=3278 mV (DT=3300)
    ADC0: 12-bit, channel 12 (expected ADC0_SE12/PTC14), Vref=3278 mV, sample time=12
    SCG SIRCCSR=01000007 SIRCDIV=00000101 PCC[ADC0]=c2000000 PCC[LPIT]=c2000000
    ADC CFG1=00000004 CFG2=0000000c SC2=00000070 SC3=00000000 CV[0]=00000800
    TRGMUXn[3]=00000011 (LPIT CH0 -> ADC0 ADHWT TLA0)
    LPIT0: 8000000 Hz, 100000 us, 800000 ticks, stop1 sleep
    LPUART1: PCS=SIRC_DIV2 BAUD=16000003 (115942 baud)
    LPIT triggers ADC0 every 100 ms; ADC IRQ wakes STOP1

    sample=1 uptime_awake=56 ms ADC0-CH12 [#####################-----------] Vin=2157 mV Raw=2695
    sample=2 uptime_awake=64 ms ADC0-CH12 [#####################-----------] Vin=2157 mV Raw=2695
    ...

The register dump decodes as follows:

* ``SIRCCSR = 0x01000007``: SIRCEN, SIRCSTEN, SIRCLPEN and SIRCVLD set
* ``SIRCDIV = 0x00000101``: SIRCDIV1 and SIRCDIV2 both divide by one
* ``PCC[ADC0] = 0xc2000000`` and ``PCC[LPIT0] = 0xc2000000``: PR and CGC
  set, PCS = 2 (SIRC_DIV2)
* ``CFG1 = 0x00000004``: ADICLK = 0, MODE = 1 (12-bit), ADIV = 0
* ``CFG2 = 0x0000000c``: SMPLTS = 12
* ``SC2 = 0x00000070``: ADTRG, ACFE and ACFGT set; compare greater than
  ``CV[0]``
* ``CV[0] = 0x00000800``: compare threshold 2048
* ``TRGMUXn[3] = 0x00000011``: SEL0 = 17, LPIT channel 0 -> ADC0 ADHWT TLA0

Hardware verification (S32K144 EVB, 2026-12-06):

Stage 4 (current firmware):

* Clean build: 0 warnings, 0 errors; ``# CONFIG_ADC is not set``.
* Boot banner: ``Vref raw: BG=1249 SH=4095 SL=0 -> Vref=3278 mV
  (DT=3300)``, then ``ADC0: ... Vref=3278 mV``; the Stage 3 registers are
  unchanged (``SC2=0x00000070``, ``CV[0]=0x00000800``,
  ``TRGMUXn[3]=0x00000011``).
* 20 s capture after reset: 126 samples, ``sample`` delta always 1, line
  interval 92-107 ms (mean 99.6 ms, median 100.0 ms), raw 2695-2696,
  Vin 2157 mV using the measured 3278 mV.
* A second boot measured ``BG=1250 -> 3276 mV`` (about 2 mV of run-to-run
  variation).
* The below-threshold path is still not measured separately: the compare
  gate is configured, but the CV override test is blocked by JLink reset
  behavior (same limitation as Stage 3).

Stage 3 (previous firmware):

* Clean build: 0 warnings, 0 errors; ``# CONFIG_ADC is not set``.
* Boot banner after reset: ``SC2=0x00000070`` (ADTRG, ACFE, ACFGT),
  ``CV[0]=0x00000800`` and ``TRGMUXn[3]=0x00000011`` (SEL0 = 17), then
  ``sample=1`` with no garbage.
* 12 s host-timestamped capture: 122 samples, consecutive ``sample``
  values differ by one, line interval 87-113 ms (mean 99.6 ms), raw
  2695-2696 (above the 2048 threshold).
* The optional ``CV[0]`` override test was skipped: JLink Commander's
  ``connect`` resets the S32K144 (V9.54 has no ``-NoReset`` option) and
  ``adc_init()`` rewrites ``CV[0]``. The gate is configured by
  ``SC2[ACFE/ACFGT]`` and ``CV[0]``; the below-threshold path was not
  measured separately because of this reset limitation.

Stage 2 (previous firmware):

* 50 s capture: 503 samples; every consecutive ``tick`` value differs by
  one, and the host-side line interval is 78-115 ms (median 100.0 ms,
  mean 99.6 ms).
* Turning the potentiometer moved raw across the full range, 4095 to 0
  (3.30 V to 0 V), confirming that external channel 12 is the ADC0_SE12
  input on PTC14.
* The console stayed readable across the ~500 STOP1 wake-ups captured,
  with the LPUART1 clock switched to SIRC_DIV2 and ``BAUD`` reprogrammed
  to ``0x16000003``.
