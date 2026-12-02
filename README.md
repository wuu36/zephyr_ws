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
│   └── hello_clocks/         # NXP S32DS "HelloClocks" demo 的 Zephyr 移植（LPIT 1s 定时）
│       ├── build.ps1
│       └── boards/s32k144_evb.overlay  # LPIT0 设备树节点
├── boards/                   # 本地板级支持（如 nxp/s32k144_evb）
├── patches/
│   └── hal_nxp-s32k1-clock-divider-fix.patch  # NXP S32K1 HAL 时钟分频表修复
├── deps/                     # west 拉取的依赖（Zephyr、HAL 等，通常不直接提交）
└── manifest/                 # west manifest
```

## 环境要求

- 已安装并可用的 Zephyr 开发环境（本仓库脚本默认通过 `C:\Users\wuu36\.zinstaller\env.ps1` 激活工具链环境；如你的环境不同，请自行调整或在运行前设置好 `west`/CMake/Ninja/Python/SDK）。
- Zephyr SDK（脚本会尝试自动探测常见位置，也可通过 `-ZephyrSdkDir` 指定）。
- west 工作区已初始化并更新依赖（`west update`）。

> 说明：`deps/`、`.west/` 等目录通常由 west 管理，不建议手动大量修改其中内容。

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

构建输出默认位于工作区根目录的 `build\<应用名>\`（例如 `build\hello_world\`、`build\s32k144_blinky\`），不会写入应用目录内。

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

## NXP S32K1 HAL 时钟分频表修复（重要）

在本仓库使用的 NXP S32K1 HAL 版本中，SCG 异步分频相关查找表存在映射问题，可能导致外设时钟上报错误，进而引发 **UART 波特率不匹配**（典型现象：配置为 115200 但实际输出约 57600）。

本仓库提供修复补丁：

- `patches/hal_nxp-s32k1-clock-divider-fix.patch`

### 何时需要打补丁

如果执行过 `west update` 导致 `deps/modules/hal/nxp` 被覆盖，或者发现串口仍出现波特率异常，请重新打补丁。

### 如何手动打补丁

在仓库根目录执行：

```powershell
cd D:\000_repo\zephyr_ws
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-clock-divider-fix.patch
```

打补丁后重新编译并烧录。

## 串口说明（S32K144 EVB）

- 默认控制台 UART：`LPUART1`（见板级 DTS 配置）
- 常用波特率：**115200 8N1**
- 若出现乱码，优先检查：
  1. 串口工具波特率是否为 115200
  2. 是否烧录了最新构建产物（`build\<应用名>\`）
  3. HAL 补丁是否已应用（见上节）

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

## 许可

各子项目/上游组件遵循其各自许可证；本仓库中新增脚本与补丁文件请以仓库实际文件头或提交说明为准。
