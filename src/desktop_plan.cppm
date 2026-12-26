module;
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
export module starlight.desktop_plan;
import starlight.core;

export namespace sl {
struct DesktopOptions {
    std::string id, theme, wallpaper, rime;
    bool dms = false, bgpicker = false, orbit = false, chinese = false, locale = false;
    bool with_deps = false, experimental = false, theme_only = false;
};
struct DesktopFile {
    fs::path target;
    std::string content;
    int mode;
};
struct Requirement {
    std::string command, pacman, apt, dnf;
};
struct DesktopPlan {
    const System &s;
    const DesktopOptions &options;
    std::vector<DesktopFile> files;
    std::vector<Requirement> requirements;
    Strings notes, errors;
    bool hypr_lua = false;
    void file(fs::path target, std::string content, int mode = 0600) {
        files.push_back({std::move(target), std::move(content), mode});
    }
    // Empty package names mean no confirmed mapping, not a guess at a provider.
    void need(std::string command, std::string pacman = {}, std::string apt = {}, std::string dnf = {}) {
        requirements.push_back({std::move(command), std::move(pacman), std::move(apt), std::move(dnf)});
    }
};
} // namespace sl
