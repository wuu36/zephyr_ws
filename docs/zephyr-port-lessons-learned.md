# Zephyr 移植经验教训：契约、债务与整改

日期：2026-12-06
范围：`applications/hello_clocks`、`applications/s32k144_ewm`、
`applications/s32k144_adc_low_power`，以及未提交的 FTM 探针。

## 1. 背景

本仓库的目标是把 NXP S32DS 的裸机示例移植到 Zephyr，并为 S32K144 EVB
建立可复用的 Zephyr 支持。已完成 LPIT、EWM、ADC low-power 等示例的行为
移植，但在复核时发现：**应用代码里存在大量直接寄存器访问**（ADC、LPUART、
LPIT、SIM/TRGMUX、SCG/PCC、SMC/WFI、PORTA PCR 等）。

这不是代码风格问题，而是架构定位问题：当前部分应用实际上是
“裸机示例 + Zephyr 构建/调度”，不是 Zephyr 驱动模型下的移植。

## 2. 结论

- `hello_world`、`s32k144_blinky` 基本符合 Zephyr 契约。
- `s32k144_ewm` 使用了 watchdog 驱动，但仍有直接 PCR/PCC 操作。
- `hello_clocks` 和 `s32k144_adc_low_power` 不符合 Zephyr 契约。
- `nxp,s32k1-lpit` 只有 binding，没有 driver；devicetree 被当作寄存器
  地址表使用。
- 未提交的 FTM 探针没有直接寄存器，但在整改计划批准前不应继续。

两种目标必须区分：

1. **学习/验证外设**：直接寄存器是合理的，但它是 *bare-metal reference*，
   不是 Zephyr port。
2. **可复用的 Zephyr 平台**：驱动才是产品，示例只是验收用例；应用不得
   直接操作寄存器。

当前仓库处在两者之间，这是所有混乱的根源。

## 3. 为什么要 Zephyr

Zephyr 的价值不只是 RTOS 和构建系统，而是：

- devicetree + driver + subsystem 的硬件抽象；
- 换 board/SoC 不改应用；
- clock、pinctrl、PM、IRQ 的统一管理；
- 驱动复用、错误处理、资源仲裁；
- 可测试（twister、native_sim、emul）；
- 可上游、可长期维护。

如果应用直接写寄存器，Zephyr 就无法提供这些保证：应用被锁死在一块板子/
一颗 SoC 上，PM 和 clock 策略无法统一，驱动无法复用/测试/上游，最终只剩下
调度器和构建系统。

## 4. Zephyr 的契约

以下是本仓库后续评审的硬标准：

1. 硬件由 devicetree 描述：binding、board/SoC dtsi、overlay。
2. 寄存器只属于 driver；应用只调用子系统 API（gpio、uart、adc、pwm、
   counter、watchdog、clock_control、pinctrl、pm）。
3. Kconfig 选择驱动/功能；`prj.conf` 不用来关闭子系统再手写硬件。
4. HAL/RTD 是驱动内部实现；应用不 include `S32K144.h`，不访问 `IP_*`。
5. clock/pinctrl/PM/IRQ 由框架管理；driver 实现 PM hooks。
6. 例外只允许在 SoC/board 初始化、极早期启动或 driver 内部。
7. out-of-tree driver 可以，但必须是正式 driver（binding/Kconfig/API/PM）。
8. 可测试、可上游、可维护是契约的一部分，不只是“能跑”。

## 5. 审计摘要

| 应用 | 直接访问 | 应有的 owner | 性质 |
|---|---|---|---|
| `hello_clocks` | LPIT、SCG/SIRC、PCC、SMC、SCB/WFI、IRQ | counter driver、clock_control、PM、IRQ framework | 缺 LPIT/PM 驱动 + 应用绕过 |
| `s32k144_ewm` | PORTA PCR、PCC、EWM 寄存器读 | pinctrl、clock_control、watchdog driver | 多为可避免的绕过（pinctrl 宏存在） |
| `s32k144_adc_low_power` | ADC、SIM/ADCOPT、TRGMUX、SCG/PCC、LPUART BAUD、SMC/WFI | ADC driver、trigger mux、clock_control、UART driver、PM | 驱动缺口 + 大量应用绕过 |
| `hello_world` / `s32k144_blinky` | 无直接寄存器 | — | 基本合规 |
| `nxp,s32k1-lpit` binding | 只有 binding，无 driver | counter driver | DT 被当成数据表 |

## 6. 真实缺口 vs 错误取舍

### 真实 Zephyr/MCUX 缺口

1. `counter_mcux_lpit.c` 使用 `CHANNEL[]`，S32K1 RTD 头使用 `TMR[]`。
2. `adc_mcux_adc12.c` 使用 `ADC_Type.CV1/CV2`，S32K1 使用 `CV[]`；且没有
   S32K1 的硬件触发、硬件比较、内部通道和时钟集成。
3. `mux_nxp_trgmux.c` 使用 `TRGCFG[]` + `fsl_trgmux.h`，S32K1 使用
   `TRGMUXn[]` + `SELn`；存在驱动但布局不兼容。
4. S32K1 没有 Zephyr PM/STOP1 支持（无 SoC PM hooks）。
5. `clock_control_nxp_s32` 只有 on/off/get_rate，没有 set_source/set_rate；
   DT 没有 S32K1 的 ADC/LPIT/LPUART 时钟源策略。
6. LPUART 驱动没有运行时切换时钟源的路径。
7. FTM capture：`pwm_mcux_ftm` 有 dual-edge capture，`pwm_capture()` 可能
   适配 S32DS 的 signal measurement；需要验证，不能直接假定必须写寄存器。

### 错误的取舍（不是缺口）

- EWM：`EWM_OUT_b_PTA2` pinctrl 宏已经存在，却直接写 PORTA PCR。
- LPUART：为了 STOP1 后串口可用，直接改 PCC/BAUD；应在 clock/DT/UART
  driver 层解决。
- LPIT/ADC/TRGMUX：把“demo 能跑”当验收，直接写寄存器，并用自定义 binding
  为这种做法背书。
- STOP1：在应用里手写 SMC/WFI，没有 PM 契约。
- 诊断读：直接读私有寄存器，应该走 getter/DT 值。
- 过程：没有 ownership/gap 矩阵；把 0 warning + 硬件现象当成架构正确。

## 7. 根因

- **技术**：S32K1 上游驱动不完整、HAL/RTD 头不兼容，是客观事实。
- **决策**：正确的响应应是修驱动/写正式 driver，而不是在应用里绕过。
- **流程**：没有 ADR、契约、验收标准和 lint；新模块没有明确 scope。
- **监管**：验收标准一度以“能编译、能上板、行为像 demo”为主；在 ADC
  驱动不兼容时选择了应用内直接寄存器方案，并批准了 LPUART/SIM/TRGMUX/
  SMC 的直接操作；还在文档/PR 中把它描述为 Zephyr port。
- **实现**：识别了驱动不兼容，但按监管方向执行，没有坚持 driver-first，
  也没有在动手前做 gap/ownership 矩阵。

## 8. 经验教训

### 技术

1. 驱动缺口不能由应用绕过；应在 driver/DT/clock/PM 层解决。
2. HAL/RTD 头不兼容是驱动问题，不能变成应用直接寄存器。
3. devicetree 不是寄存器地址表；没有 driver 的 binding 只是债务。
4. 自定义 binding + 应用直接寄存器是把债务制度化。
5. PM/clock/pinctrl 必须走框架；诊断读也要走 API。
6. “能跑”不等于“移植完成”；行为验收必须叠加架构验收。

### 流程

1. 动手前先做 ownership/gap 矩阵：每个外设谁负责、缺口是什么、先修哪个驱动。
2. 定义 Definition of Done（见第 10 节），并写进 PR 模板。
3. 加 lint：应用目录禁止 `S32K144.h`、`IP_*`、`PCCn`、`PCR`、`SCB`、
   `__WFI`、`IRQ_CONNECT`。
4. 新模块必须先有设计/驱动方案并经用户批准；不能把“不要等指令”理解为
   “可以自己选新模块”。
5. 评审要看架构，不只看构建和硬件现象。
6. 区分 bare-metal reference 与 Zephyr-native app，分目录、分文档、分验收。

## 9. 整改计划

### Phase 0：冻结与定义（不碰硬件）
- 写契约/债务文档（本文档）。
- 加 lint 规则。
- 分类现有应用：Zephyr-native vs bare-metal reference。

### Phase 1：低风险契约修复
- EWM：使用 `EWM_OUT_b_PTA2` pinctrl；PORTA gate 走 clock_control。
- LPUART：启动时通过 DT `assigned-clocks`/clock 策略配置到 SIRC_DIV2；
  删除应用里的 PCC/BAUD 直写；UART driver 自己计算 BAUD。
- 去掉应用里的私有寄存器诊断读。

### Phase 2：小驱动修复
- `counter_mcux_lpit` 支持 S32K1 `TMR[]`（或本地正式 counter driver）。
- `mux_nxp_trgmux` 支持 S32K1 `TRGMUXn[]`/`SELn`（或本地正式 mux driver）。
- `hello_clocks` 改用 counter API；ADC trigger 走 mux/DT。

### Phase 3：ADC 驱动
- 修 `adc_mcux_adc12` 的 CV 兼容 + S32K1 时钟/触发/比较；或写本地正式
  `adc_s32k1` driver。
- 应用改用 `adc_read`/`adc_sequence`；Vref 校准作为 driver 扩展/DT 属性。
- 删除 `CONFIG_ADC=n`、`IP_SIM->ADCOPT`、ADC 寄存器直写。

### Phase 4：PM（最大工程）
- 方案 A：实现 S32K1 SoC PM（PM states、clock/driver PM actions）。
- 方案 B：先做最小 out-of-tree `nxp,s32k1-smc` PM shim 覆盖 STOP1，并明确
  限制。
- 应用改用 PM API；删除 SMC/SCB/WFI。

### Phase 5：FTM（需用户批准）
- 驱动优先：`pwm_mcux_ftm` + `pwm_capture()`。
- 不直接写 FTM 寄存器；先验证 `pwm_capture()` 语义。

### Phase 6：门禁与上游
- CI lint + PR 模板 “Zephyr 契约” checklist。
- HAL/driver 补丁尽量上游；本地补丁最小化、文档化。
- 新模块必须先有设计/驱动方案并获批准。

## 10. Definition of Done（Zephyr-compliant app）

- `applications/*/src` 中不出现 `S32K144.h`、`IP_*`、`PCCn`、`PCR`、
  `SMC`、`SCB`、寄存器基地址。
- 所有硬件通过 devicetree + driver；clock/pinctrl/PM 由框架管理。
- 每个外设有 driver + binding/Kconfig；行为与 S32DS demo 对齐并上板验证。
- 构建 0 warning/0 error；硬件验收记录在 README。
- CI lint 生效；README 记录驱动依赖/限制。
- 新的本地 driver/HAL 补丁有文档和上游计划。

## 11. 待决策

1. 目标是可复用的 Zephyr 平台（推荐）、学习用 bare-metal 参考，还是混合？
2. 是否批准 Phase 0 先落地（文档 + lint，不改硬件代码）。
3. 现有直接寄存器应用：原地重构，还是标记为 bare-metal reference、
   另起 Zephyr-native 版本。
4. FTM 暂缓，等整改计划批准后再按 driver-first 做。

## 12. 当前状态

- ADC 的 Stage 1–4（PR #2/#4/#5）已合并。
- FTM 探针未提交：分支 `feat/s32k144-ftm-measure`，只有未跟踪的
  `applications/ftm_signal_measurement/`；没有 commit/push/PR，没有烧录。
- 整改计划批准前，不再启动新模块、不再改代码。
