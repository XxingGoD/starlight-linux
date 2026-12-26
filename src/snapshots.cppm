module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module starlight.snapshots;
import starlight.core;
import starlight.locale;
import starlight.deploy;
import starlight.presets;
import nlohmann.json;

namespace sl::snapshot_detail {
using json = nlohmann::json;
using deploy_detail::directory;
using deploy_detail::valid_path;

bool below(const fs::path &file, const fs::path &dir) {
    return file.native().starts_with(dir.native() + "/");
}

bool safe_name(const fs::path &path) {
    if (!valid_path(path) || std::ranges::any_of(path.native(), [](unsigned char c) {
            return c < 32 || c == 127;
        }))
        return false;
    for (auto dir : {"/etc", "/usr", "/bin", "/sbin", "/boot", "/lib", "/lib64", "/proc", "/sys", "/dev"})
        if (overlap(path, dir))
            return false;
    return true;
}

// 映射只看部署路径，不调用会探测现有目标的 Resource::target。
const Resource *preset(const System &s, const fs::path &target) {
    for (const auto &r : resources_list()) {
        if (r.script())
            continue;
        if (target == (r.location == Location::Home ? s.home : s.config) / r.path ||
            (r.id == "tmux" && target == s.home / ".tmux.conf") ||
            (r.id == "gdb" && target == s.config / "gdb/gdbinit"))
            return &r;
    }
    return nullptr;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; }

bool excluded(const fs::path &relative) {
    std::string name = relative.string();
    std::ranges::transform(name, name.begin(), lower);
    for (auto word : {"secret", "token", "password", "passwd", "credential", "cookie", "history",
                      "private", "auth", "keyring", "keystore", "login", "id_rsa", "id_ed25519",
                      "userdb", "sessionstore", "api_key", "apikey"})
        if (name.contains(word))
            return true;
    for (const auto &part : fs::path(name))
        if (part.native().starts_with('.') || part == "scripts" || part == "bin" || part == "systemd")
            return true;
    for (auto ext : {".pem", ".key", ".p12", ".pfx", ".gpg", ".env", ".sh", ".bash", ".zsh", ".py",
                     ".pl", ".rb", ".js", ".service", ".socket", ".timer", ".so", ".db", ".sqlite"})
        if (name.ends_with(ext))
            return true;
    return false;
}

// 不保存清单声明的软件名或可任意重定向的源路径。旧快照也按当前规则复核。
std::string software_id(const System &s, const fs::path &path) {
    if (!safe_name(path) || overlap(path, s.bin) || overlap(path, s.data) || overlap(path, s.state))
        return {};
    if (const auto *r = preset(s, path))
        return r->category == "security" ? "" : r->id;
    auto data = s.data.parent_path();
    if (path == data / "color-schemes/Starlight.colors")
        return "plasma";
    if (below(path, data / "fcitx5/rime")) {
        auto rel = path.lexically_relative(data / "fcitx5/rime");
        if (!excluded(rel) && (rel.extension() == ".yaml" || rel.extension() == ".json"))
            return "rime";
        return {};
    }
    if (!below(path, s.config))
        return {};
    auto rel = path.lexically_relative(s.config);
    if (excluded(rel))
        return {};
    auto app = rel.begin()->string();
    if (app == "starlight") {
        if (rel == "starlight/niri-keys.txt" || rel == "starlight/niri/config.kdl")
            return "niri";
        if (rel == "starlight/hyprland-keys.txt" || rel == "starlight/hyprland/hyprland.conf" ||
            rel == "starlight/hyprland/hyprland.lua")
            return "hyprland";
        return rel.parent_path() == "starlight/theme" ? "theme" : "";
    }
    if (app == "autostart" || rel.extension() == ".desktop")
        return rel == "autostart/org.fcitx.Fcitx5.desktop" ? "fcitx5" : "";
    if (app == "environment.d") {
        if (rel == "environment.d/60-starlight-input.conf")
            return "fcitx5";
        return rel == "environment.d/60-starlight-locale.conf" ? "locale" : "";
    }
    if (app == "nvim")
        return "neovim";
    if (app == "hypr")
        return "hyprland";
    if (app == "kwinrc" || app == "kcminputrc" || app == "kdeglobals")
        return "plasma";
    return rel.has_parent_path() ? app : rel.stem().string();
}

using Ownership = std::map<fs::path, fs::path>; // 配置文件 → 部署根（可能是私有渲染目录链接）
Ownership managed(const System &s) {
    Ownership result;
    std::set<fs::path> seen;
    for (const auto &id : backups(s)) {
        auto manifest = s.state / "backups" / id / "manifest.json";
        if (fs::hard_link_count(manifest) != 1)
            throw runtime_error(tr("备份清单含硬链接", "Backup manifest has multiple hard links"));
        for (const auto &record : deploy_detail::read_manifest(manifest)) {
            const auto &root = record.target;
            if (software_id(s, root).empty())
                continue;
            // 新部署覆盖了同路径或整棵子树时，不再从旧清单推断所有权。
            auto ancestor = root;
            while (ancestor.has_relative_path() && !seen.contains(ancestor))
                ancestor = ancestor.parent_path();
            if (ancestor.has_relative_path())
                continue;
            seen.insert(root);
            auto add = [&](const fs::path &relative) {
                auto path = root / relative;
                if (relative.is_absolute() || !valid_path(path) || !below(path, root))
                    throw runtime_error(tr("备份清单中的配置子路径无效", "Invalid config subpath in the backup manifest"));
                if (!software_id(s, path).empty())
                    result.try_emplace(std::move(path), root);
            };
            if (!record.files.empty()) {
                for (const auto &file : record.files)
                    add(file);
                continue;
            }
            // 旧版清单没有目录成员表。只从内嵌资源补全，绝不递归收集用户目录。
            bool tree = false;
            if (const auto *r = preset(s, root)) {
                auto prefix = r->path + "/";
                for (auto [name, content] : all_assets()) {
                    if (!name.starts_with(prefix))
                        continue;
                    tree = true;
                    name.remove_prefix(prefix.size());
                    if (name.ends_with(".tmpl"))
                        name.remove_suffix(5);
                    add(name);
                }
            }
            if (!tree)
                result.try_emplace(root, root);
        }
    }
    return result;
}

// 私有链接只能指向 mkdtemp 创建的这份预设或单文件模板。恢复时对实际文件做
// apply，不替换整个目录，不沿用户链接写入，也不动同目录中的其他文件。
fs::path destination(const System &s, const fs::path &root, const fs::path &path) {
    directory(root.parent_path());
    fs::path target = root;
    if (fs::is_symlink(fs::symlink_status(root))) {
        target = fs::read_symlink(root);
        if (!safe_name(target) || !below(target, s.data) || overlap(target, s.state) || overlap(target, s.bin))
            return {};
        auto relative = target.lexically_relative(s.data);
        auto stage = relative.begin()->string();
        constexpr std::string_view prefix = ".starlight-";
        if (!stage.starts_with(prefix) || stage.size() != prefix.size() + 6 ||
            stage.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", prefix.size()) != stage.npos)
            return {};
        auto file = relative.lexically_relative(stage);
        auto r = preset(s, root);
        if (!r || file != r->path) {
            const auto &name = file.native();
            if (root != path || !name.starts_with("custom-") || name.size() == 7 ||
                name.find_first_not_of("0123456789", 7) != name.npos)
                return {};
        }
    }
    if (path != root)
        target /= path.lexically_relative(root);
    directory(target.parent_path());
    return target;
}

struct File {
    std::string content;
    unsigned mode;
    bool operator==(const File &) const = default;
};
using Snapshot = std::map<fs::path, File>;

bool allowed(const File &file) {
    if ((file.mode & ~0666u) || !(file.mode & 0400) || !textual_config(file.content) ||
        file.content.contains('\0') || file.content.starts_with("#!"))
        return false;
    // 也过滤普通配置名下常见的内联凭据，不向终端输出用户配置正文。
    std::string_view text = file.content;
    while (!text.empty()) {
        auto line = text.substr(0, text.find('\n'));
        text.remove_prefix(line.size() + (line.size() < text.size()));
        auto key = line.substr(0, line.find_first_of("=:"));
        if (key.size() == line.size() && !line.contains("PRIVATE KEY"))
            continue;
        for (std::string_view word : {"private key", "password", "passwd", "secret", "token", "api_key", "apikey", "authorization"})
            if (std::ranges::search(key, word, {}, lower).begin() != key.end())
                return false;
    }
    return true;
}

struct Filter {
    const System &s;
    const Strings &software, &files;
    std::set<std::string> matched_apps, matched_files;

    bool select(const fs::path &path) {
        auto app = software_id(s, path);
        if (app.empty())
            throw runtime_error(tr("快照中存在不允许的配置路径", "Snapshot contains a prohibited config path"));
        if (!software.empty()) {
            if (!std::ranges::contains(software, app))
                return false;
            matched_apps.insert(std::move(app));
        }
        bool selected = files.empty();
        for (const auto &name : files) {
            if (name == path.native() || (s.config / name).native() == path.native() ||
                (s.home / name).native() == path.native() ||
                (name.starts_with("~/") && (s.home / name.substr(2)).native() == path.native())) {
                matched_files.insert(name);
                selected = true;
            }
        }
        return selected;
    }
    void check() const {
        for (const auto &name : files)
            if (!matched_files.contains(name))
                throw runtime_error(tr("未匹配所选配置文件：", "No match for the selected config file: ") + name);
        for (const auto &app : software)
            if (!matched_apps.contains(app))
                throw runtime_error(tr("未匹配所选软件：", "No match for the selected software: ") + app);
    }
};

// 缺失文件可由恢复操作重建；特殊文件、外部链接或敏感内容绝不能被当成缺失。
std::optional<File> current(const fs::path &target, bool restoring) {
    if (!target.empty()) {
        auto status = fs::symlink_status(target);
        if (!fs::exists(status))
            return {};
        if (fs::is_regular_file(status) && fs::hard_link_count(target) == 1 &&
            (unsigned(status.permissions()) & ~0666u) == 0) {
            File file{read_file(target), unsigned(status.permissions())};
            if (allowed(file))
                return file;
        }
    }
    if (restoring)
        throw runtime_error(tr("目标为不安全的链接、非普通配置或含敏感信息，拒绝恢复",
            "Cannot restore: the target is an unsafe link, is not a regular config file, or contains sensitive data"));
    progress(tr("跳过链接、非普通配置或敏感文件", "Skipping a link, nonstandard config file, or sensitive file"));
    return {};
}

Snapshot capture_live(const System &s, Filter &filter) {
    Snapshot result;
    for (const auto &[path, root] : managed(s)) {
        if (!filter.select(path))
            continue;
        if (auto file = current(destination(s, root, path), false))
            result.emplace(path, std::move(*file));
    }
    return result;
}

Strings list(const fs::path &dir) {
    Strings ids;
    if (directory(dir))
        for (const auto &item : fs::directory_iterator(dir)) {
            auto id = item.path().stem().string();
            if (item.path().extension() == ".json" && deploy_detail::valid_id(id) &&
                fs::is_regular_file(item.symlink_status()) && fs::hard_link_count(item.path()) == 1)
                ids.push_back(std::move(id));
        }
    std::sort(ids.rbegin(), ids.rend());
    return ids;
}

Snapshot load(const fs::path &dir, const std::string &id, Filter &filter) {
    auto path = dir / (id + ".json");
    if (!deploy_detail::valid_id(id) || !directory(dir) || !fs::is_regular_file(fs::symlink_status(path)) ||
        fs::hard_link_count(path) != 1)
        throw runtime_error(tr("快照不存在或不是安全的普通文件：", "Snapshot not found or not a safe regular file: ") + id);
    Snapshot result;
    try {
        auto data = json::parse(read_file(path));
        if (data.at("version") != 1 || !data.at("files").is_array() || data.at("files").empty())
            throw runtime_error(tr("快照版本或文件清单无效", "Invalid snapshot version or file list"));
        std::set<fs::path> names;
        for (auto &row : data.at("files")) {
            fs::path name = row.at("target").get<std::string>();
            if (!row.at("mode").is_number_unsigned() || row.at("mode") > 0777u || !names.insert(name).second)
                throw runtime_error(tr("快照权限无效或存在重复目标", "Snapshot has invalid permissions or duplicate targets"));
            File file{std::move(row.at("content").get_ref<std::string &>()), row.at("mode").get<unsigned>()};
            if (!allowed(file))
                throw runtime_error(tr("快照含非普通配置或敏感内容",
                    "Snapshot contains nonstandard config files or sensitive data"));
            if (filter.select(name))
                result.emplace(std::move(name), std::move(file));
        }
    } catch (const json::exception &) {
        throw runtime_error(tr("快照内容无效：", "Invalid snapshot contents: ") + id);
    }
    return result;
}

void create(const System &s, const fs::path &dir, Filter &filter, bool dry) {
    auto files = capture_live(s, filter);
    filter.check();
    if (files.empty())
        throw runtime_error(tr("没有可保存的 Starlight 托管配置", "No Starlight-managed configuration to save"));
    for (const auto &[path, file] : files)
        std::cout << "  + " << software_id(s, path) << '\t' << path.string() << '\n';
    if (dry) {
        progress(tr("仅预览，未创建快照。", "Preview only. No snapshot created."));
        return;
    }
    auto rows = json::array();
    for (auto &[path, file] : files) {
        auto &row = rows.emplace_back();
        row["target"] = path.native();
        row["mode"] = file.mode;
        row["content"] = std::move(file.content);
    }
    json doc;
    doc["version"] = 1;
    doc["files"] = std::move(rows);
    Temp stage(dir);
    auto pending = stage.path / "snapshot.json";
    write_file(pending, doc.dump());
    auto id = deploy_detail::new_id();
    deploy_detail::move_exclusive(pending, dir / (id + ".json"));
    progress(tr("已创建配置快照：", "Created config snapshot: ") + id);
}

void diff(const Snapshot &old, const Snapshot &next) {
    size_t count = 0;
    for (const auto &[path, file] : old) {
        auto found = next.find(path);
        if (found == next.end())
            std::cout << tr("  - 删除 ", "  - Removed ") << path.string() << '\n';
        else if (file != found->second)
            std::cout << tr("  ~ 修改 ", "  ~ Modified ") << path.string()
                      << (file.content != found->second.content ? tr(" · 内容", " · contents") : "")
                      << (file.mode != found->second.mode ? tr(" · 权限", " · permissions") : "") << '\n';
        else
            continue;
        ++count;
    }
    for (const auto &[path, file] : next)
        if (!old.contains(path)) {
            std::cout << tr("  + 新增 ", "  + Added ") << path.string() << '\n';
            ++count;
        }
    if (!count)
        progress(tr("配置无差异。", "No differences in configuration."));
}

void recover(const System &s, const Snapshot &snapshot, bool dry, bool yes) {
    auto owned = managed(s);
    struct Change {
        const fs::path &path;
        const File &file;
        fs::path target;
        std::optional<File> before;
    };
    std::vector<Change> changes;
    for (const auto &[path, file] : snapshot) {
        auto it = owned.find(path);
        if (it == owned.end())
            throw runtime_error(tr("配置已不受 Starlight 管理，拒绝恢复：",
                "Cannot restore a config no longer managed by Starlight: ") + path.string());
        auto target = destination(s, it->second, path);
        auto now = current(target, true);
        if (now && *now == file)
            continue;
        std::cout << (now ? tr("  ~ 备份后覆盖 ", "  ~ Back up and overwrite ") :
            tr("  + 新建 ", "  + Create ")) << software_id(s, path) << '\t' << path.string();
        if (path != target)
            std::cout << " → " << target.string();
        std::cout << '\n';
        changes.push_back({path, file, std::move(target), yes || dry ? std::nullopt : std::move(now)});
    }
    if (changes.empty()) {
        progress(tr("配置无变化。", "No configuration changes."));
        return;
    }
    progress(tr("将恢复 ", "Files to restore: ") + std::to_string(changes.size()) + tr(" 个文件，不删除其他文件。",
        ". No other files will be deleted."));
    if (dry || !confirm(yes))
        return;
    Temp stage(s.state);
    std::vector<Entry> entries;
    entries.reserve(changes.size());
    for (auto &[path, file, target, before] : changes) {
        if (!yes && (destination(s, owned.at(path), path) != target || current(target, true) != before))
            throw runtime_error(tr("确认期间配置已变化，请重新预览：",
                "Configuration changed during confirmation. Preview again: ") + path.string());
        auto source = stage.path / std::to_string(entries.size());
        write_file(source, file.content);
        fs::permissions(source, fs::perms(file.mode));
        entries.push_back({std::move(source), std::move(target)});
    }
    auto id = apply(s, entries, "copy");
    if (!id.empty())
        progress(tr("已恢复配置，撤销命令：starlight restore ", "Configuration restored. To undo: starlight restore ") + id);
}
} // namespace sl::snapshot_detail

export namespace sl {
int snapshot_command(const System &s, const std::string &action, const Strings &ids,
                     const Strings &software, const Strings &files, bool dry, bool yes) {
    using namespace snapshot_detail;
    if (action != "list" && action != "create" && action != "restore" && action != "diff")
        throw runtime_error(tr("snapshot 需要 create、list、diff 或 restore",
            "snapshot requires create, list, diff, or restore"));
    if (ids.size() > (action == "diff" ? 2u : action == "restore" ? 1u : 0u))
        throw runtime_error(tr("快照 ID 数量无效", "Invalid number of snapshot IDs"));
    auto dir = s.state / "snapshots";
    if (!safe_name(dir))
        throw runtime_error(tr("快照目录无效", "Invalid snapshot directory"));
    directory(dir);
    Filter filter{s, software, files, {}, {}};
    std::optional<Lock> lock;
    if (!dry && (action == "create" || action == "restore") && directory(s.state))
        lock.emplace(s.state);
    if (action == "create") {
        create(s, dir, filter, dry);
        return 0;
    }
    if (action == "list") {
        for (const auto &id : list(dir))
            if ((software.empty() && files.empty()) || !load(dir, id, filter).empty())
                std::cout << id << '\n';
        return 0;
    }
    auto resolve = [&](size_t i) {
        if (i < ids.size() && ids[i] != "latest")
            return ids[i];
        auto available = list(dir);
        if (available.empty())
            throw runtime_error(tr("没有可用的配置快照", "No config snapshots available"));
        return available.front();
    };
    auto first = resolve(0);
    auto snapshot = load(dir, first, filter);
    if (action == "restore") {
        filter.check();
        recover(s, snapshot, dry, yes);
    } else {
        auto second = ids.size() == 2 ? resolve(1) : tr("当前配置", "Current configuration");
        auto next = ids.size() == 2 ? load(dir, second, filter) : capture_live(s, filter);
        filter.check();
        std::cout << first << " → " << second << '\n';
        diff(snapshot, next);
    }
    return 0;
}
} // namespace sl
