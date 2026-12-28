module;
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>

export module starlight.desktop_theme;
import starlight.core;
import starlight.locale;
import starlight.desktop_plan;
import nlohmann.json;

namespace sl::theme_detail {
using json = nlohmann::json;

// Never load a user's Matugen configuration, templates or hooks. A pipe keeps
// the mandatory TOML config out of the filesystem, including in --dry-run.
json extract(const fs::path &matugen, const fs::path &image, const std::string &mode) {
    int fd[2];
    if (pipe2(fd, O_CLOEXEC))
        throw runtime_error(tr("无法创建 Matugen 配置管道", "Could not create the Matugen configuration pipe"));
    struct Reader {
        int fd;
        ~Reader() { close(fd); }
    } reader{fd[0]};
    constexpr std::string_view config = "[config]\n[templates]\n";
    auto n = write(fd[1], config.data(), config.size());
    close(fd[1]);
    std::string text;
    if (n != static_cast<ssize_t>(config.size()) ||
        run({matugen.string(), "image", image.string(), "--dry-run", "--config", "/dev/stdin",
             "--json", "hex", "--mode", mode, "--source-color-index", "0"}, true, &text, reader.fd))
        throw runtime_error(tr("Matugen 取色失败，请检查壁纸和 Matugen 4 版本，未更改主题",
                               "Matugen could not extract colors. Check the wallpaper and verify that Matugen 4 is installed. Theme unchanged."));
    return json::parse(text, nullptr, false);
}

// Only a regular file under real directories is eligible for integration.
// For formats without includes, keep the original rendering for comparison:
// a user edit (even to a previously generated file) opts the app out.
bool usable(DesktopPlan &p, const fs::path &path) {
    fs::path part;
    for (const auto &name : path) {
        part /= name;
        auto status = fs::symlink_status(part);
        if (!fs::exists(status))
            return true;
        if (part == path ? !fs::is_regular_file(status) : !fs::is_directory(status)) {
            p.notes.push_back(tr("保留链接或非普通配置：", "Keep symlink or non-regular configuration path: ") + part.string());
            return false;
        }
    }
    return true;
}

void integrate(DesktopPlan &p, const fs::path &path, const std::string &text,
               const fs::path &previous = {}) {
    if (!usable(p, path))
        return;
    if (!exists_any(path)) {
        p.file(path, text);
        return;
    }
    auto old = read_file(path);
    if (old == text)
        return;
    if (previous.empty() || !usable(p, previous) || !exists_any(previous) || read_file(previous) != old) {
        p.notes.push_back(tr("保留已有配置，未自动接入：", "Keep existing configuration without automatic integration: ") + path.string());
        return;
    }
    p.file(path, text, int(fs::status(path).permissions()) & 0777);
}

void include(DesktopPlan &p, const fs::path &path, const std::string &line, bool first) {
    if (!usable(p, path))
        return;
    std::string text;
    int mode = 0600;
    if (exists_any(path)) {
        text = read_file(path);
        if (text.contains(line))
            return;
        mode = int(fs::status(path).permissions()) & 0777;
    }
    if (first)
        text.insert(0, line + "\n");
    else {
        if (!text.empty() && text.back() != '\n')
            text += '\n';
        text += line + "\n";
    }
    p.file(path, std::move(text), mode);
}

bool compositor(const DesktopOptions &o) { return o.id == "niri" || o.id == "hyprland"; }

void wallpaper(DesktopPlan &p) {
    const auto &o = p.options;
    p.need("matugen", "matugen");
    if (compositor(o)) {
        if (o.dms)
            p.need("dms", {}, {}, "dms");
        else
            p.need("awww", "awww");
        auto script = p.s.bin / "sl-theme";
        if (!usable(p, script) || (exists_any(script) && read_file(script) != asset("desktop/sl-theme")))
            p.errors.push_back(tr("壁纸助手与已有文件冲突：", "Wallpaper helper conflicts with an existing file: ") + script.string());
        else
            p.file(script, std::string(asset("desktop/sl-theme")), 0700);
    } else if (o.id == "plasma") {
        p.need("plasma-apply-wallpaperimage", "plasma-workspace", "plasma-workspace", "plasma-workspace");
    } else if (o.id == "gnome") {
        p.need("gsettings", "glib2", "libglib2.0-bin", "glib2");
    } else {
        p.errors.push_back(tr("当前桌面不支持壁纸切换", "This desktop does not support wallpaper switching"));
    }
    p.notes.push_back(tr("Matugen 4 动态取色；部署后立即切换壁纸（需要目标会话），切换失败回滚配置：",
                         "Matugen 4 generates colors from the wallpaper. The wallpaper will change immediately after deployment in the target session. If that fails, configuration changes will be rolled back: ") + o.wallpaper);
}

std::string file_uri(const std::string &path) {
    std::string uri = "file://";
    constexpr auto hex = "0123456789ABCDEF";
    for (unsigned char c : path) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            std::string_view("/-._~").contains(char(c))) {
            uri += char(c);
        } else {
            uri += '%';
            uri += hex[c >> 4];
            uri += hex[c & 15];
        }
    }
    return uri;
}
} // namespace sl::theme_detail

namespace sl {
export void theme_plan(DesktopPlan &p) {
    using namespace theme_detail;
    const auto &o = p.options;
    const auto &config = p.s.config;
    auto dir = config / "starlight/theme";
    const bool dark = o.theme == "dark";
    const bool dynamic = !o.wallpaper.empty();
    json palette;
    if (dynamic) {
        wallpaper(p);
        auto image = fs::absolute(o.wallpaper);
        if (!fs::is_regular_file(image)) {
            p.errors.push_back(tr("壁纸必须是普通图片文件：", "Wallpaper must be a regular image file: ") + image.string());
            return;
        }
        auto matugen = executable("matugen");
        if (matugen.empty()) {
            p.notes.push_back(tr("安装 Matugen 4 后重新生成配色，未用静态主题代替",
                                 "Regenerate the palette after installing Matugen 4. No static theme was substituted."));
            return;
        }
        palette = extract(matugen, image, o.theme);
    }
    auto color = [&](const char *role, const char *night, const char *day) -> std::string {
        if (!dynamic)
            return dark ? night : day;
        const json::json_pointer key(std::string("/colors/") + role + "/" + o.theme + "/color");
        if (palette.contains(key)) {
            const auto &value = palette.at(key);
            if (value.is_string()) {
                const auto &s = value.get_ref<const std::string &>();
                if (s.size() == 7 && s[0] == '#' && s.find_first_not_of("0123456789ABCDEFabcdef", 1) == s.npos)
                    return s;
            }
        }
        throw runtime_error(std::string(tr("Matugen 配色缺失或无效：", "Missing or invalid Matugen color: ")) + role + tr("，未更改主题", ". Theme unchanged."));
    };
    const auto bg = color("surface", "#101820", "#f7f9ff");
    const auto fg = color("on_surface", "#e0e8f0", "#16212c");
    const auto accent = color("primary", "#89d4ff", "#005f86");
    const auto on = color("on_primary", "#003549", "#ffffff");
    const auto secondary = color("secondary", "#b5ccde", "#426273");
    const auto outline = color("outline", "#8896a2", "#6e7a84");
    const auto panel = color("surface_container", "#1d2933", "#e9eff6");
    const auto error = color("error", "#ffb4ab", "#ba1a1a");
    p.notes.push_back(tr("主题：", "Theme: ") + o.theme + tr(" · 强调色 ", " · Accent ") + accent + tr(" · GTK / Qt（GTK3 平台插件或 Plasma）· Adwaita 图标和指针；重新打开应用或登录后生效",
                                                                " · GTK / Qt (GTK3 platform plugin or Plasma) · Adwaita icons and cursor. Restart applications or log in again to apply."));

    if (o.id == "gnome")
        p.notes.push_back(tr("保留 GNOME 系统外观偏好；使用 libadwaita 的应用可能仍跟随系统明暗模式。",
                             "Keep GNOME appearance preferences. Apps using libadwaita may still follow the system light or dark mode."));
    const std::string gtk = std::string("[Settings]\ngtk-theme-name=Adwaita\ngtk-icon-theme-name=Adwaita\n"
                                        "gtk-cursor-theme-name=Adwaita\ngtk-cursor-theme-size=24\n"
                                        "gtk-application-prefer-dark-theme=") + (dark ? "1\n" : "0\n");
    p.file(dir / "gtk.ini", gtk);
    p.file(dir / "gtk.css", "@define-color accent_color " + accent + ";\n@define-color accent_bg_color " +
           accent + ";\n@define-color accent_fg_color " + on + ";\n@define-color theme_selected_bg_color " +
           accent + ";\n@define-color theme_selected_fg_color " + on + ";\n@define-color window_bg_color " +
           bg + ";\n@define-color window_fg_color " + fg + ";\n");
    for (auto name : {"gtk-3.0", "gtk-4.0"}) {
        integrate(p, config / name / "settings.ini", gtk, dir / "gtk.ini");
        include(p, config / name / "gtk.css", "@import url(\"../starlight/theme/gtk.css\");", true);
    }
    if (o.id == "plasma") {
        std::string kde = "[General]\nColorScheme=Starlight\n[Icons]\nTheme=Adwaita\n";
        for (auto group : {"Window", "View", "Button", "Selection"}) {
            bool selected = std::string_view(group) == "Selection";
            kde += std::string("[Colors:") + group + "]\nBackgroundNormal=" + (selected ? accent : bg) +
                   "\nForegroundNormal=" + (selected ? on : fg) + "\nDecorationFocus=" + accent + "\n";
        }
        auto scheme = p.s.data.parent_path() / "color-schemes/Starlight.colors";
        integrate(p, config / "kdeglobals", kde, dir / "kdeglobals");
        integrate(p, scheme, kde, dir / "kdeglobals");
        p.file(dir / "kdeglobals", std::move(kde));
        integrate(p, config / "kcminputrc", "[Mouse]\ncursorTheme=Adwaita\ncursorSize=24\n");
    }
    if (compositor(o)) {
        p.file(dir / "session", o.id + " " + o.theme + (o.dms ? " dms" : " awww") +
                                (dynamic ? " dynamic\n" : " static\n"));
        if (o.id == "niri") {
            p.file(dir / "niri.kdl", "layout {\n    focus-ring {\n        active-color \"" + accent +
                   "\"\n        inactive-color \"" + outline + "\"\n    }\n}\n"
                   "cursor {\n    xcursor-theme \"Adwaita\"\n    xcursor-size 24\n}\n"
                   "environment {\n    QT_QPA_PLATFORMTHEME \"gtk3\"\n    XCURSOR_THEME \"Adwaita\"\n" +
                   (o.dms ? "    DMS_DISABLE_MATUGEN \"1\"\n" : "") + "}\n");
        } else if (p.hypr_lua) {
            p.file(dir / "hyprland.lua", "hl.config({general={col={active_border='rgb(" + accent.substr(1) +
                   ")', inactive_border='rgb(" + outline.substr(1) + ")'}}})\n"
                   "hl.env('QT_QPA_PLATFORMTHEME', 'gtk3')\nhl.env('XCURSOR_THEME', 'Adwaita')\nhl.env('XCURSOR_SIZE', '24')\n" +
                   (o.dms ? "hl.env('DMS_DISABLE_MATUGEN', '1')\n" : ""));
        } else {
            p.file(dir / "hyprland.conf", "general {\n    col.active_border = rgb(" + accent.substr(1) +
                   ")\n    col.inactive_border = rgb(" + outline.substr(1) + ")\n}\n"
                   "env = QT_QPA_PLATFORMTHEME,gtk3\nenv = XCURSOR_THEME,Adwaita\nenv = XCURSOR_SIZE,24\n" +
                   (o.dms ? "env = DMS_DISABLE_MATUGEN,1\n" : ""));
        }
    }
    if (o.dms) {
        const json theme = {{"name", "Starlight " + o.theme}, {"primary", accent}, {"primaryText", on},
            {"primaryContainer", color("primary_container", "#004c69", "#c4e7ff")},
            {"secondary", secondary}, {"surfaceTint", accent}, {"surface", bg}, {"surfaceText", fg},
            {"surfaceVariant", color("surface_variant", "#3e4850", "#dce4eb")},
            {"surfaceVariantText", color("on_surface_variant", "#bec8d1", "#404a52")},
            {"surfaceContainerLowest", color("surface_container_lowest", "#0a1017", "#ffffff")},
            {"surfaceContainerLow", color("surface_container_low", "#161f28", "#f0f4fa")},
            {"surfaceContainer", panel}, {"surfaceContainerHigh", color("surface_container_high", "#26333e", "#e2e9f0")},
            {"surfaceContainerHighest", color("surface_container_highest", "#313e49", "#dbe2ea")},
            {"background", bg}, {"backgroundText", fg}, {"outline", outline}, {"error", error}};
        p.file(dir / "dms.json", theme.dump(2) + "\n");
        const json settings = {{"currentThemeName", "custom"}, {"customThemeFile", (dir / "dms.json").string()}};
        integrate(p, config / "dms/config.d/starlight-theme.json", settings.dump(2) + "\n");
    }
    p.file(dir / "kitty.conf", "foreground " + fg + "\nbackground " + bg + "\ncursor " + accent +
           "\ncursor_text_color " + on + "\nselection_background " + accent + "\nselection_foreground " +
           on + "\ncolor1 " + error + "\ncolor4 " + accent + "\ncolor6 " + secondary + "\n");
    include(p, config / "kitty/kitty.conf", "include ../starlight/theme/kitty.conf", false);
    auto render = [&](const char *file, const char *target, std::string text) {
        integrate(p, config / target, text, dir / file);
        p.file(dir / file, std::move(text));
    };
    render("starship.toml", "starship.toml", "[directory]\nstyle = 'bold " + accent +
           "'\n[git_branch]\nstyle = 'bold " + secondary + "'\n[character]\nsuccess_symbol = '[>](bold " +
           accent + ")'\nerror_symbol = '[>](bold " + error + ")'\n");
    render("yazi.toml", "yazi/theme.toml", "[app]\noverall = { bg = '" + bg + "' }\n[mgr]\ncwd = { fg = '" +
           accent + "', bold = true }\nborder_style = { fg = '" + outline +
           "' }\n[mode]\nnormal_main = { fg = '" + on + "', bg = '" + accent + "', bold = true }\n");
    render("nvim.lua", "nvim/plugin/starlight.lua", "vim.o.termguicolors = true\nvim.o.background = '" + o.theme +
           "'\nlocal hl = vim.api.nvim_set_hl\nhl(0, 'Normal', { fg = '" + fg + "', bg = '" + bg +
           "' })\nhl(0, 'Visual', { fg = '" + on + "', bg = '" + accent +
           "' })\nhl(0, 'StatusLine', { fg = '" + accent + "', bg = '" + panel +
           "' })\nhl(0, 'Function', { fg = '" + accent + "' })\nhl(0, 'ErrorMsg', { fg = '" + error + "' })\n");
}

// Last step of the caller's deployment transaction. Never run a setter in preview.
export void theme_commit(const DesktopPlan &p) {
    const auto &o = p.options;
    auto image = fs::absolute(o.wallpaper).string();
    if (o.id == "plasma")
        checked({"plasma-apply-wallpaperimage", image});
    else if (o.id == "gnome")
        checked({"gsettings", "set", "org.gnome.desktop.background",
                 o.theme == "dark" ? "picture-uri-dark" : "picture-uri", theme_detail::file_uri(image)});
    else
        checked({(p.s.bin / "sl-action").string(), "set-wallpaper", o.dms ? "dms" : "awww", image});
}
} // namespace sl
