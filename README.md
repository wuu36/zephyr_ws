# zephyr_ws

面向 NXP S32K144（`s32k144_evb`）的 Zephyr west 工作区示例集合，包含若干应用（`applications/`）以及配套的本地构建脚本。

## 目录结构（关键部分）

```
zephyr_ws/
├── applications/
│   ├── hello_world/          # Zephyr 官方 hello_world 示例
│   │   └── build.ps1         # 该示例的本地编译/烧录脚本
│   ├── s32k144_blinky/       # S32K144 LED 闪烁示例
│   │   └── build.ps1
│   ├── hello_clocks/         # NXP S32DS "HelloClocks" demo 的 Zephyr 移植
│   │                          #   LPIT 1s 定时（counter API），SIRC + STOP1 睡眠
│   │   ├── build.ps1
│   │   └── boards/s32k144_evb.overlay  # 启用 LPIT0，选择 SIRC/STOP1
│   ├── s32k144_ewm/          # NXP S32DS "S32K144_Project_EWM" demo 的 Zephyr 移植
│   │   ├── build.ps1
│   │   └── boards/s32k144_evb.overlay  # EWM 设备树节点，并禁用 wdog
│   └── s32k144_adc_low_power/  # NXP S32DS "adc_low_power_s32k144" demo 的 Zephyr 移植
│       ├── build.ps1
│       └── boards/s32k144_evb.overlay  # ADC0/PTC14 + LPIT0 100ms + STOP1
├── boards/                   # 本地板级支持（如 nxp/s32k144_evb）
├── dts/
│   ├── arm/nxp/s32/nxp_s32k144.dtsi   # SoC 节点（含 LPIT0）
│   └── bindings/timer/nxp,s32k1-lpit.yaml
├── patches/
│   ├── README.md                                  # 补丁说明与应用顺序
│   ├── hal_nxp-s32k1-ftm45-clock-slot-fix.patch   # HAL 时钟枚举槽位对齐修复
│   ├── hal_nxp-s32k1-lpit-trgmux-layout.patch     # LPIT/TRGMUX 寄存器布局兼容
│   └── zephyr-s32k1-lpit-trgmux-compat.patch      # counter/mux 驱动兼容
├── deps/                     # west 拉取的依赖（Zephyr、HAL 等，通常不直接提交）
└── manifest/                 # west manifest
```

## 环境要求

- 已安装并可用的 Zephyr 开发环境（本仓库脚本默认通过 `C:\Users\wuu36\.zinstaller\env.ps1` 激活工具链环境；如你的环境不同，请自行调整或在运行前设置好 `west`/CMake/Ninja/Python/SDK）。
- Zephyr SDK（脚本会尝试自动探测常见位置，也可通过 `-ZephyrSdkDir` 指定）。
- west 工作区已初始化并更新依赖（`west update`）。

> 说明：`deps/`、`.west/` 等目录通常由 west 管理，不建议手动大量修改其中内容。本仓库通过 `patches/` 修改 `deps/`，清单与应用顺序见 [`patches/README.md`](patches/README.md)。

## 构建与烧录（推荐方式）

每个应用目录下都有 `build.ps1`，在对应目录执行即可。

### 编译

```powershell
cd applications\hello_world
.\build.ps1
```

```powershell
cd applications\s32k144_blinky
.\build.ps1
```

```powershell
cd applications\hello_clocks
.\build.ps1
```

```powershell
cd applications\s32k144_ewm
.\build.ps1
```

```powershell
cd applications\s32k144_adc_low_power
.\build.ps1
```

构建输出默认位于工作区根目录的 `build\<应用名>\`（例如 `build\hello_world\`、`build\s32k144_ewm\`），不会写入应用目录内。

> `s32k144_adc_low_power` 直接操作 ADC 寄存器（MCUX ADC12 驱动与 S32K1 RTD 头不兼容），详见该应用目录下的 `README.rst`。

常用参数：

- `-Board <board>`：指定板子（默认 `s32k144_evb`）
- `-Clean` / `-Pristine`：清理后重新配置/构建（两者等价）
- `-ExtraArgs <...>`：透传给 `west build` 的额外参数

示例：

```powershell
.\build.ps1 -Pristine
.\build.ps1 -ExtraArgs '--', '-DCONFIG_LOG=y'
```

### 烧录

编译完成后可直接烧录：

```powershell
.\build.ps1 -Flash
```

或手动：

```powershell
west flash -d ..\..\build\<应用名>
```

> 提示：如果你曾使用 IDE/其他工具烧录到其他输出目录，注意不要混淆固件来源。优先使用本脚本生成的 `build\<应用名>\` 目录下的镜像。

## NXP S32K1 HAL 时钟频率表对齐修复（重要）

本工作区的 S32K144 SoC 支持来自本地 HAL fork 的提交（`0acf4f3b9`）。下面的
时钟槽位修复不在该提交里，而是 `patches/` 中打在工作树上的补丁，`west update`
后需要重新 apply。S32K144 的
`Clock_Ip_Cfg_Defines.h` 对不存在的外设（`FTM4/5_EXT`、`FTM4/5`）只保留了编号
而注释掉了宏，但 HAL 的 `FreqTable[]`、`Clock_Ip_au8ClockFeatures[]` 等表都是
按枚举值下标的紧凑数组，导致从枚举值 47 开始整体错位 4 位：

- `Clock_Ip_GetClockFrequency(LPUART1_CLK = 78)` 实际落到 `PDB0_CLK` 的
  getter，返回 BUS 80 MHz；而 LPUART1 实际是 SPLLDIV2 = 40 MHz。
- LPUART 驱动按 80 MHz 计算 SBR，硬件实际 40 MHz，于是配置 115200 时串口
  实际只有 57600（乱码）。
- `clock_control_on(LPUART1_CLK)` / `Clock_Ip_EnableModuleClock()` 也会访问
  错位的 `au8ClockFeatures` 行（78 → PDB0 的 PCC[54]，59 → FLEXCAN1 的
  PCC[37]）。目前 UART/EWM 能用是因为启动 gate 配置恰好已经把它们的 PCC
  打开了，不能依赖。

本仓库提供修复补丁：

- `patches/hal_nxp-s32k1-ftm45-clock-slot-fix.patch`

补丁恢复被注释掉的 4 个 `CLOCK_IP_HAS_FTM4/5*_CLK` 宏（编号 47/48/69/70 本来
就为它们保留），使所有按枚举值下标的表自动对齐。由于 S32K144 的
`SIM.FTMOPT0` 没有 FTM4/5 的 CLKSEL 字段，补丁同时让两个
`get_FTM4/5_EXT_CLK_Frequency()` 在 S32K144 下直接返回 0。修复后
`clock_control_get_rate(LPUART1_CLK)` 返回 40 MHz，115200 串口正常，
`clock_control_on()` 也落到正确的 PCC 槽位。

> 旧的 `patches/hal_nxp-s32k1-clock-divider-fix.patch` 是错误修复：它把
> SCG 分频编程表改成了 `log2(divider)`，导致逻辑 /1 被写成硬件 0（关闭
> SIRCDIV）。该补丁已删除，不要恢复。

### 何时需要打补丁

如果执行过 `west update` 导致 `deps/` 被覆盖，请重新打补丁：

```powershell
# 在仓库根目录执行
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-ftm45-clock-slot-fix.patch
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-lpit-trgmux-layout.patch
git -C deps\zephyr apply patches\zephyr-s32k1-lpit-trgmux-compat.patch
```

打补丁后重新编译并烧录。

### S32K1 LPIT / TRGMUX 兼容补丁

`hello_clocks` 通过 Zephyr `counter_mcux_lpit` 驱动使用 LPIT0。S32K1 RTD
头用 `TMR[]`/`TRGMUXn[]`，而 MCUX 驱动用 `CHANNEL[]`/`TRGCFG[]`，两者不
兼容。`patches/` 提供两个补丁：

- `hal_nxp-s32k1-lpit-trgmux-layout.patch`：HAL 层寄存器布局兼容；
- `zephyr-s32k1-lpit-trgmux-compat.patch`：Zephyr counter/mux 驱动兼容。

`hello_clocks` 的构建需要同时应用这两个补丁和上面的时钟槽位补丁。详细
说明和应用顺序见 [`patches/README.md`](patches/README.md)。

TRGMUX 节点 `trgmux0` 已在 SoC dtsi 中声明（默认 `disabled`），供后续
ADC 触发迁移使用；`s32k144_adc_low_power` 的应用改造留待 Phase 3。

## 串口说明（S32K144 EVB）

- 默认控制台 UART：`LPUART1`（见板级 DTS 配置）
- 常用波特率：**115200 8N1**
- 若出现乱码，优先检查：
  1. 串口工具波特率是否为 115200
  2. 是否烧录了最新构建产物（`build\<应用名>\`）
  3. HAL 频率表补丁是否已应用（见上节）

## 常见问题

### 1) `west` 找不到

请先激活你的 Zephyr 工具链环境（例如运行环境脚本），确保 `west` 在 `PATH` 中。

### 2) 找不到 Zephyr SDK

可通过参数指定：

```powershell
.\build.ps1 -ZephyrSdkDir D:\path\to\zephyr-sdk-xxx
```

或设置环境变量 `ZEPHYR_SDK_INSTALL_DIR`。

### 3) 烧录失败

- 确认开发板连接正常（J-Link/调试器驱动可用）
- 确认使用的是本脚本生成的构建目录对应固件
- 如需清理后重建，尝试 `.\build.ps1 -Pristine` 后再 `.\build.ps1 -Flash`

## 贡献

`master` 分支受保护，不接受直接 `commit` / `push`。请从 feature branch 发起 Pull
Request，并使用 Merge commit 合并；详细流程见 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 许可

本仓库原创的脚本、应用代码与文档采用 Apache-2.0（见 [LICENSE](LICENSE)）。
`deps/` 下的 Zephyr、NXP HAL 等上游组件遵循各自许可证；`patches/` 中的补丁修改
的是对应上游组件，其许可证不变。
