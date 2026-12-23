module;
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>
#include <vector>
export module starlight.lifecycle;
import starlight.core;
import starlight.packages;
import nlohmann.json;

namespace sl::life {
using json = nlohmann::json;

bool ordinary(const Item &i) {
    return i.category != "security" && !i.category.starts_with("security/");
}

std::string show(const std::string &version) { return version.empty() ? "版本未知" : version; }

// A query error is not proof that a package wasn't present before installation.
struct Package {
    bool absent = false;
    std::string version;
};
Package package(const System &s, const Item &i) {
    Strings args;
    if (s.manager == "apt")
        args = {"dpkg-query", "-W", "-f=${db:Status-Status}\t${Version}", i.pkg};
    else if (s.manager == "pacman")
        args = {"pacman", "-Q", i.pkg};
    else if (s.manager == "dnf")
        args = {"rpm", "-q", "--qf", "%{EPOCHNUM}:%{VERSION}-%{RELEASE}", i.pkg};
    else
        return {};
    std::string text;
    if (int rc = run(args, true, &text))
        return {rc == 1, {}};
    std::istringstream in(text);
    std::string label, version;
    if (s.manager != "dnf") {
        in >> label;
        if (s.manager == "apt" && (label == "config-files" || label == "not-installed"))
            return {true, {}};
        if (label != (s.manager == "apt" ? "installed" : i.pkg))
            return {};
    }
    in >> version;
    return {false, version};
}

std::string package_files(const System &s, const Item &i) {
    if (s.manager == "apt")
        return capture({"dpkg-query", "-L", i.pkg});
    if (s.manager == "dnf")
        return capture({"rpm", "-ql", i.pkg});
    return capture({"pacman", "-Qlq", i.pkg});
}

std::string package_location(const System &s, const Item &i) {
    std::istringstream lines(package_files(s, i));
    for (std::string file; getline(lines, file);) {
        std::error_code ec;
        if (file.starts_with('/') && fs::is_regular_file(fs::symlink_status(file, ec)))
            return file;
    }
    return "/";
}

// Consult the existing cache only. No network, index refresh, or executing arbitrary
// PATH binaries to determine versions during a scan.
using Versions = std::map<std::string, std::string>;
Versions candidates(const System &s, const Strings &names) {
    Versions result;
    if (names.empty() || s.manager == "仅配置")
        return result;
    Strings args{"/usr/bin/env", "LC_ALL=C"};
    if (s.manager == "apt")
        args.insert(args.end(), {"apt-cache", "policy"});
    else if (s.manager == "dnf")
        args.insert(args.end(), {"dnf", "-q", "--cacheonly", "repoquery", "--upgrades", "--latest-limit=1",
                                 "--queryformat", "%{name} %{epoch}:%{version}-%{release}"});
    else
        args.insert(args.end(), {"pacman", "-Qu"});
    args.insert(args.end(), names.begin(), names.end());
    std::string output;
    run(args, true, &output); // Some tools return nonzero for a single missing name.
    std::istringstream lines(output);
    std::string line, name;
    while (getline(lines, line)) {
        std::istringstream row(line);
        std::string version, current, arrow;
        if (s.manager == "apt") {
            if (!line.empty() && line.front() != ' ' && line.ends_with(':'))
                name = line.substr(0, line.find(':'));
            else if (row >> current >> version && current == "Candidate:" && version != "(none)")
                result[name] = version;
        } else if (s.manager == "pacman") {
            if (row >> name >> current >> arrow >> version && arrow == "->")
                result[name] = version;
        } else if (row >> name >> version)
            result[name] = version;
    }
    return result;
}

std::string pin(const Item &i) {
    if (!i.npm.empty())
        return i.npm.substr(i.npm.rfind('@') + 1);
    constexpr std::string_view marker = "/releases/download/";
    auto start = i.url.find(marker);
    if (start == i.url.npos || i.digest.empty())
        return {};
    start += marker.size();
    if (i.url[start] == 'v')
        ++start;
    return i.url.substr(start, i.url.find('/', start) - start);
}

bool newer_pin(std::string_view before, std::string_view after) {
    auto next = [](std::string_view &v, unsigned &n) {
        if (v.empty())
            return true;
        auto end = v.data() + v.size();
        auto [p, ec] = std::from_chars(v.data(), end, n);
        if (ec != std::errc{} || (p != end && *p != '.'))
            return false;
        v.remove_prefix(p - v.data() + (p != end));
        return true;
    };
    while (!before.empty() || !after.empty()) {
        unsigned a = 0, b = 0;
        if (!next(before, a) || !next(after, b))
            return false;
        if (a != b)
            return a < b;
    }
    return false;
}

fs::path command(const Item &i) {
    auto path = executable(i.binary);
    return path.empty() ? executable(i.alternative) : path;
}

std::string stamp(const fs::path &path) {
    struct stat st{};
    if (path.empty() || ::stat(path.c_str(), &st) || !S_ISREG(st.st_mode))
        return {};
    return std::to_string(st.st_dev) + ':' + std::to_string(st.st_ino) + ':' +
           std::to_string(st.st_ctim.tv_sec) + ':' + std::to_string(st.st_ctim.tv_nsec);
}

Strings commands(const Item &i) {
    if (i.binary.empty())
        return {};
    if (i.id == "yazi")
        return {i.binary, "ya"};
     if (i.id == "uv")
         return {i.binary, "uvx"};
    if (i.id == "ifda")
        return {i.binary, "ifda-service"};
    return {i.binary};
}

// The journal never supplies command arguments or paths for deletion. All names
// are re-derived from the active definition; recorded paths are comparison data.
struct Receipt {
    std::string id, origin, manager, pkg, binary, kind, source, version, location, fingerprint;
    Strings deps;
    std::map<std::string, std::string> links;

    bool local() const { return kind == "npm" || kind == "release"; }
    json encode() const {
        return {{"id", id}, {"origin", origin}, {"manager", manager}, {"pkg", pkg}, {"binary", binary},
                {"kind", kind}, {"source", source}, {"version", version}, {"location", location},
                {"fingerprint", fingerprint}, {"deps", deps}, {"links", links}};
    }
    static Receipt decode(const json &v) {
        auto text = [&](const char *key) { return v.at(key).get<std::string>(); };
        return {text("id"), text("origin"), text("manager"), text("pkg"), text("binary"), text("kind"),
                text("source"), text("version"), text("location"), text("fingerprint"), v.at("deps").get<Strings>(),
                v.at("links").get<std::map<std::string, std::string>>()};
    }
};
using Records = std::map<std::string, Receipt>;

fs::path journal(const System &s) { return s.state / "software.jsonl"; }

void writable_journal(const System &s) {
    auto path = journal(s);
    if (!exists_any(path))
        return;
    if (!fs::is_regular_file(fs::symlink_status(path)) || access(path.c_str(), W_OK))
        throw runtime_error("软件历史不是可写的普通文件：" + path.string());
    if (fs::file_size(path)) {
        std::ifstream in(path);
        in.seekg(-1, std::ios::end);
        if (in.get() != '\n')
            throw runtime_error("软件历史末行不完整，拒绝追加：" + path.string());
    }
}

// A successful event is also the new ownership record, so a failed operation
// cannot revoke the previous receipt or leave two state files out of sync.
void log(const System &s, std::string_view action, const std::string &id, const std::string &before,
         const std::string &after, const Receipt *receipt, const std::string &error = {}) {
    auto now = std::time(nullptr);
    std::tm utc{};
    char date[32];
    if (!gmtime_r(&now, &utc) || !std::strftime(date, sizeof date, "%FT%TZ", &utc))
        throw runtime_error("无法生成软件操作时间");
    json event = {{"time", date}, {"action", action}, {"id", id}, {"before", before}, {"after", after},
                  {"error", error}, {"receipt", receipt ? receipt->encode() : json(nullptr)}};
    auto line = event.dump() + '\n';
    auto path = journal(s);
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        throw runtime_error("无法打开软件历史：" + path.string());
    std::string_view remaining(line);
    while (!remaining.empty()) {
        auto n = write(fd, remaining.data(), remaining.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        remaining.remove_prefix(n);
    }
    bool failed = !remaining.empty() || fsync(fd);
    if (close(fd) || failed)
        throw runtime_error("写入软件历史失败：" + path.string());
}

Records records(const System &s, bool print) {
    Records result;
    auto path = journal(s);
    size_t count = 0;
    if (exists_any(path)) {
        if (!fs::is_regular_file(fs::symlink_status(path)))
            throw runtime_error("软件历史不是普通文件：" + path.string());
        std::ifstream in(path);
        if (!in)
            throw runtime_error("无法读取软件历史：" + path.string());
        for (std::string line; getline(in, line);) {
            ++count;
            try {
                auto e = json::parse(line);
                auto id = e.at("id").get<std::string>();
                auto why = e.at("error").get<std::string>();
                if (print) {
                    std::cout << e.at("time").get<std::string>() << '\t' << e.at("action").get<std::string>()
                              << '\t' << id << '\t' << show(e.at("before").get<std::string>()) << " → "
                              << show(e.at("after").get<std::string>())
                              << '\t' << (why.empty() ? "成功" : "失败：" + why) << '\n';
                } else if (why.empty()) {
                    if (e.at("receipt").is_null())
                        result.erase(id);
                    else
                        result[id] = Receipt::decode(e.at("receipt"));
                }
            } catch (const json::exception &e) {
                throw runtime_error("软件历史损坏：" + path.string() + ':' + std::to_string(count) + "：" + e.what());
            }
        }
        if (in.bad())
            throw runtime_error("读取软件历史失败：" + path.string());
    }
    if (print && !count)
        progress("暂无软件操作记录。");
    return result;
}

std::string link_id(const fs::path &path) {
    struct stat st{};
    if (::lstat(path.c_str(), &st) || !S_ISLNK(st.st_mode))
        return {};
    return std::to_string(st.st_dev) + ':' + std::to_string(st.st_ino) + ':' + stamp(path) + ':' +
           fs::read_symlink(path).string();
}

Receipt snapshot(const System &s, const Item &i, const std::string &kind, const std::string &version) {
    auto path = command(i);
    std::string source = kind == "npm" ? "npm " + i.npm : kind == "release" ? i.url
                         : kind == "alias" ? "已有命令链接 " + i.alias : s.manager + " " + i.pkg;
    std::string location = path.empty() ? package_location(s, i) : path.string();
    return {i.id, i.origin, s.manager, i.pkg, i.binary, kind, source, version, location, stamp(path), i.deps, {}};
}

struct Before {
    Package native;
    std::set<std::string> occupied;
    explicit Before(const System &s, const Item &i) : native(package(s, i)) {
        for (auto &name : commands(i))
            if (exists_any(s.bin / name))
                occupied.insert(name);
    }
};

Receipt installed_receipt(const System &s, const Item &i, const Before &before) {
    auto db = package(s, i);
    auto path = s.bin / i.binary;
    bool link = !i.binary.empty() && !before.occupied.contains(i.binary) && fs::is_symlink(fs::symlink_status(path));
    auto target = link ? fs::read_symlink(path) : fs::path{};
    auto relative = target.lexically_relative(s.data / "packages");
    bool local = link && !relative.empty() && relative.begin()->string().starts_with(".starlight-") &&
                 target == target.lexically_normal() && (!i.npm.empty() || !i.digest.empty());
    bool alias = link && !i.alias.empty() && target == executable(i.alias);
    bool native = before.native.absent && !db.version.empty();
    auto kind = local ? (i.npm.empty() ? "release" : "npm") : native ? "package" : alias ? "alias" : "external";
    auto r = snapshot(s, i, kind, local ? pin(i) : db.version);
    if (local || alias) {
        for (const auto &name : commands(i)) {
            auto p = s.bin / name;
            if (!before.occupied.contains(name) && fs::is_symlink(fs::symlink_status(p)) &&
                (name == i.binary || (local && overlap(s.data / "packages" / *relative.begin(), fs::read_symlink(p)))))
                r.links.emplace(name, link_id(p));
        }
    }
    if (r.kind == "external")
        progress("无法证明新增了系统包，仅记录安装结果，不接管：" + i.id);
    return r;
}
} // namespace sl::life

export namespace sl {
class InstallRecord {
    const System &system;
    const Item &item;
    std::optional<life::Before> before;

  public:
    InstallRecord(const System &s, const Item &i) : system(s), item(i) {
        if (life::ordinary(i)) {
            life::writable_journal(s);
            before.emplace(s, i);
        }
    }
    void success() {
        if (!before)
            return;
        auto r = life::installed_receipt(system, item, *before);
        life::log(system, "安装", item.id, "未安装", r.version, &r);
    }
    void failure(const std::string &why) {
        if (before)
            life::log(system, "安装", item.id, "未安装", "未安装", nullptr, why);
    }
};
} // namespace sl

namespace sl::life {
struct View {
    const Item &item;
    const Receipt *receipt;
    std::string version, next, location, owner, source, conflict;
    bool present = false;

    bool managed() const { return receipt && receipt->kind != "external" && conflict.empty() && present; }
    void print() const {
        std::cout << item.id << '\t' << (!present ? "未安装" : next.empty() ? "已安装" : "可更新") << '\t'
                  << (present ? show(version) : "—");
        if (!next.empty())
            std::cout << " → " << next;
        std::cout << '\t' << owner << '\t' << item.origin << " · " << source << '\t' << location;
        if (!conflict.empty())
            std::cout << " · 冲突：" << conflict;
        std::cout << '\n';
    }
};

std::string mismatch(const System &s, const Item &i, const Receipt &r, const std::string &native_version) {
    if (r.id != i.id || r.origin != i.origin || r.manager != s.manager || r.pkg != i.pkg || r.binary != i.binary)
        return "定义来源、平台、包名或命令已变化";
    if (r.kind == "external")
        return "没有新增安装的归属凭据";
    if (r.kind != "package" && r.kind != "alias" && !r.local())
        return "安装记录类型无效";
    if (r.kind == "package" && (r.version.empty() || native_version != r.version))
        return "系统包版本已在外部更改或无法核实";
    if (r.kind != "package" && !r.links.contains(i.binary))
        return "缺少命令链接记录";
    auto path = command(i);
    if ((!path.empty() && path != r.location) || stamp(path) != r.fingerprint)
        return "命令已被修改、移除或遮蔽：" + r.location;
    auto expected = commands(i);
    for (const auto &[name, identity] : r.links)
        if (!std::ranges::contains(expected, name) || identity.empty() || link_id(s.bin / name) != identity)
            return "链接已变化：" + name;
    return {};
}

View inspect(const System &s, const Item &i, const Receipt *r, const Versions &versions) {
    View v{i, r};
    auto path = command(i);
    v.location = path.empty() ? "—" : path.string();
    auto db = r && r->local() ? Package{} : package(s, i);
    bool system = !db.version.empty();
    if (system && !path.empty() && !r && (overlap(s.home, path) || overlap(s.bin, path))) {
        auto files = package_files(s, i);
        system = ('\n' + files + '\n').contains('\n' + path.string() + '\n');
    }
    v.present = i.installed || !path.empty() || system;
    v.source = system ? s.manager + " " + i.pkg : v.present ? "PATH" : i.hint;
    v.owner = !v.present ? "无" : system ? "系统预装/系统包（未接管）" : "用户手动安装（未接管）";
    if (system) {
        v.version = db.version;
        if (path.empty())
            v.location = r ? r->location : package_location(s, i);
        auto it = versions.find(i.pkg);
        if (it != versions.end() && it->second != db.version &&
            (s.manager != "apt" || !run({"dpkg", "--compare-versions", db.version, "lt", it->second}, true)))
            v.next = it->second;
    }
    if (r) {
        v.conflict = mismatch(s, i, *r, db.version);
        if (v.managed()) {
            v.owner = r->kind == "alias" ? "Starlight（仅链接）" : "Starlight 管理";
            v.source = r->source;
            v.location = r->location;
            if (r->local()) {
                v.version = r->version;
                auto target = pin(i);
                if (!v.version.empty() && !target.empty() && newer_pin(v.version, target))
                    v.next = target;
            } else if (r->kind == "alias")
                v.next.clear();
        }
    }
    return v;
}

void dependencies(std::string_view title, const Strings &names) {
    std::cout << "  " << title << "：";
    if (names.empty())
        std::cout << "无";
    for (const auto &name : names)
        std::cout << ' ' << name;
    std::cout << '\n';
}

Strings transaction(const System &s, const Item &i, bool remove, const std::string &next, bool preview) {
    if (s.manager == "apt") {
        Strings args{"apt-get", preview ? "-s" : "-y"};
        if (remove)
            args.insert(args.end(), {"remove", i.pkg});
        else
            args.insert(args.end(), {"install", "--only-upgrade", "--no-remove", "--no-install-recommends",
                                     i.pkg + "=" + next});
        return args;
    }
    if (s.manager == "dnf") {
        Strings args{"dnf", preview ? "--assumeno" : "-y"};
        if (preview)
            args.push_back("--cacheonly");
        if (remove)
            args.insert(args.end(), {"remove", "--noautoremove", i.pkg});
        else
            args.insert(args.end(), {"upgrade", i.pkg + "-" + next});
        return args;
    }
    if (s.manager != "pacman")
        throw runtime_error("当前平台不支持系统包事务");
    Strings args{"pacman", remove ? "-R" : "-S", "--noconfirm"};
    if (preview)
        args.insert(args.end(), {"--print", "--print-format", "%n %v"});
    args.push_back(i.pkg);
    return args;
}

// A native solver must not remove unselected reverse dependencies. Never use
// recursive removal, purge, autoremove or an implicit system-wide upgrade.
void preview_native(const System &s, const View &v, bool remove, bool print) {
    auto args = transaction(s, v.item, remove, v.next, true);
    args.insert(args.begin(), {"/usr/bin/env", "LC_ALL=C"});
    std::string text;
    int rc = run(args, true, &text);
    if (print)
        std::cout << "  系统包事务预览：\n" << text << '\n';
    if (s.manager == "dnf") {
        if ((rc && (rc != 1 || !text.contains("Transaction Summary"))) ||
            text.contains("Removing dependent packages:") || text.contains("Removing unused dependencies:") ||
            (!remove && text.contains("Removing:")))
            throw runtime_error("dnf 无法确认安全事务或将连带移除其他软件");
    } else if (rc)
        throw runtime_error(s.manager + " 事务预览失败，请检查依赖或软件源缓存");
    if (s.manager == "apt") {
        std::istringstream lines(text);
        for (std::string line; getline(lines, line);) {
            if (!line.starts_with("Remv ") && !line.starts_with("Purg "))
                continue;
            auto name = line.substr(5, line.find_first_of(" :", 5) - 5);
            if (!remove || name != v.item.pkg)
                throw runtime_error("包管理器还将移除：" + name);
        }
    }
}

void move_link(const fs::path &from, const fs::path &to, bool exchange) {
    // RENAME_EXCHANGE for staged updates, RENAME_NOREPLACE for moves to trash.
    if (syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), exchange ? 2 : 1))
        throw runtime_error("无法安全移动命令链接：" + from.string() + " → " + to.string());
}

void change(const System &s, const View &v, bool remove) {
    const auto &i = v.item;
    const auto &r = *v.receipt;
    auto action = remove ? "移除" : "更新";
    auto reason = mismatch(s, i, r, r.kind == "package" ? package(s, i).version : std::string{});
    if (!reason.empty())
        throw runtime_error(reason);
    std::optional<Temp> stage;
    Strings links;
    for (auto &[name, _] : r.links)
        links.push_back(name);
    if (r.kind == "package") {
        if (!remove && s.manager == "pacman") {
            auto versions = candidates(s, {i.pkg});
            if (!versions.contains(i.pkg) || versions.at(i.pkg) != v.next)
                throw runtime_error("pacman 更新目标已变化，请重新预览：" + i.pkg);
        }
        preview_native(s, v, remove, false);
    }
    if (!links.empty() && (remove || r.local())) {
        stage.emplace(s.bin);
        if (!remove) {
            auto staged = s;
            staged.bin = stage->path;
            if (r.kind == "npm")
                npm_install(staged, i);
            else
                release(staged, i, {}, links);
            for (auto &name : links) {
                auto p = staged.bin / name;
                if (!fs::is_symlink(fs::symlink_status(p)) || !fs::is_regular_file(p) || access(p.c_str(), X_OK))
                    throw runtime_error("新版本缺少可执行入口：" + name);
            }
        }
    }
    size_t moved = 0;
    try {
        if (stage) {
            for (auto &name : links) {
                auto from = s.bin / name, to = stage->path / name;
                move_link(from, to, !remove);
                ++moved;
                if (link_id(to) != r.links.at(name))
                    throw runtime_error("链接在确认后发生变化：" + from.string());
            }
        }
        if (r.kind == "package") {
            admin(transaction(s, i, remove, v.next, false));
            auto db = package(s, i);
            if (remove ? !db.absent : db.version != v.next)
                throw runtime_error("系统包事务结果与计划不符：" + i.pkg);
        }
        if (remove)
            log(s, action, i.id, v.version, "已移除", nullptr);
        else {
            if (r.local() && !installed(s, i))
                throw runtime_error("新版本的命令不可用：" + i.id);
            auto updated = snapshot(s, i, r.kind, v.next);
            for (auto &name : links) {
                auto identity = link_id(s.bin / name);
                if (identity.empty())
                    throw runtime_error("更新后命令链接不可用：" + name);
                updated.links.emplace(name, identity);
            }
            log(s, action, i.id, v.version, v.next, &updated);
        }
    } catch (const std::exception &e) {
        while (moved) {
            const auto &name = links[--moved];
            stage->keep = true;
            try {
                move_link(stage->path / name, s.bin / name, !remove);
            } catch (const runtime_error &error) {
                throw runtime_error(std::string(e.what()) + "；回滚失败，已保留 " + stage->path.string() + "：" + error.what());
            }
            stage->keep = false;
        }
        throw;
    }
    progress(std::string(action) + "成功：" + i.id);
}

void install_dependencies(const System &s, const std::vector<Step> &steps) {
    for (auto &step : steps) {
        auto &i = step.item;
        if (installed(s, i))
            continue;
        InstallRecord record(s, i);
        try {
            install_one(s, step);
            record.success();
        } catch (const std::exception &e) {
            record.failure(e.what());
            throw;
        }
    }
}
} // namespace sl::life

export namespace sl {
void lifecycle(const System &s, const std::vector<Item> &items, std::string_view action, const Strings &ids,
               bool dry, bool yes) {
    using namespace life;
    if (action == "history") {
        records(s, true);
        return;
    }
    const bool remove = action == "remove", update = action == "update";
    const bool mutate = remove || update;
    const bool listing = action == "installed" || action == "outdated";
    auto revision = mutate ? stamp(journal(s)) : std::string{};
    auto saved = records(s, false);
    std::map<std::string, const Item *> catalog;
    for (auto &i : items)
        if (ordinary(i))
            catalog.emplace(i.id, &i);
    Strings selected;
    auto dropped = [&](const Receipt &r) {
        std::cout << r.id << "\t定义缺失或已禁用，保留安装记录，不自动处理\t" << show(r.version)
                  << '\t' << r.origin << " · " << r.source << '\t' << r.location << '\n';
    };
    if (ids.empty()) {
        for (const auto &[id, i] : catalog)
            if ((listing && i->installed) || saved.contains(id))
                selected.push_back(id);
        if (action != "outdated")
            for (auto &[id, r] : saved)
                if (!catalog.contains(id))
                    dropped(r);
    } else {
        for (const auto &id : ids) {
            if (!catalog.contains(id)) {
                if (saved.contains(id)) {
                    dropped(saved.at(id));
                    if (!mutate)
                        return;
                }
                throw runtime_error("未知或不受管理的普通软件：" + id);
            }
            if (!std::ranges::contains(selected, id))
                selected.push_back(id);
        }
    }
    Strings packages;
    if (!remove)
        for (const auto &id : selected)
            if (!saved.contains(id) || saved.at(id).kind == "package")
                packages.push_back(catalog.at(id)->pkg);
    auto versions = candidates(s, packages);
    std::map<std::string, View> changes;
    std::vector<Step> prerequisites;
    bool any = false, blocked = false;
    for (const auto &id : selected) {
        auto &i = *catalog.at(id);
        auto r = saved.contains(id) ? &saved.at(id) : nullptr;
        auto v = inspect(s, i, r, versions);
        if (listing && (!v.present || (action == "outdated" && v.next.empty())))
            continue;
        if (update && ids.empty() && (v.next.empty() || !v.managed())) {
            if (!v.conflict.empty())
                v.print();
            continue;
        }
        v.print();
        any = true;
        if (listing)
            continue;
        if (action == "info") {
            std::cout << "  名称：" << i.name << " · " << i.category << "\n  说明：" << i.description
                      << "\n  主页：" << i.homepage << "\n  定义来源：" << i.origin << "\n  安装来源：" << v.source
                      << "\n  安装位置：" << v.location << "\n  管理归属：" << v.owner << '\n';
            if (r)
                std::cout << "  安装记录：" << show(r->version) << " · " << r->source << " · " << r->location << '\n';
            dependencies("依赖", i.deps);
            return;
        }
        auto conflict = [&](const std::string &why) {
            std::cout << "  冲突：" << why << '\n';
            blocked = true;
        };
        if (!v.managed()) {
            conflict("仅处理由 Starlight 管理且归属未变化的软件：" + id);
            continue;
        }
        if (update && v.next.empty()) {
            progress("没有可确认的更新：" + id);
            continue;
        }
        std::cout << "  " << (remove ? "移除" : "更新") << "目标：" << id << " · " << show(v.version) << " → "
                  << (remove ? "已移除" : v.next) << '\n';
        dependencies("安装时依赖（不自动移除）", r->deps);
        if (remove) {
            Strings users;
            for (const auto &other : items)
                if (other.installed && std::ranges::contains(other.deps, id))
                    users.push_back(other.id);
            for (const auto &[name, other] : saved)
                if (std::ranges::contains(other.deps, id) && !std::ranges::contains(users, name))
                    users.push_back(name);
            dependencies("受影响的反向依赖", users);
            for (const auto &name : users)
                if (!std::ranges::contains(selected, name))
                    conflict(name + " 仍依赖 " + id);
        } else {
            dependencies("更新后依赖", i.deps);
            for (const auto &name : r->deps)
                if (!std::ranges::contains(i.deps, name))
                    progress("不再依赖（保留）：" + name);
            for (const auto &name : i.deps)
                if (!std::ranges::contains(r->deps, name))
                    progress("新增依赖：" + name);
            if (!i.deps.empty()) {
                for (auto &step : plan(s, items, i.deps)) {
                    auto &dep = step.item;
                    if (!ordinary(dep)) {
                        conflict("依赖不在普通软件范围内：" + dep.id);
                        continue;
                    }
                    if (dep.installed || std::ranges::any_of(prerequisites, [&](const Step &p) { return p.item.id == dep.id; }))
                        continue;
                    progress("需安装依赖：" + dep.id + " · " + step.source);
                    if (!dep.binary.empty() && exists_any(s.bin / dep.binary))
                        conflict("依赖命令已被占用：" + dep.binary);
                    prerequisites.push_back(std::move(step));
                }
            }
        }
        for (const auto &[name, _] : r->links) {
            auto path = s.bin / name;
            std::cout << "  影响文件：" << path.string() << " → " << fs::read_symlink(path).string() << '\n';
        }
        if (r->local())
            progress("仅切换或移除上述命令链接，保留原版本数据和个人文件。");
        if (r->kind == "package") {
            if (remove) {
                auto files = package_files(s, i);
                if (files.empty())
                    conflict("无法读取系统包文件清单");
                else
                    std::cout << "  系统包文件（保留用户配置）：\n" << files << '\n';
            }
            try {
                preview_native(s, v, remove, true);
            } catch (const runtime_error &e) {
                conflict(e.what());
            }
        }
        changes.emplace(id, std::move(v));
    }
    if (!any)
        progress(action == "installed" ? "暂无已安装的软件。" : "没有可确认的更新。");
    if (dry || !mutate)
        return;
    if (blocked)
        throw runtime_error("存在冲突，未执行任何变更");
    if (changes.empty())
        return;
    // Install prerequisites first, uninstall consumers first. Include saved edges
    // so editing a plugin cannot silently discard an existing dependency.
    Strings ordered;
    std::set<std::string> visiting;
    auto visit = [&](auto &&self, const std::string &id) -> void {
        if (!changes.contains(id) || std::ranges::contains(ordered, id))
            return;
        if (!visiting.insert(id).second)
            throw runtime_error("软件依赖成环：" + id);
        auto &v = changes.at(id);
        for (auto &dep : v.item.deps)
            self(self, dep);
        if (remove)
            for (auto &dep : v.receipt->deps)
                self(self, dep);
        ordered.push_back(id);
        visiting.erase(id);
    };
    for (auto &id : selected)
        visit(visit, id);
    if (remove)
        std::ranges::reverse(ordered);
    if (!confirm(yes))
        return;
    Lock lock(s.state);
    if (stamp(journal(s)) != revision)
        throw runtime_error("确认期间软件安装记录已变化，请重新预览");
    writable_journal(s);
    install_dependencies(s, prerequisites);
    for (auto &id : ordered) {
        auto &v = changes.at(id);
        try {
            change(s, v, remove);
        } catch (const std::exception &e) {
            life::log(s, remove ? "移除" : "更新", id, v.version, v.version, nullptr, e.what());
            throw;
        }
    }
}
} // namespace sl
