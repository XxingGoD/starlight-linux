#include <CLI/CLI.hpp>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>
import starlight.core;
import starlight.locale;
import starlight.preferences;
import starlight.packages;
import starlight.plugins;
import starlight.deploy;
import starlight.presets;
import starlight.preview;
import starlight.ui;
import starlight.manager;
import starlight.environment;
import starlight.lifecycle;
import starlight.tasks;
import starlight.desktop_plan;
import starlight.desktop;
import starlight.inventory;
import starlight.migration;
import starlight.comparison;
import starlight.snapshots;
import starlight.dotfiles;

namespace sl {
PlanInput profile(const std::string &id) {
    PlanInput m;
    if (id.empty())
        return m;
    m.packages = {"git", "curl", "unzip", "jq", "rg", "fd", "fzf"};
    if (id == "minimal")
        return m;
    if (id == "modern-cli") {
        m.packages.insert(m.packages.end(),
                          {"bat", "eza", "zoxide", "fastfetch", "dust", "gdu", "procs", "tldr", "direnv",
                           "stow", "trash-cli", "chafa", "gh", "delta"});
        return m;
    }
    if (id == "tui") {
        m.packages.insert(m.packages.end(), {"btop", "lazygit", "yazi", "tmux", "gitui", "oxker"});
        return m;
    }
    if (id == "cpp" || id == "modern-cpp") {
        m.packages.insert(m.packages.end(), {"gcc", "g++", "make", "cmake", "ninja", "clang", "python3",
                                             "xlings", "mcpp", "clice"});
        return m;
    }
    if (id == "pwn") {
        m.packages.insert(m.packages.end(), {"tmux", "gdb", "pwndbg", "pwntools", "checksec",
                                             "ropgadget", "one-gadget", "patchelf", "pwncli"});
        m.configs = {"gdb", "pwn", "pwncli"};
        m.scripts = {"pwn-exp"};
        return m;
    }
    if (id == "security") {
        m.packages.insert(m.packages.end(),
                          {"ida", "libc-tool", "pwncli", "radare2", "ghidra", "jadx", "android-tools", "imhex",
                           "binwalk", "ifda", "exploitdb", "metasploit", "ropper", "capstone", "z3", "unicorn",
                           "keystone", "pyelftools", "ceccomp", "strace", "lldb", "rr", "afl++", "pbtk",
                           "joern", "nmap", "netcat", "socat", "proxychains-ng", "gost", "wireshark",
                           "tshark", "tcpdump", "sqlmap", "gobuster", "fscan", "srk-toolbox", "antsword",
                           "burpsuite", "john", "hashcat", "sagemath", "yara",
                           "steghide", "sleuthkit", "squashfs-tools", "libewf", "sasquatch", "chntpw",
                           "upx", "bpftrace", "pahole"});
        m.configs = {"ida"};
        return m;
    }
    if (id != "personal" && id != "terminal")
        throw runtime_error(tr("未知预设：", "Unknown profile: ") + id);
    m.configs = id == "personal" ? Strings{"fish", "starship", "kitty", "tmux", "yazi", "neovim"}
                                 : Strings{"fish", "starship", "tmux", "yazi"};
    m.packages.insert(m.packages.end(), {"bat", "eza", "zoxide", "lazygit", "duckdb", "file"});
    m.packages.insert(m.packages.end(), m.configs.begin(), m.configs.end());
    return m;
}
int start(int argc, char **argv) {
    // CLI11 can emit help during parsing. Resolve its language before creating the commands.
    std::string language;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--")
            break;
        if (arg == "--lang" && i + 1 < argc)
            language = argv[++i];
        else if (arg.starts_with("--lang="))
            language = arg.substr(7);
        else
            continue;
        if (language != "zh" && language != "en")
            throw runtime_error(tr("--lang 仅支持 zh / en", "--lang expects zh or en"));
        set_english(language == "en");
    }
    if (language.empty() && env("STARLIGHT_LANG").empty() && env("HOME").starts_with('/'))
        load_language(detect());
    CLI::App cli{tr("Starlight Linux · 统一终端管理中心（F1 帮助，F2 管理，F3 全局搜索）",
                    "Starlight Linux · Terminal manager (F1 help, F2 menu, F3 global search)"), "starlight"};
    cli.set_version_flag("-v,--version", "starlight " + std::string(version), tr("查看版本", "Show version"));
    cli.add_option("--lang", language, tr("界面语言：zh / en", "Interface language: zh / en"));
    cli.set_help_flag("-h,--help", tr("查看帮助", "Show help"));
    bool plain = false, yes = false, dry = false, full = false, one = false;
    bool listResources = false, viewConfig = false, exportScripts = false, withDeps = false,
         listCategories = false;
    std::string category, prof, mode = "link", output, shell;
    Strings args, extra, scriptIds;
    cli.add_flag("--no-color", plain, tr("关闭颜色", "Disable colors"));
    auto sub = [&](std::string name, std::string help) {
        auto command = cli.add_subcommand(name, help);
        command->add_option("--lang", language, tr("界面语言：zh / en", "Interface language: zh / en"));
        command->add_flag("--no-color", plain, tr("关闭颜色", "Disable colors"));
        return command;
    };
    auto sys = sub("system", tr("查看系统信息和管理目录", "Show system and managed directories"));
    DesktopOptions desk;
    auto desktop = sub("desktop", tr("桌面选择器 · 只读检测、预览与可恢复的用户配置", "Desktop selector, detection, preview and recoverable configuration"));
    desktop->add_option("id", desk.id, "none / niri / hyprland / plasma / gnome");
    auto desktops = desktop->add_flag("--list", tr("显示可用性、当前会话和兼容性清单", "Show availability, current session and compatibility"));
    desktop->add_flag("--experimental", desk.experimental, tr("明确选择尚未通过图形验收的独立预设", "Allow experimental desktop presets"));
    desktop->add_flag("--with-deps", desk.with_deps, tr("允许从已配置的软件源安装缺失依赖（可能需要 sudo）", "Install missing dependencies from configured sources (may need sudo)"));
    desktop->add_flag("--dms", desk.dms, tr("使用 DankMaterialShell", "Use DankMaterialShell"));
    desktop->add_flag("--bgpicker", desk.bgpicker, tr("启用 BgPicker", "Enable BgPicker"));
    desktop->add_flag("--orbit", desk.orbit, tr("启用 Orbit", "Enable Orbit"));
    desktop->add_option("--theme", desk.theme, tr("静态外观或动态取色模式：dark / light", "Static or dynamic palette: dark / light"));
    desktop->add_option("--wallpaper", desk.wallpaper, tr("通过 Matugen 从本地壁纸生成配色", "Generate colors from a local wallpaper with Matugen"));
    desktop->add_flag("--theme-only", desk.theme_only, tr("仅更新先前部署的桌面主题", "Only update a previously deployed desktop theme"));
    desktop->add_flag("--chinese", desk.chinese, tr("配置 Fcitx5、Rime 和中文字体回退", "Configure Fcitx5, Rime and Chinese font fallback"));
    desktop->add_flag("--locale", desk.locale, tr("按需选用可用的中文 Locale，同时启用中文输入", "Select an available Chinese locale and enable input"));
    desktop->add_option("--rime", desk.rime, tr("本机雾凇拼音数据目录，同时启用中文输入", "Local Rime Ice directory; enable Chinese input"));
    Strings categories, selected, decisions, software, files;
    std::string repo, branch, subdir, lockfile;
    bool fix = false, offline = false, locked = false, backup_conflicts = false;
    auto scan = sub("scan", tr("只读盘点软件、命令、工具链、配置、桌面、字体和用户服务", "Read-only inventory of software, commands, toolchains, configs, desktops, fonts and services"));
    auto save = sub("export-env", tr("导出 spec = 1 TOML · 仅记录普通软件和内置资源 ID，不复制文件、历史或凭据", "Export ordinary software and resource IDs as spec = 1 TOML; no files, history or credentials"));
    save->add_option("--profile", prof, tr("预设 ID，例如 minimal、personal 或 terminal", "Profile ID, e.g. minimal, personal, terminal"));
    save->add_option("--category", categories, tr("筛选已发现的分类或 packages / configs / scripts", "Filter discovered categories or packages / configs / scripts"))->delimiter(',');
    save->add_option("--packages", args, tr("显式选择软件 ID", "Select software IDs"))->delimiter(',');
    save->add_option("--configs", extra, tr("显式选择内置配置 ID，不含本机改动", "Select bundled configuration IDs, excluding local changes"))->delimiter(',');
    save->add_option("--scripts", scriptIds, tr("显式选择内置脚本 ID", "Select bundled script IDs"))->delimiter(',');
    save->add_option("--mode", mode, tr("导入方式：link 或 copy", "Import mode: link or copy"))->check(CLI::IsMember({"link", "copy"}));
    save->add_flag("--with-deps", withDeps, tr("同时迁移所选配置的依赖", "Include configuration dependencies"));
    save->add_option("-o,--output", output, tr("写入新清单，省略时仅输出 TOML", "Write a new manifest (default: print TOML)"));
    save->add_option("--lock", lockfile, tr("同时生成版本锁文件；建议使用 清单路径.lock", "Write a version lock; recommended: manifest.lock"));
    auto load = sub("import-env", tr("预览并复现可移植清单 · 默认保留冲突项并阻止部署", "Preview and reproduce a portable manifest; stop on conflicts by default"));
    load->add_option("file", args, tr("export-env 导出的 TOML", "TOML created with export-env"))->expected(1)->required();
    load->add_flag("--locked", locked, tr("严格匹配程序和软件版本、来源及摘要；默认读取 清单路径.lock", "Require exact CLI and software versions, sources and digests (default: manifest.lock)"));
    load->add_option("--lock", lockfile, tr("指定锁文件并启用严格模式", "Specify a lock file and enable strict mode"));
    load->add_flag("--backup-conflicts", backup_conflicts, tr("明确允许备份后覆盖冲突的配置与脚本", "Back up and overwrite conflicting configurations and scripts"));
    auto snapshots = sub("snapshot", tr("仅管理 Starlight 配置快照，不涉及系统 Snapper", "Manage Starlight configuration snapshots, not system Snapper"));
    snapshots->require_subcommand(1);
    auto create = snapshots->add_subcommand("create", tr("保存已管理配置", "Save managed configurations"));
    snapshots->add_subcommand("list", tr("列出配置快照", "List configuration snapshots"));
    auto compare = snapshots->add_subcommand("diff", tr("比较两份快照，省略第二份时与当前配置比较", "Compare snapshots or compare one with current configuration"));
    auto recover = snapshots->add_subcommand("restore", tr("预览并按选择恢复配置", "Preview and selectively restore configurations"));
    compare->add_option("ids", args)->expected(1, 2)->required();
    recover->add_option("id", args)->expected(1)->required();
    for (auto c : {create, compare, recover}) {
        c->add_option("--software", software, tr("软件 ID，可用逗号分隔", "Software IDs, comma separated"))->delimiter(',');
        c->add_option("--file", files, tr("快照文件路径，可重复指定", "Snapshot path (repeatable)"));
    }
    auto dots = sub("dotfiles", tr("个人 Git 配置仓库", "Personal Git configuration repository"));
    dots->require_subcommand(1);
    auto sync = dots->add_subcommand("sync", tr("预览并导入仓库配置；默认沿用上次确认的来源", "Preview and import configurations from the last confirmed source"));
    sync->add_option("--repo", repo, tr("本地 Git 仓库路径或 HTTPS 地址", "Local repository path or HTTPS URL"));
    sync->add_option("--branch", branch, tr("来源分支", "Source branch"));
    sync->add_option("--subdir", subdir, tr("相对于仓库根的 HOME 布局目录，.config 映射至 XDG_CONFIG_HOME", "HOME layout relative to repository root; .config maps to XDG_CONFIG_HOME"));
    sync->add_flag("--offline", offline, tr("使用最近一次已保存的仓库快照", "Use the last saved repository snapshot"));
    auto diagnosis = sub("doctor", tr("诊断 PATH、软件、插件、配置、桌面和输入法；默认只读", "Diagnose PATH, software, plugins, configs, desktop and input methods (read-only by default)"));
    diagnosis->add_option("names", args);
    diagnosis->add_flag("--fix", fix, tr("逐项确认安全修复，不删除失效链接", "Confirm safe repairs individually; keep broken links"));
    diagnosis->add_option("--only", selected, tr("只修复指定项目，例如 user-bin,config-dir", "Only repair named items, e.g. user-bin,config-dir"))->delimiter(',');
    diagnosis->add_flag("--dry-run", dry, tr("仅预览，不修复", "Preview without repairing"));
    auto paths = sub("path", tr("输出去重的 PATH，保留首个绝对路径并将用户命令目录置顶", "Print deduplicated absolute PATH with user commands first"));
    paths->add_option("--shell", shell, tr("生成 sh / bash / zsh / fish 环境语句，不写入启动文件", "Print sh / bash / zsh / fish commands without editing startup files"));
    auto plugin = sub("plugin", tr("管理软件定义和索引，不卸载软件", "Manage software definitions and indexes without uninstalling software"));
    plugin->require_subcommand(0, 1);
    plugin->add_subcommand("example", tr("输出可直接使用的 tree 软件描述文件", "Print a working tree package definition"));
    plugin->add_subcommand("dir", tr("显示本地插件目录", "Show the local plugin directory"));
    plugin->add_subcommand("spec", tr("查看描述格式、兼容范围及索引配置", "Show recipe format, compatibility and index configuration"));
    plugin->add_subcommand("sources", tr("查看软件索引来源与优先级", "Show index sources and priority"));
    plugin->add_subcommand("doctor", tr("诊断插件格式、冲突和依赖", "Diagnose plugin format, conflicts and dependencies"))->add_option("paths", args);
    auto refresh = plugin->add_subcommand("update", tr("校验并切换软件索引", "Validate and activate software indexes"));
    auto plugin_id = [&](const char *name, const char *help) {
        plugin->add_subcommand(name, help)->add_option("id", args)->expected(1)->required();
    };
    plugin_id("new", tr("生成可校验的 TOML 模板，不覆盖文件", "Create a TOML template without overwriting files"));
    plugin_id("info", tr("查看插件元数据、来源与依赖", "Show plugin metadata, source and dependencies"));
    plugin_id("enable", tr("启用本地插件", "Enable a local plugin"));
    plugin_id("disable", tr("停用本地插件，保留定义和已安装的软件", "Disable a plugin; keep definitions and installed software"));
    plugin->add_subcommand("list", tr("查看已注册的插件和当前平台的包名", "List registered plugins and platform package names"));
    plugin->add_subcommand("check", tr("只读校验本地索引及可选的文件或目录", "Validate local indexes and optional files or directories"))->add_option("paths", args);
    plugin->add_subcommand("add", tr("校验并注册文件或目录，不安装软件、不覆盖已有条目", "Register files or directories without installing software or overwriting entries"))
        ->add_option("paths", args)->required();
    plugin_id("remove", tr("按 ID 移除本地插件，不卸载软件", "Remove a local plugin by ID without uninstalling software"));
    auto info = sub("info", tr("查看软件版本、来源、位置和管理归属", "Show software version, source, location and ownership"));
    info->add_option("id", args)->expected(1)->required();
    auto present = sub("installed", tr("列出已安装软件及管理归属", "List installed software and ownership"));
    auto outdated = sub("outdated", tr("列出有可用更新的软件", "List available updates"));
    auto history = sub("history", tr("查看软件操作历史", "Show software history"));
    auto update = sub("update", tr("更新 Starlight 管理的软件", "Update software managed by Starlight"));
    update->add_option("packages", args);
    auto remove = sub("remove", tr("卸载 Starlight 管理的软件，保留插件定义", "Remove managed software but keep plugin definitions"));
    remove->add_option("packages", args)->required();
    auto task = sub("task", tr("安装任务、日志与安全断点恢复", "Installation tasks, logs and checkpoint recovery"));
    task->require_subcommand(0, 1);
    task->add_subcommand("list", tr("列出安装任务", "List installation tasks"));
    auto task_action = [&](const char *name, const char *help) {
        auto cmd = task->add_subcommand(name, help);
        cmd->add_option("id", args, tr("默认为最近一次任务", "Default: latest task"))->expected(0, 1);
        return cmd;
    };
    task_action("log", tr("查看任务日志与路径", "Show task log and path"));
    task_action("pause", tr("请求在安全边界暂停，等待当前系统事务结束", "Pause after the current transaction at a safe boundary"));
    task_action("cancel", tr("取消剩余任务，不回滚已完成项目", "Cancel remaining tasks without undoing completed work"));
    auto resume = task_action("resume", tr("从上一个确认点继续", "Resume from the last checkpoint"));
    auto retry = task_action("retry", tr("仅重跑失败项目及因依赖失败而跳过的项目", "Retry failed items and skipped dependents"));
    auto find = sub("search", tr("搜索软件（也可用 list）", "Search software (alias: list)"))->alias("list");
    find->add_option("keywords", args, tr("二级分类支持多词同时匹配，例如：本地调试 gdb", "Subcategories support multiple keywords"));
    find->add_flag("--categories", listCategories, tr("列出匹配的分类路径、名称和项目数", "List matching categories, names and counts"));
    auto configs = sub("config", tr("个人配置中心，默认不安装依赖", "Personal configurations (no dependencies by default)"));
    auto scripts = sub("scripts", tr("脚本中心，自动解析依赖，部署至用户命令目录", "Install scripts with dependencies in the user command directory"))->alias("script");
    for (auto c : {configs, scripts}) {
        c->add_option("names", args);
        c->add_flag("--list", listResources, tr("列出分类及依赖，可附加单个搜索词", "List categories and dependencies, optionally with one search term"));
    }
    configs->add_flag("--view", viewConfig, tr("只读查看配置内容，不部署或修改文件", "View configuration contents without changing files"));
    configs->require_subcommand(0, 1);
    auto status = configs->add_subcommand("status", tr("比较部署目标与内置配置的状态", "Compare deployed and bundled configuration status"));
    auto diff = configs->add_subcommand("diff", tr("查看当前配置与内置配置的差异", "Diff current and bundled configurations"));
    auto reconcile = configs->add_subcommand("reconcile", tr("逐项选择保留、合并、备份覆盖或跳过", "Choose keep, merge, back up and overwrite, or skip per item"));
    for (auto c : {status, diff, reconcile}) {
        c->add_option("ids", selected, tr("配置 ID", "Configuration ID"));
        c->add_option("--mode", mode, tr("link 或 copy", "link or copy"))->check(CLI::IsMember({"link", "copy"}));
    }
    reconcile->add_option("--choose", decisions, tr("ID=keep|merge|overwrite|skip，可重复或逗号分隔", "ID=keep|merge|overwrite|skip, repeatable or comma separated"))->delimiter(',');
    auto get = sub("download", tr("提取内嵌个人配置，可选指定名称，不切换配置", "Extract bundled configurations without activating them"))->alias("export");
    get->add_option("names", args);
    get->add_flag("--scripts", exportScripts, tr("导出独立可执行脚本，不安装依赖", "Export executable scripts without installing dependencies"));
    get->add_option("-o,--output", output, tr("新的导出目录", "New export directory"));
    auto apps = sub("apps", tr("软件中心（F1 查看快捷键）", "Software center (F1 for keyboard shortcuts)"));
    auto add = sub("install", tr("安装软件与依赖", "Install software and dependencies"));
    add->add_option("packages", args)->required();
    auto setup = sub("setup", tr("组合软件、配置或环境预设", "Combine software, configurations or profiles"));
    setup->add_option("packages", args);
    auto preview = sub("plan", tr("只读预览", "Read-only preview"));
    preview->add_option("packages", args);
    auto applyfile = sub("apply", tr("读取 TOML 清单", "Read a TOML manifest"));
    applyfile->add_option("file", args)->expected(1)->required();
    auto list = sub("backups", tr("列出可恢复的备份", "List recoverable backups"));
    auto rollback = sub("restore", tr("恢复指定备份，默认 latest", "Restore a backup (default: latest)"))->alias("rollback");
    rollback->add_option("id", args)->expected(0, 1);
    cli.require_subcommand(0, 1);
    TaskOptions options;
    for (auto c : {&cli, setup, configs, scripts, apps, add, applyfile, resume, retry}) {
        c->add_option("--jobs", options.jobs, tr("独立下载并发上限，默认 3", "Concurrent downloads (default: 3)"))->check(CLI::Range(1, 8));
        c->add_option("--retries", options.retries, tr("下载失败重试次数，默认 2", "Download retries (default: 2)"))->check(CLI::Range(0, 3));
    }
    for (auto c : {&cli, desktop, setup, preview, configs, scripts, apps, add, applyfile, get, rollback,
                   update, remove, refresh, resume, retry, save, load, create, recover, reconcile, sync})
        c->add_flag("--dry-run", dry, tr("只读预览", "Read-only preview"));
    for (auto c : {&cli, desktop, setup, configs, scripts, apps, add, applyfile, rollback,
                   update, remove, refresh, resume, retry, save, load, create, recover, reconcile, sync})
        c->add_flag("-y,--yes", yes, tr("跳过确认", "Skip confirmation"));
    for (auto c : {&cli, setup, preview, apps, find})
        c->add_option("--category", category, tr("分类路径，例如 security 或 security/debug", "Category path, e.g. development"));
    for (auto c : {configs, scripts})
        c->add_option("--category", category, tr("分类 ID", "Category ID"));
    for (auto c : {&cli, setup, preview, configs, scripts})
        c->add_option("--mode", mode, tr("link 或 copy", "link or copy"));
    for (auto c : {&cli, setup, preview, configs})
        c->add_flag("--with-deps", withDeps, tr("同时安装选中配置的依赖", "Install dependencies of selected configurations"));
    for (auto c : {&cli, setup, preview}) {
        c->add_option("--profile", prof,
                      "minimal / terminal / personal / modern-cli / tui / modern-cpp / pwn / security");
        c->add_option("--scripts", scriptIds, tr("脚本 ID 列表", "Script IDs"))->delimiter(',');
        c->add_option("--configs", extra, tr("配置 ID 列表", "Configuration IDs"))->delimiter(',');
        c->add_flag("--bootstrap", full, tr("联网初始化个人 Neovim 与开发工具", "Bootstrap Neovim and development tools online"));
        c->add_flag("--one-click", one, tr("安装 personal + 初始化 Neovim，无需确认", "Install personal and bootstrap Neovim without confirmation"));
    }
    try {
        cli.parse(argc, argv);
    } catch (const CLI::ParseError &e) {
        return cli.exit(e);
    }
    if (!cli.get_subcommands().empty()) {
        for (auto option : cli.get_options())
            if (option->count() && option->get_name() != "--no-color" && option->get_name() != "--lang")
                throw runtime_error(tr("请将操作选项放在子命令之后：", "Place operation options after the subcommand: ") + option->get_name());
    }
    if (plain)
        setenv("NO_COLOR", "1", 1);
    if (!interactive() && cli.get_subcommands().empty() && !full && !one && prof.empty() &&
        extra.empty() && scriptIds.empty() && category.empty() && !dry && !yes && !withDeps && mode == "link") {
        std::cout << cli.help();
        return 0;
    }
    auto s = detect();
    if (*plugin) {
        const auto actions = plugin->get_subcommands();
        return plugin_command(s, actions.empty() ? "list" : actions.front()->get_name(), args, dry, yes);
    }
    if (*diagnosis) {
        doctor(s, args, fix, dry, selected);
        return 0;
    }
    if (*snapshots)
        return snapshot_command(s, snapshots->get_subcommands().front()->get_name(), args, software, files, dry, yes);
    if (*sync)
        return dotfiles_sync(s, repo, branch, subdir, offline, dry, yes);
    if (*status || *diff || *reconcile) {
        if (!args.empty() || listResources || viewConfig || !category.empty() || withDeps)
            throw runtime_error(tr("请将配置 ID 放在 status、diff 或 reconcile 之后，不与部署选项混用", "Put configuration IDs after status, diff or reconcile, without deployment options"));
        return config_review(s, configs->get_subcommands().front()->get_name(), selected, decisions, mode, dry, yes);
    }
    if (*paths) {
        print_path(s, shell);
        return 0;
    }
    auto old = env("PATH");
    if (!*scan && (!*save || !lockfile.empty()) && !old.starts_with(s.bin.string() + ":"))
        setenv("PATH", (s.bin.string() + ":" + old).c_str(), 1);
    if (*scan || *save) {
        SoftwareCatalog catalog;
        catalog.load(s, false);
        if (*scan) {
            scan_environment(s, catalog.items);
            return 0;
        }
        auto input = profile(prof);
        input.packages.insert(input.packages.end(), args.begin(), args.end());
        input.configs.insert(input.configs.end(), extra.begin(), extra.end());
        input.scripts.insert(input.scripts.end(), scriptIds.begin(), scriptIds.end());
        input.mode = mode;
        input.with_deps = withDeps;
        auto selection = export_selection(s, catalog.items, std::move(input), categories);
        return export_environment(s, catalog, selection, output, lockfile, dry, yes);
    }
    if (*load) {
        if (locked && lockfile.empty())
            lockfile = args.at(0) + ".lock";
        return import_environment(s, args.at(0), lockfile, backup_conflicts, dry, yes);
    }
    if (*desktop) {
        desk.chinese |= desk.locale || !desk.rime.empty();
        return desktop_command(s, desk, desktops->count() != 0, dry, yes);
    }
    auto header = [&] {
        std::cout << banner(width(), color()) << "\n\n  " << s.description() << "\n\n";
    };
    if (*sys) {
        header();
        std::cout << tr("  配置源 ", "  Sources ") << s.data << tr("\n  状态   ", "\n  State   ") << s.state << tr("\n  命令   ", "\n  Bin     ") << s.bin << '\n';
        return 0;
    }
    if (*list || *rollback) {
        auto ids = backups(s);
        if (*list) {
            if (ids.empty())
                progress(tr("暂无可恢复的配置备份。", "No recoverable configuration backups."));
            for (auto &id : ids)
                std::cout << id << '\n';
            return 0;
        }
        if (ids.empty())
            throw runtime_error(tr("暂无可恢复的配置备份。", "No recoverable configuration backups."));
        auto id = args.empty() || args.front() == "latest" ? ids.front() : args.front();
        if (!std::ranges::contains(ids, id))
            throw runtime_error(tr("没有该备份", "Backup not found"));
        progress(tr("恢复配置：", "Restore configuration: ") + id);
        if (!dry && confirm(yes)) {
            Lock lock(s.state);
            restore(s, id);
            progress(tr("配置已恢复。", "Configuration restored."));
        }
        return 0;
    }
    if (*get) {
        if (output.empty())
            output = exportScripts ? "starlight-scripts" : "starlight-configs";
        download(s, args, output, dry, exportScripts);
        return 0;
    }
    if (one) {
        if (!args.empty() || !prof.empty() || !extra.empty() || !scriptIds.empty() ||
            !category.empty() || *apps || *configs || *applyfile || *add || *find)
            throw runtime_error(tr("--one-click 不能和其他选择条件混用", "--one-click cannot be combined with other selections"));
        prof = "personal";
        full = yes = true;
    }
    if (*preview)
        dry = true;
    const bool resourcesOnly = *configs || *scripts;
    auto filter = [&](std::vector<Option> options) {
        const CatalogFilter match(category, listResources && !args.empty() ? args.front() : "");
        std::erase_if(options, [&](const Option &i) { return !match(i); });
        if (options.empty())
            throw runtime_error(tr("没有匹配的项目", "No matching items"));
        return options;
    };
    if (viewConfig) {
        if (listResources)
            throw runtime_error(tr("--view 不能与 --list 同时使用", "--view cannot be combined with --list"));
        if (!category.empty())
            throw runtime_error(tr("--view 不能与分类筛选混用", "--view cannot be combined with category filters"));
        if (args.empty())
            throw runtime_error(tr("请指定要查看的配置", "Specify a configuration to view"));
        for (auto &id : args)
            preview_config(s, id).print(color());
        return 0;
    }
    if (listResources) {
        if (args.size() > 1)
            throw runtime_error(tr("--list 只接受一个搜索词", "--list accepts only one search term"));
        for (auto &i : filter(choices(bool(*scripts), nullptr)))
            std::cout << i.category << '\t' << i.id << '\t' << i.description << " · " << i.hint << '\t'
                      << i.homepage << '\n';
        return 0;
    }
    SoftwareCatalog software_index;
    auto &items = software_index.items;
    if (*task && !*resume && !*retry) {
        const auto actions = task->get_subcommands();
        task_command(s, actions.empty() ? "list" : actions.front()->get_name(), args);
        return 0;
    }
    for (auto c : {info, present, outdated, history, update, remove}) {
        if (!*c)
            continue;
        if (c != history)
            software_index.load(s);
        lifecycle(s, items, c->get_name(), args, dry, yes);
        return 0;
    }
    if (*find) {
        std::string query;
        for (const auto &arg : args) {
            if (!query.empty())
                query += ' ';
            query += arg;
        }
        const CatalogFilter match(category, std::move(query));
        software_index.load(s);
        std::map<std::string_view, int> counts;
        bool found = false;
        for (const auto &i : items) {
            if (!match(i))
                continue;
            found = true;
            if (listCategories) {
                ++counts[i.category];
                auto parent = parent_category(i.category);
                if (parent != i.category && (category.empty() || category == parent))
                    ++counts[parent];
            } else {
                std::cout << (i.installed ? "[✓] " : "[ ] ") << i.category << '\t' << i.id << '\t'
                          << i.name << " · " << i.description
                          << (i.origin == "内置" ? "" : " · " + i.origin) << '\t' << i.homepage << '\n';
            }
        }
        if (!found)
            throw runtime_error(tr("没有匹配的项目", "No matching items"));
        for (auto [id, count] : counts)
            std::cout << id << '\t' << category_label(id) << '\t' << count << '\n';
        return 0;
    }
    auto m = profile(prof);
    m.bootstrap = full;
    m.mode = mode;
    m.with_deps = withDeps;
    if (!scriptIds.empty())
        m.scripts = std::move(scriptIds);
    if (*task)
        m = resume_plan(s, args, bool(*retry), options);
    else if (*applyfile)
        m = manifest(s, args.at(0));
    else if (*configs)
        m.configs = args;
    else if (*scripts)
        m.scripts = args;
    else
        m.packages.insert(m.packages.end(), args.begin(), args.end());
    for (auto &id : extra)
        if (!std::ranges::contains(m.configs, id))
            m.configs.push_back(id);
    const bool empty = m.configs.empty() && m.scripts.empty() && m.packages.empty() && m.local.empty();
    if (!category.empty() && !empty)
        throw runtime_error(tr("分类不能与指定选择混用", "Categories cannot be combined with explicit selections"));
    if (empty) {
        std::vector<Option> software, personal, tools;
        if (!resourcesOnly) {
            software_index.load(s);
            software = filter({items.begin(), items.end()});
        }
        if (*preview) {
            if (category.empty())
                throw runtime_error(tr("请指定预设、软件、脚本、配置或分类", "Specify a profile, software, script, configuration or category"));
            for (auto &i : software)
                m.packages.push_back(i.id);
        } else {
            const bool wizard = !resourcesOnly && !*apps && category.empty();
            if (*configs || wizard)
                personal = filter(choices(false, &s));
            if (*scripts || wizard)
                tools = filter(choices(true, &s));
            auto refresh_resources = [&] {
                for (bool script : {false, true}) {
                    for (auto &item : script ? tools : personal) {
                        std::error_code ec;
                        item.installed = fs::exists(resource(item.id, script).target(s), ec);
                    }
                }
            };
            refresh_resources();
            Manager manager{.dry = dry, .wizard = wizard};
            for (const auto &item : items)
                manager.origins.emplace(item.id, item.origin);
            manager.updates = [&] { return updatable_ids(s, items); };
            manager.refresh = [&] {
                refresh_resources();
                auto current = software.begin();
                for (auto &item : items) {
                    if (parent_category(item.category) != "security")
                        item.installed = installed(s, item);
                    if (current != software.end() && current->id == item.id)
                        (current++)->installed = item.installed;
                }
            };
            manager.setup = [&](const Selection &selected) {
                PlanInput input = m;
                static_cast<Selection &>(input) = selected;
                for (bool script : {false, true})
                    for (const auto &id : script ? input.scripts : input.configs)
                        if (parent_category(resource(id, script).category) == "security")
                            throw runtime_error(tr("后台仅支持普通项目", "Background jobs support ordinary items only"));
                add_dependencies(input);
                if (items.empty() && !input.packages.empty())
                    software_index.load(s);
                for (const auto &step : plan(s, items, input.packages))
                    if (parent_category(step.item.category) == "security")
                        throw runtime_error(tr("后台仅支持普通项目", "Background jobs support ordinary items only"));
                Strings cmd{"setup", "--mode", m.mode, "--jobs", std::to_string(options.jobs),
                            "--retries", std::to_string(options.retries)};
                if (m.with_deps)
                    cmd.push_back("--with-deps");
                if (m.bootstrap)
                    cmd.push_back("--bootstrap");
                cmd.insert(cmd.end(), selected.packages.begin(), selected.packages.end());
                for (const auto &id : selected.configs)
                    cmd.push_back("--configs=" + id);
                for (const auto &id : selected.scripts)
                    cmd.push_back("--scripts=" + id);
                return cmd;
            };
            auto selected = choose(s, software, personal, tools, category, manager,
                                   [&](const std::string &id) { return preview_config(s, id); });
            if (selected.configs.empty() && selected.scripts.empty() && selected.packages.empty())
                return 0;
            static_cast<Selection &>(m) = std::move(selected);
        }
    }
    auto dest = targets(s, m);
    add_dependencies(m);
    if (!m.packages.empty() && items.empty())
        software_index.load(s);
    auto steps = plan(s, items, m.packages);
    validate_resume(s, steps, options);
    header();
    bool pending = false;
    for (auto &step : steps) {
        pending |= !step.item.installed;
        std::cout << (step.item.installed ? "  ✓ " : "  + ") << step.item.id << "  "
                  << (step.item.installed && english() ? "Installed" : step.source)
                  << (step.item.origin == "内置" ? "" : " · " + step.item.origin) << '\n';
    }
    const bool highlight = color();
    for (size_t k = 0; k < dest.size(); ++k) {
        auto &p = dest[k];
        std::cout << (highlight ? "  \033[1;38;2;103;221;173m[x]\033[0m " : "  [x] ") << m.mode << "  "
                  << p.string() << (exists_any(p) ? tr("  [已有 · 变更前备份]", "  [existing · back up before changing]") : tr("  [新增]", "  [new]"));
        if (k < m.configs.size() && !m.with_deps) {
            std::cout << tr("  建议依赖：", "  Recommended dependencies: ");
            for (auto &dep : resource(m.configs[k], false).deps)
                std::cout << dep << ' ';
        } else if (k >= m.configs.size() && k < m.configs.size() + m.scripts.size()) {
            auto current = executable(p.filename().string());
            if (!current.empty() && current != p)
                std::cout << tr("  同名命令：", "  Existing command: ") << current.string();
        }
        std::cout << '\n';
    }
    if (pending)
        progress(tr("系统软件可能需要 sudo，缺包时使用校验过的上游发行包及必要下载工具", "System packages may require sudo. Missing packages may use verified upstream releases and download tools."));
    if (m.bootstrap)
        progress(tr("联网安装 Neovim 系统依赖、开发工具、插件与解析器（可能需要 sudo）", "Install Neovim dependencies, development tools, plugins and parsers online (may need sudo)"));
    if (dry) {
        progress(tr("仅预览 · 未执行安装或部署。", "Preview only · nothing installed or deployed."));
        return 0;
    }
    if (!pending && dest.empty() && !*task) {
        progress(tr("已满足软件要求。", "All software requirements are met."));
        return 0;
    }
    if (!confirm(yes))
        return 0;
    Lock lock(s.state);
    if (!steps.empty() || env("STARLIGHT_BACKGROUND") == "1")
        run_tasks(s, m, steps, dest, options);
    else {
        meter(0, 1, tr("准备并部署配置与脚本", "Prepare and deploy configurations and scripts"));
        configure(s, m, dest);
        meter(1, 1, tr("完成", "Completed"));
    }
    if ((pending || m.bootstrap || !m.scripts.empty()) &&
        !(":" + old + ":").contains(":" + s.bin.string() + ":"))
        progress(tr("请将以下目录放在 PATH 首位：", "Prepend this directory to PATH: ") + s.bin.string());
    return 0;
}
} // namespace sl
int main(int argc, char **argv) {
    try {
        return sl::start(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "starlight: " << e.what() << '\n';
        return 1;
    }
}
