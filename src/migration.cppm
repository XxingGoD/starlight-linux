module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
export module starlight.migration;
import starlight.core;
import starlight.locale;
import starlight.deploy;
import starlight.packages;
import starlight.plugins;
import starlight.indexes;
import starlight.presets;
import starlight.tasks;
import starlight.env_lock;
import starlight.inventory;
import starlight.comparison;
import tomlplusplus;

namespace sl::migration {
std::string serialize(const toml::table &table) {
    std::ostringstream out;
    out << table << '\n';
    return std::move(out).str();
}

// A portable plan is a strict subset of `apply`. No local paths, templates,
// arbitrary commands or bootstrap operations can arrive through this channel.
std::string portable(const PlanInput &m) {
    toml::table table;
    table.insert("spec", 1);
    auto add = [&](const char *key, const Strings &ids) {
        toml::array values;
        for (const auto &id : ids)
            values.push_back(id);
        table.insert(key, std::move(values));
    };
    add("packages", m.packages);
    add("configs", m.configs);
    add("scripts", m.scripts);
    table.insert("mode", m.mode);
    table.insert("with_deps", m.with_deps);
    return serialize(table);
}

struct SoftwarePlan {
    std::vector<Step> steps;
    std::map<std::string, std::string> native;
};

SoftwarePlan software_plan(const System &s, const SoftwareCatalog &catalog, PlanInput m, bool strict,
                           Strings &unsupported) {
    add_dependencies(m);
    if (m.packages.empty())
        return {};
    SoftwarePlan plan{{}, inventory_versions(s)};
    std::map<std::string_view, const Item *> by_id;
    for (auto &i : catalog.items)
        by_id.emplace(i.id, &i);
    std::set<std::string> seen, active;
    auto visit = [&](auto &&self, const std::string &id) -> void {
        if (active.contains(id))
            throw runtime_error(tr("软件依赖成环：", "Circular software dependency: ") + id);
        if (!seen.insert(id).second)
            return;
        auto it = by_id.find(id);
        if (it == by_id.end()) {
            unsupported.push_back(tr("软件 ", "Software ") + id + tr(" · 定义缺失或已停用", " · definition missing or disabled"));
            return;
        }
        const auto &item = *it->second;
        if (item.category == "security" || item.category.starts_with("security/")) {
            unsupported.push_back(tr("软件 ", "Software ") + id + tr(" · 非普通软件不自动迁移",
                " · only standard software can migrate automatically"));
            return;
        }
        bool found = plan.native.contains(item.pkg) || !executable(item.binary).empty() || !executable(item.alternative).empty();
        if (!found && (s.manager == "仅配置" || ((item.upstream || item.pkg.empty()) && item.digest.empty() && item.npm.empty()))) {
            unsupported.push_back(tr("软件 ", "Software ") + id + tr(" · 当前发行版或架构不支持",
                " · unsupported on this distribution or architecture"));
            return;
        }
        // Include the entire dependency closure in a lock, even when this
        // parent is installed on the exporting machine.
        if (strict || !found) {
            active.insert(id);
            for (const auto &dep : item.deps)
                self(self, dep);
            active.erase(id);
        }
        bool upstream = item.upstream || (item.id == "neovim" && !item.digest.empty() && s.manager == "apt");
        plan.steps.push_back({item, item.hint, upstream});
        plan.steps.back().item.installed = found;
    };
    for (const auto &id : m.packages)
        visit(visit, id);
    return plan;
}

struct Review {
    Strings present, pending, conflicts, unsupported;
    bool blocked = false;
    void print() const {
        auto section = [](const char *name, const Strings &rows) {
            std::cout << "\n  " << name << " (" << rows.size() << ")\n";
            for (const auto &row : rows)
                progress(row);
        };
        section(tr("已有", "Already present"), present);
        section(tr("待安装 / 部署", "To install / deploy"), pending);
        section(tr("冲突", "Conflicts"), conflicts);
        section(tr("不支持", "Unsupported"), unsupported);
    }
};

PlanInput review_files(const System &s, const PlanInput &input, Review &report, bool replace) {
    PlanInput files;
    files.mode = input.mode;
    files.with_deps = input.with_deps;
    for (bool script : {false, true}) {
        for (const auto &id : script ? input.scripts : input.configs) {
            auto label = (script ? tr("脚本 ", "Script ") : tr("配置 ", "Config ")) + id;
            auto &all = resources_list();
            auto it = std::ranges::find_if(all, [&](const auto &r) { return r.script() == script && r.id == id; });
            if (it == all.end() || it->category == "security") {
                report.unsupported.push_back(label);
                continue;
            }
            (script ? files.scripts : files.configs).push_back(id);
            try {
                auto target = it->target(s);
                label += " → " + target.string();
                deploy_detail::directory(target.parent_path());
                if (!exists_any(target)) {
                    report.pending.push_back(label);
                    continue;
                }
                Temp temp(fs::temp_directory_path());
                auto prepared = prepare(s, temp.path, *it);
                if (resource_matches(s, *it, prepared, input.mode)) {
                    report.present.push_back(label);
                    continue;
                }
                report.conflicts.push_back(label + (replace ? tr(" · 将备份后覆盖", " · back up and overwrite") :
                    tr(" · 保留现有目标", " · keep existing target")));
                report.blocked |= !replace;
            } catch (const runtime_error &e) {
                report.conflicts.push_back(label + " · " + e.what());
                report.blocked = true;
            }
        }
    }
    return files;
}

void publish(const fs::path &path, const std::string &text) {
    auto target = fs::absolute(path).lexically_normal();
    deploy_detail::directory(target.parent_path());
    Temp stage(target.parent_path());
    auto source = stage.path / "new";
    write_file(source, text);
    deploy_detail::move_exclusive(source, target);
}
} // namespace sl::migration

export namespace sl {
int export_environment(const System &s, const SoftwareCatalog &catalog, const PlanInput &input,
                       const std::string &output, const std::string &lockfile, bool dry, bool yes) {
    using namespace migration;
    const auto text = portable(input);
    std::cout << tr("# 仅包含已知软件和内置资源 ID；不含个人文件、凭据、历史或本机路径。\n",
        "# Only known software and built-in resource IDs are included. No personal files, credentials, history, or local paths.\n") << text;
    if (output.empty() && lockfile.empty())
        return 0;
    if (output.empty())
        throw runtime_error(tr("生成锁文件请同时指定 -o 清单路径",
            "To create a lockfile, also specify the manifest path with -o"));
    if (exists_any(output) || (!lockfile.empty() && (exists_any(lockfile) ||
            overlap(fs::absolute(output).lexically_normal(), fs::absolute(lockfile).lexically_normal()))))
        throw runtime_error(tr("拒绝覆盖已有文件或使用重叠的导出路径",
            "Cannot overwrite existing files or use overlapping export paths"));
    std::string lock;
    if (!lockfile.empty()) {
        Strings unsupported;
        auto plan = software_plan(s, catalog, input, true, unsupported);
        if (!unsupported.empty())
            throw runtime_error(tr("无法锁定：", "Cannot lock: ") + unsupported.front());
        lock = serialize(environment_lock(s, catalog, input, plan.steps, plan.native, text));
        std::cout << tr("\n# 版本锁：", "\n# Version lock: ") << lockfile << '\n' << lock;
    }
    progress(tr("导出至 ", "Export to ") + output);
    if (dry || !confirm(yes))
        return 0;
    publish(output, text);
    if (!lockfile.empty()) {
        try {
            publish(lockfile, lock);
        } catch (const std::exception &e) {
            throw runtime_error(tr("清单已导出，但未写入锁文件：",
                "Manifest exported, but the lockfile could not be written: ") + std::string(e.what()));
        }
    }
    return 0;
}

int import_environment(const System &s, const std::string &file, const std::string &lockfile,
                       bool replace, bool dry, bool yes) {
    using namespace migration;
    auto input = portable_manifest(toml::parse(plugins::regular(file, 1024 * 1024)));
    const bool strict = !lockfile.empty();
    toml::table expected;
    if (strict) {
        expected = toml::parse(plugins::regular(lockfile, 4 * 1024 * 1024));
        plugins::check_spec(expected);
        if (expected["config_version"].value<std::string_view>() != version)
            throw runtime_error(tr("锁文件的 config_version 不匹配。请使用原版本，或核对清单后重新导出锁文件。",
                "Lockfile config_version mismatch. Use the original version or review the manifest and regenerate the lock."));
    }
    SoftwareCatalog catalog;
    catalog.load(s, false);
    Review review;
    auto files = review_files(s, input, review, replace);
    auto requested = files;
    requested.packages = input.packages;
    auto plan = software_plan(s, catalog, requested, strict, review.unsupported);
    const auto &steps = plan.steps;
    std::optional<toml::table> lock;
    if (strict && review.unsupported.empty()) {
        lock = environment_lock(s, catalog, input, steps, plan.native, portable(input), &expected);
        progress(tr("锁文件校验通过：", "Lockfile verified: ") + lockfile);
    }
    bool install = false;
    for (auto &step : steps) {
        const auto &i = step.item;
        std::string label = tr("软件 ", "Software ") + i.id + " · " + i.origin;
        if (lock) {
            const auto &record = *(*lock)["packages"][i.id].as_table();
            label += " · " + field(record, "source") + " " + field(record, "version");
        } else if (!i.installed) {
            label += " · " + step.source;
        }
        if (!i.installed && !i.binary.empty() && exists_any(s.bin / i.binary)) {
            review.conflicts.push_back(label + tr(" · 用户命令已占用", " · user command already exists"));
            review.blocked = true;
        } else {
            (i.installed ? review.present : review.pending).push_back(label);
            install |= !i.installed;
        }
    }
    review.print();
    if (strict && !review.unsupported.empty())
        throw runtime_error(tr("锁定清单含不支持的项目，未执行变更",
            "The locked manifest contains unsupported items. No changes made."));
    if (dry) {
        progress(tr("仅预览，未执行导入。", "Preview only. Nothing imported."));
        return 0;
    }
    if (review.blocked || !review.unsupported.empty())
        throw runtime_error(tr("存在冲突或不支持的项目，未导入。请先检查清单和 config diff。",
            "Import blocked by conflicts or unsupported items. Check the manifest and run config diff first."));
    if (review.pending.empty() && review.conflicts.empty()) {
        progress(tr("已满足清单，无变化。", "Manifest already satisfied. No changes needed."));
        return 0;
    }
    auto dest = targets(s, files);
    if (install)
        progress(tr("软件安装可能需要 sudo；配置备份不卸载系统包。",
            "Installing software may require sudo. Backing up configuration does not uninstall system packages."));
    deploy_detail::directory(s.state);
    deploy_detail::directory(s.data);
    if (install)
        deploy_detail::directory(s.bin);
    if (!confirm(yes))
        return 0;
    Lock guard(s.state);
    if (install) {
        if (lock) {
            install_locked(s, steps, *lock);
            // A later package transaction can also change an earlier dependency.
            // Recheck the entire closure before deploying any configuration.
            environment_lock(s, catalog, input, steps, inventory_versions(s), portable(input), &*lock, true);
        } else {
            // The task runner probes commands again. Never hand it a system package
            // the inventory already found, even when its command isn't on PATH.
            std::erase_if(plan.steps, [](const Step &step) { return step.item.installed; });
            run_tasks(s, PlanInput{}, plan.steps, {}, TaskOptions{});
        }
    }
    if (!dest.empty()) {
        // Installation may have created a configuration or changed a template.
        // Do not let approval of an empty slot authorize a later overwrite.
        Review now;
        review_files(s, files, now, replace);
        if (now.blocked || now.conflicts != review.conflicts || targets(s, files) != dest)
            throw runtime_error(tr("目标在确认后已变化，请重新预览，未部署配置",
                "Targets changed after confirmation. No configuration deployed. Preview again."));
        configure(s, files, dest);
    }
    return 0;
}
} // namespace sl
