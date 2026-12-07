# 贡献流程

本仓库默认分支 `master` 受保护：**不允许直接 commit / push**。所有修改必须走
feature branch → Pull Request → Merge commit。

## 分支

从最新的 `master` 创建分支，命名建议：

| 前缀 | 用途 |
|---|---|
| `feat/` | 新功能、新示例 |
| `fix/` | 缺陷修复 |
| `docs/` | 文档 |
| `chore/` | 构建、脚本、仓库维护 |
| `dts/` | 设备树 / binding |

## 提交

- 使用 Conventional Commits：`feat: ...`、`fix: ...`、`docs: ...`、`dts: ...`、`chore: ...`
- 一个提交只做一件事；不要提交 `deps/`、`build/`、`.west/`。
- 不提交本机路径、串口日志、临时诊断代码。

## 本地准备

```bash
git config core.hooksPath .githooks
```

`.githooks/pre-commit` 与 `.githooks/pre-push` 会阻止在 `master` 上直接提交或
推送。首次初始化分支时如需推送 `master` 本身，可使用 `git push --no-verify`
（仅限仓库初始化）。

## Pull Request

```bash
git switch -c feat/my-change
# 修改、构建、上板验证
git add <paths>
git commit
git push -u origin feat/my-change
gh pr create --base master
```

PR 合并方式为 **Create a merge commit**，合并后删除 head branch。`master` 不再
要求线性历史，merge commit 会把分支拓扑连回主分支。GitHub 要求至少保留
squash 或 rebase 之一，仓库仍允许 squash 作为备用，但常规流程使用 merge
commit。PR 描述请写明：

- 改了什么、为什么；
- 构建结果（0 warning / 0 error）；
- 上板验证项：串口在 115200 下是否清晰、LED / 超时功能是否正常；
- 是否已在 `west update` 后重新应用 `patches/` 中的 HAL 补丁。

## 构建与烧录

每个应用目录下：

```powershell
cd applications\<应用名>
.\build.ps1 -Pristine
.\build.ps1 -Flash
```

`west update` 覆盖 `deps/` 后需要重新应用 `patches/` 中的补丁。补丁清单、
作用对象和详细说明见 [`patches/README.md`](patches/README.md)：

```powershell
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-ftm45-clock-slot-fix.patch
git -C deps\modules\hal\nxp apply patches\hal_nxp-s32k1-lpit-trgmux-layout.patch
git -C deps\zephyr apply patches\zephyr-s32k1-lpit-trgmux-compat.patch
```

## 许可证

本仓库原创的脚本、应用代码与文档采用 Apache-2.0（见 `LICENSE`）。`deps/` 下的
Zephyr、NXP HAL 等组件遵循各自许可证；`patches/` 中的补丁修改的是对应上游组件，
其许可证不变。
