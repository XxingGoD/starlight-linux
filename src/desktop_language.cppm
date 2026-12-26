module;
#include <algorithm>
#include <charconv>
#include <fcntl.h>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>
export module starlight.desktop_language;
import starlight.core;
import starlight.locale;
import starlight.desktop_plan;

namespace sl::language {
// Respect non-default XDG roots, including installations outside /usr.
fs::path installed(const char *variable, const char *defaults, const fs::path &relative) {
    auto value = env(variable);
    std::istringstream dirs(value.empty() ? defaults : value);
    for (std::string dir; std::getline(dirs, dir, ':');) {
        if (!dir.starts_with('/'))
            continue;
        auto file = fs::path(dir) / relative;
        if (fs::is_regular_file(file))
            return file;
    }
    return {};
}
fs::path data_file(const fs::path &relative) {
    return installed("XDG_DATA_DIRS", "/usr/local/share:/usr/share", relative);
}

void locale_plan(DesktopPlan &p) {
    p.need("locale", "glibc", "libc-bin", "glibc-common");
    auto command = executable("locale");
    if (command.empty())
        return;
    std::istringstream list(capture({command.string(), "-a"}));
    bool mainland = false, other = false;
    for (std::string line; std::getline(list, line);) {
        if (!line.starts_with("zh_") || line.size() < 6)
            continue;
        auto encoding = std::string_view(line).substr(5);
        if (encoding != ".utf8" && encoding != ".UTF-8" && encoding != ".utf-8" && encoding != ".UTF8")
            continue;
        if (line.starts_with("zh_CN"))
            mainland = true;
        else
            other = true;
    }
    if (!mainland) {
        p.notes.push_back(other ? tr("检测到其他地区中文 Locale，未检测到 zh_CN.UTF-8。",
                                     "Another Chinese locale is available, but zh_CN.UTF-8 was not found.")
                                : tr("未检测到中文 UTF-8 Locale。请先通过发行版启用 zh_CN.UTF-8。",
                                     "No Chinese UTF-8 locale found. Enable zh_CN.UTF-8 using your distribution's locale tools first."));
    } else {
        p.notes.push_back(tr("可用中文 Locale：zh_CN.UTF-8。", "Chinese locale available: zh_CN.UTF-8."));
    }
    for (auto name : {"LC_ALL", "LC_MESSAGES", "LANGUAGE", "LANG"}) {
        if (!env(name).empty()) {
            p.notes.push_back(std::string(tr("保留已有语言设置：", "Keeping existing language setting: ")) + name + tr("。不修改系统 Locale。", ". System locale unchanged."));
            return;
        }
    }
    auto target = p.s.config / "environment.d/60-starlight-locale.conf";
    if (!p.options.locale || exists_any(target) || exists_any(p.s.config / "locale.conf"))
        return;
    if (!mainland) {
        p.errors.push_back(tr("--locale 需要可用的 zh_CN.UTF-8；仅配置输入法和字体可用 --chinese。",
                              "--locale requires zh_CN.UTF-8. Use --chinese for input methods and fonts only."));
        return;
    }
    p.file(target, "LANG=${LANG:-zh_CN.UTF-8}\n");
    p.notes.push_back(tr("仅为未指定语言的用户服务提供 zh_CN.UTF-8 默认值。",
                         "Default to zh_CN.UTF-8 only for user services without a language setting."));
}

void input_plan(DesktopPlan &p) {
    p.need("fcitx5", "fcitx5", "fcitx5", "fcitx5");
    p.need("fcitx5-remote", "fcitx5", "fcitx5", "fcitx5");
    if (data_file("fcitx5/addon/rime.conf").empty())
        p.need("file:/usr/share/fcitx5/addon/rime.conf", "fcitx5-rime", "fcitx5-rime", "fcitx5-rime");
    auto profile = p.s.config / "fcitx5/profile";
    if (exists_any(profile)) {
        p.notes.push_back(tr("保留已有 Fcitx5 输入法组；若组中没有 Rime，请在 Fcitx5 配置中添加。",
                             "Keep existing Fcitx5 input method groups. If Rime is missing, add it in Fcitx5 settings."));
    } else {
        p.file(profile, R"([Groups/0]
Name=Default
Default Layout=us
DefaultIM=rime

[Groups/0/Items/0]
Name=keyboard-us
Layout=

[Groups/0/Items/1]
Name=rime
Layout=

[GroupOrder]
0=Default
)");
    }

    // GTK uses text-input-v3. On Plasma KWin must hand its Wayland socket to Fcitx.
    bool plasma = p.options.id == "plasma";
    auto input = p.s.config / "environment.d/60-starlight-input.conf";
    if (!exists_any(input)) {
        std::string settings;
        if (env("XMODIFIERS").empty())
            settings += "XMODIFIERS=${XMODIFIERS:-@im=fcitx}\n";
        if (!plasma && env("QT_IM_MODULE").empty())
            settings += "QT_IM_MODULE=${QT_IM_MODULE:-fcitx}\n";
        if (!settings.empty())
            p.file(input, std::move(settings));
    }
    if (plasma) {
        auto kwin = p.s.config / "kwinrc";
        auto entry = data_file("applications/org.fcitx.Fcitx5.desktop");
        if (!exists_any(kwin) && !entry.empty() &&
            entry.native().find_first_of("\r\n\\") == std::string::npos)
            p.file(kwin, "[Wayland]\nInputMethod=" + entry.string() + "\n");
        else
            p.notes.push_back(tr("Plasma：请在系统设置 → 虚拟键盘选择 Fcitx 5，由 KWin 启动，勿重复自启。",
                                 "Plasma: Select Fcitx 5 in System Settings → Virtual Keyboard. Let KWin start it and disable any duplicate autostart entry."));
    } else if (p.options.id == "gnome") {
        const fs::path autostart = "autostart/org.fcitx.Fcitx5.desktop";
        if (!exists_any(p.s.config / autostart) &&
            installed("XDG_CONFIG_DIRS", "/etc/xdg", autostart).empty())
            p.file(p.s.config / autostart, "[Desktop Entry]\nType=Application\nName=Fcitx 5\n"
                                            "TryExec=fcitx5\nExec=fcitx5 -d\nOnlyShowIn=GNOME;\n");
        p.notes.push_back(tr("GNOME：Fcitx5 使用 IBus 前端；Shell 候选框可能需要 Kimpanel 扩展。",
                             "GNOME: Fcitx5 uses the IBus frontend. The Shell candidate window may require the Kimpanel extension."));
    }
    p.notes.push_back(tr("重新登录后用 fcitx5-remote -n 检查输入法。GTK 使用 Wayland 原生输入，Qt 需 Fcitx 插件；"
                      "Electron 可使用 --ozone-platform=wayland --enable-wayland-ime --wayland-text-input-version=3，"
                      "Java/XWayland 可使用 _JAVA_AWT_WM_NONREPARENTING=1。首次使用请等待 Rime 完成部署。",
                         "After logging in again, run fcitx5-remote -n to check the input method. GTK uses native Wayland input; Qt requires the Fcitx plugin. "
                        "For Electron, try --ozone-platform=wayland --enable-wayland-ime --wayland-text-input-version=3. "
                        "For Java/XWayland, try _JAVA_AWT_WM_NONREPARENTING=1. On first use, wait for Rime to finish deploying."));
}

// Only scheme resources from an explicitly trusted source. Never import userdb,
// installation metadata, local patches, synchronized state or generated build files.
bool ice_resource(const fs::path &relative) {
    auto dir = relative.parent_path();
    const auto &name = relative.native();
    if (dir.empty())
        return name.ends_with(".schema.yaml") || name.ends_with(".dict.yaml") || name == "default.yaml" ||
               name == "symbols_v.yaml" || name == "symbols_caps_v.yaml" || name == "custom_phrase.txt";
    if (dir == "cn_dicts" || dir == "en_dicts")
        return name.ends_with(".dict.yaml") || (name.ends_with(".txt") && !name.ends_with(".userdb.txt"));
    if (dir == "lua" || dir == "lua/cold_word_drop")
        return name.ends_with(".lua");
    return dir == "opencc" && (name.ends_with(".json") || name.ends_with(".txt") || name.ends_with(".ocd2"));
}
bool import_ice(DesktopPlan &p, const fs::path &target) {
    auto source = fs::absolute(p.options.rime).lexically_normal();
    if (!fs::is_directory(fs::symlink_status(source)) ||
        !fs::is_regular_file(fs::symlink_status(source / "rime_ice.schema.yaml")) ||
        !fs::is_regular_file(fs::symlink_status(source / "rime_ice.dict.yaml"))) {
        p.errors.push_back(tr("--rime 需要本地雾凇拼音目录，含 rime_ice.schema.yaml 和 rime_ice.dict.yaml。",
                              "--rime requires a local rime-ice directory containing rime_ice.schema.yaml and rime_ice.dict.yaml."));
        return false;
    }
    const bool customized = exists_any(target / "default.custom.yaml");
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(source), end; it != end; ++it) {
        auto rel = it->path().lexically_relative(source);
        if (rel == "cn_dicts" || rel == "en_dicts" || rel == "lua" || rel == "lua/cold_word_drop" ||
            rel == "opencc") {
            if (!fs::is_directory(it->symlink_status())) {
                p.errors.push_back(tr("雾凇拼音资源目录无效或为链接：", "Invalid rime-ice resource directory or symlink: ") + rel.string());
                return false;
            }
            continue;
        }
        it.disable_recursion_pending();
        if (!ice_resource(rel) || (customized && rel == "default.yaml"))
            continue;
        if (!fs::is_regular_file(it->symlink_status())) {
            p.errors.push_back(tr("雾凇拼音资源必须为普通文件：", "The rime-ice resource must be a regular file: ") + rel.string());
            return false;
        }
        if (!exists_any(target / rel))
            files.push_back(std::move(rel));
    }
    std::ranges::sort(files);
    for (const auto &rel : files)
        p.file(target / rel, read_file(source / rel));
    p.notes.push_back(tr("仅补充缺少的雾凇拼音资源，保留同名文件及用户词库。Rime 会加载方案中的 Lua，"
                      "请确认 --rime 目录可信。",
                         "Add only missing rime-ice resources. Keep existing files and user dictionaries. Rime loads Lua scripts from the input schema, "
                        "so make sure you trust the --rime directory."));
    return true;
}
void rime_plan(DesktopPlan &p) {
    auto dir = p.s.data.parent_path() / "fcitx5/rime";
    if (!p.options.rime.empty()) {
        if (!import_ice(p, dir))
            return;
    } else if (!fs::is_regular_file(dir / "rime_ice.schema.yaml") &&
               data_file("rime-data/rime_ice.schema.yaml").empty() &&
               data_file("rime-data/build/rime_ice.schema.yaml").empty()) {
        p.notes.push_back(tr("未找到雾凇拼音，使用 Rime 已有方案。可用 --rime DIR 指定本地 rime-ice，不联网下载。",
                             "rime-ice not found. Using existing Rime schemas. Specify a local rime-ice directory with --rime DIR. Nothing will be downloaded."));
        return;
    }
    auto patch = dir / "default.custom.yaml";
    if (exists_any(patch) || exists_any(dir / "default.yaml"))
        p.notes.push_back(tr("保留已有 Rime 配置；请确认 schema_list 已包含 rime_ice。",
                             "Keep existing Rime configuration. Check that schema_list includes rime_ice."));
    else if (p.options.rime.empty() || !exists_any(fs::path(p.options.rime) / "default.yaml"))
        p.file(patch, "patch:\n  \"schema_list/@before 0\":\n    schema: rime_ice\n");
    p.notes.push_back(tr("在 Fcitx5 中重新部署 Rime 后按 F4 选择雾凇拼音。",
                         "Redeploy Rime in Fcitx5, then press F4 to select rime-ice."));
}

// fc-list normally updates the user's caches. Feed it an isolated configuration
// over stdin instead; /dev/null cannot contain a cache file.
bool font_list(std::string &out) {
    auto list = executable("fc-list"), wrapper = executable("env");
    if (list.empty() || wrapper.empty())
        return false;
    constexpr std::string_view config = R"(<fontconfig>
<dir>/usr/share/fonts</dir><dir>/usr/local/share/fonts</dir>
<dir prefix="xdg">fonts</dir><dir>~/.fonts</dir><cachedir>/dev/null</cachedir>
</fontconfig>)";
    int fds[2];
    if (pipe2(fds, O_CLOEXEC))
        return false;
    auto n = write(fds[1], config.data(), config.size());
    close(fds[1]);
    struct Reader {
        int fd;
        ~Reader() { close(fd); }
    } reader{fds[0]};
    return n == static_cast<ssize_t>(config.size()) &&
           !run({wrapper.string(), "FONTCONFIG_FILE=/proc/self/fd/0", "XDG_CACHE_HOME=/dev/null",
                 list.string(), "-f", "%{family}\t%{spacing}\t%{charset}\n", ":", "family", "spacing", "charset"},
                true, &out, reader.fd);
}

// Fontconfig serializes its charset as a sorted list of hex points and ranges.
bool glyph(std::string_view charset, unsigned code) {
    auto ptr = charset.data(), end = ptr + charset.size();
    while (ptr < end) {
        if (*ptr == ' ') {
            ++ptr;
            continue;
        }
        unsigned first = 0;
        auto start = std::from_chars(ptr, end, first, 16);
        if (start.ec != std::errc{} || first > code)
            return false;
        ptr = start.ptr;
        if (first == code)
            return true;
        if (ptr < end && *ptr == '-') {
            unsigned last = 0;
            auto finish = std::from_chars(ptr + 1, end, last, 16);
            if (finish.ec != std::errc{})
                return false;
            if (last >= code)
                return true;
            ptr = finish.ptr;
        }
    }
    return false;
}
void font_plan(DesktopPlan &p) {
    p.need("fc-list", "fontconfig", "fontconfig", "fontconfig");
    constexpr auto rule = "fontconfig/conf.d/99-starlight.conf";
    if (!exists_any(p.s.config / rule))
        p.file(p.s.config / rule, std::string(asset(rule)));
    else
        p.notes.push_back(tr("保留现有 Fontconfig 回退规则：99-starlight.conf。",
                             "Keep existing Fontconfig fallback rules: 99-starlight.conf."));
    std::string fonts;
    if (!font_list(fonts)) {
        p.notes.push_back(tr("无法通过 env 和 fc-list 检查中文、Nerd Fonts、Emoji 字形及等宽属性。",
                             "Could not use env and fc-list to check Chinese, Nerd Fonts and emoji glyphs or monospacing."));
        return;
    }
    bool chinese = false, nerd = false, emoji = false, mono = false, dual = false;
    std::string_view rows(fonts);
    while (!rows.empty()) {
        auto end = rows.find('\n');
        auto line = rows.substr(0, end);
        rows.remove_prefix(end == rows.npos ? rows.size() : end + 1);
        auto split = line.find('\t');
        if (split == line.npos)
            continue;
        auto family = line.substr(0, split);
        line.remove_prefix(split + 1);
        split = line.find('\t');
        if (split == line.npos)
            continue;
        auto spacing = line.substr(0, split), set = line.substr(split + 1);
        bool fixed = spacing == "100" || spacing == "110";
        bool cjk_mono = fixed || spacing == "90";
        if ((!chinese || (!dual && cjk_mono)) && glyph(set, 0x4e2d) && glyph(set, 0x6587)) {
            chinese = true;
            dual = cjk_mono;
        }
        if (!nerd && fixed && (family.contains("Nerd Font") || family.contains("NerdFont")))
            nerd = glyph(set, 0xf120);
        if (!emoji && family.contains("Emoji"))
            emoji = glyph(set, 0x1f600);
        if (!mono && fixed)
            mono = glyph(set, 'i') && glyph(set, 'W');
        if (dual && nerd && emoji && mono)
            break;
    }
    p.notes.push_back(tr("标准字体目录抽查：中文 U+4E2D/U+6587、Nerd Fonts U+F120、Emoji U+1F600 及等宽属性。",
                         "Spot check in standard font directories: Chinese U+4E2D/U+6587, Nerd Fonts U+F120, emoji U+1F600 and monospacing."));
    if (!chinese)
        p.notes.push_back(tr("中文缺字：建议安装 Noto Sans CJK SC。",
                             "Missing Chinese glyphs. Try installing Noto Sans CJK SC."));
    if (!nerd)
        p.notes.push_back(tr("缺少等宽 Nerd Fonts 图标：建议安装 Symbols Nerd Font Mono。",
                             "Missing monospaced Nerd Fonts icons. Try installing Symbols Nerd Font Mono."));
    if (!emoji)
        p.notes.push_back(tr("Emoji 缺字：建议安装 Noto Color Emoji。",
                             "Missing emoji glyphs. Try installing Noto Color Emoji."));
    if (!mono || !dual)
        p.notes.push_back(tr("中西文等宽对齐有风险：请检查 JetBrains Mono 和 Noto Sans Mono CJK SC。",
                             "Chinese and Latin text may not align. Check JetBrains Mono and Noto Sans Mono CJK SC."));
    if (dual && nerd && emoji && mono)
        p.notes.push_back(tr("字形和等宽属性抽查通过；请在终端对照两列英文与一列汉字的实际宽度。",
                             "Glyph and monospacing checks passed. In your terminal, compare the width of two Latin letters with one Chinese character."));
}
} // namespace sl::language

export namespace sl {
void language_plan(DesktopPlan &p) {
    language::locale_plan(p);
    language::input_plan(p);
    language::rime_plan(p);
    language::font_plan(p);
}
} // namespace sl
