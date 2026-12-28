module;
#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>
#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/terminal.hpp>
export module starlight.desktop;
import starlight.core;
import starlight.locale;
import starlight.packages;
import starlight.deploy;
import starlight.desktop_plan;
import starlight.compositors;
import starlight.desktop_theme;
import starlight.desktop_language;

namespace sl::desktop {
enum class Support { primary, experimental, inventory };
struct Session {
    std::string id, title, registered;
    Requirement launcher;
    Support support;
};
const std::array<Session, 8> sessions{{
    {"none", "无桌面", "", {}, Support::primary},
    {"niri", "Niri", "niri", {"niri", "niri", "niri", "niri"}, Support::primary},
    {"hyprland", "Hyprland", "hyprland", {"Hyprland", "hyprland", "hyprland", "hyprland"}, Support::experimental},
    {"plasma", "KDE Plasma", "plasma", {"startplasma-wayland", "plasma-workspace", "plasma-workspace", "plasma-workspace-wayland"}, Support::experimental},
    {"gnome", "GNOME", "gnome", {"gnome-session", "gnome-session", "gnome-session", "gnome-session-wayland-session"}, Support::experimental},
    {"sway", "Sway", "sway", {"sway", "sway", "sway", "sway"}, Support::inventory},
    {"xfce", "XFCE", "xfce", {"startxfce4", "xfce4-session", "xfce4-session", "xfce4-session"}, Support::inventory},
    {"cinnamon", "Cinnamon", "cinnamon", {"cinnamon-session", "cinnamon", "cinnamon", "cinnamon"}, Support::inventory},
}};
const std::string &provider(const System &s, const Requirement &r) {
    static const std::string none;
    if (s.arch != "amd64" && s.arch != "arm64")
        return none;
    if (s.manager == "pacman")
        return r.pacman;
    if (s.manager == "apt")
        return r.apt;
    if (s.manager == "dnf")
        return r.dnf;
    return none;
}
// No repository refresh, installation, or probing a running display manager.
bool in_repo(const System &s, const std::string &package) {
    if (package.empty())
        return false;
    if (s.manager == "dnf")
        return !run({"dnf", "--cacheonly", "-q", "list", "--available", package}, true);
    Item probe;
    probe.pkg = package;
    return available(s, probe);
}

const char *session_title(const Session &session) {
    return session.id == "none" ? tr(session.title.c_str(), "No desktop") : session.title.c_str();
}

std::string session_status(const System &s, const Session &session) {
    if (session.id == "none")
        return tr("保持现状 · 不安装图形依赖", "Keep current setup · No graphical dependencies will be installed");
    const auto &r = session.launcher;
    std::string result = session.support == Support::inventory ? tr("未验证 · 仅检测", "Unverified · Detection only") :
                         session.support == Support::experimental ? tr("未验证 · 实验预设", "Unverified · Experimental preset") : tr("优先预设", "Preferred preset");
    const auto &package = provider(s, r);
    if (!executable(r.command).empty())
        result += tr(" · 已安装 ", " · Installed: ") + r.command;
    else if (package.empty())
        result += tr(" · 无平台映射 ", " · No package mapping for ") + s.distro + "/" + s.arch;
    else if (in_repo(s, package))
        result += tr(" · 软件源有 ", " · Available in repository: ") + package;
    else
        result += tr(" · 未安装，软件源缓存未找到 ", " · Not installed or found in repository cache: ") + package;
    auto entry = session.registered + ".desktop";
    if (fs::is_regular_file(fs::path("/usr/share/wayland-sessions") / entry))
        result += tr(" · 已注册 Wayland", " · Wayland session registered");
    else if (fs::is_regular_file(fs::path("/usr/share/xsessions") / entry))
        result += tr(" · 已注册 X11", " · X11 session registered");
    else
        result += tr(" · 未找到登录项", " · No login entry found");
    return result;
}

std::string select(const System &s, bool experimental, bool list) {
    using namespace ftxui;
    Strings states;
    for (auto &session : sessions)
        states.push_back(session_status(s, session));
    if (list || !interactive()) {
        std::cout << s.description() << '\n';
        for (size_t k = 0; k < sessions.size(); ++k)
            std::cout << sessions[k].id << '\t' << session_title(sessions[k]) << '\t' << states[k] << '\n';
        progress(tr("只读检测 · 桌面入口不代表完整依赖或图形验收通过。预览：starlight desktop niri --dry-run",
                    "Read-only check · A desktop entry does not guarantee that all dependencies are installed or that the session works. Preview: starlight desktop niri --dry-run"));
        return {};
    }
    auto app = App::Fullscreen();
    app.TrackMouse(false);
    auto quit = app.ExitLoopClosure();
    int current = 0;
    std::string result;
    auto enabled = [&](const Session &session) {
        return session.support == Support::primary || (experimental && session.support == Support::experimental);
    };
    auto view = Renderer([&] {
        auto [width, height] = Terminal::Size();
        const auto accent = sl::color() ? Color::RGB(84, 210, 248) : Color::Default;
        Elements items;
        const int visible = std::clamp(height - 10, 1, int(sessions.size()));
        int first = std::clamp(current - visible / 2, 0, int(sessions.size()) - visible);
        for (int i = first; i < first + visible; ++i) {
            auto &session = sessions[i];
            auto title = text(std::string(i == current ? " › " : "   ") + session_title(session)) | size(WIDTH, EQUAL, 18);
            auto hint = text(enabled(session) ? tr("预览计划", "Preview plan") : session.support == Support::experimental ? tr("需 --experimental", "Needs --experimental") : tr("仅检测", "Detection only"));
            auto row = hbox({title, filler(), hint, text(" ")});
            if (i == current)
                row |= ftxui::color(accent) | bold | inverted;
            else if (!enabled(session))
                row |= dim;
            items.push_back(std::move(row));
        }
        auto body = vbox({text(" " + s.description()), separator(), vbox(std::move(items)), separator(),
                          paragraph(states[current]), text(tr(" ↑↓ 选择 · Enter 预览 · q 返回", " ↑↓ Select · Enter Preview · q Back")) | ftxui::color(accent)});
        return window(text(tr(" Starlight · 桌面环境 ", " Starlight · Desktop environments ")) | bold, std::move(body)) |
               size(WIDTH, EQUAL, std::min(80, std::max(18, width - 2))) | center;
    });
    auto picker = CatchEvent(view, [&](Event e) {
        if (e == Event::Escape || e == Event::Character('q'))
            quit();
        else if (e == Event::ArrowUp || e == Event::Character('k'))
            current = std::max(0, current - 1);
        else if (e == Event::ArrowDown || e == Event::Character('j'))
            current = std::min(int(sessions.size()) - 1, current + 1);
        else if (e == Event::Return && enabled(sessions[current])) {
            result = sessions[current].id;
            quit();
        } else
            return false;
        return true;
    });
    app.Loop(picker);
    return result;
}

// Keep the display manager, existing sessions and default applications intact.
// The optional TTY entry runs only when the user invokes it outside a session.
void full_session(DesktopPlan &p) {
    bool plasma = p.options.id == "plasma";
    const auto &s = p.s;
    const std::string cmd = plasma ? "startplasma-wayland" : "gnome-session --session=gnome";
    auto path = s.bin / ("sl-session-" + p.options.id);
    p.file(path, "#!/bin/sh\nset -eu\n"
                 "if [ -n \"${WAYLAND_DISPLAY:-}${DISPLAY:-}${XDG_CURRENT_DESKTOP:-}\" ]; then\n"
                 "  echo '请先注销并返回本地 TTY，不在已有桌面中启动新会话。' >&2; exit 1\nfi\n"
                 "export XDG_SESSION_TYPE=wayland\nexport XDG_CURRENT_DESKTOP=" + std::string(plasma ? "KDE" : "GNOME") +
                 "\nif [ -z \"${DBUS_SESSION_BUS_ADDRESS:-}\" ]; then exec dbus-run-session -- " + cmd +
                 "; fi\nexec " + cmd + "\n", 0700);
    p.notes.push_back(tr("优先使用登录器的 Wayland 入口；独立会话启动脚本：",
                         "Use the Wayland entry in your display manager when possible. Standalone session script: ") + path.string());
    if (!plasma)
        p.notes.push_back(tr("GNOME 51 需要登录器注册 Wayland 会话，仅在普通 TTY 设置环境变量可能无法启动。",
                             "GNOME 51 requires a Wayland session registered by the display manager. Setting environment variables in a TTY alone may not be enough."));
    p.notes.push_back(tr("保留默认应用与显示管理器，不改 mimeapps.list",
                         "Keep default applications and display manager. Leave mimeapps.list unchanged."));
    if (executable(plasma ? "kwin_wayland" : "gnome-shell").empty())
        p.notes.push_back(plasma ? tr("未检测到 kwin_wayland，请确认 Plasma 会话完整",
                                      "kwin_wayland not found. Check that the Plasma session is fully installed.") : tr("未检测到 gnome-shell，请确认 GNOME 会话完整",
                                                                            "gnome-shell not found. Check that the GNOME session is fully installed."));
    constexpr auto shell = "/usr/share/plasma/shells/org.kde.plasma.desktop/metadata.json";
    if (plasma && !fs::is_regular_file(shell))
        p.notes.push_back(tr("未检测到 Plasma 桌面外壳，请确认已安装 plasma-desktop，仅有工作区无法启动完整桌面。",
                             "Plasma shell not found. Check that plasma-desktop is installed. The workspace alone cannot start a full desktop."));
    if (p.options.with_deps) {
        if (plasma) {
            p.need(std::string("file:") + shell, "plasma-desktop", "plasma-desktop", "plasma-desktop");
            p.need("kwin_wayland", "kwin", "kwin-wayland", "kwin-wayland");
            p.need("plasmashell", "plasma-workspace", "plasma-workspace", "plasma-workspace");
        } else {
            p.need("gnome-shell", "gnome-shell", "gnome-shell", "gnome-shell");
        }
        p.need("dbus-run-session", "dbus", "dbus-daemon", "dbus-daemon");
    }
}

DesktopPlan prepare(const System &s, const DesktopOptions &o, const Session &session) {
    DesktopPlan p{s, o};
    if (o.id == "none") {
        if (o.dms || o.orbit || o.bgpicker || o.chinese || !o.theme.empty() || !o.wallpaper.empty() || o.theme_only)
            throw runtime_error(tr("无桌面不能与图形组件或主题选项组合",
                                   "Cannot combine 'none' with graphical components or theme options"));
        p.notes.push_back(tr("保持现状，不卸载或切换当前桌面", "Keep the current desktop without removing or switching it"));
        return p;
    }
    bool tiling = o.id == "niri" || o.id == "hyprland";
    if (!tiling && (o.dms || o.bgpicker || o.orbit))
        throw runtime_error(tr("DMS、BgPicker 和 Orbit 仅支持 Niri 或 Hyprland",
                               "DMS, BgPicker and Orbit require Niri or Hyprland"));
    if (o.theme_only && (o.chinese || o.orbit || o.bgpicker))
        throw runtime_error(tr("--theme-only 不更改输入法或启动器", "--theme-only cannot change the input method or launcher"));
    if ((!o.theme.empty() || o.theme_only || !o.wallpaper.empty()) && o.theme != "dark" && o.theme != "light")
        throw runtime_error(tr("请指定 --theme dark 或 --theme light", "Specify --theme dark or --theme light"));
    if (o.id == "hyprland") {
        // Use the installed compositor's example, not a user's possibly stale entry.
        const auto bin = executable("Hyprland");
        p.hypr_lua = !bin.empty() && fs::is_regular_file(bin.parent_path().parent_path() / "share/hypr/hyprland.lua");
    }
    if (o.theme_only) {
        if (tiling && access((s.bin / "sl-action").c_str(), X_OK) != 0)
            throw runtime_error(tr("未找到已部署的 sl-action，请先部署桌面", "sl-action not found. Deploy the desktop first."));
    } else {
        p.requirements.push_back(session.launcher);
        p.notes.push_back(session_status(s, session));
        p.notes.push_back(tr("不更改默认登录会话，不自动注销；请在下次登录时手动选择 ",
                             "The default session will not change and you will not be logged out. At next login, select ") + session.title);
        if (tiling)
            compositor_plan(p);
        else
            full_session(p);
        if (o.chinese)
            language_plan(p);
    }
    if (!o.theme.empty())
        theme_plan(p);
    return p;
}

void heading(std::string_view text) {
    if (color())
        std::cout << "\033[1;38;2;84;210;248m";
    std::cout << "\n  " << text << (color() ? "\033[0m\n" : "\n");
}
Strings preview(DesktopPlan &p) {
    const auto &s = p.s;
    heading(tr("软件", "Software"));
    Strings packages;
    std::set<std::string> seen;
    if (p.requirements.empty())
        progress(tr("无新增依赖", "No new dependencies"));
    for (const auto &r : p.requirements) {
        if (!seen.insert(r.command).second)
            continue;
        fs::path installed;
        if (r.command.starts_with("file:")) {
            fs::path path = r.command.substr(5);
            if (fs::is_regular_file(path))
                installed = path;
        } else {
            installed = executable(r.command);
        }
        if (!installed.empty()) {
            progress(r.command + tr(" · 已安装 ", " · Installed: ") + installed.string());
            continue;
        }
        const auto &pkg = provider(s, r);
        std::string reason;
        if (!in_repo(s, pkg)) {
            reason = pkg.empty() ? tr("没有已确认的软件源映射", "No confirmed repository mapping") : tr("软件源缓存未找到 ", "Not found in repository cache: ") + pkg;
            if (s.manager == "dnf" && (pkg == "dms" || pkg == "satty")) {
                reason += tr("；请核对第三方 COPR 和本用户的 DNF 缓存：", "; check the third-party COPR and your DNF cache: ");
                reason += pkg == "dms" ? "duxlabs/dms" : "mineiro/hyprland";
            }
        } else if (!p.options.with_deps)
            reason = tr("可通过 --with-deps 安装 ", "Use --with-deps to install ") + pkg;
        else {
            if (!std::ranges::contains(packages, pkg))
                packages.push_back(pkg);
            progress(r.command + tr(" · 待安装 ", " · To install: ") + s.manager + " " + pkg);
            continue;
        }
        p.errors.push_back(tr("缺少 ", "Missing: ") + r.command + " · " + reason);
    }
    heading(tr("配置", "Configuration"));
    if (p.files.empty())
        progress(tr("无变更", "No changes"));
    std::set<fs::path> targets;
    for (auto &f : p.files) {
        const auto &path = f.target;
        auto st = fs::symlink_status(path);
        if (!targets.insert(path).second || !path.is_absolute() || path.lexically_normal() != path ||
            overlap(path, s.state) || (fs::exists(st) && !fs::is_regular_file(st))) {
            p.errors.push_back(tr("目标冲突，拒绝写入：", "Conflicting target. Refusing to write: ") + path.string());
            continue;
        }
        // Session commands are published on the user's PATH. A same-name
        // executable is not ours merely because it lives in XDG_BIN_HOME.
        if (path.parent_path() == s.bin && fs::exists(st) &&
            (fs::file_size(path) != f.content.size() || read_file(path) != f.content)) {
            p.errors.push_back(tr("保留已有命令，拒绝覆盖：", "Refusing to overwrite existing command: ") + path.string());
            continue;
        }
        for (auto parent = path.parent_path(); parent.has_relative_path(); parent = parent.parent_path()) {
            auto dir = fs::symlink_status(parent);
            if (fs::exists(dir) && !fs::is_directory(dir)) {
                p.errors.push_back(tr("父目录含链接或非目录：", "Parent path is a symlink or not a directory: ") + parent.string());
                break;
            }
        }
        progress(std::string(fs::exists(st) ? tr("已有 · 变更前备份 ", "Existing · Back up before changes: ") : tr("新增 ", "New: ")) + path.string());
    }
    heading(tr("会话", "Session"));
    for (auto &note : p.notes)
        progress(note);
    if (!p.errors.empty()) {
        heading(tr("阻塞项", "Blockers"));
        for (const auto &reason : p.errors)
            progress(reason);
    }
    if (!packages.empty())
        progress(tr("软件安装是系统事务，配置恢复不会卸载系统包。",
                    "Packages are installed system-wide. Restoring the configuration will not uninstall them."));
    return packages;
}

std::string deploy_files(const DesktopPlan &p) {
    const auto &s = p.s;
    Temp stage(s.data);
    std::vector<Entry> entries;
    entries.reserve(p.files.size());
    for (auto &file : p.files) {
        auto source = stage.path / std::to_string(entries.size());
        write_file(source, file.content, file.mode);
        entries.push_back({source, file.target});
    }
    return apply(s, entries, "copy");
}

int commit(const DesktopPlan &p) {
    auto backup = deploy_files(p);
    if (!p.options.wallpaper.empty()) {
        try {
            theme_commit(p);
        } catch (const std::exception &e) {
            if (!backup.empty()) {
                try {
                    restore(p.s, backup);
                } catch (const std::exception &rollback) {
                    throw runtime_error(std::string(e.what()) + tr("；恢复失败：", "; restore failed: ") + rollback.what() + tr("，备份 ", "; backup: ") + backup);
                }
            }
            throw runtime_error(std::string(e.what()) + tr("；保留原主题配置", "; original theme configuration retained"));
        }
    }
    if (!backup.empty())
        progress(tr("恢复配置：starlight restore ", "Restore configuration: starlight restore ") + backup);
    else
        progress(tr("配置无变化", "Configuration unchanged"));
    return 0;
}

int finish(DesktopPlan plan, bool yes) {
    if (!preview(plan).empty() || !plan.errors.empty())
        throw runtime_error(tr("安装后仍有缺失项，未部署桌面配置",
                               "Some requirements are still missing after installation. Desktop configuration not deployed."));
    return confirm(yes) ? commit(plan) : 0;
}
} // namespace sl::desktop

export namespace sl {
int desktop_command(const System &s, DesktopOptions &o, bool list, bool dry, bool yes) {
    using namespace desktop;
    if (list || o.id.empty()) {
        o.id = desktop::select(s, o.experimental, list);
        if (o.id.empty())
            return 0;
    }
    auto it = std::ranges::find(sessions, o.id, &Session::id);
    if (it == sessions.end())
        throw runtime_error(tr("未知桌面：", "Unknown desktop: ") + o.id + tr("，可用 desktop --list 查看清单", ". Run desktop --list to see available desktops."));
    if (it->support == Support::inventory)
        throw runtime_error(it->title + tr(" 未验证，仅提供兼容性检测", " is unverified. Only compatibility checks are available."));
    if (it->support == Support::experimental && !o.experimental && !o.theme_only && !dry)
        throw runtime_error(it->title + tr(" 尚未通过图形验收，需显式指定 --experimental",
                                           " has not passed graphical validation. Specify --experimental explicitly."));
    std::cout << "  " << session_title(*it) << " · " << s.description() << '\n';
    auto p = prepare(s, o, *it);
    auto packages = preview(p);
    if (dry || o.id == "none") {
        progress(tr("仅预览 · 未执行安装或部署。", "Preview only · Nothing installed or deployed."));
        return 0;
    }
    if (!p.errors.empty())
        throw runtime_error(tr("请先解决阻塞项，未部署配置", "Resolve the blockers first. Configuration not deployed."));
    if (!confirm(yes))
        return 0;
    Lock lock(s.state);
    if (!packages.empty()) {
        native(s, packages);
        // New applications can change detection, output geometry and theme files.
        return desktop::finish(prepare(s, o, *it), yes);
    }
    return desktop::commit(p);
}
} // namespace sl
