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

TRGMUX hardware triggering and the Vref calibration are out of scope for
now.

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

* ``SC2 = 0``: software trigger, VREFH/VREFL reference, no compare, no DMA
* ``CFG1``: ``ADICLK = 0`` (ALTCLK1), ``MODE = 1`` (12-bit), ``ADIV = 0``
  (divide by one)
* ``CFG2``: ``SMPLTS = 12``
* ``SC3``: automatic calibration with maximum hardware averaging, then
  restored to zero; ``CALF`` (SC3 bit 6, not named in the RTD header) is
  checked
* ``SC1[0] = ADCH(12)`` starts one conversion; ``COCO`` is polled with a
  10 ms timeout and the result is read from ``R[0]``

LPIT and STOP1:

* ``LPIT0`` runs from SIRCDIV2 and keeps counting in STOP1 because SIRC is
  kept enabled (SIRCSTEN/SIRCLPEN). Its IRQ sets ``sample_due`` and
  increments ``tick_count``.
* ``enter_stop1()`` selects STOP1 through ``SMC_PMCTRL``/``SMC_STOPCTRL``,
  sets ``SCB_SCR_SLEEPDEEP`` and executes ``WFI``; the LPIT interrupt wakes
  the core. Sampling happens in the main loop after the wake, not in the
  ISR.
* The serial line prints ``tick`` (LPIT interrupts) and ``uptime_awake``
  (Zephyr millisecond clock). ``uptime_awake`` stops while the core is in
  STOP1 because SysTick stops, so it is not wall-clock time and must not be
  used to measure the period. The 100 ms cadence is verified from the
  host-side line timestamps and from consecutive ``tick`` values, which
  increase by one per wake-up.

Build and flash::

    .\build.ps1 -Pristine
    .\build.ps1 -Flash

Serial console: COM3 @115200 8N1 (JLink CDC UART). Expected output
(values depend on the voltage on ADC0_SE12)::

    *** Booting Zephyr OS build v4.5.0 ***

    *** S32K144 ADC low-power demo (Stage 2) ***
    ADC0: 12-bit, channel 12 (expected ADC0_SE12/PTC14), Vref=3300 mV, sample time=12
    SCG SIRCCSR=01000007 SIRCDIV=00000101 PCC[ADC0]=c2000000 PCC[LPIT]=c2000000
    ADC CFG1=00000004 CFG2=0000000c SC2=00000000 SC3=00000000
    LPIT0: 8000000 Hz, 100000 us, 800000 ticks, stop1 sleep
    LPUART1: PCS=SIRC_DIV2 BAUD=16000003 (115942 baud)
    Sampling after each wake; core enters STOP1 between samples

    tick=1 uptime_awake=45 ms ADC0-CH12 [##########################------] Vin=2768 mV Raw=3436
    tick=2 uptime_awake=53 ms ADC0-CH12 [##########################------] Vin=2769 mV Raw=3437
    ...

The register dump decodes as follows:

* ``SIRCCSR = 0x01000007``: SIRCEN, SIRCSTEN, SIRCLPEN and SIRCVLD set
* ``SIRCDIV = 0x00000101``: SIRCDIV1 and SIRCDIV2 both divide by one
* ``PCC[ADC0] = 0xc2000000`` and ``PCC[LPIT0] = 0xc2000000``: PR and CGC
  set, PCS = 2 (SIRC_DIV2)
* ``CFG1 = 0x00000004``: ADICLK = 0, MODE = 1 (12-bit), ADIV = 0
* ``CFG2 = 0x0000000c``: SMPLTS = 12

Hardware verification (S32K144 EVB, 2026-12-06):

* 50 s capture: 503 samples; every consecutive ``tick`` value differs by
  one, and the host-side line interval is 78-115 ms (median 100.0 ms,
  mean 99.6 ms). A 10 s window with 100 samples showed ticks 253 -> 352
  and intervals of 90-106 ms.
* Turning the potentiometer moved raw across the full range, 4095 to 0
  (3.30 V to 0 V), confirming that external channel 12 is the ADC0_SE12
  input on PTC14.
* The console stayed readable across the ~500 STOP1 wake-ups captured,
  with the LPUART1 clock switched to SIRC_DIV2 and ``BAUD`` reprogrammed
  to ``0x16000003``.
* A J-Link reset with the serial capture open produced the full Stage 2
  boot banner and ``LPUART1: PCS=SIRC_DIV2 BAUD=16000003 (115942 baud)``,
  followed immediately by ``tick=1`` with no garbage at the switch.
