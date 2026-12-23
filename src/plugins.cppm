module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
export module starlight.plugins;
import starlight.core;
import starlight.packages;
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

// Local recipes describe native packages. They never supply shell commands,
// download URLs, installer arguments, paths or post-install hooks.
void token(std::string_view key, std::string_view value, bool lowercase = false) {
    constexpr std::string_view letters = "abcdefghijklmnopqrstuvwxyz0123456789";
    constexpr std::string_view upper = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    auto alnum = [&](char c) { return letters.contains(c) || (!lowercase && upper.contains(c)); };
    if (value.empty() || value.size() > 128 || !alnum(value.front()) || value.ends_with('-') ||
        !std::ranges::all_of(value, [&](char c) { return alnum(c) || std::string_view("-._+").contains(c); }))
        throw runtime_error("无效的名称：" + std::string(key));
}

struct Recipe {
    Item item;
    std::string homepage, data;
    bool incoming = false;
    enum { pending, visiting, ready, invalid } state = pending;
};

Recipe parse(const System &s, const fs::path &path) {
    if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > 65536)
        throw runtime_error("需要不超过 64 KiB 的普通文件，不能使用软链接");
    Recipe r;
    r.data = read_file(path);
    auto t = toml::parse(r.data);
    if (!t["spec"].is_integer() || t["spec"].value_or(0) != 1)
        throw runtime_error("需要 spec = 1");
    constexpr std::string_view metadata[] = {"id", "name", "description", "category", "homepage"};
    constexpr std::string_view native[] = {"package", "binary", "arch", "fedora", "apt", "ubuntu", "debian"};
    for (auto &&[key, node] : t) {
        auto k = key.str();
        if (k == "spec" || k == "deps")
            continue;
        auto value = node.value<std::string_view>();
        if (!value || std::ranges::any_of(*value, [](unsigned char c) { return c < 32 || c == 127; }))
            throw runtime_error("需要单行字符串：" + std::string(k));
        if (std::ranges::contains(metadata, k))
            continue;
        if (k.starts_with("arm64_") || k.starts_with("amd64_"))
            k.remove_prefix(6);
        if (!std::ranges::contains(native, k))
            throw runtime_error("未知插件字段：" + std::string(key.str()));
        if (k != "binary" || !value->empty())
            token(key.str(), *value);
    }
    auto &i = r.item;
    i.id = field(t, "id");
    token("id", i.id, true);
    i.category = field(t, "category", "cli");
    token("category", i.category, true);
    if (i.category == "security")
        throw runtime_error("网安目录不接受本地插件");
    i.name = field(t, "name");
    i.description = field(t, "description");
    if (i.name.find_first_not_of(' ') == i.name.npos || i.description.find_first_not_of(' ') == i.description.npos)
        throw runtime_error("name 和 description 不能为空");
    r.homepage = field(t, "homepage");
    std::string_view url = r.homepage;
    if (!url.starts_with("https://") || url.contains(' ') || url.contains('\\'))
        throw runtime_error("homepage 需要 HTTPS 项目地址");
    url.remove_prefix(8);
    auto host = url.substr(0, url.find_first_of("/?#"));
    if (!host.contains('.') || host.starts_with('.') || host.ends_with('.') || host.contains("..") ||
        host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != host.npos)
        throw runtime_error("homepage 需要有效域名");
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
    i.hint = "本地插件 · " + i.manager + " " + i.pkg;
    if (!i.binary.empty() && i.binary != i.id)
        i.hint += " · 命令 " + i.binary;
    for (const auto &dep : i.deps)
        i.hint += " · " + dep;
    return r;
}

struct Index {
    const System &system;
    std::map<std::string, bool> builtin;
    std::map<std::string, Recipe> entries;
    bool clean = true;

    void reserve(const std::string &id, const std::string &category) {
        builtin.emplace(id, category != "security" && !category.starts_with("security/"));
    }
    void problem(const std::string &name, const std::string &why) {
        clean = false;
        std::cerr << "starlight: 软件插件 " << name << "：" << why << '\n';
    }
    void read(const fs::path &path, bool incoming) {
        try {
            auto recipe = parse(system, path);
            const auto &i = recipe.item;
            if (!incoming && path.filename() != i.id + ".toml")
                throw runtime_error("文件名应为 " + i.id + ".toml");
            if (builtin.contains(i.id))
                throw runtime_error("不能覆盖内置软件：" + i.id);
            for (const auto *name : {&i.pkg, &i.binary}) {
                auto it = builtin.find(*name);
                if (it != builtin.end() && !it->second)
                    throw runtime_error("不能引用网安目录中的软件");
            }
            recipe.incoming = incoming;
            // The key is independent of the item moved out during discovery.
            auto [it, added] = entries.try_emplace(std::string(i.id), std::move(recipe));
            if (!added && it->second.data != recipe.data)
                throw runtime_error("插件 ID 冲突：" + i.id);
        } catch (const toml::parse_error &e) {
            problem(path.string(), std::string(e.description()));
        } catch (const runtime_error &e) {
            problem(path.string(), e.what());
        }
    }
    void scan(const fs::path &path, bool incoming) {
        auto status = fs::symlink_status(path);
        if (!incoming && !fs::exists(status))
            return;
        if (!fs::is_directory(status)) {
            if (incoming)
                read(path, true);
            else
                problem(path.string(), "需要本地插件目录");
            return;
        }
        std::vector<fs::path> files;
        for (const auto &entry : fs::directory_iterator(path))
            if (entry.path().extension() == ".toml" && !entry.path().filename().native().starts_with('.'))
                files.push_back(entry.path());
        if (incoming && files.empty())
            problem(path.string(), "未找到 .toml 文件");
        std::ranges::sort(files);
        for (const auto &file : files)
            read(file, incoming);
    }

    // Resolve the complete overlay before publishing it. Bad drop-ins and their
    // dependents stay out of the menu without hiding unrelated or built-in apps.
    bool resolve(Recipe &r) {
        if (r.state != Recipe::pending)
            return r.state == Recipe::ready;
        r.state = Recipe::visiting;
        for (const auto &dep : r.item.deps) {
            auto base = builtin.find(dep);
            if (base != builtin.end() && base->second)
                continue;
            auto other = entries.find(dep);
            if (other != entries.end() && resolve(other->second))
                continue;
            bool cycle = other != entries.end() && other->second.state == Recipe::visiting;
            problem(r.item.id, (cycle ? "依赖成环：" : "依赖不可用：") + dep);
            r.state = Recipe::invalid;
            return false;
        }
        r.state = Recipe::ready;
        return true;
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
        std::cout << "新增 " << count << " 个软件插件，未安装软件。\n";
    }
};
} // namespace sl::plugins

export namespace sl {
struct SoftwareCatalog {
    // Option::homepage is a view. Keep local URLs alive through menu and plan copies.
    std::map<std::string, std::string> pages;
    std::vector<Item> items;

    void load(const System &s) {
        items = catalog(s);
        auto dir = plugins::directory(s);
        if (!exists_any(dir))
            return;
        plugins::Index index{s};
        for (const auto &i : items)
            index.reserve(i.id, i.category);
        index.scan(dir, false);
        for (auto &[id, r] : index.entries) {
            if (!index.resolve(r))
                continue;
            r.item.homepage = pages.emplace(id, std::move(r.homepage)).first->second;
            r.item.installed = installed(s, r.item);
            items.push_back(std::move(r.item));
        }
    }
};

int plugin_command(const System &s, std::string_view action, const Strings &args) {
    auto dir = plugins::directory(s);
    if (action == "example") {
        std::cout << plugins::example;
        return 0;
    }
    if (action == "dir") {
        std::cout << dir.string() << '\n';
        return 0;
    }
    // Validation needs names only, never execute installed programs to check recipes.
    plugins::Index index{s};
    auto data = toml::parse(asset("internal/packages/catalog.toml"));
    for (auto &row : *data["item"].as_array()) {
        auto &t = *row.as_table();
        index.reserve(field(t, "id"), field(t, "category"));
    }
    std::optional<Lock> lock;
    if (action == "add" || action == "remove")
        lock.emplace(s.state);
    index.scan(dir, false);
    if (action == "remove") {
        const auto &id = args.at(0);
        if (!index.entries.contains(id))
            throw runtime_error("没有此本地软件插件：" + id);
        for (const auto &[name, r] : index.entries)
            if (name != id && std::ranges::contains(r.item.deps, id))
                throw runtime_error(name + " 仍依赖 " + id);
        fs::remove(dir / (id + ".toml"));
        std::cout << "已移除插件 " << id << "，未卸载软件。\n";
        return 0;
    }
    for (const auto &path : args)
        index.scan(path, true);
    for (auto &[id, r] : index.entries)
        if (index.resolve(r) && action == "list")
            std::cout << id << '\t' << r.item.category << '\t' << r.item.name << '\t' << r.item.manager
                      << ' ' << r.item.pkg << '\t' << r.homepage << '\n';
    if (!index.clean)
        return 1;
    if (action == "add")
        index.publish(dir);
    else if (action == "check")
        std::cout << "校验通过：" << index.entries.size() << " 个软件插件。\n";
    else if (index.entries.empty())
        std::cout << "暂无本地软件插件：" << dir.string() << '\n';
    return 0;
}
} // namespace sl
