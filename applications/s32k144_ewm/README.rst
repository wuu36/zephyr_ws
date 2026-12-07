EWM (External Watchdog Monitor)
===============================

Zephyr port of the NXP S32DS bare-metal example ``S32K144_Project_EWM``.

What the original demo does:

* Disable the regular WDOG
* Configure PTA2 as ALT4 (``EWM_OUT_b``)
* Enable the EWM clock, prescaler 127 (128 kHz LPO / 128 = 1 kHz)
* Set ``CMPL = 0x0F`` (15 ms) and ``CMPH = 0xFE`` (254 ms)
* Enable ``INTEN`` and ``EWMEN``, then never feed EWM
* About 255 ms later the EWM hardware asserts ``EWM_OUT_b`` and raises IRQ 22
* The ISR only disables ``INTEN``; ``EWM_OUT_b`` stays asserted until reset

Zephyr implementation:

* Uses the generic ``nxp,ewm`` watchdog driver
  (``drivers/watchdog/wdt_nxp_ewm.c``) through the standard WDT API.
* ``boards/s32k144_evb.overlay`` adds the EWM node:
  base ``0x40061000``, IRQ 22, ``clocks = <&clock NXP_S32_EWM0_CLK>``,
  ``clk-divider = <127>``.
* ``&wdog`` is disabled in the overlay because WDOG32 and EWM share IRQ 22.
  ``CONFIG_WDOG_INIT`` (SoC default) still disables the WDOG hardware at boot.
* PTA2 is configured through pinctrl. The overlay adds an ``EWM_OUT_b_PTA2``
  group and attaches it to ``ewm0``; ``main()`` applies it with
  ``PINCTRL_DT_DEFINE()`` and ``pinctrl_apply_state()``. The application
  contains no direct PCR or PCC access, and ``prj.conf`` enables
  ``CONFIG_PINCTRL``.
* The pinctrl properties on ``ewm0`` require
  ``patches/zephyr-wdt-nxp-ewm-pinctrl.patch``: the upstream ``nxp,ewm``
  binding does not include ``pinctrl-device.yaml``. Apply the patch after
  ``west update`` (see below).
* Do not add a ``clk-sel`` property on S32K1: this SoC has no EWM ``CLKCTRL``
  register and the driver would fail to compile.
* Requires the HAL clock-slot alignment fix in
  ``patches/hal_nxp-s32k1-ftm45-clock-slot-fix.patch`` (same as
  ``hello_clocks``). Without it the LPUART console is clocked for 80MHz while
  the hardware runs at 40MHz (garbage at 115200), and the EWM clock gate is
  enabled through the wrong PCC slot.

Important behaviour:

* The WDT window is passed as raw EWM counter ticks, not converted to
  milliseconds by the driver. With ``clk-divider = 127`` one tick is 1 ms,
  so ``window.min = 15`` and ``window.max = 254`` match the original demo.
* ``wdt_install_timeout()`` must use ``flags = 0``
  (``WDT_FLAG_RESET_NONE``); the driver rejects any other flags.
* ``wdt_setup()`` must use ``options = 0``; pause-in-sleep/debug is not
  supported by this driver.
* EWM cannot be disabled after setup and ``EWM_OUT_b`` cannot be cleared by
  software. A reset is required to recover.

Apply both patches after ``west update`` (from the workspace root)::

    git -C deps\zephyr apply ..\..\patches\zephyr-wdt-nxp-ewm-pinctrl.patch
    git -C deps\modules\hal\nxp apply ..\..\..\..\patches\hal_nxp-s32k1-ftm45-clock-slot-fix.patch

Build and flash::

    .\build.ps1 -Pristine
    .\build.ps1 -Flash

Build result: 0 warning / 0 error (Zephyr 4.5.0, GCC 14.3.0, 2026-12-07).

Serial console: COM3 @115200 8N1. The direct-register firmware was verified
on hardware (S32K144 EVB, 2026-12-05); the pinctrl revision is **not
verified on hardware yet**. Expected output::

    *** Booting Zephyr OS build v4.5.0 ***
    EWM enabled: window 15..254 ms
    Waiting for EWM_OUT_b on PTA2 (~255 ms)
    EWM_OUT_b asserted (IRQ 22); output stays latched until reset

Use a scope or logic analyzer on PTA2 to observe the active-low
``EWM_OUT_b`` assertion. If PTA2 is not routed to a header on your board,
the IRQ 22 message is still enough to verify the EWM timeout path.

Hardware checks:

* Confirm PTA2/``EWM_OUT_b`` is accessible on the EVB.
* Confirm EWM_OUT_b is not wired directly to the MCU reset on your board;
  if it is, the demo becomes a reset loop by design.
