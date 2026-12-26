module;
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>
export module starlight.environment;
import starlight.core;
import starlight.locale;
import starlight.plugins;
import starlight.presets;

namespace sl {
struct SearchPath {
    Strings directories;
    std::size_t duplicates = 0, relative = 0;
    void add(std::string_view component) {
        if (!component.starts_with('/')) {
            ++relative;
            return;
        }
        while (component.size() > 1 && component.back() == '/')
            component.remove_suffix(1);
        if (std::ranges::contains(directories, component))
            ++duplicates;
        else
            directories.emplace_back(component);
    }
    void parse(std::string_view value) {
        for (;;) {
            auto i = value.find(':');
            add(value.substr(0, i));
            if (i == value.npos)
                break;
            value.remove_prefix(i + 1);
        }
    }
};
std::string quoted_path(std::string_view value, bool fish) {
    std::string out = "'";
    for (char c : value) {
        if (c == '\'')
            out += fish ? "\\'" : "'\\''";
        else if (fish && c == '\\')
            out += "\\\\";
        else
            out += c;
    }
    return out + "'";
}
} // namespace sl
export namespace sl {
// Emit a shell statement only on explicit request. No startup files are rewritten.
void print_path(const System &s, const std::string &shell) {
    bool fish = shell == "fish";
    if (!fish && shell != "sh" && shell != "bash" && shell != "zsh" && !shell.empty())
        throw runtime_error(tr("--shell 支持 sh、bash、zsh 或 fish", "--shell supports sh, bash, zsh or fish"));
    SearchPath path;
    path.add(s.bin.native());
    path.parse(env("PATH"));
    for (auto dir : {".xlings/bin", ".xlings/subos/current/bin", ".cargo/bin", "go/bin",
                     ".local/share/pnpm", ".npm-global/bin", ".dotnet/tools"}) {
        auto p = s.home / dir;
        if (!p.native().contains(':') && fs::is_directory(p))
            path.add(p.native());
    }
    std::string line;
    for (auto &dir : path.directories) {
        if (dir.find_first_of("\n\r") != dir.npos)
            throw runtime_error(tr("PATH 目录不能包含换行符", "PATH directories cannot contain line breaks"));
        if (!line.empty())
            line += fish ? ' ' : ':';
        line += fish ? quoted_path(dir, true) : dir;
    }
    if (fish)
        std::cout << "set -gx PATH " << line;
    else if (shell.empty())
        std::cout << line;
    else
        std::cout << "export PATH=" << quoted_path(line, false);
    std::cout << '\n';
}
} // namespace sl

namespace sl::health {
// Filenames and plugin errors are untrusted terminal input, including during confirmation.
std::string display(std::string_view text) {
    std::string out;
    for (unsigned char c : text) {
        if (c < 32 || c == 127) {
            constexpr auto hex = "0123456789abcdef";
            out += "\\x";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else
            out += c;
    }
    return out;
}

enum Severity { warning, blocker };
struct Repair {
    std::string_view id;
    const fs::path &target;
};
struct Report {
    std::size_t warnings = 0, errors = 0;
    std::vector<Repair> repairs;

    void issue(Severity level, std::string_view evidence, std::string_view impact, std::string_view advice) {
        ++(level == blocker ? errors : warnings);
        std::cout << (level == blocker ? tr("  [阻塞错误]", "  [Blocking error]") : tr("  [警告]", "  [Warning]")) <<
                  tr(" 证据：", " Evidence: ") << display(evidence)
                  << tr("\n    影响：", "\n    Impact: ") << impact << tr("\n    建议：", "\n    Advice: ") << advice
                  << '\n';
    }
};

// Reopen each component without following links even if the path changed at the prompt.
// mkdirat only creates missing directories; no startup files, lock files or backups.
bool directory(const fs::path &path, bool create) {
    struct Folder {
        int fd;
        ~Folder() { close(fd); }
    } parent{open("/", O_DIRECTORY | O_PATH | O_CLOEXEC)};
    constexpr auto flags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    for (const auto &part : path.relative_path()) {
        if (part.empty())
            continue;
        int fd = openat(parent.fd, part.c_str(), flags);
        if (fd < 0 && errno == ENOENT) {
            if (!create)
                return false;
            if (mkdirat(parent.fd, part.c_str(), 0700) && errno != EEXIST) {
                std::error_code ec(errno, std::generic_category());
                throw runtime_error(tr("无法创建目录：", "Cannot create directory: ") + display(path.native()) +
                    tr("：", ": ") + ec.message());
            }
            fd = openat(parent.fd, part.c_str(), flags);
        }
        if (fd < 0)
            throw runtime_error(tr("目录不可访问、不是目录或含软链接：",
                "Path is inaccessible, is not a directory or contains a symlink: ") + display(path.native()));
        close(parent.fd);
        parent.fd = fd;
    }
    return true;
}

void check_directory(Report &r, const fs::path &path, std::string_view id, std::string_view usage) {
    try {
        if (!directory(path, false)) {
            r.issue(warning, tr("目录尚未创建：", "Directory does not exist yet: ") + path.string(), usage,
                    tr("首次使用前可创建此目录。", "You can create this directory before first use."));
            r.repairs.push_back({id, path});
        } else if (access(path.c_str(), W_OK | X_OK))
            r.issue(blocker, tr("目录不可写或无法进入：", "Cannot write to or enter directory: ") + path.string(), usage,
                    tr("检查目录归属和访问权限。", "Check directory ownership and permissions."));
    } catch (const runtime_error &e) {
        r.issue(blocker, e.what(), usage,
                tr("检查目录和链接目标，选择可直接写入的 XDG 目录。",
                    "Check directories and symlink targets. Choose a directly writable XDG directory."));
    }
}

void commands(const System &s, const Strings &names, Report &r) {
    SearchPath path;
    path.parse(env("PATH"));
    std::cout << tr("\n【PATH】\nPATH · 独立目录 ", "\n[PATH]\nPATH · Unique directories: ") << path.directories.size() <<
              tr(" · 重复 ", " · Duplicates: ") << path.duplicates
              << tr(" · 空或相对路径 ", " · Empty or relative paths: ") << path.relative << '\n';
    if (path.relative)
        r.issue(warning, tr("PATH 空或相对路径：", "Empty or relative paths in PATH: ") + std::to_string(path.relative),
                tr("切换目录可能改变实际运行的命令。", "Changing directories may change which command runs."),
                    tr("用 starlight path 预览仅含绝对目录的搜索路径。",
                        "Run starlight path to preview a search path with only absolute directories."));
    if (path.duplicates)
        r.issue(warning, tr("PATH 重复目录：", "Duplicate directories in PATH: ") + std::to_string(path.duplicates),
                tr("同一目录被反复搜索。", "The same directory is searched repeatedly."),
                    tr("用 starlight path 查看去重结果。", "Run starlight path to see the result without duplicates."));
    if (!std::ranges::contains(path.directories, s.bin.native()))
        r.issue(warning, tr("用户命令目录未在 PATH 中：", "User command directory is not in PATH: ") + s.bin.string(),
                tr("按名称可能找不到用户命令。", "User commands may not be found by name."),
                tr("用 starlight path --shell sh 预览设置，再按当前 Shell 调整。",
                    "Run starlight path --shell sh to preview the settings, then adapt them to your shell."));
    else if (path.directories.front() != s.bin.native())
        r.issue(warning, tr("用户命令目录不在首位：", "User command directory is not first in PATH: ") + s.bin.string(),
                tr("用户命令可能被遮蔽。", "Other commands may take precedence over user commands."),
                tr("检查搜索顺序，按需调整 PATH。", "Check the search order and adjust PATH as needed."));
    check_directory(r, s.bin, "user-bin",
        tr("安装用户命令需要可写目录。", "Installing user commands requires a writable directory."));
    std::map<std::string, Strings> found;
    std::size_t broken = 0, conflicts = 0;
    auto inspect = [&](const fs::path &file) {
        std::error_code ec;
        auto status = fs::status(file, ec);
        if (ec) {
            if (fs::is_symlink(fs::symlink_status(file, ec))) {
                ++broken;
                r.issue(warning, tr("无法解析链接：", "Cannot resolve symlink: ") + file.string(),
                        tr("此入口无法运行，可能命中其他同名命令。", "This entry cannot run. Another command with the same name may run instead."),
                        tr("核对原安装位置和链接目标；保留链接直到确认来源。",
                            "Check the original installation location and symlink target. Keep the link until you confirm its origin."));
            }
            return;
        }
        if (!fs::is_regular_file(status) || access(file.c_str(), X_OK))
            return;
        auto &list = found[file.filename().string()];
        for (const auto &other : list)
            if (fs::equivalent(file, other, ec))
                return;
        list.push_back(file.string());
    };
    std::set<fs::path> scanned;
    for (const auto &dir : path.directories) {
        std::error_code ec;
        auto real = fs::canonical(dir, ec);
        if (ec || !fs::is_directory(real, ec) || access(real.c_str(), X_OK)) {
            if (dir != s.bin.native())
                r.issue(warning, tr("目录不可用：", "Directory unavailable: ") + dir,
                        tr("此目录中的命令无法查找。", "Commands in this directory cannot be found."),
                        tr("核对目录、权限或 PATH 条目。", "Check the directory, permissions or PATH entry."));
            continue;
        }
        if (!scanned.insert(real).second)
            continue;
        if (!names.empty()) {
            for (const auto &name : names)
                inspect(fs::path(dir) / name);
        } else {
            fs::directory_iterator it(dir, ec), end;
            for (; !ec && it != end; it.increment(ec))
                inspect(it->path());
            if (ec)
                r.issue(warning, tr("目录读取失败：", "Cannot read directory: ") + dir,
                        tr("同名命令检查不完整。", "The check for duplicate command names is incomplete."),
                        tr("核对目录的读取权限。", "Check read permissions on the directory."));
        }
    }
    std::cout << tr("\n【软件】\n", "\n[Software]\n");
    for (const auto &name : names)
        if (!found.contains(name))
            r.issue(blocker, tr("未找到：", "Not found: ") + name,
                    tr("无法通过当前绝对 PATH 调用此命令。", "This command cannot be run using the current absolute PATH entries."),
                    tr("检查安装位置、执行权限和 PATH。", "Check the installation location, execute permissions and PATH."));
    for (const auto &[name, files] : found) {
        if (files.size() > 1) {
            ++conflicts;
            std::string evidence = tr("冲突 ", "Conflict: ") + name + " → " + files.front();
            for (std::size_t i = 1; i < files.size(); ++i)
                evidence += tr(" · 被遮蔽：", " · Shadowed: ") + files[i];
            r.issue(warning, evidence,
                    tr("仅首个同名命令生效，版本可能不符合预期。", "Only the first matching command runs. Its version may not be what you expect."),
                    tr("核实来源，使用绝对路径或调整 PATH 顺序。", "Verify the source, then use an absolute path or reorder PATH."));
        } else if (!names.empty())
            std::cout << tr("可用 ", "Available: ") << display(name) << " → " << display(files.front()) << '\n';
    }
    std::cout << tr("命令冲突 ", "Command conflicts: ") << conflicts << tr(" · 无法解析链接 ", " · Unresolved symlinks: ")
              << broken << '\n';
}

void configurations(const System &s, Report &r) {
    std::cout << tr("\n【配置】\n", "\n[Configuration]\n");
    auto before = r.warnings + r.errors;
    check_directory(r, s.config, "config-dir",
        tr("部署个人配置需要可写目录。", "Deploying personal configuration requires a writable directory."));
    for (const auto &item : resources_list()) {
        if (item.script() || item.category == "security")
            continue;
        try {
            auto target = item.target(s);
            auto state = fs::symlink_status(target);
            if (!fs::exists(state))
                continue;
            std::error_code ec;
            if (fs::is_symlink(state))
                state = fs::status(target, ec);
            const auto prefix = item.path + '/';
            bool tree = std::ranges::any_of(all_assets(), [&](const auto &asset) { return asset.first.starts_with(prefix); });
            if (ec || !(tree ? fs::is_directory(state) : fs::is_regular_file(state)) ||
                access(target.c_str(), tree ? R_OK | X_OK : R_OK))
                r.issue(blocker, tr("配置不可读或链接失效：", "Unreadable configuration or broken symlink: ")
                        + target.string(),
                        tr("应用可能无法加载现有配置。", "Applications may fail to load the existing configuration."),
                        tr("检查文件类型、权限与链接目标；用 config status 查看部署差异。",
                            "Check the file type, permissions and symlink target. Run config status to see deployment differences."));
        } catch (const fs::filesystem_error &e) {
            r.issue(blocker, e.what(), tr("无法检查原配置。", "Cannot inspect the original configuration."),
                    tr("检查配置目录及其上级目录的访问权限。", "Check access permissions on the configuration directory and its parents."));
        }
    }
    if (before == r.warnings + r.errors)
        progress(tr("配置目录和已有预设路径未发现异常。", "No issues found in the configuration directory or existing preset paths."));
}

void session(Report &r) {
    std::cout << tr("\n【桌面】\n", "\n[Desktop]\n");
    auto type = env("XDG_SESSION_TYPE"), wayland = env("WAYLAND_DISPLAY");
    auto errors = r.errors;
    if ((type == "wayland" || !wayland.empty()) && env("WAYLAND_SOCKET").empty()) {
        fs::path socket = wayland.empty() ? "wayland-0" : wayland;
        if (!socket.is_absolute())
            socket = fs::path(env("XDG_RUNTIME_DIR")) / socket;
        std::error_code ec;
        if (!socket.is_absolute() || !fs::is_socket(socket, ec))
            r.issue(blocker, tr("Wayland 套接字不可用：", "Wayland socket unavailable: ") + socket.string(),
                    tr("Wayland 客户端无法通过此地址连接。", "Wayland clients cannot connect at this address."),
                    tr("在图形会话中核对 XDG_RUNTIME_DIR 和 WAYLAND_DISPLAY。",
                        "Check XDG_RUNTIME_DIR and WAYLAND_DISPLAY in the graphical session."));
    } else if (type == "x11" && env("DISPLAY").empty())
        r.issue(blocker, tr("XDG_SESSION_TYPE=x11 但未设置 DISPLAY", "XDG_SESSION_TYPE=x11 but DISPLAY is unset"),
                tr("X11 客户端找不到显示服务。", "X11 clients cannot find the display server."),
                tr("从图形会话重新打开终端。", "Reopen the terminal from a graphical session."));
    if (errors == r.errors)
        progress(type.empty() && wayland.empty() ?
            tr("未声明图形会话，不要求安装桌面。", "No graphical session declared. A desktop is not required.") :
            tr("会话显示变量未发现异常。", "No issues found with session display variables."));

    std::cout << tr("\n【输入法】\n", "\n[Input methods]\n");
    auto gtk = env("GTK_IM_MODULE"), qt = env("QT_IM_MODULE"), x = env("XMODIFIERS");
    auto setting = [&](const std::string &name) -> std::string {
        if (gtk == name)
            return "GTK_IM_MODULE=" + gtk;
        if (qt == name)
            return "QT_IM_MODULE=" + qt;
        return x == "@im=" + name ? "XMODIFIERS=" + x : "";
    };
    auto fcitx = setting("fcitx5");
    bool legacy = fcitx.empty();
    if (legacy)
        fcitx = setting("fcitx");
    if (!fcitx.empty()) {
        if (executable("fcitx5").empty() && (!legacy || executable("fcitx").empty()))
            r.issue(warning, fcitx + tr("，PATH 中未找到对应的 Fcitx 命令", ": matching Fcitx command not found in PATH"),
                    tr("应用可能无法启动输入法。", "Applications may fail to start the input method."),
                    tr("核对 Fcitx 安装、PATH 和当前会话的输入法设置。",
                        "Check the Fcitx installation, PATH and input method settings for this session."));
        else
            progress(fcitx + tr("，已找到 Fcitx 命令。", ": Fcitx command found."));
    } else if (auto ibus = setting("ibus"); !ibus.empty()) {
        if (executable("ibus-daemon").empty() && executable("fcitx5").empty())
            r.issue(warning, ibus + tr("，未找到 ibus-daemon 或 fcitx5", ": neither ibus-daemon nor fcitx5 found"),
                    tr("输入法前端可能没有可用服务。", "The input method frontend may have no service available."),
                    tr("核对 IBus 服务或 Fcitx5 前端设置。", "Check the IBus service or Fcitx5 frontend settings."));
        else
            progress(ibus + tr("，已找到输入法服务命令。", ": input method service command found."));
    } else
        progress(tr("未明确选择 Fcitx 或 IBus，不检查可选输入法。",
            "Neither Fcitx nor IBus is explicitly selected. Skipping optional input method checks."));
}

void repair(const Report &r, bool fix, bool dry, const Strings &selected) {
    for (const auto &id : selected)
        if (std::ranges::find(r.repairs, id, &Repair::id) == r.repairs.end())
            throw runtime_error(tr("未知或当前不可用的修复 ID：", "Unknown or currently unavailable repair ID: ") + display(id));
    if (!r.repairs.empty()) {
        std::cout << tr("\n修复预览（仅新建缺失目录及其父目录，权限 0700，不改启动文件）\n",
            "\nRepair preview (only create missing directories and their parents with mode 0700; no startup file changes)\n");
        for (const auto &item : r.repairs) {
            if (!selected.empty() && !std::ranges::contains(selected, item.id))
                continue;
            std::cout << "  [" << item.id << tr("] 创建目录：", "] Create directory: ") << display(item.target.native())
                      << '\n';
            if (!fix || dry)
                continue;
            if (!interactive())
                throw runtime_error(tr("doctor --fix 需要交互终端逐项确认；仅预览请加 --dry-run",
                    "doctor --fix requires an interactive terminal to confirm each repair. Use --dry-run to preview only."));
            if (confirm(false)) {
                directory(item.target, true);
                progress(tr("已创建：", "Created: ") + display(item.target.native()));
            }
        }
    }
    if (!fix || dry)
        std::cout << tr("仅诊断和预览，未修改环境。可用 doctor --fix 逐项确认修复。\n",
            "Diagnostics and preview only. No changes made. Run doctor --fix to confirm each repair.\n");
    else if (r.repairs.empty())
        std::cout << tr("没有可自动修复的项目。\n", "No automatic repairs available.\n");
}
} // namespace sl::health

export namespace sl {
void doctor(const System &s, const Strings &names, bool fix, bool dry, const Strings &selected) {
    if (!fix && !selected.empty())
        throw runtime_error(tr("doctor --only 需要同时指定 --fix", "doctor --only requires --fix"));
    for (const auto &name : names)
        if (name.empty() || name.contains('/') || name == "." || name == "..")
            throw runtime_error(tr("诊断参数应为命令名：", "Expected a command name for diagnostics: ") + health::display(name));
    health::Report report;
    std::cout << health::display(s.description()) << '\n';
    health::commands(s, names, report);
    std::cout << tr("\n【插件】\n", "\n[Plugins]\n");
    auto problems = plugin_diagnostics(s);
    for (const auto &problem : problems)
        report.issue(health::blocker, problem,
                     tr("相关插件或索引无法正常加载。", "The affected plugin or index cannot load correctly."),
                     tr("修正对应描述或依赖，再运行 plugin doctor。", "Fix the corresponding definition or dependency, then run plugin doctor."));
    if (problems.empty())
        progress(tr("插件与索引校验通过。", "Plugin and index validation passed."));
    health::configurations(s, report);
    health::session(report);
    std::cout << tr("\n诊断汇总：警告 ", "\nDiagnostic summary: warnings: ") << report.warnings <<
              tr(" · 阻塞错误 ", " · Blocking errors: ") << report.errors << '\n';
    health::repair(report, fix, dry, selected);
}
} // namespace sl
