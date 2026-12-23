module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>
#include <cstdio>
#include <fcntl.h>
#include <sys/syscall.h>
export module starlight.presets;
import starlight.core;
import starlight.deploy;
import starlight.packages;
import tomlplusplus;

export namespace sl {
struct Local {
    fs::path source, target;
    bool render;
};
struct PlanInput : Selection {
    std::string mode = "link";
    bool bootstrap = false, with_deps = false;
    std::vector<Local> local;
};
enum class Location { Config, Home, Bin };
struct Resource {
    std::string id, name, category, description, path;
    Strings deps;
    Location location = Location::Config;
    bool script() const { return location == Location::Bin; }
    std::string exported() const { return script() ? id : path; }
    fs::path target(const System &s) const {
        if (script())
            return s.bin / id;
        // GDB prefers the XDG init file when both locations exist.
        if (id == "gdb" && exists_any(s.config / "gdb/gdbinit"))
            return s.config / "gdb/gdbinit";
        if (location == Location::Home)
            return s.home / path;
        auto target = s.config / path;
        if (id == "tmux" && s.config == s.home / ".config" &&
            (exists_any(s.home / ".tmux.conf") || fs::is_symlink(target.parent_path())))
            return s.home / ".tmux.conf";
        return target;
    }
};
const std::vector<Resource> &resources_list() {
    static const std::vector<Resource> items{
        {"fish", "Fish", "shell", "Vi 键位、Yazi 跳转与终端别名", "fish/config.fish", {"fish"}},
        {"bash", "Bash", "shell", "交互式 Shell 与命令补全", ".bashrc", {"bash"}, Location::Home},
        {"zsh", "Zsh", "shell", "历史、自动补全与提示符", ".zshrc", {"zsh"}, Location::Home},
        {"fish-functions",
         "Fish 扩展",
         "shell",
         "个人函数与快捷命令",
         "fish/conf.d/starlight.fish",
         {"fish", "fastfetch"}},
        {"starship", "Starship", "terminal", "完整提示符", "starship.toml", {"starship"}},
        {"starship-lite",
         "Starship Lite",
         "terminal",
         "轻量提示符，独立文件",
         "starship-lite.toml",
         {"starship"}},
        {"kitty", "Kitty", "terminal", "光标、字体与标签页", "kitty/kitty.conf", {"kitty"}},
        {"tmux", "Tmux", "terminal", "终端复用与分屏快捷键", "tmux/tmux.conf", {"tmux"}},
        {"yazi", "Yazi", "terminal", "文件管理、插件与键位", "yazi", {"yazi"}},
        {"neovim", "Neovim", "editors", "个人编辑器与插件配置", "nvim", {"neovim"}},
        {"vim", "Vim", "editors", "轻量编辑与持久撤销", ".vimrc", {"vim"}, Location::Home},
        {"git", "Git", "development", "全局偏好，不包含身份与凭据", "git/config", {"git"}},
        {"gdb", "GDB", "development", "本地调试、对象显示和原生 TUI 布局", ".gdbinit", {"gdb"}, Location::Home},
        {"ida", "IDA 插件", "security", "IDA 用户插件集（逆向、PWN 与同步辅助）", ".idapro/plugins", {}, Location::Home},
        {"pwn", "PWN 环境", "security", "利用脚本模板、Shell 环境与 GDB 扩展自动加载", "pwn",
         {"python3", "pwntools", "gdb", "pwndbg"}},
        {"pwncli",
         "pwncli 配置",
         "security",
         "pwncli 调试、patchelf 与远程利用配置",
         ".pwncli.conf",
         {"pwncli"},
         Location::Home},
        {"fastfetch",
         "Fastfetch",
         "monitor",
         "终端系统信息卡片",
         "fastfetch/config.jsonc",
         {"fastfetch"}},
        {"btop", "Btop", "monitor", "系统资源面板与静态主题", "btop", {"btop"}},
        {"cava", "Cava", "monitor", "终端音频频谱", "cava/config", {"cava"}},
        {"fonts",
         "Fontconfig",
         "theme",
         "等宽、中日韩与表情字体回退",
         "fontconfig/conf.d/99-starlight.conf",
         {"fontconfig", "fonts-noto-cjk", "fonts-jetbrains-mono", "fonts-noto-emoji"}},
        {"kitty-theme",
         "Kitty 静态主题",
         "theme",
         "配合 Kitty 预设，无需桌面取色",
         "kitty/starlight.conf",
         {"kitty"}},
        {"satty",
         "Satty",
         "desktop",
         "Wayland 截图标注与复制",
         "satty/config.toml",
         {"satty", "wl-clipboard"}},
        {"preview",
         "preview",
         "files",
         "文本、图片、PDF 和归档预览",
         "bin/preview",
         {"bash", "file", "bat", "chafa", "poppler-utils", "tar", "unzip", "mediainfo",
          "ffmpegthumbnailer"},
         Location::Bin},
        {"lsi", "lsi", "files", "在终端中查看图片", "bin/lsi", {"bash", "file", "chafa"}, Location::Bin},
        {"media-info",
         "media-info",
         "multimedia",
         "查看音视频元数据",
         "bin/media-info",
         {"bash", "mediainfo"},
         Location::Bin},
        {"compressvideos",
         "compressvideos",
         "multimedia",
         "批量压缩视频，保留原片",
         "bin/compressvideos",
         {"bash", "ffmpeg"},
         Location::Bin},
        {"video2gif",
         "video2gif",
         "multimedia",
         "视频转换为 GIF",
         "bin/video2gif",
         {"bash", "ffmpeg"},
         Location::Bin},
        {"satty-clipboard",
         "satty-clipboard",
         "desktop",
         "标注剪贴板中的图片",
         "bin/satty-clipboard",
         {"bash", "wl-clipboard", "libnotify", "satty"},
         Location::Bin},
        {"pwn-exp",
         "pwn-exp",
         "security",
         "创建 pwntools 利用脚本模板",
         "bin/pwn-exp",
         {"bash", "python3", "pwntools"},
         Location::Bin},
        {"timer",
         "timer",
         "base",
         "终端倒计时；桌面通知可选 libnotify",
         "bin/timer",
         {"bash"},
         Location::Bin},
    };
    return items;
}
const Resource &resource(const std::string &id, bool script) {
    for (auto &item : resources_list())
        if (item.script() == script && item.id == id)
            return item;
    throw runtime_error((script ? "未知脚本：" : "未知配置：") + id);
}
std::vector<Option> choices(bool script, const System *display) {
    std::vector<Option> out;
    for (auto &r : resources_list()) {
        if (r.script() != script)
            continue;
        std::string hint = script ? "自动安装依赖：" : "建议依赖：";
        for (auto &dep : r.deps)
            hint += dep + " ";
        if (r.deps.empty())
            hint += "无";
        std::string target;
        if (display) {
            auto path = r.target(*display);
            auto relative = path.lexically_relative(display->home);
            target = !relative.empty() && *relative.begin() != ".." ? "~/" + relative.string() : path.string();
        }
        // Presets describe their primary application; the bundled scripts are ours.
        auto page = script || r.deps.empty() ? project_page("starlight") : project_page(r.deps.front());
        out.push_back({r.id, r.name, r.category, r.description, false, std::move(hint), std::move(target), page});
    }
    return out;
}
void add_dependencies(PlanInput &m) {
    auto add = [&](const Resource &r) {
        for (auto &dep : r.deps)
            if (!std::ranges::contains(m.packages, dep))
                m.packages.push_back(dep);
    };
    if (m.with_deps)
        for (auto &id : m.configs)
            add(resource(id, false));
    for (auto &id : m.scripts)
        add(resource(id, true));
}
void check_keys(const toml::table &t, const Strings &keys) {
    for (auto &&[key, value] : t)
        if (!std::ranges::contains(keys, key.str()))
            throw runtime_error("未知清单字段：" + std::string(key.str()));
}
bool flag(const toml::table &t, std::string_view k) {
    if (!t.contains(k))
        return false;
    if (!t[k].is_boolean())
        throw runtime_error("清单需要布尔值：" + std::string(k));
    return *t[k].value<bool>();
}
PlanInput manifest(const System &s, const fs::path &file) {
    auto t = toml::parse(read_file(file));
    check_keys(t, {"mode", "packages", "configs", "scripts", "with_deps", "bootstrap", "dotfiles"});
    PlanInput m;
    m.packages = strings(t, "packages");
    m.configs = strings(t, "configs");
    m.scripts = strings(t, "scripts");
    m.with_deps = flag(t, "with_deps");
    m.mode = t.contains("mode") ? field(t, "mode") : "link";
    m.bootstrap = flag(t, "bootstrap");
    if (t.contains("dotfiles")) {
        auto array = t["dotfiles"].as_array();
        if (!array)
            throw runtime_error("dotfiles 必须是表数组");
        for (auto &row : *array) {
            auto d = row.as_table();
            if (!d)
                throw runtime_error("dotfiles 格式错误");
            check_keys(*d, {"source", "target", "template"});
            fs::path src = field(*d, "source"), target = field(*d, "target");
            if (src.empty() || target.empty() || target.is_absolute() ||
                target.lexically_normal() == "." || std::ranges::find(target, "..") != target.end() ||
                src.native().contains('\0') || target.native().contains('\0'))
                throw runtime_error("需要 source 和相对于配置目录的 target");
            src = (fs::absolute(file).parent_path() / src).lexically_normal();
            bool render = flag(*d, "template");
            if (!fs::exists(src) || (render && !fs::is_regular_file(src)))
                throw runtime_error("源文件不可用：" + src.string());
            m.local.push_back({src, (s.config / target).lexically_normal(), render});
        }
    }
    if (m.configs.empty() && m.scripts.empty() && m.packages.empty() && m.local.empty())
        throw runtime_error("清单为空");
    return m;
}
std::vector<fs::path> targets(const System &s, const PlanInput &m) {
    if (m.mode != "link" && m.mode != "copy")
        throw runtime_error("部署方式必须为 link 或 copy");
    if (m.bootstrap && !std::ranges::contains(m.configs, "neovim"))
        throw runtime_error("--bootstrap 需要选择 neovim 配置");
    std::vector<fs::path> paths;
    for (auto &id : m.configs)
        paths.push_back(resource(id, false).target(s));
    for (auto &id : m.scripts)
        paths.push_back(resource(id, true).target(s));
    for (auto &d : m.local)
        paths.push_back(d.target);
    for (size_t k = 0; k < paths.size(); ++k) {
        auto &t = paths[k];
        bool script = k >= m.configs.size() && k < m.configs.size() + m.scripts.size();
        if (!t.has_filename() || overlap(t, s.data) || overlap(t, s.state) ||
            (!script && overlap(t, s.bin)))
            throw runtime_error("配置目标无效：" + t.string());
        for (auto &p : paths)
            if (&p != &t && overlap(p, t))
                throw runtime_error("配置目标重叠：" + t.string());
        for (auto &d : m.local)
            if (overlap(t, d.source) || overlap(t, fs::canonical(d.source)))
                throw runtime_error("源与目标重叠");
        for (fs::path p = t.parent_path(); p != "/"; p = p.parent_path())
            if (exists_any(p) && !fs::is_directory(fs::symlink_status(p)))
                throw runtime_error("拒绝穿透软链接或非目录：" + p.string());
    }
    return paths;
}
} // namespace sl
namespace sl {
// Interpret only the declarative variables and conditional blocks used by presets.
std::string render(const System &s, std::string_view input) {
    std::map<std::string, std::string> vars = {{".Home", s.home},
                                               {".UID", std::to_string(getuid())},
                                               {".Bin", s.bin},
                                               {".Arch", s.arch},
                                               {".Distro", s.distro}};
    std::string out;
    std::vector<bool> active{true};
    while (!input.empty()) {
        auto pos = input.find("{{");
        if (active.back())
            out += input.substr(0, pos);
        if (pos == input.npos)
            break;
        input.remove_prefix(pos + 2);
        auto end = input.find("}}");
        if (end == input.npos)
            throw runtime_error("模板缺少 }}");
        auto token = std::string(input.substr(0, end));
        input.remove_prefix(end + 2);
        if (token.starts_with("if installed \"") && token.ends_with('"')) {
            auto name = token.substr(14, token.size() - 15);
            active.push_back(active.back() && !executable(name).empty());
        } else if (token == "else" && active.size() > 1)
            active.back() = active[active.size() - 2] && !active.back();
        else if (token == "end" && active.size() > 1)
            active.pop_back();
        else if (vars.contains(token)) {
            if (active.back())
                out += vars.at(token);
        } else
            throw runtime_error("未知模板表达式：" + token);
    }
    if (active.size() != 1)
        throw runtime_error("模板缺少 end");
    return out;
}
fs::path prepare(const System &s, const fs::path &root, const Resource &r) {
    const auto &rel = r.path;
    auto dest = root / r.exported();
    if (r.script()) {
        write_file(dest, asset(rel), 0700);
        return dest;
    }
    bool found = false;
    for (auto [n, data] : all_assets()) {
        if (n != rel && n != rel + ".tmpl" && !n.starts_with(rel + "/"))
            continue;
        bool tmpl = n.ends_with(".tmpl");
        fs::path path = root / n.substr(0, n.size() - (tmpl ? 5 : 0));
        if (tmpl)
            write_file(path, render(s, data));
        else
            write_file(path, data, n.ends_with("scripts/install.sh") ? 0700 : 0600);
        found = true;
    }
    if (!found)
        throw runtime_error("配置资源缺失：" + r.id);
    return dest;
}
} // namespace sl
export namespace sl {
void download(const System &s, Strings ids, fs::path out, bool dry, bool scripts) {
    if (ids.empty())
        for (auto &r : resources_list())
            if (r.script() == scripts)
                ids.push_back(r.id);
    out = fs::absolute(out).lexically_normal();
    if (!out.has_filename() && out != out.root_path())
        out = out.parent_path();
    if (exists_any(out))
        throw runtime_error("保留已有目录，请更换 --output：" + out.string());
    for (auto it = ids.begin(); it != ids.end(); ++it) {
        if (std::find(ids.begin(), it, *it) != it)
            throw runtime_error("重复的配置项：" + *it);
        std::cout << "  + " << (out / resource(*it, scripts).exported()).string() << '\n';
    }
    if (dry)
        return;
    Temp stage(out.parent_path());
    for (auto &id : ids)
        prepare(s, stage.path, resource(id, scripts));
    if (syscall(SYS_renameat2, AT_FDCWD, stage.path.c_str(), AT_FDCWD, out.c_str(), 1))
        throw runtime_error("无法创建导出目录");
    stage.keep = true;
    progress(scripts ? "脚本已导出，未安装依赖或修改 PATH。" : "个人配置已导出，未切换当前配置。");
}
void configure(const System &s, const PlanInput &m, const std::vector<fs::path> &dest) {
    Temp stage(s.data);
    std::vector<Entry> entries;
    for (auto &id : m.configs) {
        auto src = prepare(s, stage.path, resource(id, false));
        entries.push_back({src, dest.at(entries.size())});
        if (id == "neovim" && m.bootstrap) {
            Temp work(fs::temp_directory_path());
            checked({"bash", src / "scripts/install.sh", "--one-click", "--target", work.path / "nvim"});
        }
    }
    for (auto &id : m.scripts) {
        auto src = prepare(s, stage.path / "bin", resource(id, true));
        entries.push_back({src, dest.at(entries.size())});
    }
    for (auto &d : m.local) {
        auto src = d.source;
        if (d.render) {
            src = stage.path / ("custom-" + std::to_string(entries.size()));
            write_file(src, render(s, read_file(d.source)));
        }
        entries.push_back({src, d.target});
    }
    auto id = apply(s, entries, m.mode);
    if (id.empty()) {
        progress("配置无变化，未创建备份。");
        return;
    }
    if (m.mode == "link")
        for (auto &e : entries)
            if (fs::is_symlink(e.target) && fs::read_symlink(e.target) == e.source &&
                overlap(stage.path, e.source))
                stage.keep = true;
    progress("恢复命令：starlight restore " + id);
}
} // namespace sl
