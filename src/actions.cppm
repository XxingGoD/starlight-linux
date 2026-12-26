module;
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
export module starlight.actions;
import starlight.core;
import starlight.desktop_plan;

export namespace sl {
struct Binding {
    std::string key, description;
    Strings argv; // 空命令由合成器实现原生窗口或工作区动作。
};

std::vector<Binding> desktop_bindings(DesktopPlan &p) {
    const auto &o = p.options;
    const auto action = (p.s.bin / "sl-action").string();
    const auto help = p.s.config / "starlight" / (o.id + "-keys.txt");
    const std::string wallpaper = !o.wallpaper.empty() ? "theme" : o.dms ? "dms" : "awww";
    p.file(action, std::string(asset("desktop/sl-action")), 0700);
    p.need("python3", "python", "python3", "python3");
    p.need("fuzzel", "fuzzel", "fuzzel", "fuzzel");
    p.need("notify-send", "libnotify", "libnotify-bin", "libnotify");
    if (executable("wl-screenrec").empty() && executable("wf-recorder").empty() &&
        !fs::exists("/dev/dri") && !executable("grim").empty() && !executable("ffmpeg").empty()) {
        p.need("grim", "grim", "grim", "grim");
        p.need("ffmpeg", "ffmpeg", "ffmpeg", "ffmpeg");
    } else if (executable("wl-screenrec").empty()) {
        p.need("wf-recorder", "wf-recorder", "wf-recorder", "wf-recorder");
    } else {
        p.need("wl-screenrec");
    }
    p.notes.push_back("无 GPU 渲染节点时，若已安装 grim 和 FFmpeg，使用共享内存软件录屏（上限 12 帧/秒）。");
    p.need("slurp", "slurp", "slurp", "slurp");
    p.need("wpctl", "wireplumber", "wireplumber", "wireplumber");
    p.need("brightnessctl", "brightnessctl", "brightnessctl", "brightnessctl");
    p.need("thunar", "thunar", "thunar", "Thunar");
    if (o.id == "hyprland") {
        p.need("grim", "grim", "grim", "grim");
        p.need("hyprctl", "hyprland", {}, "hyprland");
    } else {
        p.notes.push_back("截图使用 Niri 原生 screenshot 系列动作（需要支持 --stdout 的版本）。");
    }
    if (!o.dms) {
        if (!o.wallpaper.empty())
            p.need("awww", "awww");
        else
            p.notes.push_back("壁纸快捷键按需启动 awww-daemon，需另备 awww 和 awww-daemon。");
    }
    p.notes.push_back("Mod+F1 查询快捷键；Satty 按 Enter 保存并复制，Esc 取消。Mod+R 选择录屏范围、确认文件或停止。");
    p.notes.push_back("Mod+W 选择壁纸，Mod+Shift+W 随机切换；壁纸目录为 ~/Pictures/Wallpapers，可用 STARLIGHT_WALLPAPERS 指定。");

    std::vector<Binding> keys{
        {"Mod+F1", "搜索快捷键", {action, "help", help.string()}},
        {"Mod+Return", "打开 Kitty 终端", {"kitty"}},
        {"Mod+E", "打开 Thunar 文件管理器", {"thunar"}},
        {"Print", "区域截图 · Satty 标注", {action, "shot", o.id, "region"}},
        {"Shift+Print", "当前窗口截图 · Satty 标注", {action, "shot", o.id, "window"}},
        {"Ctrl+Print", "全屏截图 · Satty 标注", {action, "shot", o.id, "screen"}},
        {"Mod+R", "录屏 · 开始或停止", {action, "record", "menu"}},
        {"Mod+W", "选择壁纸", {action, "wallpaper", "choose", wallpaper}},
        {"Mod+Shift+W", "随机壁纸", {action, "wallpaper", "random", wallpaper}},
        {"XF86AudioRaiseVolume", "提高音量", {"wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", "5%+"}},
        {"XF86AudioLowerVolume", "降低音量", {"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%-"}},
        {"XF86AudioMute", "切换静音", {"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"}},
        {"XF86MonBrightnessUp", "提高亮度", {"brightnessctl", "set", "+5%"}},
        {"XF86MonBrightnessDown", "降低亮度", {"brightnessctl", "--min-value", "set", "5%-"}},
        {"Mod+Q", "关闭窗口", {}},
        {"Mod+F", "切换全屏", {}},
        {"Mod+V", "切换浮动", {}},
        {"Mod+Left", "聚焦左侧窗口", {}},
        {"Mod+Right", "聚焦右侧窗口", {}},
        {"Mod+Up", "聚焦上方窗口", {}},
        {"Mod+Down", "聚焦下方窗口", {}},
        {"Mod+Shift+E", "退出会话", {}},
    };
    for (int i = 1; i <= 4; ++i) {
        auto n = std::to_string(i);
        keys.push_back({"Mod+" + n, "切换到工作区 " + n, {}});
        keys.push_back({"Mod+Shift+" + n, "移动窗口到工作区 " + n, {}});
    }
    if (o.chinese)
        keys.push_back({"Mod+I", "切换输入法", {"fcitx5-remote", "-t"}});
    if (o.orbit)
        keys.push_back({"Mod+D", "打开 Orbit 启动器", {"orbit"}});
    if (o.bgpicker)
        keys.push_back({"Mod+Alt+W", "打开 BgPicker 壁纸选择器", {"bgpicker"}});
    if (o.dms) {
        keys.push_back({"Mod+L", "锁屏", {"dms", "ipc", "call", "lock", "lock"}});
        keys.push_back({"Mod+N", "通知中心", {"dms", "ipc", "call", "notifications", "toggle"}});
        keys.push_back({"Mod+C", "控制中心", {"dms", "ipc", "call", "control-center", "toggle"}});
    }

    std::set<std::string_view> seen;
    std::string panel;
    for (const auto &binding : keys) {
        if (!seen.insert(binding.key).second)
            p.errors.push_back("快捷键重复：" + binding.key);
        panel += binding.key + "    " + binding.description + '\n';
    }
    p.file(help, std::move(panel));
    return keys;
}
} // namespace sl
