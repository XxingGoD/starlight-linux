module;
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
export module starlight.manager;
import starlight.core;
import starlight.locale;

export namespace sl {
// Higher-level catalog and plan code already depends on the picker. Keep those
// dependencies out of the renderer and pass only stable IDs across the boundary.
struct Manager {
    bool dry, wizard;
    std::map<std::string, std::string> origins;
    std::function<Strings()> updates;
    std::function<void()> refresh;
    std::function<Strings(const Selection &)> setup;
};

enum class Page { apps, config, scripts, desktop, dev, themes, plugins, tasks, diagnostics, backups, settings };
const char *caption(Page page, bool brief = false) {
    switch (page) {
    case Page::apps: return brief ? tr("软件", "Apps") : tr("软件中心", "Software");
    case Page::config: return brief ? tr("配置", "Config") : tr("个人配置", "Configurations");
    case Page::scripts: return brief ? tr("脚本", "Scripts") : tr("脚本工具", "Scripts");
    case Page::desktop: return tr("桌面", "Desktop");
    case Page::dev: return tr("开发环境", "Development");
    case Page::themes: return tr("主题", "Themes");
    case Page::plugins: return tr("插件", "Plugins");
    case Page::tasks: return tr("任务", "Tasks");
    case Page::diagnostics: return tr("诊断", "Diagnostics");
    case Page::backups: return tr("备份", "Backups");
    case Page::settings: return tr("设置", "Settings");
    }
    return "";
}

struct Action {
    enum Kind { inspect, review, theme, language, live, palette };
    Page page;
    const char *name;
    Strings command;
    Kind kind = inspect;
};
std::vector<Action> actions() {
    using enum Page;
    return {
        {desktop, tr("会话与兼容性", "Sessions and compatibility"), {"desktop", "--list"}},
        {desktop, "Niri", {"desktop", "niri"}, Action::review},
        {desktop, tr("Hyprland · 预览", "Hyprland · preview"), {"desktop", "hyprland", "--dry-run"}},
        {desktop, tr("KDE Plasma · 预览", "KDE Plasma · preview"), {"desktop", "plasma", "--dry-run"}},
        {desktop, tr("GNOME · 预览", "GNOME · preview"), {"desktop", "gnome", "--dry-run"}},
        {dev, tr("C++ 工具链", "C++ toolchain"), {"setup", "--profile", "modern-cpp"}, Action::review},
        {dev, tr("现代命令行", "Modern CLI"), {"setup", "--profile", "modern-cli"}, Action::review},
        {dev, tr("终端开发工具", "Terminal tools"), {"setup", "--profile", "tui"}, Action::review},
        {themes, tr("默认 · 海蓝", "Default · Ocean"), {"default"}, Action::theme},
        {themes, tr("琥珀", "Amber"), {"amber"}, Action::theme},
        {themes, tr("紫罗兰", "Violet"), {"violet"}, Action::theme},
        {themes, tr("自定义", "Custom"), {"custom"}, Action::theme},
        {themes, tr("自定义配色说明", "Custom palette guide"), {}, Action::palette},
        {plugins, tr("插件列表", "Registered plugins"), {"plugin", "list"}},
        {plugins, tr("插件诊断", "Check plugins"), {"plugin", "doctor"}},
        {plugins, tr("索引来源", "Index sources"), {"plugin", "sources"}},
        {tasks, tr("当前后台输出", "Background output"), {}, Action::live},
        {tasks, tr("任务历史", "Task history"), {"task", "list"}},
        {tasks, tr("最近任务日志", "Latest task log"), {"task", "log"}},
        {tasks, tr("软件操作记录", "Software history"), {"history"}},
        {diagnostics, tr("环境诊断", "Environment checks"), {"doctor"}},
        {diagnostics, tr("修复预览", "Preview repairs"), {"doctor", "--fix", "--dry-run"}},
        {diagnostics, tr("配置状态", "Configuration status"), {"config", "status"}},
        {backups, tr("可恢复备份", "Available backups"), {"backups"}},
        {backups, tr("配置快照", "Configuration snapshots"), {"snapshot", "list"}},
        {backups, tr("新建配置快照", "Create configuration snapshot"), {"snapshot", "create"}, Action::review},
        {settings, tr("语言 · 中文 / English", "Language · English / 中文"), {}, Action::language},
        {settings, tr("系统与管理目录", "System and directories"), {"system"}},
        {settings, tr("命令搜索路径", "Command search path"), {"path"}},
    };
}
} // namespace sl
