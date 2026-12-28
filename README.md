# Starlight Linux

在 Linux 终端里预览软件安装计划、部署可恢复的个人配置，或把环境清单带到另一台机器。`1.0.0` 是稳定版。先安装命令行程序，再决定是否改动环境。

| 要做什么 | 从哪里开始 |
| --- | --- |
| 首次安装、升级或回退命令行程序 | [离线安装与升级](#离线安装与升级) |
| 部署 Niri + DMS 桌面 | [Niri 与 DMS](#niri-与-dms) |
| 给软件目录添加一项 | [编写本地插件](#编写本地插件) |
| 在另一台机器上复现环境 | [跨机迁移](#跨机迁移) · [版本兼容与迁移规则](docs/compatibility.md) |
| 撤销部署、排查安装失败 | [恢复与排错](#恢复与排错) |
| 判断平台是否经过验证 | [兼容矩阵与发布条件](#兼容矩阵与发布条件) |

## 离线安装与升级

需要 Linux AMD64 或 ARM64、Bash、GNU 核心工具和 `cmp`。以普通用户操作。准备可信的 `install.sh` 和同一批次的 `dist/`，其中至少要有本机对应的 `starlight-linux-amd64` 或 `starlight-linux-arm64`。若自行运行 `bash tools/release.sh` 生成候选包，使用该次生成的 `dist/install.sh` 作为下文的安装器，仓库根目录的脚本不会自动更新。

```bash
bash install.sh --from-dir dist
sl=${XDG_BIN_HOME:-"$HOME/.local/bin"}/starlight
"$sl" --version
"$sl" system
"$sl" plan git
```

安装器离线校验 SHA-256 和版本，只安装 `starlight`，不改启动文件、不部署配置。目标已是相同内容的可执行普通文件时，重复安装不改动它；内容不同、不可执行、目录或符号链接（含断链）都会保留并报错。`XDG_BIN_HOME` 必须是绝对路径。

下文用 `starlight` 表示上面的 `"$sl"`。若命令目录不在 `PATH`，继续用完整路径。真实终端里运行 `starlight --dry-run` 可预览向导；`starlight download yazi -o ./yazi-preview` 仅把内嵌配置提取到新目录，不启用它。安装软件或缺失依赖仍可能需要联网和 `sudo`。

**从旧版升级。** 先停下相关任务，用 `starlight system` 确认路径。另存个人配置、链接指向的实际文件、插件及 Starlight 的数据和状态目录到独立备份介质。环境清单和配置快照都不能替代这份备份。

仅当现有文件是你直接安装的旧版 CLI 时，在 Bash 中执行下面的步骤。新版先装到同一文件系统的私有目录，检查通过后才备份旧程序。**记下打印的回退命令**，确认目标路径无误再同意替换；包管理器或符号链接管理的命令应由原管理工具升级。

```bash
(
  set -eu
  bin=${XDG_BIN_HOME:-"$HOME/.local/bin"}
  old=$bin/starlight
  [[ -f $old && -x $old && ! -L $old ]] || exit 1
  stage=$(mktemp -d "$bin/.starlight-upgrade.XXXXXXXX")
  XDG_BIN_HOME="$stage" bash install.sh --from-dir dist
  [[ $("$stage/starlight" --version) == 'starlight 1.0.0' ]]
  "$stage/starlight" plan git
  cp -p -- "$old" "$stage/previous"
  printf '回退命令：mv -iT -- %q %q\n' "$stage/previous" "$old"
  mv -iT -- "$stage/starlight" "$old"
  "$old" --version
)
```

保留暂存目录。需要回退时，停止新版任务，执行打印的命令并核对 `starlight --version`。这只换回旧程序，不撤销配置和软件变更。

## Niri 与 DMS

用普通用户预览 Niri 和 [Dux Modular Shell（DMS）](https://duxlabs.dev/docs/dms/installation) 的依赖、配置和登录入口。`--with-deps` 只从已配置的软件源安装可用依赖，不会自动启用第三方仓库。

```bash
starlight desktop --list
starlight desktop niri --dms --with-deps --dry-run
```

**Fedora（使用 DNF 的非原子版本）**：若缓存中缺少 `dms` 或截图工具 `satty`，先核对 [duxlabs/dms](https://copr.fedorainfracloud.org/coprs/duxlabs/dms/) 和 [mineiro/hyprland](https://copr.fedorainfracloud.org/coprs/mineiro/hyprland/) 是否支持本机版本和架构。仅在信任对应维护者后启用所需的 COPR。以下示例将后者限定为只提供 Satty；最后一条用普通用户刷新预览所读的缓存。

```bash
sudo dnf copr enable duxlabs/dms
sudo dnf copr enable mineiro/hyprland
sudo dnf config-manager setopt copr:copr.fedorainfracloud.org:mineiro:hyprland.includepkgs=satty
dnf makecache --refresh
```

若使用已发布的 `1.0.0`，该版本还没有这两个 DNF 映射，请先执行 `sudo dnf install dms satty`。重新预览，解决阻塞项并备份已有的 `~/.config/niri/config.kdl` 后再部署：

```bash
starlight desktop niri --dms --with-deps
niri validate
```

通过校验后保存工作，注销并在登录界面选择 **Niri**。Starlight 会配置 DMS 自启动，不会自动注销或切换默认桌面。按 `Mod+F1` 查看快捷键，`Mod+Enter` 打开终端。要撤销配置，按[恢复与排错](#恢复与排错)核对并恢复部署批次；这不会卸载软件或移除 COPR。

## 编写本地插件

一个插件用一个 UTF-8 TOML 文件描述系统软件包，不执行自定义安装脚本。在新目录中把下面的示例保存为 `tree.toml`，或用 `starlight plugin new tree` 生成模板后编辑。`homepage` 是项目元数据，注册时无需访问它。

```toml
spec = 1
id = "tree"
name = "Tree"
description = "以树形结构展示目录和文件"
homepage = "https://gitlab.com/OldManProgrammer/unix-tree"
```

包名 `package` 和命令名 `binary` 默认都取 `id`。用 `starlight plugin spec` 查看依赖和各发行版包名的写法。先只读校验，再注册到 `starlight plugin dir` 显示的用户目录：

```bash
starlight plugin check tree.toml
starlight plugin add tree.toml
starlight plugin info tree
starlight install tree --dry-run
```

注册不安装软件。`starlight plugin disable tree` 保留定义并停用，`starlight plugin remove tree` 只移除本地定义，两者都不卸载软件。

## 跨机迁移

源机可先用 `starlight scan` 只读盘点。在新目录中导出所需项目，确认后将 `env.toml` 和 `env.toml.lock` 一起复制到目标机。清单记录软件、内置配置和脚本的 ID 及部署选项，不复制本机改动、凭据、插件文件或安装包。自定义插件需在目标机另行校验并注册。

```bash
starlight export-env --packages bash --configs vim,btop --scripts timer -o env.toml --lock env.toml.lock
```

目标机按目的**选择一种**预览方式：

| 目的 | 命令与约束 |
| --- | --- |
| 严格复现 | `starlight import-env env.toml --locked --dry-run` 读取相邻的 `env.toml.lock`。核对清单、程序版本和资源摘要；含软件时还核对发行版、架构、索引、来源和版本。不匹配就停止。自定义锁路径用 `--lock 路径`。 |
| 适配不同平台或修改清单 | `starlight import-env env.toml --dry-run` 按目标机重新解析，即使旁边有锁文件也不会自动使用。若只需这种方式，导出时可省略 `--lock env.toml.lock`。 |

检查“已有、待安装 / 部署、冲突、不支持”后，保留选定模式，去掉 `--dry-run` 并在终端确认。默认遇到冲突停止；先用 `starlight config diff vim` 比较，确需备份后覆盖配置或脚本时，加 `--backup-conflicts` 重新预览。已满足清单时重复导入不再部署。锁文件不提供离线软件源。

## 恢复与排错

- **撤销一次配置或脚本部署**：`starlight backups` 列出可恢复批次。用 `starlight restore latest --dry-run` 核对最近批次的编号，再用 `starlight restore 编号` 确认恢复。原来不存在的目标会移走。先另存部署后的个人修改；恢复不会卸载系统包。
- **只取回部分配置**：在改动前用 `starlight snapshot create --dry-run` 查看范围，再用 `starlight snapshot create` 保存受管配置。用 `starlight snapshot list` 选编号，`starlight snapshot diff 编号` 对比现状，`starlight snapshot restore 编号 --software btop --dry-run` 预览，确认后去掉 `--dry-run`。快照不是系统还原点。
- **安装器拒绝文件**：摘要或版本错误时，重新取得同批可信安装器和产物，不要改摘要绕过检查。提示保留已有文件时，按上面的升级流程处理。
- **命令找不到或锁校验失败**：用 `starlight doctor bash` 排查命令遮蔽和失效链接；核对两端版本、软件源缓存和索引。锁校验需要 `/usr/bin/sha256sum`。不要把取消锁定当作严格复现。
- **插件无效**：运行 `starlight plugin doctor` 定位文件、重名或依赖环；用 `starlight plugin dir` 确认实际加载目录。
- **安装中断**：先用 `starlight task list` 和 `starlight task log 任务号` 查原因。有任务记录时，暂停或中断用 `starlight task resume 任务号 --dry-run`，失败项及受影响依赖用 `starlight task retry 任务号 --dry-run`。处理原因后去掉 `--dry-run` 并确认。已完成的安装不会因取消而自动撤销。

## 兼容矩阵与发布条件

`1.0.0` 在下列 AMD64 系统的独立、断网根文件系统中实测。每次安装使用真实包管理器和本地 `sl-ci-timer` 包，核对原生数据库、执行结果和第二次安装无变化。结果不涵盖所有上游包或完整桌面环境。

| 发行版 | 计划解析 | 实际安装与重复执行 | 跨系统配置锁 |
| --- | --- | --- | --- |
| Arch Linux（2026.12.01） | 通过 | pacman 通过 | 导出源 |
| Debian 13 | 通过 | APT 通过 | 导入、重放、恢复通过 |
| Ubuntu 24.04.5 | 通过 | APT 通过 | 导入、重放、恢复通过 |
| Ubuntu 26.04.1 | 通过 | APT 通过 | 导入、重放、恢复通过 |
| Fedora 44 | 通过 | DNF 通过 | 导入、重放、恢复通过 |

- **跨机**：从 Arch 导出 `vim,btop` 纯配置锁，其他系统用 `copy` 模式复现。AMD64 到 ARM64 另测了 `link` 模式。含软件依赖的锁不能这样跨平台使用。
- **架构**：AMD64 原生与 ARM64 QEMU 用户态均可启动，两端配置及脚本归档逐字节相同。没有把用户态模拟当作 ARM64 实机验收。
- **图形**：AMD64 QEMU/KVM 中使用 Xvfb + GTK/VTE 实测中文软件中心和 F2 只读管理中心。未复测完整桌面登录或会话切换。
- **升级**：分别从 `0.5.6` 和 `0.9.0-dev` 升级，验证插件启停状态、旧备份恢复及可执行文件回退。旧环境锁需要重新生成，见[迁移规则](docs/compatibility.md#从-0x-迁移)。

[自动构建](.github/workflows/ci.yml)制作并测试候选包。正式发布须由维护者核对[验收记录](TODO.md#v100--最终目标--稳定版)，在默认分支为同一提交取得成功的 CI 运行和已有稳定标签，再按[手动发布流程](.github/workflows/publish.yml)确认六个文件、变更说明、回退方案与图形验收证据。生成 `dist/` 或通过本地预检不等于已发布。
