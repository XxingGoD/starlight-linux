module;
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
export module starlight.plugins;
import starlight.core;
import starlight.locale;
import starlight.packages;
import starlight.indexes;
import starlight.ui;
import tomlplusplus;

namespace sl::plugins {
fs::path directory(const System &s) { return s.config / "starlight/packages.d"; }

constexpr std::string_view example = R"(spec = 1
id = "tree"
name = "Tree"
category = "cli"
description = "以树形结构展示目录和文件"
homepage = "https://gitlab.com/OldManProgrammer/unix-tree"

# 包名和命令默认等于 id；binary = "" 时查询系统包数据库。
package = "tree"
binary = "tree"
deps = []
# 可按发行版覆盖包名：arch、fedora、ubuntu、debian，apt 为后两者的通用值。
# 可给包名或命令字段加架构前缀，例如 arm64_ubuntu、amd64_binary。
)";

constexpr auto spec = R"(Starlight Linux 1.x 兼容 spec = 1 的插件、索引、环境清单和锁文件。旧版无版本环境清单仍可导入。
锁文件要求相同程序版本及资源；升级后先预览清单，再从可信环境重新导出锁文件。破坏性变更仅在下一主版本引入。

插件：每个普通软件一个 UTF-8 TOML 普通文件（最多 64 KiB），plugin new <id> 在当前目录生成模板。
必填：整数 spec = 1、id、name、description、HTTPS 项目地址 homepage。其他规范版本、未知字段和控制字符均拒绝。
id、category、依赖 ID、来源名用小写英文字母、数字或 -._+，开头须为字母或数字，末尾不能是 -，最长 128 字符。
可选字符串：version（描述版本，不是已安装版本）、author、license、status（维护状态）、display_name（替代 name 显示）。
category 默认为 cli；category_name 可为普通分类声明中文名称。不能改写内置分类、重复显示名、重用其他分类的名称或引用网安目录。
可选 deps 是依赖 ID 数组。package 和 binary 默认等于 id，允许大写；binary = "" 表示查询系统包数据库。
arch、fedora、ubuntu、debian 可覆盖包名，apt 为后两者的通用值；包名和命令字段可加 amd64_ 或 arm64_ 前缀。
不接受安装脚本、下载地址或附加参数。plugin doctor [路径...] 定位错误；disable 保留描述，remove 只删除本地描述，不卸载软件。

索引配置：$XDG_CONFIG_HOME/starlight/indexes.toml（默认 ~/.config/starlight/indexes.toml）：
spec = 1
[[source]]
name = "community"
priority = 100
path = "/absolute/path/community.toml"
# 远程时把 path 换成 url = "https://example.org/community.toml"，并填写可信来源提供的 sha256（64 位小写十六进制；本地可选）。

索引文件（单个最多 4 MiB，合计最多 8 MiB）：
spec = 1
source = "community"
version = 1
[[item]]
spec = 1
id = "tree"
name = "Tree"
description = "以树形结构展示目录和文件"
homepage = "https://gitlab.com/OldManProgrammer/unix-tree"

每个 [[item]] 遵循上述插件规范。索引版本为递增正整数，同版本内容必须一致；更新远程索引前同步可信摘要。
最多 32 个来源，priority 为 0～9999，较大者优先；跨索引同 ID 会明确提示，同优先级冲突或覆盖内置、本地插件时拒绝更新。
plugin sources 列出来源；plugin update --dry-run 校验并预览，确认或 --yes 后整体切换。配置 source = [] 可清空外部索引。
平时搜索、预览和安装只读已验证的本地快照，不联网更新索引。启停插件不会修改索引原文。
)";

constexpr auto spec_en = R"(Starlight Linux 1.x supports spec = 1 plugins, indexes, environment manifests and lockfiles. Legacy unversioned environment manifests remain readable.
Locks require the same application version and resources. After upgrading, preview the manifest and regenerate the lock from a trusted environment. Breaking changes require a new major version.

Plugins: one regular UTF-8 TOML file per application (up to 64 KiB). plugin new <id> creates a template in the current directory.
Required: integer spec = 1, id, name, description and an HTTPS project URL in homepage. Other spec versions, unknown fields and control characters are rejected.
Use lowercase ASCII letters, digits or -._+ for id, category, dependency IDs and source names. Start with a letter or digit, do not end with -, and use at most 128 characters.
Optional strings: version (definition version, not installed version), author, license, status (maintenance status), display_name (shown instead of name).
category defaults to cli. category_name can declare a Chinese label for an ordinary category. Do not rename built-in categories, duplicate display names, reuse another category's name or reference the security catalog.
Optional deps is an array of dependency IDs. package and binary default to id and allow uppercase letters. binary = "" queries the system package database.
arch, fedora, ubuntu and debian can override the package name; apt applies to both Ubuntu and Debian. Package and command fields can use the amd64_ or arm64_ prefix.
Install scripts, download URLs and extra arguments are not accepted. Use plugin doctor [path...] to locate errors. disable keeps the definition; remove deletes only the local definition and does not uninstall software.

Index configuration: $XDG_CONFIG_HOME/starlight/indexes.toml (default ~/.config/starlight/indexes.toml):
spec = 1
[[source]]
name = "community"
priority = 100
path = "/absolute/path/community.toml"
# For a remote source, replace path with url = "https://example.org/community.toml" and provide sha256 from a trusted source (64 lowercase hexadecimal digits; optional for local files).

Index file (up to 4 MiB each, 8 MiB total):
spec = 1
source = "community"
version = 1
[[item]]
spec = 1
id = "tree"
name = "Tree"
description = "以树形结构展示目录和文件"
homepage = "https://gitlab.com/OldManProgrammer/unix-tree"

Each [[item]] follows the plugin specification above. Index versions are increasing positive integers. Content must match for the same version. Refresh the trusted digest before updating a remote index.
Up to 32 sources. Higher priority wins (0–9999). Duplicate IDs across indexes are reported. Equal priorities or conflicts with built-in software or local plugins block the update.
plugin sources lists sources. plugin update --dry-run validates and previews changes. Confirm or use --yes to switch the entire set. Set source = [] to clear external indexes.
Search, preview and installation read only verified local snapshots and do not update indexes online. Enabling or disabling plugins does not modify the original index.
)";

fs::path marker(const System &s, const std::string &id) { return s.state / "plugins-disabled" / id; }

struct Recipe {
    Item item;
    std::string homepage, data, location, category_name, version, author, license, status;
    bool incoming = false, disabled = false, version_declared = false;
    std::string_view display_version() const {
        return version_declared ? std::string_view(version) : tr("未声明", "unspecified");
    }
    int priority = -1;
    enum { pending, visiting, ready, invalid } state = pending;
};

Recipe parse(const System &s, const toml::table &t, std::string origin) {
    check_spec(t);
    constexpr std::string_view metadata[] = {"id", "name", "description", "category", "homepage", "display_name",
                                             "category_name", "version", "author", "license", "status"};
    constexpr std::string_view native[] = {"package", "binary", "arch", "fedora", "apt", "ubuntu", "debian"};
    for (auto &&[key, node] : t) {
        auto k = key.str();
        if (k == "spec" || k == "deps")
            continue;
        auto value = node.value<std::string_view>();
        if (!value)
            throw runtime_error(tr("需要字符串：", "Expected a string: ") + std::string(k));
        if (std::ranges::contains(metadata, k)) {
            single_line(k, *value);
            continue;
        }
        if (k.starts_with("arm64_") || k.starts_with("amd64_"))
            k.remove_prefix(6);
        if (!std::ranges::contains(native, k))
            throw runtime_error(tr("未知插件字段：", "Unknown plugin field: ") + std::string(key.str()));
        if (k != "binary" || !value->empty())
            token(key.str(), *value);
    }
    Recipe r;
    auto &i = r.item;
    i.origin = std::move(origin);
    i.id = field(t, "id");
    token("id", i.id, true);
    i.category = field(t, "category", "cli");
    token("category", i.category, true);
    if (i.category == "security")
        throw runtime_error(tr("网安目录不接受本地插件", "The security catalog does not accept local plugins"));
    if (!t.contains("name") || !t.contains("description"))
        throw runtime_error(tr("缺少必填项 name 或 description", "Missing required field: name or description"));
    i.name = field(t, t.contains("display_name") ? "display_name" : "name");
    i.description = field(t, "description");
    r.homepage = field(t, "homepage");
    https("homepage", r.homepage);
    r.category_name = field(t, "category_name");
    r.version_declared = t.contains("version");
    r.version = field(t, "version", "未声明");
    r.author = field(t, "author", tr("未声明", "unspecified"));
    r.license = field(t, "license", tr("未声明", "unspecified"));
    r.status = field(t, "status", tr("未声明", "unspecified"));
    i.deps = strings(t, "deps");
    for (const auto &dep : i.deps)
        token("deps", dep, true);

    auto variant = [&](const std::string &key, std::string fallback) {
        auto platform = s.arch + "_" + key;
        return field(t, t.contains(platform) ? platform : key, std::move(fallback));
    };
    i.manager = s.manager;
    i.binary = variant("binary", i.id);
    i.pkg = variant("package", i.id);
    if (s.manager == "apt")
        i.pkg = variant("apt", std::move(i.pkg));
    if (s.manager != "仅配置")
        i.pkg = variant(s.distro, std::move(i.pkg));
    i.hint = i.origin + " · " + i.manager + " " + i.pkg;
    if (!i.binary.empty() && i.binary != i.id)
        i.hint += " · 命令 " + i.binary;
    for (const auto &dep : i.deps)
        i.hint += " · " + dep;
    return r;
}

std::string folded(std::string_view text) {
    text.remove_prefix(text.find_first_not_of(' '));
    std::string result(text.substr(0, text.find_last_not_of(' ') + 1));
    for (auto &c : result)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return result;
}

struct Index {
    const System &system;
    std::map<std::string, bool> builtin;
    std::map<std::string, std::string> names, categories, labels;
    std::map<std::string, Recipe> entries;
    bool clean = true, incoming_ok = true;
    Strings *diagnostics = nullptr;

    void reserve(const std::string &id, const std::string &category, const std::string &name) {
        builtin.emplace(id, parent_category(category) != "security");
        names.emplace(folded(name), id);
        for (auto key : {std::string_view(category), parent_category(category)}) {
            auto label = category_label(key);
            if (categories.emplace(key, label).second)
                labels.emplace(folded(label), key);
        }
    }
    void problem(const std::string &name, const std::string &why, bool incoming = false) {
        clean = false;
        if (incoming)
            incoming_ok = false;
        if (diagnostics)
            diagnostics->push_back(name + tr("：", ": ") + why);
        else
            std::cerr << tr("starlight: 软件插件 ", "starlight: software plugin ") << name << tr("：", ": ") << why << '\n';
    }
    void insert(Recipe recipe, bool report_shadow = false) {
        const auto &i = recipe.item;
        if (builtin.contains(i.id))
            throw runtime_error(tr("不能覆盖内置软件：", "Cannot override built-in software: ") + i.id);
        for (const auto *name : {&i.pkg, &i.binary}) {
            auto it = builtin.find(*name);
            if (it != builtin.end() && !it->second)
                throw runtime_error(tr("不能引用网安目录中的软件", "Cannot reference software in the security catalog"));
        }
        auto it = entries.find(i.id);
        if (it != entries.end()) {
            const auto &old = it->second;
            if (recipe.priority >= 0 && old.priority > recipe.priority) {
                if (report_shadow)
                    std::cout << tr("同名 ID ", "Duplicate ID ") << i.id << tr("：采用 ", ": using ") << old.item.origin
                              << tr("（优先级 ", " (priority ") << old.priority
                              << tr("），忽略 ", "), ignoring ") << i.origin << tr("（优先级 ", " (priority ")
                              << recipe.priority << tr("）\n", ")\n");
                return;
            }
            if (recipe.incoming && old.priority < 0 && old.data == recipe.data)
                return;
            throw runtime_error(tr("插件 ID 冲突：", "Plugin ID conflict: ") + i.id +
                tr("，已由 ", ", already declared by ") + old.location + tr(" 声明", ""));
        }
        recipe.disabled = exists_any(marker(system, i.id));
        entries.emplace(std::string(i.id), std::move(recipe));
    }
    void read(const fs::path &path, bool incoming) {
        try {
            auto data = regular(path, 65536);
            auto recipe = parse(system, toml::parse(data), "本地插件");
            if (!incoming && path.filename() != recipe.item.id + ".toml")
                throw runtime_error(tr("文件名应为 ", "Expected filename: ") + recipe.item.id + ".toml");
            recipe.incoming = incoming;
            recipe.location = path.string();
            recipe.data = std::move(data);
            insert(std::move(recipe));
        } catch (const toml::parse_error &e) {
            problem(path.string(), std::string(e.description()), incoming);
        } catch (const runtime_error &e) {
            problem(path.string(), e.what(), incoming);
        }
    }
    void scan(const fs::path &path, bool incoming) {
        try {
            auto status = fs::symlink_status(path);
            if (!incoming && !fs::exists(status))
                return;
            if (!fs::is_directory(status)) {
                if (incoming)
                    read(path, true);
                else
                    problem(path.string(), tr("需要本地插件目录", "Expected a local plugin directory"), true);
                return;
            }
            std::vector<fs::path> files;
            for (const auto &entry : fs::directory_iterator(path))
                if (entry.path().extension() == ".toml" && !entry.path().filename().native().starts_with('.'))
                    files.push_back(entry.path());
            if (incoming && files.empty())
                problem(path.string(), tr("未找到 .toml 文件", "No .toml files found"), true);
            std::ranges::sort(files);
            for (const auto &file : files)
                read(file, incoming);
        } catch (const fs::filesystem_error &e) {
            problem(path.string(), e.what(), true);
        }
    }

    // Reserve labels only for usable entries. A malformed or cyclic drop-in
    // cannot claim a name and hide a healthy one that sorts after it.
    void claim(const Recipe &r) {
        const auto &i = r.item;
        auto name = folded(i.name);
        if (auto it = names.find(name); it != names.end())
            throw runtime_error(tr("显示名称冲突：", "Display name conflict: ") + i.name + tr("（", " (") + it->second +
                tr("）", ")"));
        auto known = categories.find(i.category);
        if (known != categories.end()) {
            if (!r.category_name.empty() && known->second != r.category_name)
                throw runtime_error(tr("分类名称冲突：", "Category name conflict: ") + i.category +
                    tr(" 已命名为 ", " is already named ") + known->second);
        } else {
            auto label = category_label(i.category);
            if (!r.category_name.empty()) {
                if (label != i.category && label != r.category_name)
                    throw runtime_error(tr("不能重命名内置分类：", "Cannot rename built-in category: ") + i.category);
                label = r.category_name;
            }
            if (!labels.emplace(folded(label), i.category).second)
                throw runtime_error(tr("分类显示名称冲突：", "Category display name conflict: ") + std::string(label));
            categories.emplace(i.category, label);
        }
        names.emplace(std::move(name), i.id);
    }
    bool resolve(Recipe &r) {
        if (r.state != Recipe::pending)
            return r.state == Recipe::ready;
        r.state = Recipe::visiting;
        try {
            for (const auto &dep : r.item.deps) {
                auto base = builtin.find(dep);
                if (base != builtin.end() && base->second)
                    continue;
                auto other = entries.find(dep);
                if (other == entries.end())
                    throw runtime_error(tr("未知或不允许的依赖：", "Unknown or disallowed dependency: ") + dep);
                if (other->second.state == Recipe::visiting)
                    throw runtime_error(tr("依赖成环：", "Dependency cycle: ") + dep);
                if (!resolve(other->second))
                    throw runtime_error(tr("依赖不可用：", "Unavailable dependency: ") + dep);
                if (!r.disabled && other->second.disabled)
                    throw runtime_error(tr("依赖已停用：", "Disabled dependency: ") + dep);
            }
            claim(r);
            r.state = Recipe::ready;
            return true;
        } catch (const runtime_error &e) {
            problem(r.location + " [" + r.item.id + "]", e.what(), r.incoming);
            r.state = Recipe::invalid;
            return false;
        }
    }
    void resolve_all() {
        for (auto &[id, r] : entries)
            resolve(r);
    }
    void external(Sources &sources, bool preview = false, bool report_shadow = false) {
        for (auto &src : sources.entries) {
            try {
                auto doc = toml::parse(src.body);
                check_spec(doc);
                if (field(doc, "source") != src.name)
                    throw runtime_error(tr("来源标识不匹配：需要 source = \"", "Source ID mismatch: expected source = \"")
                        + src.name + "\"");
                src.version = doc["version"].value_or(std::int64_t{0});
                if (!doc["version"].is_integer() || src.version < 1)
                    throw runtime_error(tr("索引 version 需要正整数", "Index version must be a positive integer"));
                auto rows = doc["item"].as_array();
                if (doc.size() != 4 || !rows)
                    throw runtime_error(tr("索引仅允许 spec、source、version 和 [[item]] 数组",
                        "An index accepts only spec, source, version and an [[item]] array"));
                std::set<std::string> ids;
                for (const auto &row : *rows) {
                    auto t = row.as_table();
                    if (!t)
                        throw runtime_error(tr("item 必须是描述表", "item must be a definition table"));
                    auto r = parse(system, *t, "索引:" + src.name);
                    if (!ids.insert(r.item.id).second)
                        throw runtime_error(tr("同一索引内重复 ID：", "Duplicate ID in the same index: ") + r.item.id);
                    r.location = src.location;
                    r.priority = src.priority;
                    if (preview) {
                        std::ostringstream text;
                        text << *t;
                        r.data = std::move(text).str();
                        if (r.data.size() > 65536)
                            throw runtime_error(tr("索引条目超过 64 KiB：", "Index entry exceeds 64 KiB: ") + r.item.id);
                    }
                    insert(std::move(r), report_shadow);
                }
            } catch (const toml::parse_error &e) {
                problem(src.location, std::string(e.description()));
            } catch (const runtime_error &e) {
                problem(src.location, e.what());
            }
        }
        resolve_all();
    }
    void active(Sources &sources, bool preview = false) {
        try {
            sources.active(system);
            external(sources, preview);
        } catch (const toml::parse_error &e) {
            problem(Sources::snapshot(system).string(), std::string(e.description()));
        } catch (const runtime_error &e) {
            problem(Sources::snapshot(system).string(), e.what());
        }
    }
    void publish(const fs::path &dir) const {
        Temp stage(dir);
        std::vector<fs::path> pending;
        for (const auto &[id, r] : entries) {
            if (!r.incoming)
                continue;
            auto file = id + ".toml";
            write_file(stage.path / file, r.data);
            pending.push_back(dir / file);
        }
        size_t count = 0;
        try {
            for (const auto &path : pending) {
                fs::create_hard_link(stage.path / path.filename(), path);
                ++count;
            }
        } catch (const fs::filesystem_error &) {
            while (count)
                fs::remove(pending[--count]);
            throw;
        }
        std::cout << tr("新增 ", "Software plugins added: ") << count <<
                  tr(" 个软件插件，未安装软件。\n", ". No software installed.\n");
    }
};

// Validation needs catalog metadata only. Never probe installed binaries here.
Index reserved(const System &s) {
    Index index{s};
    auto data = toml::parse(asset("internal/packages/catalog.toml"));
    for (auto &row : *data["item"].as_array()) {
        auto &t = *row.as_table();
        index.reserve(field(t, "id"), field(t, "category"), field(t, "name"));
    }
    return index;
}

Sources configuration(const System &s) {
    Sources result;
    try {
        result.configured(s);
    } catch (const toml::parse_error &e) {
        throw runtime_error(Sources::path(s).string() + tr("：", ": ") + std::string(e.description()));
    } catch (const runtime_error &e) {
        throw runtime_error(Sources::path(s).string() + tr("：", ": ") + e.what());
    }
    return result;
}

int sources(const System &s, const Sources &active) {
    std::cout << tr("内置\t离线索引（保留）\n本地插件\t", "Built-in\tOffline index (reserved)\nLocal plugins\t")
              << directory(s).string()
              << tr("\n索引配置\t", "\nIndex configuration\t") << Sources::path(s).string() << '\n';
    for (const auto &src : active.entries)
        std::cout << tr("已启用\t", "Enabled\t") << src.name << tr("\t优先级 ", "\tPriority ") << src.priority <<
                  tr("\t版本 ", "\tVersion ") << src.version
                  << '\t' << src.location << '\n';
    if (exists_any(Sources::path(s))) {
        auto configured = configuration(s);
        for (const auto &src : configured.entries)
            std::cout << tr("已配置\t", "Configured\t") << src.name << tr("\t优先级 ", "\tPriority ") << src.priority
                      << (src.remote ? tr("\t远程\t", "\tRemote\t") : tr("\t本地\t", "\tLocal\t")) << src.location << '\n';
    }
    return 0;
}

int update(const System &s, const Index &before, const Sources &active, bool dry, bool yes) {
    auto candidate = configuration(s);
    candidate.fetch();
    auto after = reserved(s);
    after.external(candidate, true, true);
    if (!after.clean)
        throw runtime_error(tr("索引校验失败，保留原索引", "Index validation failed; keeping the current index"));
    after.scan(directory(s), false);
    after.resolve_all();
    for (const auto &[id, r] : before.entries) {
        if (r.priority >= 0 || r.state != Recipe::ready)
            continue;
        auto it = after.entries.find(id);
        if (it == after.entries.end() || it->second.priority >= 0 || it->second.state != Recipe::ready)
            throw runtime_error(tr("更新会覆盖本地插件或破坏其依赖：", "Update would override a local plugin or break its dependencies: ") + id);
    }
    std::cout << tr("索引更新预览（不安装或卸载软件）\n", "Index update preview (no software will be installed or uninstalled)\n");
    bool changed = candidate.config != active.config;
    for (const auto &src : candidate.entries) {
        auto old = active.find(src.name);
        if (old && src.version < old->version)
            throw runtime_error(src.name + tr("：拒绝索引版本回退", ": refusing to downgrade the index"));
        if (old && src.version == old->version && src.body != old->body)
            throw runtime_error(src.name + tr("：相同版本内容不一致", ": different content for the same version"));
        changed |= !old || src.version != old->version;
        std::cout << "  " << src.name << tr(" 版本 ", " version ") << (old ? std::to_string(old->version) :
                  tr("无", "none"))
                  << " → " << src.version << tr("  优先级 ", "  priority ") << src.priority << "  " << src.location
                  << '\n';
    }
    for (const auto &old : active.entries)
        if (!candidate.find(old.name))
            std::cout << tr("  移除来源 ", "  Remove source ") << old.name << tr(" 版本 ", " version ") << old.version
                      << '\n';
    for (const auto &[id, r] : after.entries) {
        if (r.priority < 0)
            continue;
        auto old = before.entries.find(id);
        if (old == before.entries.end())
            std::cout << "  + " << id << "  " << r.item.name << " · " << r.item.description << " · " << r.item.hint << '\n';
        else if (old->second.item.origin != r.item.origin || old->second.data != r.data) {
            const auto &prior = old->second;
            std::cout << "  ~ " << id << "  " << prior.item.hint << " → " << r.item.hint << '\n';
            auto change = [](const char *label, const std::string &from, const std::string &to) {
                if (from != to)
                    std::cout << "    " << label << tr("：", ": ") << from << " → " << to << '\n';
            };
            change(tr("名称", "Name"), prior.item.name, r.item.name);
            change(tr("说明", "Description"), prior.item.description, r.item.description);
            if (prior.version != r.version)
                std::cout << tr("    版本：", "    Version: ") << prior.display_version() << " → " << r.display_version() << '\n';
            change(tr("分类", "Category"), prior.item.category, r.item.category);
            change(tr("主页", "Homepage"), prior.homepage, r.homepage);
        }
    }
    for (const auto &[id, r] : before.entries)
        if (r.priority >= 0 && !after.entries.contains(id))
            std::cout << "  - " << id << "  " << r.item.origin << '\n';
    if (!changed) {
        std::cout << tr("索引已是最新。\n", "The index is up to date.\n");
        return 0;
    }
    if (dry || (!yes && !interactive())) {
        std::cout << tr("仅预览；确认后使用 plugin update --yes 切换索引。\n",
            "Preview only. After review, run plugin update --yes to switch indexes.\n");
        return 0;
    }
    if (confirm(yes)) {
        candidate.publish(s);
        std::cout << tr("已切换索引。\n", "Switched indexes.\n");
    }
    return 0;
}

void info(const Recipe &r, const Index &index) {
    const auto &i = r.item;
    std::cout << i.name << " [" << i.id << "]  " << (r.disabled ? tr("已停用", "Disabled") : tr("已启用", "Enabled"))
              << tr("\n说明：", "\nDescription: ") << i.description << tr("\n分类：", "\nCategory: ") << i.category
              << " · " << index.categories.at(i.category)
              << tr("\n版本：", "\nVersion: ") << r.display_version() << tr("（spec = 1）\n作者：", " (spec = 1)\nAuthor: ")
              << r.author << tr("\n许可证：", "\nLicense: ") << r.license
              << tr("\n维护状态：", "\nMaintenance status: ") << r.status << tr("\n主页：", "\nHomepage: ") << r.homepage <<
              tr("\n来源：", "\nSource: ") << i.origin << " · " << r.location
              << tr("\n软件包：", "\nPackage: ") << (i.manager == "仅配置" && english() ? "config only" : i.manager) << ' '
              << i.pkg << tr("\n依赖：", "\nDependencies: ");
    if (i.deps.empty())
        std::cout << tr("无", "none");
    for (const auto &dep : i.deps)
        std::cout << ' ' << dep;
    std::cout << '\n';
}

void manage(Index &index, std::string_view action, const std::string &id) {
    token("id", id, true);
    const auto &s = index.system;
    if (action == "new") {
        std::string text = "spec = 1\nid = \"" + id + "\"\nname = \"" + id + "\"\ncategory = \"cli\"\n"
                           "description = \"" + id + " 软件描述\"\nhomepage = \"https://example.org/" + id + "\"\n"
                           "deps = []\n# 注册前请填写真实的说明与项目主页。包名和命令默认等于 id。\n"
                           "# version = \"1.0\"\n# author = \"作者\"\n# license = \"MIT\"\n# status = \"维护中\"\n";
        auto recipe = parse(s, toml::parse(text), "本地插件");
        index.insert(std::move(recipe));
        index.claim(index.entries.at(id));
        auto file = fs::current_path() / (id + ".toml");
        write_file(file, text);
        std::cout << tr("已生成模板：", "Created template: ") << file.string() << tr("，尚未注册。\n", ". Not registered yet.\n");
        return;
    }
    auto it = index.entries.find(id);
    if (it == index.entries.end())
        throw runtime_error(tr("没有此软件插件：", "No such software plugin: ") + id);
    const auto &r = it->second;
    auto flag = marker(s, id);
    if (action == "disable" || action == "remove") {
        if (action == "remove" && r.priority >= 0)
            throw runtime_error(tr("索引条目只能停用，不能删除来源中的描述",
                "Index entries can only be disabled. Definitions cannot be removed from the source."));
        for (const auto &[name, other] : index.entries)
            if (name != id && (action == "remove" || !other.disabled) && other.state == Recipe::ready &&
                std::ranges::contains(other.item.deps, id))
                throw runtime_error(name + tr(" 仍依赖 ", " still depends on ") + id +
                    tr("，请先处理依赖方", "; handle the dependent plugin first"));
        if (action == "remove") {
            fs::remove(directory(s) / (id + ".toml"));
            if (r.disabled)
                fs::remove(flag);
            std::cout << tr("已移除插件 ", "Removed plugin ") << id << tr("，未卸载软件。\n", ". No software uninstalled.\n");
        } else {
            if (!r.disabled)
                write_file(flag, "");
            std::cout << tr("已停用插件 ", "Disabled plugin ") << id <<
                      tr("，保留描述，未卸载软件。\n", ". Definition retained; no software uninstalled.\n");
        }
        return;
    }
    if (r.state != Recipe::ready)
        throw runtime_error(tr("插件不可用，请运行 plugin doctor：", "Plugin unavailable. Run plugin doctor: ") + id);
    if (action == "info") {
        info(r, index);
        return;
    }
    for (const auto &dep : r.item.deps) {
        auto other = index.entries.find(dep);
        if (other != index.entries.end() && other->second.disabled)
            throw runtime_error(tr("请先启用依赖：", "Enable this dependency first: ") + dep);
    }
    if (r.disabled)
        fs::remove(flag);
    std::cout << tr("已启用插件 ", "Enabled plugin ") << id << tr("，未安装软件。\n", ". No software installed.\n");
}
} // namespace sl::plugins

export namespace sl {
struct SoftwareCatalog {
    // Option::homepage is a view. Keep local URLs alive through menu and plan copies.
    std::map<std::string, std::string> pages;
    std::vector<Item> items;

    std::map<std::string, std::string> versions;

    void load(const System &s, bool probe = true) {
        items = catalog(s, probe);
        pages.clear();
        versions.clear();
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(plugins::directory(s), ec)) &&
            !fs::exists(fs::symlink_status(plugins::Sources::snapshot(s), ec)))
            return;
        plugins::Index index{s};
        for (const auto &i : items)
            index.reserve(i.id, i.category, i.name);
        plugins::Sources sources;
        index.active(sources);
        index.scan(plugins::directory(s), false);
        index.resolve_all();
        for (auto &[id, r] : index.entries) {
            if (r.state != plugins::Recipe::ready || r.disabled)
                continue;
            if (!r.category_name.empty())
                register_category(r.item.category, r.category_name);
            r.item.homepage = pages.emplace(id, std::move(r.homepage)).first->second;
            if (!probe) {
                if (r.priority < 0)
                    versions.emplace(id, r.version);
                else if (auto src = sources.find(r.item.origin.substr(std::string_view("索引:").size())))
                    versions.emplace(id, std::to_string(src->version));
            }
            r.item.installed = probe && installed(s, r.item);
            items.push_back(std::move(r.item));
        }
    }
};

Strings plugin_diagnostics(const System &s) {
    Strings errors;
    auto index = plugins::reserved(s);
    index.diagnostics = &errors;
    plugins::Sources active;
    index.active(active);
    index.scan(plugins::directory(s), false);
    index.resolve_all();
    try {
        if (exists_any(plugins::Sources::path(s)))
            plugins::configuration(s);
    } catch (const runtime_error &e) {
        errors.push_back(e.what());
    }
    return errors;
}

int plugin_command(const System &s, std::string_view action, const Strings &args, bool dry, bool yes) {
    using namespace plugins;
    auto dir = directory(s);
    if (action == "example" || action == "spec") {
        std::cout << (action == "spec" ? tr(spec, spec_en) : example);
        return 0;
    }
    if (action == "dir") {
        std::cout << dir.string() << '\n';
        return 0;
    }
    std::optional<Lock> lock;
    if (action == "add" || action == "remove" || action == "enable" || action == "disable" ||
        (action == "update" && !dry && (yes || interactive())))
        lock.emplace(s.state);
    auto index = reserved(s);
    Sources active;
    index.active(active, action == "update");
    if (action == "sources")
        return sources(s, active);
    index.scan(dir, false);
    index.resolve_all();
    if (action == "update")
        return update(s, index, active, dry, yes);
    if (action == "new" || action == "info" || action == "enable" || action == "disable" || action == "remove") {
        manage(index, action, args.at(0));
        return 0;
    }
    for (const auto &path : args)
        index.scan(path, true);
    index.resolve_all();
    if (action == "add") {
        if (!index.incoming_ok)
            return 1;
        index.publish(dir);
    } else if (action == "check" || action == "doctor") {
        if (action == "doctor" && exists_any(Sources::path(s)))
            configuration(s);
        if (!index.clean)
            return 1;
        std::cout << tr("校验通过：", "Validation passed. Software plugins: ") << index.entries.size() <<
                  tr(" 个软件插件。\n", ".\n");
    } else {
        for (const auto &[id, r] : index.entries)
            if (r.state == Recipe::ready)
                std::cout << id << '\t' << r.item.category << '\t' << r.item.name << '\t' << (r.item.manager == "仅配置" && english() ? "config only" : r.item.manager)
                          << ' ' << r.item.pkg << '\t' << r.homepage << '\t' << r.item.origin << '\t'
                          << (r.disabled ? tr("已停用", "Disabled") : tr("已启用", "Enabled")) << '\n';
        if (index.entries.empty())
            std::cout << tr("暂无软件插件：", "No software plugins yet: ") << dir.string() << '\n';
    }
    return 0;
}
} // namespace sl
