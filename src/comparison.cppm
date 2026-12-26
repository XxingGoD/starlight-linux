module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module starlight.comparison;
import starlight.core;
import starlight.locale;
import starlight.deploy;
import starlight.presets;
import tomlplusplus;

namespace sl::comparison_detail {
using deploy_detail::directory;
using deploy_detail::same_file;
using deploy_detail::same_tree;

// Keep the link itself separate from the content that may safely be inspected.
struct Current {
    fs::path target, content, link;
    std::string blocked;
};

Current inspect(const System &s, const Resource &r) {
    Current c;
    c.target = r.target(s);
    try {
        directory(c.target.parent_path());
    } catch (const runtime_error &e) {
        c.blocked = e.what();
        return c;
    }
    if (!fs::is_symlink(fs::symlink_status(c.target))) {
        c.content = c.target;
        return c;
    }
    c.link = fs::read_symlink(c.target);
    // A private rendering of some other resource is not a valid source either.
    if (deploy_detail::private_render(s, c.link)) {
        auto rel = c.link.lexically_relative(s.data);
        if (rel == *rel.begin() / r.path)
            c.content = c.link;
    }
    return c;
}

bool matches(const Current &c, const fs::path &prepared, const std::string &mode) {
    return !c.content.empty() && mode == (c.link.empty() ? "copy" : "link") &&
           same_tree(prepared, c.content, fs::symlink_status(prepared), fs::symlink_status(c.content));
}

std::string visible(std::string text) {
    for (char &c : text)
        if ((static_cast<unsigned char>(c) < 32 && c != '\t') || c == 127)
            c = '?';
    return text;
}

// A single replacement hunk, trimming unchanged whole lines. No external diff
// process, shell expansion, or quadratic matching on arbitrarily large inputs.
void show_diff(const fs::path &current, const fs::path &source, const fs::path &target) {
    constexpr size_t limit = 1024 * 1024;
    if (fs::file_size(source) > limit || (!current.empty() && fs::file_size(current) > limit)) {
        std::cout << tr("    文件超过 1 MiB，省略内容。\n", "    File exceeds 1 MiB; contents omitted.\n");
        return;
    }
    auto old = current.empty() ? std::string{} : read_file(current);
    auto next = read_file(source);
    if (!textual_config(old) || !textual_config(next)) {
        std::cout << tr("    二进制文件：", "    Binary file: ") << old.size() << " → " << next.size() << tr(" 字节\n", " bytes\n");
        return;
    }
    std::string_view a = old, b = next;
    size_t line = 1;
    while (!a.empty() && !b.empty()) {
        auto n = a.find('\n');
        if (n == a.npos || a.substr(0, n + 1) != b.substr(0, n + 1))
            break;
        a.remove_prefix(n + 1);
        b.remove_prefix(n + 1);
        ++line;
    }
    auto last = [](std::string_view v) { return v.size() == 1 ? 0 : v.rfind('\n', v.size() - 2) + 1; };
    while (!a.empty() && !b.empty()) {
        auto x = last(a), y = last(b);
        if (a.substr(x) != b.substr(y))
            break;
        a = a.substr(0, x);
        b = b.substr(0, y);
    }
    auto range = [line](std::string_view v) {
        auto count = std::ranges::count(v, '\n') + (!v.empty() && !v.ends_with('\n'));
        return std::to_string(count ? line : line - 1) + "," + std::to_string(count);
    };
    auto rows = [](char sign, std::string_view v) {
        while (!v.empty()) {
            auto n = v.find('\n');
            std::cout << sign << visible(std::string(v.substr(0, n))) << '\n';
            if (n == v.npos) {
                std::cout << tr("\\ 文件末尾缺少换行\n", "\\ No newline at end of file\n");
                break;
            }
            v.remove_prefix(n + 1);
        }
    };
    std::cout << "--- " << (current.empty() ? "/dev/null" : visible(target.string()))
              << tr("\n+++ 预设/", "\n+++ preset/") << visible(source.filename().string()) << "\n@@ -" << range(a)
              << " +" << range(b) << " @@\n";
    rows('-', a);
    rows('+', b);
}

void compare(const fs::path &current, const fs::path &source, const fs::path &target, bool diff,
             bool root = true) {
    auto from = fs::symlink_status(source), to = fs::symlink_status(current);
    bool added = !fs::exists(to);
    bool conflict = !added && from.type() != to.type();
    bool permissions = !added && !conflict && from.permissions() != to.permissions();
    bool changed = !added && !conflict && fs::is_regular_file(from) && !same_file(current, source);
    if (root || added || conflict || permissions || changed) {
        std::cout << (added ? tr("新增", "Added") : conflict ? tr("目标冲突", "Target conflict") : permissions || changed ? tr("修改", "Modified") :
                      fs::is_directory(from) ? tr("修改（目录）", "Modified (directory)") :
                          tr("一致", "Unchanged")) << "  " << visible(target.string());
        if (fs::is_symlink(to))
            std::cout << tr("  软链接 → ", "  Symlink → ") << visible(fs::read_symlink(current).string());
        if (permissions)
            std::cout << tr("  权限 ", "  Permissions ") << std::oct << unsigned(to.permissions()) << " → "
                      << unsigned(from.permissions()) << std::dec;
        std::cout << '\n';
    }
    if (conflict)
        return;
    if (fs::is_regular_file(from)) {
        if (diff && (changed || added))
            show_diff(added ? fs::path{} : current, source, target);
        return;
    }
    if (added && !diff)
        return;
    for (const auto &item : fs::directory_iterator(source)) {
        auto name = item.path().filename();
        compare(current / name, item.path(), target / name, diff, false);
    }
    if (!added)
        for (const auto &item : fs::directory_iterator(current)) {
            auto name = item.path().filename();
            if (!exists_any(source / name)) {
                std::cout << tr("仅本地（覆盖时移出）  ",
                    "Local only (moved aside on overwrite)  ") << visible((target / name).string());
                if (fs::is_symlink(item.symlink_status()))
                    std::cout << tr("  软链接 → ", "  Symlink → ") << visible(fs::read_symlink(item.path()).string());
                std::cout << '\n';
            }
        }
}

[[noreturn]] void conflict(const fs::path &path) {
    throw runtime_error(tr("合并冲突，未覆盖原配置，请手动处理：",
        "Merge conflict. Original configuration unchanged. Resolve manually: ") + visible(path.string()));
}

// With no common ancestor, only accept disjoint or identical top-level TOML
// entries. Preserve the local text and verify that the result parses as the
// exact union; in particular, new globals must not end up inside a local table.
std::string merge_toml(const fs::path &current, const fs::path &source) {
    auto text = read_file(current);
    try {
        auto local = toml::parse(text), preset = toml::parse(read_file(source));
        auto expected = local;
        toml::table globals, sections;
        for (auto &&[key, value] : preset)
            if (expected.insert(key, value).second)
                (value.is_table() ? sections : globals).insert(key, value);
        for (auto &&[key, value] : local)
            preset.insert(key, value);
        if (preset != expected)
            conflict(current);
        if (sections.empty() && globals.empty())
            return text;
        std::ostringstream result;
        if (!globals.empty())
            result << globals << '\n';
        result << text;
        if (!sections.empty())
            result << '\n' << sections << '\n';
        auto merged = std::move(result).str();
        if (toml::parse(merged) == expected)
            return merged;
    } catch (const toml::parse_error &) {
        conflict(current);
    }
    conflict(current);
}

void merge(const fs::path &current, const fs::path &source, bool write) {
    auto local = fs::symlink_status(current), preset = fs::symlink_status(source);
    if (!fs::exists(local))
        return;
    if (fs::exists(preset) && local.type() != preset.type())
        conflict(current);
    if (fs::is_directory(local)) {
        if (write && !fs::exists(preset))
            fs::create_directory(source);
        for (const auto &item : fs::directory_iterator(current))
            merge(item.path(), source / item.path().filename(), write);
    } else if (fs::is_regular_file(local)) {
        if (!fs::exists(preset)) {
            if (write)
                fs::copy_file(current, source);
        } else if (!same_file(current, source)) {
            if (source.extension() != ".toml" || fs::file_size(current) > 1024 * 1024)
                conflict(current);
            auto text = merge_toml(current, source);
            if (write) {
                fs::remove(source);
                write_file(source, text);
            }
        }
    } else {
        // Never traverse or relocate local links, devices or named pipes.
        conflict(current);
    }
    if (write)
        fs::permissions(source, local.permissions() & fs::perms::all);
}

bool valid(std::string_view value) {
    return value == "keep" || value == "merge" || value == "overwrite" || value == "skip";
}

std::string prompt(const std::string &id) {
    if (!interactive())
        throw runtime_error(tr("请逐项指定 --choose ",
            "For each item, specify --choose ") + id + "=keep|merge|overwrite|skip");
    std::string value;
    do {
        std::cout << "  " << id << tr("：保留 keep / 合并 merge / 备份后覆盖 overwrite / 跳过 skip / 取消 [q]：",
            ": keep / merge / overwrite (after backup) / skip / cancel [q]: ");
        if (!std::getline(std::cin, value) || value.empty() || value == "q")
            return {};
    } while (!valid(value));
    return value;
}
} // namespace sl::comparison_detail

export namespace sl {
bool resource_matches(const System &s, const Resource &r, const fs::path &prepared, const std::string &mode) {
    return comparison_detail::matches(comparison_detail::inspect(s, r), prepared, mode);
}

int config_review(const System &s, const std::string &action, const Strings &ids, const Strings &decisions,
                  const std::string &mode, bool dry, bool yes) {
    using namespace comparison_detail;
    const bool reconcile = action == "reconcile";
    if (!reconcile && action != "status" && action != "diff")
        throw runtime_error(tr("未知配置操作：", "Unknown config action: ") + action);
    if (!reconcile && !decisions.empty())
        throw runtime_error(tr("--choose 仅用于 config reconcile", "--choose is only valid with config reconcile"));
    if (mode != "copy" && mode != "link")
        throw runtime_error(tr("部署方式必须为 link 或 copy", "Deployment mode must be link or copy"));
    Strings selected = ids;
    std::map<std::string, std::string> choices;
    for (const auto &group : decisions) {
        std::string_view rest = group;
        for (;;) {
            auto comma = rest.find(',');
            auto item = rest.substr(0, comma);
            auto equal = item.find('=');
            std::string id(item.substr(0, equal));
            if (!equal || equal == item.npos || !valid(item.substr(equal + 1)))
                throw runtime_error(tr("需要 --choose ID=keep|merge|overwrite|skip",
                    "Expected --choose ID=keep|merge|overwrite|skip"));
            if (!choices.emplace(id, item.substr(equal + 1)).second)
                throw runtime_error(tr("重复的配置决策：", "Duplicate config decision: ") + id);
            if (ids.empty())
                selected.push_back(id);
            else if (!std::ranges::contains(ids, id))
                throw runtime_error(tr("未选择该配置：", "Config not selected: ") + id);
            if (comma == rest.npos)
                break;
            rest.remove_prefix(comma + 1);
        }
    }
    if (selected.empty()) {
        if (reconcile)
            throw runtime_error(tr("请指定要处理的配置 ID 或 --choose", "Specify a config ID or use --choose"));
        for (const auto &r : resources_list())
            if (!r.script())
                selected.push_back(r.id);
    }
    PlanInput changes;
    changes.mode = mode;
    std::vector<fs::path> reviewed;
    for (auto it = selected.begin(); it != selected.end(); ++it) {
        const auto &id = *it;
        if (std::find(selected.begin(), it, id) != it)
            throw runtime_error(tr("重复的配置项：", "Duplicate config item: ") + id);
        const auto &r = resource(id, false);
        auto c = inspect(s, r);
        Temp preview(fs::temp_directory_path());
        auto source = prepare(s, preview.path, r);
        std::cout << '[' << id << "] ";
        if (!c.link.empty())
            std::cout << tr("软链接 → ", "Symlink → ") << visible(c.link.string()) << "  ";
        if (c.content.empty())
            std::cout << tr("目标冲突  ", "Target conflict  ") << visible(c.target.string()) << "  " << visible(c.blocked) << '\n';
        else if (fs::is_directory(fs::symlink_status(source)) &&
                 same_tree(source, c.content, fs::symlink_status(source), fs::symlink_status(c.content)))
            std::cout << tr("一致  ", "Unchanged  ") << visible(c.target.string()) << '\n';
        else
            compare(c.content, source, c.target, action == "diff");
        if (!reconcile)
            continue;
        auto &choice = choices[id];
        if (choice.empty()) {
            if (dry) {
                progress(tr("待选择 --choose ", "Choose with --choose ") + id + "=keep|merge|overwrite|skip");
                continue;
            }
            choice = prompt(id);
            if (choice.empty()) {
                progress(tr("已取消。", "Canceled."));
                return 0;
            }
        }
        if (choice == "keep" || choice == "skip") {
            progress(choice == "keep" ? tr("保留本地配置", "Keeping local configuration") : tr("跳过", "Skipping"));
            continue;
        }
        if (!c.blocked.empty())
            throw runtime_error(c.blocked);
        auto status = fs::symlink_status(c.target);
        if (fs::exists(status) && !fs::is_symlink(status) && !fs::is_regular_file(status) &&
            !fs::is_directory(status))
            throw runtime_error(tr("拒绝替换特殊文件：", "Refusing to replace a special file: ") + visible(c.target.string()));
        if (choice == "merge") {
            if (c.content.empty())
                conflict(c.target);
            merge(c.content, source, false);
        }
        progress((choice == "merge" ? tr("备份后合并 · ", "Back up and merge · ") :
            tr("备份后覆盖 · ", "Back up and overwrite · ")) + mode);
        changes.configs.push_back(id);
        reviewed.push_back(c.target);
    }
    if (!reconcile || changes.configs.empty())
        return 0;
    if (targets(s, changes) != reviewed)
        throw runtime_error(tr("配置目标已变化，请重新检查", "Config targets changed. Review them again."));
    directory(s.state);
    if (mode == "link")
        directory(s.data);
    if (dry || !confirm(yes))
        return 0;

    Lock lock(s.state);
    Temp stage(mode == "link" ? s.data : fs::temp_directory_path());
    std::vector<Entry> entries;
    for (const auto &id : changes.configs) {
        const auto &r = resource(id, false);
        auto c = inspect(s, r);
        if (!c.blocked.empty() || c.target != reviewed[entries.size()])
            throw runtime_error(tr("配置目标已变化，请重新检查：", "Config target changed. Review it again: ") + id);
        auto source = prepare(s, stage.path, r);
        if (choices.at(id) == "merge") {
            if (c.content.empty())
                conflict(c.target);
            merge(c.content, source, true);
        }
        entries.push_back({source, c.target});
    }
    auto backup = apply(s, entries, mode);
    stage.keep = mode == "link" && !backup.empty();
    progress(backup.empty() ? tr("配置无变化，未创建备份。",
        "No configuration changes. No backup created.") : tr("恢复命令：starlight restore ",
        "To restore: starlight restore ") + backup);
    return 0;
}
} // namespace sl
