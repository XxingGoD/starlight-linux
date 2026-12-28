module;
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module starlight.compositors;
import starlight.core;
import starlight.locale;
import starlight.desktop_plan;
import starlight.actions;
import nlohmann.json;

namespace sl::compositor_detail {
using json = nlohmann::json;

// 仅使用当前启用的模式，不固化输出位置或禁用状态；接入新屏幕时由合成器自动布局。
std::string monitors(DesktopPlan &p, bool niri) {
    std::string text;
    // Probe the source compositor, not necessarily the destination preset.
    const bool from_niri = !env("NIRI_SOCKET").empty();
    const bool from_hypr = !env("HYPRLAND_INSTANCE_SIGNATURE").empty();
    const bool from_kde = !from_niri && !from_hypr && p.s.session.contains("KDE") &&
                          !env("WAYLAND_DISPLAY").empty();
    if (from_niri || from_hypr || from_kde) {
        const auto raw = from_niri ? capture({"niri", "msg", "--json", "outputs"})
                       : from_hypr ? capture({"hyprctl", "-j", "monitors"})
                                   : capture({"kscreen-doctor", "-j"});
        auto data = json::parse(raw, nullptr, false);
        if (from_kde && (!data.is_object() || !data.contains("outputs")))
            data = nullptr;
        const auto &outputs = from_kde && data.is_object() ? data.at("outputs") : data;
        if (from_niri ? outputs.is_object() : outputs.is_array()) {
            for (auto i = outputs.begin(); i != outputs.end(); ++i) {
                try {
                    const auto &output = *i;
                    const auto &name = from_niri ? i.key() : output.at("name").get_ref<const std::string &>();
                    if (name.empty() || name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                            "abcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
                        continue;
                    const json *mode = &output;
                    if (from_niri) {
                        if (!output.at("current_mode").is_number_unsigned())
                            continue;
                        mode = &output.at("modes").at(output.at("current_mode").get<size_t>());
                    } else if (from_kde) {
                        if (!output.value("connected", false) || !output.value("enabled", false))
                            continue;
                        const auto &modes = output.at("modes");
                        auto active = std::find_if(modes.begin(), modes.end(), [&](const auto &m) {
                            return m.at("id") == output.at("currentModeId");
                        });
                        if (active == modes.end())
                            continue;
                        mode = &*active;
                    } else if (output.value("disabled", false)) {
                        continue;
                    }
                    const auto &size = from_kde ? mode->at("size") : *mode;
                    const auto &w = size.at("width"), &h = size.at("height");
                    auto hz = from_niri ? mode->at("refresh_rate").get<double>() / 1000.0
                                        : mode->at("refreshRate").get<double>();
                    auto scale = (from_niri ? output.at("logical") : output).at("scale").get<double>();
                    if (!w.is_number_unsigned() || !h.is_number_unsigned() || w < 1 || h < 1 ||
                        w > 65535 || h > 65535 || hz < 1 || hz > 2000 || scale < 0.5 || scale > 10)
                        continue;
                    auto resolution = std::format("{}x{}@{:.3f}", w.get<unsigned>(), h.get<unsigned>(), hz);
                    p.notes.push_back(std::vformat(tr("显示器 {}：{}，缩放 {}", "Monitor {}: {}, scale {}"), std::make_format_args(name, resolution, scale)));
                    if (niri)
                        text += std::format("output \"{}\" {{ mode \"{}\"; scale {}; }}\n", name, resolution, scale);
                    else if (p.hypr_lua)
                        text += std::format("hl.monitor({{output='{}', mode='{}', position='auto', scale={}}})\n", name, resolution, scale);
                    else
                        text += std::format("monitor = {},{},auto,{}\n", name, resolution, scale);
                } catch (const json::exception &) {
                    // 断开的输出或未知的 IPC 数据格式不能影响其他屏幕。
                    continue;
                }
            }
        }
    }
    if (text.empty())
        p.notes.emplace_back(tr("未检测到当前会话的有效显示器，分辨率、刷新率与缩放将由合成器自动选择。",
                                "No valid monitor detected in the current session. The compositor will choose the resolution, refresh rate and scale automatically."));
    if (!niri)
        text += p.hypr_lua ? "hl.monitor({output='', mode='preferred', position='auto', scale='auto'})\n"
                           : "monitor = ,preferred,auto,auto\n";
    return text;
}

std::string native_action(std::string_view key, bool niri, bool lua) {
    struct Action {
        std::string_view key;
        const char *niri, *hypr, *lua;
    };
    constexpr Action native[] = {
        {"Mod+Q", "close-window", "killactive,", "window.close()"},
        {"Mod+F", "fullscreen-window", "fullscreen, 0", "window.fullscreen()"},
        {"Mod+V", "toggle-window-floating", "togglefloating,", "window.float({action='toggle'})"},
        {"Mod+Left", "focus-column-left", "movefocus, l", "focus({direction='left'})"},
        {"Mod+Right", "focus-column-right", "movefocus, r", "focus({direction='right'})"},
        {"Mod+Up", "focus-window-up", "movefocus, u", "focus({direction='up'})"},
        {"Mod+Down", "focus-window-down", "movefocus, d", "focus({direction='down'})"},
        {"Mod+Shift+E", "quit", "exit,", "exit()"},
    };
    for (const auto &a : native)
        if (a.key == key)
            return niri ? a.niri : lua ? a.lua : a.hypr;
    auto prefix = key.substr(0, key.size() - 1);
    if ((prefix == "Mod+" || prefix == "Mod+Shift+") && key.back() >= '1' && key.back() <= '4') {
        bool move = prefix == "Mod+Shift+";
        if (niri)
            return std::format("{} \"desk-{}\"", move ? "move-window-to-workspace" : "focus-workspace", key.back());
        if (lua)
            return std::format("{}({{workspace={}}})", move ? "window.move" : "focus", key.back());
        return std::format("{}, {}", move ? "movetoworkspace" : "workspace", key.back());
    }
    throw runtime_error(tr("无法识别原生快捷键：", "Unknown native shortcut: ") + std::string(key));
}

std::string hypr_key(std::string_view key, bool lua) {
    std::string mods;
    while (key.contains('+')) {
        auto end = key.find('+');
        auto mod = key.substr(0, end);
        if (!mods.empty())
            mods += lua ? '+' : ' ';
        mods += mod == "Mod" ? "SUPER" : mod == "Alt" ? "ALT" : mod == "Ctrl" ? "CTRL" :
                mod == "Shift" ? "SHIFT" : mod;
        key.remove_prefix(end + 1);
    }
    return mods + (lua ? (mods.empty() ? "" : "+") : ", ") + std::string(key);
}

std::string shell_quote(std::string_view arg) {
    std::string quoted = "'";
    for (char c : arg) {
        if (c == '\'')
            quoted += "'\\''";
        else
            quoted += c;
    }
    quoted += '\'';
    return quoted;
}

// Niri 直接接收 argv；Hyprland 的 exec 参数先经 hyprlang 展开，再由 shell 解析。
std::string arguments(const Strings &argv, bool niri) {
    std::string text;
    for (const auto &arg : argv) {
        if (std::ranges::any_of(arg, [](unsigned char c) { return c < 32; }) ||
            (!niri && arg.find_first_of("#$") != std::string::npos))
            throw runtime_error(tr("合成器命令路径含控制字符或 Hyprland 保留字符 #、$",
                                   "Compositor command path contains control characters or characters reserved by Hyprland (# or $)"));
        if (!text.empty())
            text += ' ';
        text += niri ? json(arg).dump() : shell_quote(arg);
    }
    return text;
}

std::string bindings(DesktopPlan &p, bool niri) {
    std::string text = niri ? "binds {\n" : "";
    for (const auto &b : desktop_bindings(p)) {
        auto action = b.argv.empty() ? native_action(b.key, niri, p.hypr_lua) : arguments(b.argv, niri);
        if (p.hypr_lua) {
            if (!b.argv.empty())
                action = "exec_cmd(" + json(action).dump() + ")";
            text += "hl.bind('" + hypr_key(b.key, true) + "', hl.dsp." + action + ")\n";
            continue;
        }
        if (!b.argv.empty())
            action = (niri ? "spawn " : "exec, ") + action;
        if (niri)
            text += "    " + b.key + " hotkey-overlay-title=" + json(b.description).dump() + " { " + action + "; }\n";
        else
            text += "bind = " + hypr_key(b.key, false) + ", " + action + "\n";
    }
    if (niri)
        text += "}\n";
    return text;
}

std::string startup(DesktopPlan &p, bool niri) {
    std::string text;
    const auto script = p.s.bin / "starlight-session-start";
    auto launch = [&](const char *service) {
        auto cmd = arguments({script.string(), service}, niri);
        if (p.hypr_lua)
            text += "hl.on('hyprland.start', function() hl.exec_cmd(" + json(cmd).dump() + ") end)\n";
        else
            text += (niri ? "spawn-at-startup " : "exec-once = ") + cmd + "\n";
    };
    if (p.options.dms || p.options.chinese || !p.options.wallpaper.empty())
        p.file(script, std::string(asset("desktop/starlight-session-start")), 0700);
    if (p.options.chinese) {
        std::string vars;
        if (!std::getenv("XMODIFIERS"))
            vars += niri ? "    XMODIFIERS \"@im=fcitx\"\n" : p.hypr_lua ? "hl.env('XMODIFIERS', '@im=fcitx')\n" : "env = XMODIFIERS,@im=fcitx\n";
        if (!std::getenv("QT_IM_MODULE"))
            vars += niri ? "    QT_IM_MODULE \"fcitx\"\n" : p.hypr_lua ? "hl.env('QT_IM_MODULE', 'fcitx')\n" : "env = QT_IM_MODULE,fcitx\n";
        if (!vars.empty())
            text += niri ? "environment {\n" + vars + "}\n" : vars;
        launch("fcitx5");
    }
    if (p.options.dms) {
        p.need("dms", {}, {}, "dms");
        p.notes.emplace_back(tr("DMS：登录时复用已有服务或启动状态栏、锁屏、通知和控制中心；请勿另启通知守护程序。",
                                "DMS: At login, reuse the existing service or start the status bar, lock screen, notifications and control center. Do not start another notification daemon."));
        launch("dms");
    } else if (!p.options.wallpaper.empty()) {
        p.need("awww-daemon", "awww");
        launch("awww-daemon");
    }
    return text;
}

void entry(DesktopPlan &p, bool niri, const fs::path &preset) {
    const auto target = p.s.config / (niri ? "niri/config.kdl" : p.hypr_lua ? "hypr/hyprland.lua" : "hypr/hyprland.conf");
    const std::string directive = niri ? "include \"../starlight/niri/config.kdl\""
        : p.hypr_lua ? "dofile(" + json(preset.native()).dump() + ")"
                     : "source = ../starlight/hyprland/hyprland.conf";
    const std::string session = niri ? "Niri" : "Hyprland";
    const bool alternate = !niri && exists_any(target.parent_path() / (p.hypr_lua ? "hyprland.conf" : "hyprland.lua"));
    if (!alternate && !fs::is_symlink(target.parent_path()) && !exists_any(target)) {
        p.file(target, directive + "\n");
        p.notes.push_back(tr("新建入口，注销后在登录管理器中选择 ", "Create a new entry. After logging out, select the ") + session + tr(" 会话。", " session in your display manager."));
    } else {
        p.notes.push_back(tr("保留已有入口。可单独启动：", "Keep existing entry. To start separately, run: ") + std::string(niri ? "niri" : "Hyprland") +
                          " --config " + shell_quote(preset.native()));
        if (!alternate)
            p.notes.push_back(tr("从登录管理器使用：如尚未接入，请在 ", "To use the display manager, check ") + target.string() +
                              tr(" 中检查快捷键和自启动冲突后添加一行「",
                                 " for shortcut and autostart conflicts. If not already present, add the line “") + directive + tr("」，再登录 ", "”, then log in to ") + session + tr("。", "."));
        else
            p.notes.emplace_back(tr("检测到另一种格式的 Hyprland 入口，不自动接管或遮蔽原配置。",
                                    "Found a Hyprland entry in another format. The existing configuration will not be replaced or hidden."));
    }
}
} // namespace sl::compositor_detail

export namespace sl {
void compositor_plan(DesktopPlan &p) {
    using namespace compositor_detail;
    const bool niri = p.options.id == "niri";
    p.need("kitty", "kitty", "kitty", "kitty");
    p.need("satty", "satty", {}, "satty");
    p.need("wl-copy", "wl-clipboard", "wl-clipboard", "wl-clipboard");
    p.need("wl-paste", "wl-clipboard", "wl-clipboard", "wl-clipboard");
    if (p.options.orbit)
        p.need("orbit");
    if (p.options.bgpicker)
        p.need("bgpicker");

    auto preset = p.s.config / "starlight" / (niri ? "niri/config.kdl" : p.hypr_lua ? "hyprland/hyprland.lua" : "hyprland/hyprland.conf");
    auto text = monitors(p, niri);
    if (niri) {
        p.notes.emplace_back(tr("Niri 入口使用 include，需要 25.11 或更新版本。",
                                "The Niri entry uses include and requires version 25.11 or later."));
        text += R"(layout {
    gaps 8
    center-focused-column "on-overflow"
    default-column-width { proportion 0.5; }
)";
        if (p.options.dms)
            text += "    background-color \"transparent\"\n";
        text += R"(}
workspace "desk-1"
workspace "desk-2"
workspace "desk-3"
workspace "desk-4"
window-rule {
    match app-id="^kitty$"
    default-column-width { proportion 0.4; }
}
window-rule {
    match app-id="(?i)(^|[.])satty$"
    match app-id="firefox$" title="^Picture-in-Picture$"
    open-floating true
}
)";
        if (p.options.dms)
            text += R"(layer-rule {
    match namespace="^quickshell$"
    match namespace="^dms:blurwallpaper$"
    place-within-backdrop true
}
)";
        if (!p.options.theme.empty())
            text += "include \"../theme/niri.kdl\"\n";
    } else if (p.hypr_lua) {
        p.notes.emplace_back(tr("检测到 Hyprland Lua 配置，使用独立 Lua 预设。",
                                "Hyprland Lua configuration detected. Using a separate Lua preset."));
        text += "hl.config({general={gaps_in=4, gaps_out=8, border_size=2, layout='dwindle'}, decoration={rounding=8}})\n";
        if (!p.options.theme.empty())
            text += "dofile(" + json((p.s.config / "starlight/theme/hyprland.lua").native()).dump() + ")\n";
    } else {
        p.notes.emplace_back(tr("Hyprland 独立预设使用 hyprlang，需支持 .conf 配置的版本。",
                                "The standalone Hyprland preset uses hyprlang and requires a version that supports .conf files."));
        // source 对包含目录的整条路径做 glob 展开，不能让它加载其他用户文件。
        if (p.s.config.native().find_first_of("*?[]\\") != std::string::npos)
            p.errors.emplace_back(tr("Hyprland 配置目录不能包含 glob 通配符或转义符。",
                                     "The Hyprland configuration directory cannot contain glob wildcards or escape characters."));
        text += R"(general {
    gaps_in = 4
    gaps_out = 8
    border_size = 2
    layout = dwindle
}
decoration {
    rounding = 8
}
)";
        if (!p.options.theme.empty())
            text += "source = ../theme/hyprland.conf\n";
    }
    text += startup(p, niri);
    text += bindings(p, niri);
    p.file(preset, std::move(text));
    entry(p, niri, preset);
}
} // namespace sl
