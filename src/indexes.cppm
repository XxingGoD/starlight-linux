module;
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
export module starlight.indexes;
import starlight.core;
import starlight.locale;
import starlight.packages;
import tomlplusplus;
import nlohmann.json;

export namespace sl::plugins {
void token(std::string_view key, std::string_view value, bool lowercase = false) {
    constexpr std::string_view letters = "abcdefghijklmnopqrstuvwxyz0123456789";
    constexpr std::string_view upper = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    auto alnum = [&](char c) { return letters.contains(c) || (!lowercase && upper.contains(c)); };
    if (value.empty() || value.size() > 128 || !alnum(value.front()) || value.ends_with('-') ||
        !std::ranges::all_of(value, [&](char c) { return alnum(c) || std::string_view("-._+").contains(c); }))
        throw runtime_error(tr("无效的名称：", "Invalid name: ") + std::string(key));
}

void single_line(std::string_view key, std::string_view value) {
    if (value.find_first_not_of(' ') == value.npos ||
        std::ranges::any_of(value, [](unsigned char c) { return c < 32 || c == 127; }))
        throw runtime_error(tr("需要非空单行字符串：", "Expected a nonempty single-line string: ") + std::string(key));
}

void https(std::string_view key, std::string_view url) {
    single_line(key, url);
    if (!url.starts_with("https://") || url.contains(' ') || url.contains('\\'))
        throw runtime_error(std::string(key) + tr(" 需要 HTTPS 地址", " requires an HTTPS URL"));
    url.remove_prefix(8);
    auto host = url.substr(0, url.find_first_of("/?#"));
    if (!host.contains('.') || host.starts_with('.') || host.ends_with('.') || host.contains("..") ||
        host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != host.npos)
        throw runtime_error(std::string(key) + tr(" 需要有效域名", " requires a valid domain name"));
}

void check_spec(const toml::table &t) {
    if (!t["spec"].is_integer() || t["spec"].value_or(0) != 1)
        throw runtime_error(tr("规范版本缺失或不兼容：仅支持整数 spec = 1",
            "Missing or incompatible specification version: only integer spec = 1 is supported"));
}

std::string regular(const fs::path &file, size_t limit) {
    if (!fs::is_regular_file(fs::symlink_status(file)) || fs::file_size(file) > limit)
        throw runtime_error(tr("需要不超过 ", "Expected a regular file no larger than ") + std::to_string(limit / 1024) +
            tr(" KiB 的普通文件，不能使用软链接：", " KiB, not a symlink: ") + file.string());
    return read_file(file);
}

struct Source {
    std::string name, location, digest;
    int priority;
    bool remote;
    std::string body;
    std::int64_t version = 0;
};

struct Sources {
    std::string config;
    std::vector<Source> entries;

    static fs::path path(const System &s) { return s.config / "starlight/indexes.toml"; }
    static fs::path snapshot(const System &s) { return s.state / "indexes.json"; }
    static constexpr size_t max_source = 4 * 1024 * 1024;

    void parse() {
        auto t = toml::parse(config);
        check_spec(t);
        auto rows = t["source"].as_array();
        if (t.size() != 2 || !rows || rows->size() > 32)
            throw runtime_error(tr("索引配置仅支持 spec 和 source 数组（最多 32 个来源）",
                "Index configuration accepts only spec and a source array (up to 32 sources)"));
        std::set<std::string> names;
        for (const auto &row : *rows) {
            const auto *table = row.as_table();
            if (!table)
                throw runtime_error(tr("需要 [[source]] 来源表", "Expected a [[source]] table"));
            const auto &r = *table;
            for (const auto &[key, value] : r) {
                auto k = key.str();
                if (k != "name" && k != "path" && k != "url" && k != "sha256" && k != "priority")
                    throw runtime_error(tr("未知来源字段：", "Unknown source field: ") + std::string(k));
                if (k != "priority" && !value.is_string())
                    throw runtime_error(tr("来源字段需要字符串：", "Expected a string for source field: ") + std::string(k));
            }
            bool remote = r.contains("url");
            Source src{field(r, "name"), field(r, remote ? "url" : "path"), field(r, "sha256"),
                       r["priority"].value_or(-1), remote};
            token("source.name", src.name, true);
            if (!names.insert(src.name).second)
                throw runtime_error(tr("来源名称重复：", "Duplicate source name: ") + src.name);
            if (!r["priority"].is_integer() || src.priority < 0 || src.priority > 9999)
                throw runtime_error(src.name +
                    tr("：priority 需要 0～9999 的整数", ": priority must be an integer from 0 to 9999"));
            if (remote == r.contains("path"))
                throw runtime_error(src.name + tr("：path 和 url 必须二选一", ": specify exactly one of path and url"));
            if (remote)
                https("url", src.location);
            else {
                single_line("path", src.location);
                if (!fs::path(src.location).is_absolute())
                    throw runtime_error(src.name + tr("：path 需要绝对路径", ": path must be absolute"));
            }
            if ((remote || r.contains("sha256")) &&
                (src.digest.size() != 64 || src.digest.find_first_not_of("0123456789abcdef") != src.digest.npos))
                throw runtime_error(src.name +
                    tr("：需要可信的 64 位小写十六进制 sha256", ": provide a trusted sha256 digest of 64 lowercase hexadecimal digits"));
            entries.push_back(std::move(src));
        }
        std::ranges::stable_sort(entries, [](const auto &a, const auto &b) { return a.priority > b.priority; });
    }

    void configured(const System &s) {
        config = regular(path(s), 65536);
        parse();
    }

    const Source *find(const std::string &name) const {
        auto it = std::ranges::find(entries, name, &Source::name);
        return it == entries.end() ? nullptr : &*it;
    }

    // Only an explicit update touches external files or the network. The active
    // bundle contains its own configuration and every original source byte.
    void active(const System &s) {
        auto file = snapshot(s);
        if (!exists_any(file))
            return;
        try {
            auto bundle = nlohmann::json::parse(regular(file, 64 * 1024 * 1024));
            bundle.at("config").get_to(config);
            parse();
            for (auto &src : entries)
                src.body = std::move(bundle.at("sources").at(src.name).get_ref<std::string &>());
        } catch (const nlohmann::json::exception &e) {
            throw runtime_error(tr("索引快照损坏：", "Corrupt index snapshot: ") + std::string(e.what()));
        }
    }

    void fetch() {
        size_t total = 0;
        for (auto &src : entries) {
            if (src.remote) {
                if (run({"curl", "-q", "--fail", "--silent", "--show-error", "--globoff", "--proto", "=https",
                         "--max-filesize", std::to_string(max_source), "--connect-timeout", "5", "--max-time", "30",
                         "--", src.location}, false, &src.body))
                    throw runtime_error(src.name + tr("：下载失败，保留原索引", ": download failed; keeping the current index"));
            } else
                src.body = regular(src.location, max_source);
            total += src.body.size();
            if (src.body.size() > max_source || total > 8 * 1024 * 1024)
                throw runtime_error(src.name +
                    tr("：索引过大（单个最多 4 MiB，合计最多 8 MiB）", ": index too large (4 MiB per index, 8 MiB total)"));
            if (!src.digest.empty()) {
                // Check exactly the bytes that will be parsed and persisted, not a mutable input path.
                Temp stage(fs::temp_directory_path());
                auto file = stage.path / "source.toml";
                write_file(file, src.body);
                if (!capture({"sha256sum", "--", file}).starts_with(src.digest + " "))
                    throw runtime_error(src.name +
                        tr("：SHA256 校验失败，检查摘要和 sha256sum", ": SHA256 verification failed; check the digest and sha256sum"));
            }
        }
    }

    void publish(const System &s) {
        nlohmann::json bundle;
        bundle["config"] = std::move(config);
        for (auto &src : entries)
            bundle["sources"][src.name] = std::move(src.body);
        Temp stage(s.state);
        auto file = stage.path / "indexes.json";
        write_file(file, bundle.dump());
        // A reader observes the complete old or new set, even if killed during a write.
        fs::rename(file, snapshot(s));
    }
};
} // namespace sl::plugins
