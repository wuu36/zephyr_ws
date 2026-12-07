Hello Clocks (LPIT, sleep-safe)
===============================

Zephyr port of the NXP S32DS bare-metal example ``S32K144_Project_HelloClocks``,
extended so that the LPIT keeps generating a 1-second tick **while the CPU is
sleeping**.

What the original demo does:

* SOSC 8MHz -> SPLL 160MHz -> core 80MHz / bus 40MHz
* LPIT0 channel 0, TVAL = 40000000 (1 second at 40MHz), clock source SPLLDIV2
* toggle PTD0 (blue LED) on every LPIT timeout (polled in a busy loop)

What this port does differently:

* The LPIT0 node is declared in ``dts/arm/nxp/s32/nxp_s32k144.dtsi`` and
  described by ``dts/bindings/timer/nxp,s32k1-lpit.yaml``. The board overlay
  (``boards/s32k144_evb.overlay``) enables it and selects the SIRC/STOP1
  configuration. The node is compatible with both ``nxp,s32k1-lpit`` and
  ``nxp,lpit``, so Zephyr's ``counter_mcux_lpit`` driver binds to its
  ``channel@0`` child. The application configures and starts the timer with
  ``counter_set_top_value()`` and ``counter_start()`` and does not touch LPIT
  registers. The S32K1 ``TMR[]`` layout is handled by the compatibility
  patches under ``patches/``; see ``patches/README.md``.
* The LPIT0 functional clock is switched at runtime from SPLLDIV2 to
  **SIRCDIV2** by writing ``PCC[LPIT].PCS = 2``. SIRC is the only oscillator on
  this SoC that can be kept alive in STOP/VLP mode, which is exactly what the
  official ``adc_low_power_s32k144`` demo uses (``CLK_SRC_SIRC_DIV2``). This
  is still a direct PCC/SCG write: the S32K1 ``clock_control`` driver has no
  ``set_source``/``set_rate`` yet (see section 6 of
  ``docs/zephyr-port-lessons-learned.md``).
* ``SCG_SIRCCSR.SIRCSTEN`` and ``SIRCLPEN`` are set so SIRC (and therefore
  LPIT0) keeps running in STOP1 / VLP modes. Zephyr's HAL clock configuration
  leaves ``SIRCSTEN`` cleared.
* The top value is derived at runtime from ``counter_get_frequency()``
  multiplied by the ``period-us`` DT property, so the 1-second period follows
  the configured LPIT clock. ``nxp,source-frequency`` and
  ``nxp,clock-divider`` remain the inputs for the clock setup and for a
  compile-time sanity check. The old ``freq *= 2`` workaround for the LPIT0
  rate is gone.
* ``main()`` sleeps instead of busy-waiting. The sleep mode is selected with
  the ``nxp,sleep-mode`` DT property (``"stop1"`` by default, or ``"wait"`` for
  plain WFI/WAIT). The previous direct-register implementation was verified on
  hardware: the LPIT interrupt wakes the core every second and toggles the blue
  LED. The counter-API version in this branch has **not** been verified on
  hardware; its expected behavior is the same. STOP1 entry is still direct
  until S32K1 PM support lands (Phase 4).
* Requires the HAL clock-slot alignment fix in ``patches/`` (see below).
  Without it ``clock_control_get_rate()`` returns a 2x wrong LPUART1 clock and
  the console runs at 57600 baud instead of 115200.

Four S32K1 details that matter (learned the hard way):

1. **PCS may only change while CGC is already 0.** Writing "clear CGC + set PCS"
   in a single store is ignored by the PCC and surfaces later as an imprecise
   bus fault. Use separate writes (gate off, change PCS/PCD, gate on).
2. **SCG divider encoding is 0 = output disabled, 1 = /1, 2 = /2, 3 = /4, ...**
   SIRCDIV2 is programmed explicitly by the application using that encoding.
   The HAL programming table (``Clock_Ip_au8DividerValueHardwareValue``) is
   already correct; do not "fix" it to ``log2(divider)``.
3. **LPIT channel registers are only accessible after ``MCR.M_CEN`` is set.**
   The counter driver's ``LPIT_Init()`` programs ``MCR`` before it touches
   ``TCTRL``/``TVAL``. Keep that ordering in any driver change; a channel
   access before ``M_CEN`` faults.
4. **All HAL clock tables must stay aligned with the clock enum.**
   The S32K144 clock configuration left numeric gaps for absent clocks
   (``FTM4/5_EXT`` and ``FTM4/5``) by commenting the macros out, while the
   shared ``FreqTable[]`` and ``Clock_Ip_au8ClockFeatures[]`` are compact
   arrays. That shifted every lookup after index 46 by 4, so
   ``Clock_Ip_GetClockFrequency(LPUART1_CLK)`` returned the PDB0/BUS clock
   (80MHz) instead of SPLLDIV2 (40MHz), and ``clock_control_on()`` programmed
   the wrong PCC slot. The fix restores the four commented-out
   ``CLOCK_IP_HAS_FTM4/5*_CLK`` macros, so every name-indexed table aligns
   again. S32K144's ``SIM.FTMOPT0`` has no FTM4/5 CLKSEL fields, so the patch
   also makes the two ``get_FTM4/5_EXT_CLK_Frequency()`` functions return 0 on
   this SoC. It is shipped as
   ``patches/hal_nxp-s32k1-ftm45-clock-slot-fix.patch``.

Startup diagnostics print the real register state so the clock source can be
verified without a debugger::

    [before] RCCR=06010012 SPLLCSR=03000001 SPLLDIV=00000302 SPLLCFG=00180000
    [before] SIRCCSR=01000005 SIRCDIV=00000101 PCC[LUART1]=c6000000 PCC[LPIT]=c6000000
    [before] HAL: LPUART1=40000000 Hz LPIT0=40000000 Hz LPUART_BAUD=1c00000c
    [after]  RCCR=06010012 SPLLCSR=03000001 SPLLDIV=00000302 SPLLCFG=00180000
    [after]  SIRCCSR=01000007 SIRCDIV=00000101 PCC[LUART1]=c6000000 PCC[LPIT]=c2000000
    [after]  HAL: LPUART1=40000000 Hz LPIT0=8000000 Hz LPUART_BAUD=1c00000c

``PCC[LPIT]`` changes from PCS=6 (SPLLDIV2) to PCS=2 (SIRCDIV2); ``SIRCCSR``
gains ``STEN=1`` (bit 1); LPIT0 reports 8MHz (SIRCDIV2 = /1).

STOP1 mode
----------

The sleep mode is a devicetree property in ``boards/s32k144_evb.overlay``::

    nxp,sleep-mode = "stop1";   /* "wait" = WFI/WAIT */

``stop1`` sets:

* ``SMC->PMCTRL.STOPM = 0`` (normal stop)
* ``SMC->STOPCTRL.STOPO = 1`` (STOP1)
* ``SCB->SCR.SLEEPDEEP = 1`` then ``__WFI()``

In STOP1 the system and bus clocks are gated, but the SIRC-derived LPIT0 clock
and its interrupt keep running, so the LPIT timeout is what wakes the core.
After wake-up ``SLEEPDEEP`` is cleared and the core returns to RUN.

Build and flash::

    .\build.ps1 -Flash

Serial console: COM3 @115200 8N1. Expected output (STOP1 build)::

    *** Booting Zephyr OS build v4.5.0 ***
    [before] RCCR=06010012 SPLLCSR=03000001 SPLLDIV=00000302 SPLLCFG=00180000
    [before] SIRCCSR=01000005 SIRCDIV=00000101 PCC[LUART1]=c6000000 PCC[LPIT]=c6000000
    [before] HAL: LPUART1=40000000 Hz LPIT0=40000000 Hz LPUART_BAUD=1c00000c
    [after]  RCCR=06010012 SPLLCSR=03000001 SPLLDIV=00000302 SPLLCFG=00180000
    [after]  SIRCCSR=01000007 SIRCDIV=00000101 PCC[LUART1]=c6000000 PCC[LPIT]=c2000000
    [after]  HAL: LPUART1=40000000 Hz LPIT0=8000000 Hz LPUART_BAUD=1c00000c
    LPIT0: 8000000 Hz, 1000000 us, stop1 sleep

The blue LED (PTD0) toggles once per second while the CPU sleeps.

Notes:

* SIRC accuracy is roughly +/-2% to +/-5%; the period is stable but not a
  precision time reference. Use SOSC/SPLL if tight accuracy is required.
* ``clock_control_get_rate()`` still reports LPUART1 from SPLLDIV2 even after
  the application switches LPIT0 to SIRC, which is expected: the two
  peripherals have independent PCC clock selections.