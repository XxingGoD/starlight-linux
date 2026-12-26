module;
#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>
export module starlight.env_lock;
import starlight.core;
import starlight.locale;
import starlight.inventory;
import starlight.lifecycle;
import starlight.packages;
import starlight.plugins;
import starlight.presets;
import tomlplusplus;

namespace sl::migration {
// Hash the original template bytes, not an expansion containing this machine's HOME.
// Length framing also separates adjacent files and fields containing delimiters.
class Digest {
    int fd = memfd_create("starlight-lock", MFD_CLOEXEC);
    void put(std::string_view bytes) {
        while (!bytes.empty()) {
            auto n = ::write(fd, bytes.data(), bytes.size());
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                throw runtime_error(tr("无法准备锁文件校验数据", "Cannot prepare lockfile verification data"));
            bytes.remove_prefix(n);
        }
    }
public:
    Digest() = default;
    Digest(const Digest &) = delete;
    ~Digest() { if (fd >= 0) ::close(fd); }
    void add(std::string_view data) {
        put(std::to_string(data.size()));
        put(":");
        put(data);
    }
    std::string finish() {
        std::string result;
        if (lseek(fd, 0, SEEK_SET) < 0 || run({"/usr/bin/sha256sum"}, true, &result, fd) || result.size() < 64)
            throw runtime_error(tr("锁文件需要 /usr/bin/sha256sum，无法校验",
                "Cannot verify the lockfile. A working /usr/bin/sha256sum is required."));
        return result.substr(0, 64);
    }
};

std::string resource_hash(const Resource &r) {
    Digest hash;
    hash.add(r.id);
    hash.add(r.path);
    hash.add(std::to_string(int(r.location)));
    for (auto &dep : r.deps)
        hash.add(dep);
    const auto prefix = r.path + '/', tmpl = r.path + ".tmpl";
    for (auto [path, bytes] : all_assets()) {
        if (path == r.path || path == tmpl || path.starts_with(prefix)) {
            hash.add(path);
            hash.add(bytes);
        }
    }
    return hash.finish();
}

std::string definition_hash(const Item &i) {
    Digest hash;
    for (const auto *field : {&i.id, &i.origin, &i.manager, &i.pkg, &i.binary, &i.alias, &i.alternative,
                             &i.npm, &i.url, &i.digest, &i.source_url, &i.source_digest, &i.verify, &i.category})
        hash.add(*field);
    hash.add(i.upstream ? "upstream" : "native");
    hash.add(i.raw ? "raw" : "archive");
    for (const auto &dep : i.deps)
        hash.add(dep);
    return hash.finish();
}

// Only consult local metadata. Never refresh the package database while planning.
std::string candidate(const System &s, const Item &i) {
    Strings args{"/usr/bin/env", "-i", "LC_ALL=C", "HOME=/nonexistent", "PATH=/usr/bin"};
    std::string key;
    if (s.manager == "pacman") {
        args.insert(args.end(), {"/usr/bin/pacman", "-Si", "--", i.pkg});
        key = "Version";
    } else if (s.manager == "apt") {
        args.insert(args.end(), {"/usr/bin/apt-cache", "-o", "Dir::Cache::pkgcache=", "-o",
                                 "Dir::Cache::srcpkgcache=", "policy", i.pkg});
        key = "Candidate";
    } else if (s.manager == "dnf") {
        args.insert(args.end(), {"/usr/bin/dnf", "-q", "--cacheonly", "repoquery", "--available",
                                 "--latest-limit=1", "--queryformat", "Version: %{epoch}:%{version}-%{release}", i.pkg});
        key = "Version";
    } else {
        return {};
    }
    std::istringstream in(capture(args));
    for (std::string line; getline(in, line);) {
        auto sep = line.find(':');
        if (sep == line.npos)
            continue;
        std::istringstream left(line.substr(0, sep)), right(line.substr(sep + 1));
        std::string name, value;
        if (left >> name && name == key && right >> value && value != "(none)")
            return value;
    }
    return {};
}

struct Resolution {
    std::string kind, number;
};

Resolution resolve(const System &s, const Item &i, const std::map<std::string, std::string> &native,
                   const std::map<std::string, std::string> &local, const std::string &requested,
                   bool installed_only) {
    const auto path = executable(i.binary);
    auto managed = local.find(i.id);
    if (managed != local.end()) {
        if (managed->second.empty() || managed->second != life::pin(i))
            throw runtime_error(tr("已安装的发行版与软件定义不符：",
                "Installed release does not match the software definition: ") + i.id);
        return {i.npm.empty() ? "release" : "npm", managed->second};
    }
    if (auto it = native.find(i.pkg); it != native.end()) {
        if (!path.empty()) {
            std::error_code ec;
            if (!fs::equivalent(path, fs::path("/usr/bin") / i.binary, ec) &&
                !fs::equivalent(path, fs::path("/usr/sbin") / i.binary, ec))
                throw runtime_error(tr("命令遮蔽系统包，无法证明版本：",
                    "Another command shadows the system package. Cannot verify the version: ") + i.id);
        }
        return {"native", it->second};
    }
    if (!path.empty() || !executable(i.alternative).empty() || !executable(i.alias).empty())
        throw runtime_error(tr("无法核实外部命令的版本，拒绝锁定：",
            "Cannot lock an external command with an unverified version: ") + i.id);
    if (installed_only)
        throw runtime_error(tr("安装后未找到锁定的软件：", "Locked software not found after installation: ") + i.id);
    if ((requested.empty() && !i.upstream && i.npm.empty()) || requested == "native") {
        auto number = candidate(s, i);
        if (!number.empty())
            return {"native", std::move(number)};
        if (requested == "native")
            throw runtime_error(tr("软件源缓存无法满足锁定的系统包：",
                "Repository cache cannot supply the locked system package: ") + i.id);
    }
    auto number = life::pin(i);
    if (!number.empty() && (!i.npm.empty() || !i.digest.empty()))
        return {i.npm.empty() ? "release" : "npm", std::move(number)};
    throw runtime_error(tr("无法解析软件版本，未生成不完整的锁：",
        "Cannot resolve the software version. No incomplete lockfile was created: ") + i.id);
}
} // namespace sl::migration

export namespace sl::migration {
// Recompute every field on the destination. An input lock may constrain the
// source, but never supplies commands, package names, URLs or install arguments.
toml::table environment_lock(const System &s, const SoftwareCatalog &catalog, const PlanInput &input,
                             const std::vector<Step> &steps, const std::map<std::string, std::string> &native,
                             const std::string &manifest, const toml::table *expected = nullptr,
                             bool installed_only = false) {
    toml::table lock;
    lock.insert("spec", 1);
    Digest hash;
    hash.add(manifest);
    lock.insert("manifest_sha256", hash.finish());
    lock.insert("config_version", std::string(sl::version));
    toml::table configs, scripts, packages;
    for (bool script : {false, true})
        for (const auto &id : script ? input.scripts : input.configs)
            (script ? scripts : configs).insert(id, resource_hash(resource(id, script)));
    lock.insert("configs", std::move(configs));
    lock.insert("scripts", std::move(scripts));
    if (!steps.empty()) {
        lock.insert("arch", s.arch);
        lock.insert("distro", s.distro);
        Digest index;
        index.add(asset("internal/packages/catalog.toml"));
        index.add(asset("internal/packages/releases.toml"));
        lock.insert("index_sha256", index.finish());
        auto local = life::local_versions(s, catalog.items);
        for (const auto &step : steps) {
            const auto &i = step.item;
            auto wanted = expected ? (*expected)["packages"][i.id]["source"].value_or(std::string{}) : std::string{};
            auto resolved = resolve(s, i, native, local, wanted, installed_only);
            constexpr std::string_view version_chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_+~:";
            if (resolved.number.find_first_not_of(version_chars) != std::string::npos)
                throw runtime_error(tr("软件版本格式不可移植：", "Software version format is not portable: ") + i.id);
            toml::table record;
            record.insert("source", resolved.kind);
            record.insert("version", resolved.number);
            record.insert("index", i.origin);
            auto it = catalog.versions.find(i.id);
            const auto index_version = it == catalog.versions.end() ? std::string(sl::version) : it->second;
            if (index_version != "未声明" && index_version.find_first_not_of(version_chars) != std::string::npos)
                throw runtime_error(tr("索引版本不可移植：", "Index version is not portable: ") + i.id);
            record.insert("index_version", index_version);
            record.insert("definition_sha256", definition_hash(i));
            if (resolved.kind == "release")
                record.insert("digest", i.digest);
            if (expected) {
                auto old = (*expected)["packages"][i.id].as_table();
                if (!old)
                    throw runtime_error(tr("锁文件缺少软件记录：", "Missing software record in lockfile: ") + i.id);
                for (const auto &[key, value] : record) {
                    const auto &actual = value.as_string()->get();
                    if ((*old)[key.str()].value<std::string_view>() != actual)
                        throw runtime_error(tr("锁文件校验失败：", "Lockfile verification failed: ") + i.id + tr(" 的 ", ": ") + std::string(key.str()) +
                                            tr(" 不匹配，本机解析为 ", " mismatch. Local value: ") + actual);
                }
                if (old->size() != record.size())
                    throw runtime_error(tr("锁文件含未知软件字段：", "Unknown software field in lockfile: ") + i.id);
            }
            packages.insert(i.id, std::move(record));
        }
    }
    lock.insert("packages", std::move(packages));
    if (expected && *expected != lock)
        throw runtime_error(tr("锁文件校验失败：清单、平台、索引或配置版本不匹配，拒绝切换版本",
            "Lockfile verification failed: manifest, platform, index, or config version mismatch. Refusing to switch versions."));
    return lock;
}

void install_locked(const System &s, const std::vector<Step> &steps, const toml::table &lock) {
    for (const auto &step : steps) {
        const auto &i = step.item;
        if (i.installed)
            continue;
        const auto &record = *lock["packages"][i.id].as_table();
        auto kind = field(record, "source"), number = field(record, "version");
        progress(tr("锁定安装：", "Installing locked version: ") + i.id + " " + number);
        InstallRecord receipt(s, i);
        try {
            if (kind == "native") {
                auto current = inventory_versions(s);
                if (!current.contains(i.pkg)) {
                    native(s, {i.pkg + (s.manager == "dnf" ? "-" : "=") + number});
                    current = inventory_versions(s);
                }
                if (!current.contains(i.pkg) || current.at(i.pkg) != number)
                    throw runtime_error(tr("安装后版本不符：", "Version mismatch after installation: ") + i.id + tr(" 要求 ", " requires ") + number);
            } else if (kind == "npm") {
                npm_install(s, i);
            } else {
                release(s, i);
            }
            receipt.success();
        } catch (const std::exception &e) {
            receipt.failure(e.what());
            throw;
        }
    }
}
} // namespace sl::migration
