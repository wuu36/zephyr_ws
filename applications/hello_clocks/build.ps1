#Requires -Version 5.1
<#
.SYNOPSIS
    编译当前这个 Zephyr 示例工程（在本目录下运行即可）。

.DESCRIPTION
    在示例工程目录（applications\<示例名>\）下执行：

        .\build.ps1

    脚本会自动：
      1. 向上查找到 west 工作区根目录（含 .west 的目录）
      2. 加载 Zephyr Workbench 的宿主工具环境（cmake/ninja/dtc/gperf/python/west）
      3. 设置 ZEPHYR_BASE、BOARD_ROOT、DTS_ROOT、ZEPHYR_SDK_INSTALL_DIR 等环境变量
      4. 调用 west build，输出统一放在 <工作区根>\build\<示例名>\

    编译产物不会写进示例工程目录。

.EXAMPLE
    .\build.ps1
        编译当前工程，输出到 <工作区根>\build\<示例名>\

.EXAMPLE
    .\build.ps1 -Clean
        清空构建目录后重新编译（-Pristine 是它的别名，效果相同）

.EXAMPLE
    .\build.ps1 -Board s32k148_evb
        临时换一块板子编译

.EXAMPLE
    .\build.ps1 -Flash
        编译后直接用 west flash 烧录到板子（用本脚本自己的 build 目录，
        避免 VS Code 烧录按钮刷到 applications\<示例>\build\<配置> 下的旧固件）

.EXAMPLE
    .\build.ps1 -ExtraArgs '--','-DCONFIG_BUILD_OUTPUT_HEX=1'
        额外参数原样追加到 west build 命令行（传给 cmake 的参数放在 '--' 之后）
#>
[CmdletBinding()]
param(
    # 目标板，默认 s32k144_evb
    [string]$Board = 's32k144_evb',

    # 清空构建目录后重新编译（等价于 west build --pristine=always）
    [Alias('Pristine')]
    [switch]$Clean,

    # 编译成功后直接烧录到板子（west flash -d <build 目录>）
    [switch]$Flash,

    # 显式指定 Zephyr SDK 目录（默认自动查找）
    [string]$ZephyrSdkDir,

    # 追加到 west build 命令行的额外参数
    [string[]]$ExtraArgs = @()
)

$ErrorActionPreference = 'Stop'

$AppDir  = $PSScriptRoot
$AppName = Split-Path $AppDir -Leaf

function Write-Step([string]$Msg) { Write-Host "[build] $Msg" -ForegroundColor Cyan }
function Write-Ok([string]$Msg)   { Write-Host "[build] $Msg" -ForegroundColor Green }
function Fail([string]$Msg) {
    Write-Host "[build] 错误: $Msg" -ForegroundColor Red
    exit 1
}

# ---------------------------------------------------------------------------
# 1. 找到 west 工作区根目录（含 .west 的目录）
# ---------------------------------------------------------------------------
function Get-WorkspaceRoot([string]$StartDir) {
    $dir = $StartDir
    while ($dir) {
        if (Test-Path (Join-Path $dir '.west')) { return $dir }
        $parent = Split-Path $dir -Parent
        if ($parent -eq $dir) { return $null }
        $dir = $parent
    }
    return $null
}

# ---------------------------------------------------------------------------
# 2. 加载宿主工具环境（Zephyr Workbench / zinstaller 提供的 west、cmake 等）
# ---------------------------------------------------------------------------
function Initialize-HostEnv {
    $zinstaller = Join-Path $env:USERPROFILE '.zinstaller'
    $envScript = Join-Path $zinstaller 'env.ps1'
    $venvWest  = Join-Path $zinstaller '.venv\Scripts\west.exe'

    if (-not (Get-Command west -ErrorAction SilentlyContinue)) {
        if (Test-Path $envScript) {
            Write-Step "加载宿主工具环境: $envScript"
            . $envScript
        }
        elseif (Test-Path $venvWest) {
            $env:Path = "$(Join-Path $zinstaller '.venv\Scripts');$env:Path"
        }
    }

    if (-not (Get-Command west -ErrorAction SilentlyContinue)) {
        Fail "找不到 west。请先安装 Zephyr Workbench 宿主工具（或手动把 west 所在目录加入 PATH）。"
    }
}

# ---------------------------------------------------------------------------
# 3. 设置 Zephyr 构建所需的环境变量
# ---------------------------------------------------------------------------
function Set-ZephyrEnv([string]$Root) {
    # Zephyr 源码位置（west manifest 中的 zephyr 项目）
    $zephyrBase = Join-Path $Root 'deps\zephyr'
    if (-not (Test-Path (Join-Path $zephyrBase 'CMakeLists.txt'))) {
        Fail "找不到 Zephyr 源码: $zephyrBase （工作区可能还没执行 west update）"
    }
    $env:ZEPHYR_BASE = $zephyrBase

    # 工作区根目录下的 boards\ 、dts\ （自定义板子 s32k144_evb 就在这里）
    foreach ($name in @('BOARD_ROOT', 'DTS_ROOT')) {
        $cur = [Environment]::GetEnvironmentVariable($name)
        $parts = @()
        if ($cur) { $parts = $cur -split ';' | Where-Object { $_ } }
        $exists = $parts | Where-Object { $_.TrimEnd('\') -ieq $Root }
        if (-not $exists) {
            $parts = @($Root) + $parts
            [Environment]::SetEnvironmentVariable($name, ($parts -join ';'))
        }
    }

    # Zephyr SDK：优先 -ZephyrSdkDir / 已有环境变量，否则在工作区同级目录下自动查找
    if ($ZephyrSdkDir) {
        if (-not (Test-Path $ZephyrSdkDir)) { Fail "指定的 SDK 目录不存在: $ZephyrSdkDir" }
        $env:ZEPHYR_SDK_INSTALL_DIR = (Resolve-Path $ZephyrSdkDir).Path
    }
    if (-not $env:ZEPHYR_SDK_INSTALL_DIR -or -not (Test-Path $env:ZEPHYR_SDK_INSTALL_DIR)) {
        $patterns = @(
            (Join-Path (Split-Path $Root -Parent) 'zephyr-sdk*'),
            (Join-Path $Root 'zephyr-sdk*'),
            (Join-Path $env:USERPROFILE 'zephyr-sdk*')
        )
        foreach ($pat in $patterns) {
            $hit = Get-Item $pat -ErrorAction SilentlyContinue |
                   Where-Object { $_.PSIsContainer -and (Test-Path (Join-Path $_.FullName 'cmake')) } |
                   Sort-Object LastWriteTime -Descending |
                   Select-Object -First 1
            if ($hit) {
                $env:ZEPHYR_SDK_INSTALL_DIR = $hit.FullName
                break
            }
        }
    }
    if (-not $env:ZEPHYR_SDK_INSTALL_DIR -or -not (Test-Path $env:ZEPHYR_SDK_INSTALL_DIR)) {
        Fail "找不到 Zephyr SDK，请用 -ZephyrSdkDir 指定，或设置环境变量 ZEPHYR_SDK_INSTALL_DIR。"
    }

    if (-not $env:ZEPHYR_TOOLCHAIN_VARIANT) { $env:ZEPHYR_TOOLCHAIN_VARIANT = 'zephyr' }

    Write-Step "工程                   = $AppName"
    Write-Step "ZEPHYR_BASE            = $env:ZEPHYR_BASE"
    Write-Step "BOARD_ROOT             = $([Environment]::GetEnvironmentVariable('BOARD_ROOT'))"
    Write-Step "ZEPHYR_SDK_INSTALL_DIR = $env:ZEPHYR_SDK_INSTALL_DIR"
}

# ============================= 主流程 =======================================
if (-not (Test-Path (Join-Path $AppDir 'CMakeLists.txt'))) {
    Fail "$AppDir 不是一个 Zephyr 工程目录（缺少 CMakeLists.txt）"
}

$Root = Get-WorkspaceRoot $AppDir
if (-not $Root) {
    Fail "从 $AppDir 向上没有找到 west 工作区根目录（含 .west）。"
}
$BuildRoot = Join-Path $Root 'build'
$BuildDir  = Join-Path $BuildRoot $AppName

Initialize-HostEnv
Set-ZephyrEnv $Root

# ---- 编译 ----
$pristine = if ($Clean) { '--pristine=always' } else { '--pristine=auto' }

Write-Step "west build -b $Board -d $BuildDir  <-  $AppDir"
$sw = [System.Diagnostics.Stopwatch]::StartNew()

Push-Location $Root
try {
    & west build -b $Board -d $BuildDir $pristine $AppDir @ExtraArgs
    if ($LASTEXITCODE -ne 0) {
        Fail "编译失败: $AppName (west build 退出码 $LASTEXITCODE)"
    }
}
finally {
    Pop-Location
}
$sw.Stop()

$elf = Join-Path $BuildDir 'zephyr\zephyr.elf'
$bin = Join-Path $BuildDir 'zephyr\zephyr.bin'
$hex = Join-Path $BuildDir 'zephyr\zephyr.hex'

Write-Ok ("编译成功: {0}  (用时 {1:N1}s)" -f $AppName, $sw.Elapsed.TotalSeconds)
Write-Host "  build 目录 : $BuildDir"
foreach ($f in @($elf, $bin, $hex)) {
    if (Test-Path $f) {
        $kb = (Get-Item $f).Length / 1KB
        Write-Host ("  产物       : {0}  ({1:N1} KB)" -f $f, $kb)
    }
}
Write-Host "  烧录       : .\build.ps1 -Flash   或   west flash -d `"$BuildDir`"" -ForegroundColor DarkGray

if ($Flash) {
    Write-Step "west flash -d $BuildDir"
    Push-Location $Root
    try {
        & west flash -d $BuildDir
        if ($LASTEXITCODE -ne 0) {
            Fail "烧录失败: $AppName (west flash 退出码 $LASTEXITCODE)"
        }
    }
    finally {
        Pop-Location
    }
    Write-Ok "烧录完成: $AppName"
}
