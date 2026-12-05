## 变更内容

<!-- 改了什么、为什么；关联的 issue（如有） -->

## 构建与验证

- 构建：`.\build.ps1 -Pristine`（0 warning / 0 error）
- HAL 补丁：已在 `west update` 后重新应用 `patches/hal_nxp-s32k1-ftm45-clock-slot-fix.patch`
- 上板验证：
  - [ ] `hello_world`：115200 串口清晰
  - [ ] `s32k144_blinky`：LED 正常翻转
  - [ ] `hello_clocks`：LPIT 1s、STOP1 唤醒
  - [ ] `s32k144_ewm`：IRQ 22 / EWM_OUT_b 断言

## 备注

<!-- 未验证的内容、已知限制、后续工作 -->
