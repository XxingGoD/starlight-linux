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
import starlight.packages;
import starlight.plugins;
import starlight.deploy;
import starlight.presets;
import starlight.preview;
import starlight.ui;
import starlight.environment;
import starlight.lifecycle;
import starlight.tasks;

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
        throw runtime_error("未知预设：" + id);
    m.configs = id == "personal" ? Strings{"fish", "starship", "kitty", "tmux", "yazi", "neovim"}
                                 : Strings{"fish", "starship", "tmux", "yazi"};
    m.packages.insert(m.packages.end(), {"bat", "eza", "zoxide", "lazygit", "duckdb", "file"});
    m.packages.insert(m.packages.end(), m.configs.begin(), m.configs.end());
    return m;
}
int start(int argc, char **argv) {
    CLI::App cli{"Starlight Linux · 终端环境安装器，默认进入交互向导", "starlight"};
    cli.set_version_flag("-v,--version", "starlight 0.5.6");
    cli.set_help_flag("-h,--help", "查看帮助");
    bool plain = false, yes = false, dry = false, full = false, one = false;
    bool listResources = false, viewConfig = false, exportScripts = false, withDeps = false,
         listCategories = false;
    std::string category, prof, mode = "link", output, shell;
    Strings args, extra, scriptIds;
    cli.add_flag("--no-color", plain, "关闭颜色");
    auto sub = [&](std::string name, std::string help) {
        auto command = cli.add_subcommand(name, help);
        command->add_flag("--no-color", plain, "关闭颜色");
        return command;
    };
    auto sys = sub("system", "查看系统信息和管理目录");
    auto diagnosis = sub("doctor", "只读扫描 PATH、失效链接和同名命令，可指定命令名");
    diagnosis->add_option("names", args);
    auto paths = sub("path", "输出去重的 PATH，保留首个绝对路径并将用户命令目录置顶");
    paths->add_option("--shell", shell, "生成 sh / bash / zsh / fish 环境语句，不写入启动文件");
    auto plugin = sub("plugin", "管理软件定义和索引，不卸载软件");
    plugin->require_subcommand(0, 1);
    plugin->add_subcommand("example", "输出可直接使用的 tree 软件描述文件");
    plugin->add_subcommand("dir", "显示本地插件目录");
    plugin->add_subcommand("spec", "查看描述格式、兼容范围及索引配置");
    plugin->add_subcommand("sources", "查看软件索引来源与优先级");
    plugin->add_subcommand("doctor", "诊断插件格式、冲突和依赖")->add_option("paths", args);
    auto refresh = plugin->add_subcommand("update", "校验并切换软件索引");
    auto plugin_id = [&](const char *name, const char *help) {
        plugin->add_subcommand(name, help)->add_option("id", args)->expected(1)->required();
    };
    plugin_id("new", "生成可校验的 TOML 模板，不覆盖文件");
    plugin_id("info", "查看插件元数据、来源与依赖");
    plugin_id("enable", "启用本地插件");
    plugin_id("disable", "停用本地插件，保留定义和已安装的软件");
    plugin->add_subcommand("list", "查看已注册的插件和当前平台的包名");
    plugin->add_subcommand("check", "只读校验本地索引及可选的文件或目录")->add_option("paths", args);
    plugin->add_subcommand("add", "校验并注册文件或目录，不安装软件、不覆盖已有条目")
        ->add_option("paths", args)->required();
    plugin_id("remove", "按 ID 移除本地插件，不卸载软件");
    auto info = sub("info", "查看软件版本、来源、位置和管理归属");
    info->add_option("id", args)->expected(1)->required();
    auto present = sub("installed", "列出已安装软件及管理归属");
    auto outdated = sub("outdated", "列出有可用更新的软件");
    auto history = sub("history", "查看软件操作历史");
    auto update = sub("update", "更新 Starlight 管理的软件");
    update->add_option("packages", args);
    auto remove = sub("remove", "卸载 Starlight 管理的软件，保留插件定义");
    remove->add_option("packages", args)->required();
    auto task = sub("task", "安装任务、日志与安全断点恢复");
    task->require_subcommand(0, 1);
    task->add_subcommand("list", "列出安装任务");
    auto task_action = [&](const char *name, const char *help) {
        auto cmd = task->add_subcommand(name, help);
        cmd->add_option("id", args, "默认为最近一次任务")->expected(0, 1);
        return cmd;
    };
    task_action("log", "查看任务日志与路径");
    task_action("pause", "请求在安全边界暂停，等待当前系统事务结束");
    task_action("cancel", "取消剩余任务，不回滚已完成项目");
    auto resume = task_action("resume", "从上一个确认点继续");
    auto retry = task_action("retry", "仅重跑失败项目及因依赖失败而跳过的项目");
    auto find = sub("search", "搜索软件（也可用 list）")->alias("list");
    find->add_option("keywords", args, "二级分类支持多词同时匹配，例如：本地调试 gdb");
    find->add_flag("--categories", listCategories, "列出匹配的分类路径、名称和项目数");
    auto configs = sub("config", "个人配置中心，默认不安装依赖");
    auto scripts = sub("scripts", "脚本中心，自动解析依赖，部署至用户命令目录")->alias("script");
    for (auto c : {configs, scripts}) {
        c->add_option("names", args);
        c->add_flag("--list", listResources, "列出分类及依赖，可附加单个搜索词");
    }
    configs->add_flag("--view", viewConfig, "只读查看配置内容，不部署或修改文件");
    auto get = sub("download", "提取内嵌个人配置，可选指定名称，不切换配置")->alias("export");
    get->add_option("names", args);
    get->add_flag("--scripts", exportScripts, "导出独立可执行脚本，不安装依赖");
    get->add_option("-o,--output", output, "新的导出目录");
    auto apps = sub("apps", "软件中心（F1 查看快捷键）");
    auto add = sub("install", "安装软件与依赖");
    add->add_option("packages", args)->required();
    auto setup = sub("setup", "组合软件、配置或环境预设");
    setup->add_option("packages", args);
    auto preview = sub("plan", "只读预览");
    preview->add_option("packages", args);
    auto applyfile = sub("apply", "读取 TOML 清单");
    applyfile->add_option("file", args)->expected(1)->required();
    auto list = sub("backups", "列出可恢复的备份");
    auto rollback = sub("restore", "恢复指定备份，默认 latest")->alias("rollback");
    rollback->add_option("id", args)->expected(0, 1);
    cli.require_subcommand(0, 1);
    TaskOptions options;
    for (auto c : {&cli, setup, configs, scripts, apps, add, applyfile, resume, retry}) {
        c->add_option("--jobs", options.jobs, "独立下载并发上限，默认 3")->check(CLI::Range(1, 8));
        c->add_option("--retries", options.retries, "下载失败重试次数，默认 2")->check(CLI::Range(0, 3));
    }
    for (auto c : {&cli, setup, preview, configs, scripts, apps, add, applyfile, get, rollback,
                   update, remove, refresh, resume, retry})
        c->add_flag("--dry-run", dry, "只读预览");
    for (auto c : {&cli, setup, configs, scripts, apps, add, applyfile, rollback,
                   update, remove, refresh, resume, retry})
        c->add_flag("-y,--yes", yes, "跳过确认");
    for (auto c : {&cli, setup, preview, apps, find})
        c->add_option("--category", category, "分类路径，例如 security 或 security/debug");
    for (auto c : {configs, scripts})
        c->add_option("--category", category, "分类 ID");
    for (auto c : {&cli, setup, preview, configs, scripts})
        c->add_option("--mode", mode, "link 或 copy");
    for (auto c : {&cli, setup, preview, configs})
        c->add_flag("--with-deps", withDeps, "同时安装选中配置的依赖");
    for (auto c : {&cli, setup, preview}) {
        c->add_option("--profile", prof,
                      "minimal / terminal / personal / modern-cli / tui / modern-cpp / pwn / security");
        c->add_option("--scripts", scriptIds, "脚本 ID 列表")->delimiter(',');
        c->add_option("--configs", extra, "配置 ID 列表")->delimiter(',');
        c->add_flag("--bootstrap", full, "联网初始化个人 Neovim 与开发工具");
        c->add_flag("--one-click", one, "安装 personal + 初始化 Neovim，无需确认");
    }
    try {
        cli.parse(argc, argv);
    } catch (const CLI::ParseError &e) {
        return cli.exit(e);
    }
    if (!cli.get_subcommands().empty()) {
        for (auto option : cli.get_options())
            if (option->count() && option->get_name() != "--no-color")
                throw runtime_error("请将操作选项放在子命令之后：" + option->get_name());
    }
    if (plain)
        setenv("NO_COLOR", "1", 1);
    if (argc == 1 && !interactive()) {
        std::cout << cli.help();
        return 0;
    }
    auto s = detect();
    if (*plugin) {
        const auto actions = plugin->get_subcommands();
        return plugin_command(s, actions.empty() ? "list" : actions.front()->get_name(), args, dry, yes);
    }
    if (*diagnosis) {
        doctor(s, args);
        return 0;
    }
    if (*paths) {
        print_path(s, shell);
        return 0;
    }
    auto old = env("PATH");
    setenv("PATH", (s.bin.string() + ":" + old).c_str(), 1);
    auto header = [&] {
        std::cout << banner(width(), color()) << "\n\n  " << s.description() << "\n\n";
    };
    if (*sys) {
        header();
        std::cout << "  配置源 " << s.data << "\n  状态   " << s.state << "\n  命令   " << s.bin << '\n';
        return 0;
    }
    if (*list || *rollback) {
        auto ids = backups(s);
        if (*list) {
            if (ids.empty())
                progress("暂无可恢复的配置备份。");
            for (auto &id : ids)
                std::cout << id << '\n';
            return 0;
        }
        if (ids.empty())
            throw runtime_error("暂无可恢复的配置备份。");
        auto id = args.empty() || args.front() == "latest" ? ids.front() : args.front();
        if (!std::ranges::contains(ids, id))
            throw runtime_error("没有该备份");
        progress("恢复配置：" + id);
        if (!dry && confirm(yes)) {
            Lock lock(s.state);
            restore(s, id);
            progress("配置已恢复。");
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
            throw runtime_error("--one-click 不能和其他选择条件混用");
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
            throw runtime_error("没有匹配的项目");
        return options;
    };
    if (viewConfig) {
        if (listResources)
            throw runtime_error("--view 不能与 --list 同时使用");
        if (!category.empty())
            throw runtime_error("--view 不能与分类筛选混用");
        if (args.empty())
            throw runtime_error("请指定要查看的配置");
        for (auto &id : args)
            preview_config(s, id).print(color());
        return 0;
    }
    if (listResources) {
        if (args.size() > 1)
            throw runtime_error("--list 只接受一个搜索词");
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
            throw runtime_error("没有匹配的项目");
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
        throw runtime_error("分类不能与指定选择混用");
    if (empty) {
        std::vector<Option> software, personal, tools;
        if (!resourcesOnly) {
            software_index.load(s);
            software = filter({items.begin(), items.end()});
        }
        if (*preview) {
            if (category.empty())
                throw runtime_error("请指定预设、软件、脚本、配置或分类");
            for (auto &i : software)
                m.packages.push_back(i.id);
        } else {
            const bool wizard = !resourcesOnly && !*apps && category.empty();
            if (*configs || wizard)
                personal = filter(choices(false, &s));
            if (*scripts || wizard)
                tools = filter(choices(true, &s));
            auto selected = choose(s, software, personal, tools, category,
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
        std::cout << (step.item.installed ? "  ✓ " : "  + ") << step.item.id << "  " << step.source
                  << (step.item.origin == "内置" ? "" : " · " + step.item.origin) << '\n';
    }
    const bool highlight = color();
    for (size_t k = 0; k < dest.size(); ++k) {
        auto &p = dest[k];
        std::cout << (highlight ? "  \033[1;38;2;103;221;173m[x]\033[0m " : "  [x] ") << m.mode << "  "
                  << p.string() << (exists_any(p) ? "  [已有 · 变更前备份]" : "  [新增]");
        if (k < m.configs.size() && !m.with_deps) {
            std::cout << "  建议依赖：";
            for (auto &dep : resource(m.configs[k], false).deps)
                std::cout << dep << ' ';
        } else if (k >= m.configs.size() && k < m.configs.size() + m.scripts.size()) {
            auto current = executable(p.filename().string());
            if (!current.empty() && current != p)
                std::cout << "  同名命令：" << current.string();
        }
        std::cout << '\n';
    }
    if (pending)
        progress("系统软件可能需要 sudo，缺包时使用校验过的上游发行包及必要下载工具");
    if (m.bootstrap)
        progress("联网安装 Neovim 系统依赖、开发工具、插件与解析器（可能需要 sudo）");
    if (dry) {
        progress("仅预览 · 未执行安装或部署。");
        return 0;
    }
    if (!pending && dest.empty() && !*task) {
        progress("已满足软件要求。");
        return 0;
    }
    if (!confirm(yes))
        return 0;
    Lock lock(s.state);
    if (!steps.empty())
        run_tasks(s, m, steps, dest, options);
    else {
        meter(0, 1, "准备并部署配置与脚本");
        configure(s, m, dest);
        meter(1, 1, "完成");
    }
    if ((pending || m.bootstrap || !m.scripts.empty()) &&
        !(":" + old + ":").contains(":" + s.bin.string() + ":"))
        progress("请将以下目录放在 PATH 首位：" + s.bin.string());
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
