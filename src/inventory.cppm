module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>
export module starlight.inventory;
import starlight.core;
import starlight.locale;
import starlight.packages;
import starlight.presets;
import starlight.ui;

namespace sl::inventory {
using Versions = std::map<std::string, std::string>;

// Do not run user commands, shell startup files, package wrappers or user RPM macros.
Versions versions(const System &s) {
    Strings args{"/usr/bin/env", "-i", "PATH=/usr/bin", "LC_ALL=C", "HOME=/nonexistent"};
    if (s.manager == "pacman")
        args.insert(args.end(), {"/usr/bin/pacman", "-Q"});
    else if (s.manager == "apt")
        args.insert(args.end(), {"/usr/bin/dpkg-query", "-W",
                                 "-f=${Package} ${Version} ${Architecture} ${db:Status-Status}\\n"});
    else if (s.manager == "dnf")
        args.insert(args.end(), {"/usr/bin/rpm", "-qa", "--qf",
                                 "%{NAME} %{EPOCHNUM}:%{VERSION}-%{RELEASE} %{ARCH}\\n"});
    else
        return {};
    std::istringstream lines(capture(args));
    Versions result;
    std::string line, name, version, arch, status;
    while (getline(lines, line)) {
        std::istringstream row(line);
        if (!(row >> name >> version))
            continue;
        if (s.manager == "apt" && (!(row >> arch >> status) || status != "installed" ||
                                   (arch != s.arch && arch != "all")))
            continue;
        if (s.manager == "dnf" && (!(row >> arch) ||
                                   (arch != "noarch" && arch != (s.arch == "arm64" ? "aarch64" : "x86_64"))))
            continue;
        result.emplace(name, version);
    }
    return result;
}

enum class State { present, missing, unknown };
const char *label(State state) {
    return state == State::present ? tr("已发现", "Found") : state == State::missing ? tr("缺失", "Missing") :
        tr("无法识别", "Unknown");
}
State inspect(const fs::path &p, bool command, bool directory = false) {
    std::error_code ec;
    auto status = fs::symlink_status(p, ec);
    if (status.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory))
        return State::missing;
    if (fs::is_symlink(status))
        status = fs::status(p, ec);
    bool valid = directory ? fs::is_directory(status) : fs::is_regular_file(status);
    return valid && (!command || !access(p.c_str(), X_OK)) ? State::present : State::unknown;
}
State resource_state(const System &s, const Resource &r) {
    try {
        bool directory = false;
        if (!r.script()) {
            auto prefix = r.path + '/';
            for (auto [name, data] : all_assets())
                if (name.starts_with(prefix)) {
                    directory = true;
                    break;
                }
        }
        return inspect(r.target(s), r.script(), directory);
    } catch (const fs::filesystem_error &) {
        return State::unknown;
    }
}

// Only inventory output contains local names. Keep terminal control bytes out of it.
std::string display(std::string value) {
    for (char &c : value)
        if (static_cast<unsigned char>(c) < 32 || c == 127)
            c = '?';
    return value;
}
struct Commands {
    std::vector<fs::path> paths;
    explicit Commands(const System &s, bool report) {
        std::istringstream input(env("PATH"));
        std::set<fs::path> seen;
        for (std::string dir; getline(input, dir, ':');) {
            fs::path p(dir);
            const char *note = "";
            if (!p.is_absolute())
                note = tr("忽略空或相对路径", "Ignoring empty or relative path");
            else if (!seen.insert(p).second)
                note = tr("重复", "Duplicate");
            else {
                paths.push_back(p);
                if (!report)
                    continue;
                note = label(inspect(p, false, true));
            }
            if (report)
                std::cout << "  " << note << "  " << display(dir) << '\n';
        }
        // Include installed user commands even if the shell has not picked up XDG_BIN_HOME yet.
        if (!seen.contains(s.bin)) {
            if (report)
                std::cout << tr("  用户命令目录未加入 PATH\n", "  User command directory is not in PATH\n");
            paths.push_back(s.bin);
        }
    }
    State find(const std::string &name) const {
        State result = State::missing;
        if (!name.empty() && !name.contains('/'))
            for (const auto &dir : paths) {
                auto state = inspect(dir / name, true);
                if (state == State::present)
                    return state;
                if (state == State::unknown)
                    result = state;
            }
        return result;
    }
    State package(const Item &item, const Versions &native) const {
        if (native.contains(item.pkg))
            return State::present;
        auto state = find(item.binary);
        if (state == State::present)
            return state;
        auto alt = find(item.alternative);
        if (alt != State::missing)
            return alt;
        if (native.empty() && item.binary.empty())
            return State::unknown;
        return state;
    }
};

// Enumerate filenames only. Never open the files or follow directory links recursively.
enum class Kind { command, service, font, theme };
void listing(const fs::path &dir, Kind kind) {
    std::error_code ec;
    std::set<std::string> names;
    fs::recursive_directory_iterator it(dir, ec), end;
    bool unknown = ec && ec != std::errc::no_such_file_or_directory;
    for (; !ec && it != end; it.increment(ec)) {
        const auto &p = it->path();
        if (kind != Kind::font || it.depth() >= 8)
            it.disable_recursion_pending();
        auto name = p.filename().string();
        if (name.starts_with('.')) {
            it.disable_recursion_pending();
            continue;
        }
        if (kind == Kind::service && !name.ends_with(".service"))
            continue;
        if (kind == Kind::font) {
            auto ext = p.extension().string();
            if (ext != ".ttf" && ext != ".otf" && ext != ".ttc" && ext != ".woff" && ext != ".woff2")
                continue;
        }
        auto state = inspect(p, kind == Kind::command, kind == Kind::theme);
        if (state == State::present)
            names.insert(std::move(name));
        else if (state == State::unknown) {
            std::error_code error;
            if (kind != Kind::theme || it->is_symlink(error) || error)
                unknown = true;
        }
    }
    std::cout << "  " << display(dir.string()) << tr("：", ":");
    for (const auto &name : names)
        std::cout << ' ' << display(name);
    if (unknown || (ec && ec != std::errc::no_such_file_or_directory))
        std::cout << tr(" 存在无法识别项", " Some entries could not be identified");
    else if (names.empty())
        std::cout << tr(" 缺失", " Missing");
    std::cout << '\n';
}
} // namespace sl::inventory

export namespace sl {
std::map<std::string, std::string> inventory_versions(const System &s) {
    return inventory::versions(s);
}

void scan_environment(const System &s, const std::vector<Item> &items) {
    using namespace inventory;
    std::cout << tr("环境扫描 · 只读，仅检查包数据库及文件元数据，不执行发现的命令\nPATH\n",
        "Environment scan · Read-only. Checks only the package database and file metadata; never runs discovered commands.\nPATH\n");
    Commands commands(s, true);
    auto native = inventory_versions(s);
    std::cout << tr("系统软件 · ", "System software · ") << (s.manager == "仅配置" && english() ? "config only"
              : s.manager) << " · ";
    if (native.empty())
        std::cout << tr("包数据库无法识别\n", "Could not identify the package database\n");
    else {
        std::cout << native.size() << tr(" 个原生软件包\n", " native packages\n");
        for (const auto &[name, version] : native)
            std::cout << "  " << display(name) << ' ' << display(version) << '\n';
    }
    std::cout << tr("软件目录（按包名或命令识别，不验证版本兼容性）\n",
        "Software catalog (identified by package name or command; version compatibility not checked)\n");
    for (const auto &item : items) {
        std::cout << "  " << label(commands.package(item, native)) << "  " << item.id;
        if (auto it = native.find(item.pkg); it != native.end())
            std::cout << " · " << it->first << ' ' << display(it->second);
        std::cout << '\n';
    }
    const auto data = s.data.parent_path();
    std::cout << tr("用户命令\n", "User commands\n");
    listing(s.bin, Kind::command);
    if (s.bin != s.home / "bin")
        listing(s.home / "bin", Kind::command);
    auto group = [&](const char *title, const Strings &names) {
        std::cout << title << '\n';
        for (const auto &name : names)
            std::cout << "  " << label(commands.find(name)) << "  " << name << '\n';
    };
    group(tr("开发工具链", "Development toolchains"), {"gcc", "g++", "clang", "make", "cmake", "ninja", "rustc", "cargo", "go",
                         "python3", "node", "npm", "java", "javac"});
    group("Shell", {"sh", "bash", "fish", "zsh", "nu"});
    auto shell = env("SHELL");
    std::cout << tr("  SHELL：", "  SHELL: ") << (shell.empty() ? tr("未设置", "not set") : display(shell)) << '\n';
    group(tr("编辑器", "Editors"), {"vi", "vim", "nvim", "emacs", "hx", "code", "nano"});
    auto editor = env("EDITOR");
    std::cout << tr("  EDITOR：", "  EDITOR: ") << (editor.empty() ? tr("未设置", "not set")
              : display(editor.substr(0, editor.find_first_of(" \t")))) << '\n';
    group(tr("桌面", "Desktop"), {"niri", "Hyprland", "gnome-shell", "plasmashell", "sway", "xfce4-session", "cinnamon"});
    std::cout << tr("  当前会话：", "  Current session: ") << display(s.session) <<
              tr("\n用户级服务（单元文件，非运行状态）\n", "\nUser services (unit files, not running status)\n");
    for (const auto &base : {s.config, data, fs::path("/etc"), fs::path("/usr/lib")})
        listing(base / "systemd/user", Kind::service);
    for (bool script : {false, true}) {
        std::cout << (script ? tr("个人脚本", "Personal scripts") : tr("配置", "Configuration")) <<
                  tr("（按目标位置识别）\n", " (identified by target location)\n");
        for (const auto &r : resources_list())
            if (script == r.script())
                std::cout << "  " << label(resource_state(s, r)) << "  " << r.id << '\n';
    }
    std::cout << tr("字体\n", "Fonts\n");
    for (const auto &dir : {data / "fonts", s.home / ".fonts", fs::path("/usr/local/share/fonts"),
                            fs::path("/usr/share/fonts")})
        listing(dir, Kind::font);
    std::cout << tr("主题\n", "Themes\n");
    for (const auto &dir : {data / "themes", s.home / ".themes", data / "icons", s.home / ".icons",
                            fs::path("/usr/share/themes"), fs::path("/usr/share/icons")})
        listing(dir, Kind::theme);
}

PlanInput export_selection(const System &s, const std::vector<Item> &items, PlanInput selected,
                           const Strings &categories) {
    using namespace inventory;
    if (!selected.local.empty())
        throw runtime_error(tr("环境清单不接受本地文件路径", "Environment manifests do not accept local file paths"));
    auto validate = [](Strings &ids, auto check) {
        for (auto it = ids.begin(); it != ids.end();) {
            check(*it);
            if (std::find(ids.begin(), it, *it) != it)
                it = ids.erase(it);
            else
                ++it;
        }
    };
    auto ordinary = [](std::string_view category) { return parent_category(category) != "security"; };
    auto require_portable = [&](const auto &item) {
        if (!ordinary(item.category))
            throw runtime_error(tr("该项目不支持自动迁移：", "Automatic migration is not supported for: ") + item.id);
    };
    validate(selected.packages, [&](const auto &id) {
        auto item = std::ranges::find(items, id, &Item::id);
        if (item == items.end())
            throw runtime_error(tr("未知软件：", "Unknown software: ") + id);
        require_portable(*item);
    });
    validate(selected.configs, [&](const auto &id) { require_portable(resource(id, false)); });
    validate(selected.scripts, [&](const auto &id) { require_portable(resource(id, true)); });
    auto empty = [&] { return selected.packages.empty() && selected.configs.empty() && selected.scripts.empty(); };
    if (categories.empty() && !empty())
        return selected;
    auto matches = [](std::string_view filter, std::string_view category) {
        if (filter == "packages" || filter == "configs" || filter == "scripts")
            return false;
        return filter == category || filter == parent_category(category);
    };
    for (const auto &filter : categories)
        if (filter != "packages" && filter != "configs" && filter != "scripts" &&
            !std::ranges::any_of(items, [&](const Item &i) { return matches(filter, i.category); }) &&
            !std::ranges::any_of(resources_list(), [&](const Resource &r) { return matches(filter, r.category); }))
            throw runtime_error(tr("未知分类：", "Unknown category: ") + filter);
    auto wanted = [&](std::string_view kind, std::string_view category) {
        return ordinary(category) && (categories.empty() || std::ranges::any_of(categories, [&](const auto &filter) {
            return filter == kind || matches(filter, category);
        }));
    };
    if (std::ranges::any_of(items, [&](const Item &i) { return wanted("packages", i.category); })) {
        auto native = inventory_versions(s);
        Commands commands(s, false);
        for (const auto &item : items)
            if (wanted("packages", item.category) && !std::ranges::contains(selected.packages, item.id) &&
                commands.package(item, native) == State::present)
                selected.packages.push_back(item.id);
    }
    for (const auto &r : resources_list()) {
        auto &ids = r.script() ? selected.scripts : selected.configs;
        if (wanted(r.script() ? "scripts" : "configs", r.category) && !std::ranges::contains(ids, r.id) &&
            resource_state(s, r) == State::present)
            ids.push_back(r.id);
    }
    if (empty())
        throw runtime_error(tr("未发现可导出的项目，请显式指定预设或项目 ID", "No items found to export. Specify a preset or item ID explicitly."));
    return selected;
}
} // namespace sl
