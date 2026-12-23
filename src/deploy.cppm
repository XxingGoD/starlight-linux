module;
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

export module starlight.deploy;
import starlight.core;
import nlohmann.json;

namespace sl::deploy_detail {
using json = nlohmann::json;
using std::runtime_error;
using Paths = std::vector<fs::path>;
constexpr auto active = "manifest.json";
constexpr auto permissions = fs::perms::owner_all | fs::perms::group_all | fs::perms::others_all;

bool valid_path(const fs::path &path) {
    const auto &text = path.native();
    if (!path.is_absolute() || !path.has_filename() || text.contains('\0') ||
        text != path.lexically_normal().native())
        return false;
    // A manifest must be able to round-trip the exact bytes of each path.
    if (std::ranges::any_of(text, [](unsigned char c) { return c >= 128; })) {
        try {
            (void)json(text).dump();
        } catch (const json::type_error &) {
            return false;
        }
    }
    return true;
}

void make_dir(const fs::path &path) {
    if (::mkdir(path.c_str(), 0700) != 0)
        throw fs::filesystem_error("创建目录失败", path, {errno, std::generic_category()});
}

// Inspect each component without following links. With no journal, only probe.
bool directory(const fs::path &path, Paths *created = nullptr) {
    fs::path part = "/";
    for (const auto &name : path.relative_path()) {
        part /= name;
        auto status = fs::symlink_status(part);
        if (!fs::exists(status)) {
            if (!created)
                return false;
            make_dir(part);
            created->push_back(part);
        } else if (!fs::is_directory(status)) {
            throw runtime_error("路径不是目录或含有符号链接：" + part.string());
        }
    }
    return true;
}

fs::path backup_root(const System &sys) {
    if (!valid_path(sys.state))
        throw runtime_error("状态目录无效：" + sys.state.string());
    return sys.state / "backups";
}

struct Record {
    fs::path target, original;
};

template <class T> void check_targets(const System &sys, const std::vector<T> &entries) {
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto &target = entries[i].target;
        if (!valid_path(target) || overlap(sys.state, target))
            throw runtime_error("目标路径无效或与状态目录重叠：" + target.string());
        for (size_t j = 0; j < i; ++j)
            if (overlap(entries[j].target, target))
                throw runtime_error("部署目标重叠：" + entries[j].target.string() + " 和 " +
                                    target.string());
        directory(target.parent_path());
    }
}

std::string new_id() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto seconds_part = floor<seconds>(now);
    const auto timestamp = system_clock::to_time_t(seconds_part);
    std::tm utc{};
    char text[27];
    if (!::gmtime_r(&timestamp, &utc) || !std::strftime(text, sizeof text, "%Y%m%dT%H%M%S", &utc))
        throw runtime_error("无法生成备份时间");
    std::snprintf(text + 15, sizeof text - 15, ".%09dZ",
                  int(duration_cast<nanoseconds>(now - seconds_part).count()));
    return text;
}

bool valid_id(std::string_view id) {
    using namespace std::chrono;
    if (id.size() != 26 || id[8] != 'T' || id[15] != '.' || id[25] != 'Z')
        return false;
    for (size_t i = 0; i < id.size(); ++i)
        if (i != 8 && i != 15 && i != 25 && (id[i] < '0' || id[i] > '9'))
            return false;
    auto pair = [&](size_t i) { return 10 * (id[i] - '0') + id[i + 1] - '0'; };
    auto date = year(100 * pair(0) + pair(2)) / pair(4) / pair(6);
    return date.ok() && pair(9) < 24 && pair(11) < 60 && pair(13) < 60;
}

bool same_file(const fs::path &a, const fs::path &b) {
    if (fs::file_size(a) != fs::file_size(b))
        return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    if (!x || !y)
        throw runtime_error("无法打开配置文件：" + (!x ? a : b).string());
    char left[32768], right[32768];
    do {
        x.read(left, sizeof left);
        y.read(right, sizeof right);
        if (x.bad() || y.bad())
            throw runtime_error("比较配置文件失败：" + a.string() + " 和 " + b.string());
        if (x.gcount() != y.gcount() || std::memcmp(left, right, x.gcount()))
            return false;
    } while (!x.eof());
    return y.eof();
}

bool same_tree(const fs::path &a, const fs::path &b, fs::file_status x, fs::file_status y) {
    if (x.type() != y.type() || (x.permissions() & permissions) != (y.permissions() & permissions))
        return false;
    if (fs::is_symlink(x))
        return fs::read_symlink(a).native() == fs::read_symlink(b).native();
    if (fs::is_regular_file(x))
        return same_file(a, b);
    if (!fs::is_directory(x))
        return false;
    size_t count = 0;
    for (const auto &child : fs::directory_iterator(a)) {
        auto other = b / child.path().filename();
        if (!same_tree(child.path(), other, child.symlink_status(), fs::symlink_status(other)))
            return false;
        ++count;
    }
    return std::distance(fs::directory_iterator(b), fs::directory_iterator{}) ==
           static_cast<std::ptrdiff_t>(count);
}

void copy_tree(const fs::path &from, const fs::path &to) {
    auto status = fs::symlink_status(from);
    if (fs::is_symlink(status)) {
        fs::copy_symlink(from, to);
        return;
    }
    if (fs::is_directory(status)) {
        make_dir(to);
        for (const auto &child : fs::directory_iterator(from))
            copy_tree(child.path(), to / child.path().filename());
    } else if (fs::is_regular_file(status)) {
        fs::copy_file(from, to);
    } else {
        throw runtime_error("无法复制特殊文件：" + from.string());
    }
    fs::permissions(to, status.permissions() & permissions);
}

bool matches(const System &sys, const Entry &e, bool link) {
    auto source = fs::symlink_status(e.source);
    if (!fs::is_regular_file(source) && !fs::is_directory(source))
        throw runtime_error("源必须是普通文件或目录：" + e.source.string());
    auto dest = fs::symlink_status(e.target);
    if (!link)
        return same_tree(e.source, e.target, source, dest);
    if (!fs::is_symlink(dest))
        return false;
    auto old = fs::read_symlink(e.target);
    if (!old.is_absolute())
        return old.native() == e.source.lexically_relative(e.target.parent_path()).native();
    if (old.native() == e.source.native())
        return true;
    // Compare only private renderings. Never dereference an arbitrary destination link.
    if (sys.data.empty() || !e.source.native().starts_with(sys.data.native() + "/") ||
        !old.native().starts_with(sys.data.native() + "/") || !valid_path(old))
        return false;
    try {
        if (fs::canonical(old).native() != old.native())
            return false;
        return same_tree(e.source, old, source, fs::symlink_status(old));
    } catch (const runtime_error &) {
        return false;
    }
}

// Address both parents by descriptor for the rename, and never overwrite an
// object that appeared after validation (including when undoing a move).
struct Parent {
    int fd;
    explicit Parent(const fs::path &path) {
        if (!directory(path))
            throw runtime_error("目录不存在：" + path.string());
        fd = ::open(path.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0)
            throw fs::filesystem_error("打开目录失败", path, {errno, std::generic_category()});
    }
    Parent(const Parent &) = delete;
    ~Parent() { ::close(fd); }
};

void move_exclusive(const fs::path &from, const fs::path &to) {
    Parent src(from.parent_path()), dst(to.parent_path());
    constexpr unsigned no_replace = 1; // Linux RENAME_NOREPLACE, also on musl
    if (::syscall(SYS_renameat2, src.fd, from.filename().c_str(), dst.fd, to.filename().c_str(),
                  no_replace) != 0) {
        const auto ec = std::error_code(errno, std::generic_category());
        throw fs::filesystem_error(ec.value() == EEXIST ? "拒绝覆盖已存在的路径" : "移动配置失败", from,
                                   to, ec);
    }
}

struct Transaction {
    fs::path dir;
    std::vector<std::pair<fs::path, fs::path>> moves;
    Paths parents, stages;

    explicit Transaction(fs::path path) : dir(std::move(path)) {}

    void move(const fs::path &from, const fs::path &to) {
        moves.emplace_back(from, to);
        try {
            move_exclusive(from, to);
        } catch (...) {
            moves.pop_back();
            throw;
        }
    }

    void clean_stages() const {
        for (const auto &stage : stages) {
            std::error_code ignored;
            fs::remove_all(stage, ignored);
        }
    }

    [[noreturn]] void rollback(const std::exception &cause, bool installing) const {
        std::string message = cause.what();
        for (auto it = moves.rbegin(); it != moves.rend(); ++it) {
            try {
                move_exclusive(it->second, it->first);
            } catch (const std::exception &error) {
                message += "\n回滚失败，备份目录 " + dir.string() + "：" + error.what();
            }
        }
        clean_stages();
        for (auto it = parents.rbegin(); it != parents.rend(); ++it)
            if (::rmdir(it->c_str()) != 0)
                message += "\n无法移除新建目录：" + it->string();
        if (installing)
            ::rmdir(dir.c_str()); // Preserve nonempty backups on failure.
        throw runtime_error(message);
    }

    std::pair<fs::path, fs::path> locations(const fs::path &target, const std::string &kind,
                                            size_t i) const {
        auto name = kind + "-" + std::to_string(i);
        return {dir / name,
                target.parent_path() / (".starlight-linux-" + dir.filename().string() + "-" + name)};
    }

    fs::path stash(const fs::path &target, const std::string &kind, size_t i) {
        auto status = fs::symlink_status(target);
        if (!fs::exists(status))
            return {};
        if (!fs::is_directory(status) && !fs::is_regular_file(status) && !fs::is_symlink(status))
            throw runtime_error("拒绝替换特殊文件：" + target.string());
        auto [path, local] = locations(target, kind, i);
        try {
            move(target, path);
        } catch (const fs::filesystem_error &e) {
            if (e.code() != std::errc::cross_device_link)
                throw;
            move(target, local);
            return local;
        }
        return path;
    }

    void install(const std::vector<Entry> &entries, bool link) {
        // Finish all copies on their destination filesystems before moving any original.
        stages.reserve(entries.size());
        for (const auto &e : entries) {
            auto parent = e.target.parent_path();
            directory(parent, &parents);
            auto temp = (parent / ".starlight-linux-XXXXXX").string();
            if (!::mkdtemp(temp.data()))
                throw fs::filesystem_error("创建暂存目录失败", parent, {errno, std::generic_category()});
            auto next = stages.emplace_back(std::move(temp)) / "next";
            if (link)
                fs::create_symlink(e.source, next);
            else
                copy_tree(e.source, next);
        }
        auto records = json::array();
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto &target = entries[i].target;
            auto original = stash(target, "original", i);
            json record{{"target", target.native()}};
            if (!original.empty())
                record["original"] = original.native();
            records.push_back(std::move(record));
            move(stages[i] / "next", target);
        }
        auto pending = dir / "pending.json";
        write_file(pending, records.dump(2));
        move_exclusive(pending, dir / active);
        clean_stages();
    }

    void restore(const std::vector<Record> &records) {
        for (size_t i = 0; i < records.size(); ++i) {
            const auto &r = records[i];
            if (r.original.empty())
                continue;
            auto [path, local] = locations(r.target, "original", i);
            if (r.original.native() != path.native() && r.original.native() != local.native())
                throw runtime_error("备份清单中的原件路径无效：" + r.original.string());
            if (!exists_any(r.original))
                throw runtime_error("备份原件不存在：" + r.original.string());
        }
        for (size_t i = 0; i < records.size(); ++i) {
            const auto &r = records[i];
            stash(r.target, "displaced", i);
            if (!r.original.empty()) {
                directory(r.target.parent_path(), &parents);
                move(r.original, r.target);
            }
        }
        move_exclusive(dir / active, dir / "restored.json");
    }
};

std::vector<Record> read_manifest(const fs::path &path) {
    if (!fs::is_regular_file(fs::symlink_status(path)))
        throw runtime_error("备份清单不是普通文件：" + path.string());
    std::vector<Record> records;
    try {
        auto data = json::parse(read_file(path));
        if (!data.is_array() || data.empty())
            throw runtime_error("备份清单为空或格式无效");
        records.reserve(data.size());
        for (const auto &record : data)
            records.push_back(
                {record.at("target").get<std::string>(), record.value("original", std::string{})});
    } catch (const json::exception &e) {
        throw runtime_error(std::string("备份清单无效：") + e.what());
    }
    return records;
}
} // namespace sl::deploy_detail

export namespace sl {
std::string apply(const System &sys, const std::vector<Entry> &entries, const std::string &mode) {
    using namespace deploy_detail;
    if (mode != "link" && mode != "copy")
        throw runtime_error("部署模式必须是 link 或 copy：" + mode);
    const auto root = backup_root(sys);
    check_targets(sys, entries);
    std::vector<Entry> changes;
    for (const auto &e : entries) {
        if (!valid_path(e.source))
            throw runtime_error("源路径无效：" + e.source.string());
        Entry resolved{fs::canonical(e.source), e.target};
        if (resolved.source == "/" || overlap(resolved.source, root))
            throw runtime_error("源路径与备份目录重叠：" + resolved.source.string());
        for (const auto &t : entries)
            if (overlap(t.target, e.source) || overlap(t.target, resolved.source))
                throw runtime_error("源与目标重叠：" + e.source.string() + " 和 " + t.target.string());
        if (!matches(sys, resolved, mode == "link"))
            changes.push_back(std::move(resolved));
    }
    Paths created;
    directory(root, &created);
    if (changes.empty())
        return {};
    auto id = new_id();
    Transaction tx(root / id);
    make_dir(tx.dir);
    try {
        tx.install(changes, mode == "link");
    } catch (const std::exception &e) {
        tx.rollback(e, true);
    }
    return id;
}

Strings backups(const System &sys) {
    using namespace deploy_detail;
    auto root = backup_root(sys);
    Strings ids;
    if (!directory(root))
        return ids;
    for (const auto &item : fs::directory_iterator(root)) {
        auto id = item.path().filename().string();
        if (valid_id(id) && fs::is_directory(item.symlink_status()) &&
            fs::is_regular_file(fs::symlink_status(item.path() / active)))
            ids.push_back(std::move(id));
    }
    std::sort(ids.rbegin(), ids.rend());
    return ids;
}

void restore(const System &sys, const std::string &id) {
    using namespace deploy_detail;
    auto root = backup_root(sys);
    if (id == "latest") {
        auto ids = backups(sys);
        if (ids.empty())
            throw runtime_error("没有可恢复的备份");
        return restore(sys, ids.front());
    }
    if (!valid_id(id))
        throw runtime_error("备份 ID 无效：" + id);
    Transaction tx(root / id);
    if (!directory(tx.dir))
        throw runtime_error("备份目录不存在：" + tx.dir.string());
    auto records = read_manifest(tx.dir / active);
    check_targets(sys, records);
    try {
        tx.restore(records);
    } catch (const std::exception &e) {
        tx.rollback(e, false);
    }
}
} // namespace sl
