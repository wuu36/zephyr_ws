# deps/ 补丁

`deps/` 由 west 管理，仓库不提交。下面的补丁修改上游 Zephyr / NXP HAL
源码，`west update` 覆盖 `deps/` 后必须重新应用。

| 补丁 | 作用对象 | 内容 |
|---|---|---|
| `hal_nxp-s32k1-ftm45-clock-slot-fix.patch` | `deps/modules/hal/nxp` | 恢复 S32K144 时钟枚举中 FTM4/5 的槽位，修复 `Clock_Ip_GetClockFrequency()` 与 PCC 槽位整体错位 |
| `hal_nxp-s32k1-lpit-trgmux-layout.patch` | `deps/modules/hal/nxp` | 让 MCUX `fsl_lpit` / `fsl_trgmux` 驱动兼容 S32K1 RTD 头的 `TMR[]` / `TRGMUXn[]` 寄存器布局 |
| `zephyr-s32k1-lpit-trgmux-compat.patch` | `deps/zephyr` | `counter_mcux_lpit` / `mux_nxp_trgmux` 使用兼容后的通道与寄存器访问 |

## 应用顺序

在仓库根目录执行：

```powershell
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-ftm45-clock-slot-fix.patch
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-lpit-trgmux-layout.patch
git -C deps\zephyr apply patches\zephyr-s32k1-lpit-trgmux-compat.patch
```

三个补丁修改的文件互不重叠。LPIT/TRGMUX 的 Zephyr 驱动补丁依赖 HAL
补丁新增的 `LPIT_CHANNEL()` 与 `TRGMUX_GetTriggerSource()`，因此两个 HAL
补丁必须与 Zephyr 补丁一起应用。

## LPIT 兼容细节

S32K1 RTD 头 `S32K144_LPIT.h` 用 `TMR[]` 表示通道，字段宏带 `TMR_` 前缀；
MCUX `fsl_lpit.h/.c` 用 `CHANNEL[]` 和无前缀宏。HAL 补丁在 `fsl_lpit.h`
中按 `LPIT_TMR_COUNT` 选择布局，并在 `S32K144_device.h` 中补上
`LPIT_BASE_PTRS` 等实例别名。Zephyr `counter_mcux_lpit.c` 改用
`LPIT_CHANNEL(base, ch)`，不再直接访问 `CHANNEL[]`。

## TRGMUX 兼容细节

S32K1 头 `S32K144_TRGMUX.h` 用 `TRGMUXn[]` 和 `TRGMUX_TRGMUXn_*` 字段宏；
MCUX `fsl_trgmux.h/.c` 用 `TRGCFG[]` 和 `TRGMUX_TRGCFG_*`。HAL 补丁在
`fsl_trgmux.h` 中做名称映射，并新增 `TRGMUX_GetTriggerSource()` 读取接口；
Zephyr `mux_nxp_trgmux.c` 的 `get_state` 改用它。

## 上游计划

这些补丁是 S32K1 本地兼容层，目标是最终按上游风格提交到 Zephyr 与
`hal_nxp`。提交上游前需要补 DCO/`Assisted-by` 并运行 checkpatch；本仓库
只维护可重复应用的补丁副本。
