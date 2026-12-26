# Starlight Linux 1.x 兼容约定

从 1.0.0 到最后一个 1.x 版本，保留下列命令的调用方式、默认行为及 `spec = 1` 的读写语义。修订版修复错误；次版本可以增加命令和可选参数，但不能让已有输入改变含义。需要改变必填项、默认行为或删除接口时，先在 1.x 发布说明中给出替代命令与转换示例，最早在下一主版本切换。**格式兼容不等于可以用不同版本的程序解同一把锁。**

## 核心 CLI

`starlight --version` 输出 `starlight <版本>`。`--help` 查看参数；`--lang zh|en`、`--no-color` 可置于顶层。操作选项放在对应子命令后。成功退出码为 0；参数错误或执行失败为非零。预览成功只表示得到了计划，仍应检查冲突与不支持项。交互取消不是执行成功的凭据。

| 场景 | 保持兼容的调用 |
| --- | --- |
| 发现与计划 | `system`、`scan`、`doctor [ID…]`、`search [关键词…]`（别名 `list`）、`plan ID…`、`install ID… --dry-run` |
| 安装和部署 | `install ID…`、`setup --profile ID`、`apply 文件`、`config ID…`、`scripts ID…`（别名 `script`）；配置默认 `--mode link`，可选 `copy`。配置依赖需 `--with-deps`，脚本依赖自动解析 |
| 资源与恢复 | `download [ID…] [--scripts] -o 新目录`（别名 `export`）、`config status`、`config diff`、`backups`、`restore [编号或 latest]`（别名 `rollback`）、`snapshot create/list/diff/restore` |
| 任务 | `task list`、`task log/pause/cancel/resume/retry [任务号]`；省略编号指向最近任务 |
| 插件 | `plugin spec/example/dir/list/sources`、`plugin new/info/enable/disable/remove ID`、`plugin check/doctor [路径…]`、`plugin add 路径…`、`plugin update` |
| 迁移 | `export-env [--packages 列表] [--configs 列表] [--scripts 列表] [--mode link或copy] [--with-deps] [-o 新文件] [--lock 新锁文件]`；列表用逗号分隔。`import-env 文件 [--locked 或 --lock 路径] [--backup-conflicts]` |

安装、部署、导入、恢复和索引更新支持 `--dry-run` 与 `-y`/`--yes`。同时指定时预览优先。非交互写入需要明确同意；插件注册、启停和删除是直接操作，先用 `plugin check`。帮助文本、翻译、进度条、终端布局、内部状态目录结构不作为机器接口。不要解析提示文案来决定是否覆盖文件。

## 插件和索引

每个插件是一个不超过 64 KiB 的普通 UTF-8 TOML 文件。`plugin example` 输出完整实例，`plugin spec` 列出索引格式。未知字段、软链接、命令参数和安装脚本不属于该格式。

| 字段 | 类型和含义 |
| --- | --- |
| `spec` | 必填整数 `1`，字符串、布尔值和其他版本无效 |
| `id`、`name`、`description`、`homepage` | 必填单行字符串；主页使用 HTTPS 域名地址 |
| `category`、`category_name`、`display_name` | 可选分类 ID（默认 `cli`）、分类名称和显示名；不能覆盖内置项或重名 |
| `version`、`author`、`license`、`status` | 可选描述元数据。`version` 是插件版本，不是系统包版本 |
| `deps` | 可选依赖 ID 字符串数组，不允许缺失依赖或环 |
| `package`、`binary` | 默认为 `id`；空字符串 `binary` 表示查包数据库。包名优先级为发行版 `arch/debian/ubuntu/fedora`、通用 `apt`（仅 Debian 和 Ubuntu）、`package`。同一字段以 `amd64_` 或 `arm64_` 前缀的值优先 |

插件 ID、分类 ID、依赖 ID 和索引来源名用小写 ASCII 字母、数字和 `-._+`，首字符必须是字母或数字，不能以 `-` 结尾，最长 128 字符。包名、命令名也允许大写。索引配置和索引本身分别要求 `spec = 1`；来源的正整数 `version` 随内容递增，与格式版本独立。

## 可移植环境清单

`export-env` 输出如下结构。`import-env` 读取不超过 1 MiB 的普通文件，拒绝软链接和未知字段。未指定输出路径时可把标准输出作为 TOML 使用；生成锁时必须指定新文件名。

```toml
spec = 1
packages = ["bash"]
configs = ["vim", "btop"]
scripts = ["timer"]
mode = "link"
with_deps = false
```

三组 ID 的默认值均为空数组，至少选一个项目，组内不重复。`mode` 只接受 `link`（默认）或 `copy`；`with_deps` 为布尔值，默认 `false`。脚本仍会带入依赖。清单只描述普通软件和内置资源，不传输用户文件、插件定义或密钥。`apply` 也可读取该格式，但不核验相邻的锁，也不提供 `import-env` 的冲突拦截；跨机请用 `import-env`。

## 环境锁文件

`--locked` 读取 `<清单路径>.lock`；`--lock 路径` 显式启用严格模式。锁是最多 4 MiB 的普通 TOML 文件，不能是软链接。此格式与构建工具使用的 `mcpp.lock` 无关。

- 必填 `spec = 1`、`config_version`（精确的 CLI 版本字符串）、`manifest_sha256`、`[configs]`、`[scripts]` 和 `[packages]`。配置和脚本表按 ID 记录内置资源摘要，空表也要保留。
- 依赖展开后有软件时才包含 `arch`、`distro` 和 `index_sha256`。每条 `packages.<ID>` 都有 `source`（`native`、`release` 或 `npm`）、`version`、`index`、`index_version`、`definition_sha256`。`release` 另有 `digest`。这些值都是字符串，不是安装指令。
- 摘要针对规范化清单、资源和定义分别计算，按字节长度分段，不是直接对 TOML 文件运行 `sha256sum`。目标机重新解析并比较整份锁；不接受未识别字段、缺项、平台漂移或版本替换。只有配置、没有软件依赖的锁可以跨架构验证。

## 从 0.x 迁移

1. 按 [升级与回退步骤](../README.md#离线安装与升级) 另存旧程序、原配置、插件和状态。先在临时目录验证新版。不要在旧任务执行中替换程序。
2. 保留 `spec = 1` 的插件，运行 `starlight plugin doctor`。无版本的旧环境清单仍按原默认值读取，先运行 `starlight import-env old.toml --dry-run`。带 `[[dotfiles]]` 或 `bootstrap` 的本机 `apply` 文件继续用原命令，不要给它直接加 `spec = 1`。
3. 需要原样复现旧锁时保留原版本程序和原始清单。要升级时，在可信源机用新版按原选择重新导出到新路径，例如 `starlight export-env --configs vim,btop --mode link -o new.toml --lock new.toml.lock`。按旧清单补齐软件、脚本和依赖选项，核对变化后再在目标机运行 `starlight import-env new.toml --locked --dry-run`。不要编辑锁内版本或摘要来跳过校验。
4. 冲突时先比较并独立备份；不接受新计划则停止。配置按备份批次恢复，程序按原安装方式回退。已完成的系统包事务不随配置恢复撤销。
