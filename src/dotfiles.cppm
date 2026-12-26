module;
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>

export module starlight.dotfiles;
import starlight.core;
import starlight.locale;
import starlight.deploy;
import nlohmann.json;

namespace sl::dot {
using json = nlohmann::json;
constexpr size_t max_files = 4096, max_size = 64 * 1024 * 1024;

bool printable(std::string_view text) {
    return !std::ranges::any_of(text, [](unsigned char c) { return c < 32 || c == 127; });
}

bool object_id(std::string_view id) {
    return id.size() == 40 && id.find_first_not_of("0123456789abcdef") == id.npos;
}

void relative(const fs::path &path) {
    if (path.empty() || path.is_absolute() || !path.has_filename() || !printable(path.native()) ||
        path.native() != path.lexically_normal().native())
        throw runtime_error(tr("配置需要规范的相对路径", "Config paths must be normalized and relative"));
    for (const auto &name : path)
        if (name == ".." || name == "." || name == ".git")
            throw runtime_error(tr("禁止越界路径或 Git 元数据：",
                "Path traversal and Git metadata are not allowed: ") + path.string());
}

void parents(const fs::path &path, const System *target = nullptr) {
    fs::path part = "/";
    bool in_home = false;
    for (const auto &name : path.parent_path().relative_path()) {
        part /= name;
        auto status = fs::symlink_status(part);
        if (!fs::exists(status))
            return;
        if (!fs::is_directory(status))
            throw runtime_error(tr("拒绝穿透软链接或非目录：",
                "Refusing to follow a symlink or traverse a non-directory: ") + part.string());
        if (target && (part == target->home || part == target->config))
            in_home = true;
        if (in_home && (name == ".git" || exists_any(part / ".git")))
            throw runtime_error(tr("拒绝写入另一个 Git 工作区：",
                "Refusing to write to another Git working tree: ") + part.string());
    }
}

// The install lock is acquired only after approval. Detect edits made during
// preview, including a file appearing where a new target was proposed.
struct Stamp {
    dev_t device;
    ino_t inode;
    time_t seconds;
    long nanos;
    bool operator==(const Stamp &) const = default;
};
Stamp stamp(const fs::path &p) {
    struct stat st{};
    if (::lstat(p.c_str(), &st) == 0)
        return {st.st_dev, st.st_ino, st.st_ctim.tv_sec, st.st_ctim.tv_nsec};
    if (errno == ENOENT)
        return {};
    throw runtime_error(tr("无法检查路径：", "Cannot inspect path: ") + p.string());
}
using Reviewed = std::vector<std::pair<fs::path, Stamp>>;

// Never use a caller's Git environment, templates, filters, helpers or hooks.
// Even for local worktrees, read the index with our private repository config.
struct Git {
    fs::path dir, objects;
    explicit Git(const fs::path &root) : dir(root / "git") {
        fs::create_directory(dir);
        command({"init", "--quiet", "--bare", "--template="}, tr("初始化失败，请检查 Git",
            "initialization failed. Check your Git installation"));
    }

    std::string command(const Strings &args, const char *failure, bool network = false, int input = -1) const {
        Strings cmd{"/usr/bin/env", "-i", "PATH=/usr/bin:/bin", "LC_ALL=C", "GIT_CONFIG_NOSYSTEM=1",
                    "GIT_CONFIG_GLOBAL=/dev/null", "GIT_TERMINAL_PROMPT=0", "GIT_OPTIONAL_LOCKS=0",
                    "GIT_NO_LAZY_FETCH=1", network ? "GIT_ALLOW_PROTOCOL=https" : "GIT_ALLOW_PROTOCOL="};
        if (!objects.empty())
            cmd.push_back("GIT_OBJECT_DIRECTORY=" + objects.string());
        cmd.insert(cmd.end(), {"git", "--no-replace-objects", "-C", dir.string(), "-c", "core.hooksPath=/dev/null",
                               "-c", "core.fsmonitor=false", "-c", "http.followRedirects=false"});
        cmd.insert(cmd.end(), args.begin(), args.end());
        std::string out;
        if (run(cmd, true, &out, input))
            throw runtime_error(std::string("Git ") + failure + tr("；未更改本地配置", "; local configuration unchanged"));
        return out;
    }

    std::string batch(const Strings &args, const std::string &input, const char *failure) const {
        auto path = dir / "batch-input";
        write_file(path, input);
        std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path.c_str(), "re"), std::fclose);
        if (!file)
            throw runtime_error(tr("无法读取 Git 批处理参数", "Cannot read Git batch arguments"));
        fs::remove(path);
        return command(args, failure, false, fileno(file.get()));
    }

    std::string resolve(const std::string &ref, const fs::path &repo) const {
        auto out = command({"--git-dir=" + repo.string(), "rev-parse", "--verify", "--end-of-options",
                            ref + "^{commit}"}, tr("无法解析分支或提交", "could not resolve the branch or commit"));
        if (out.ends_with('\n'))
            out.pop_back();
        if (!object_id(out))
            throw runtime_error(tr("Git 提交编号无效或不支持该对象格式", "Invalid Git commit ID or unsupported object format"));
        return out;
    }

    std::string local(const fs::path &path, const std::string &ref) {
        bool worktree = exists_any(path / ".git");
        auto repo = worktree ? path / ".git" : path;
        if (!fs::is_directory(fs::symlink_status(repo)) || !fs::is_directory(fs::symlink_status(repo / "objects")))
            throw runtime_error(tr("需要本地独立 Git 仓库或裸仓库；可用 --offline 读取上次同步的快照",
                "Specify a standalone local Git repository or a bare repository. Use --offline for the last synced snapshot."));
        if (!worktree && command({"--git-dir=" + repo.string(), "rev-parse", "--is-bare-repository"},
                                 tr("无法检查仓库类型", "could not determine the repository type")) != "true\n")
            throw runtime_error(tr("请指定工作区目录，而不是其 .git 目录",
                "Specify the working tree directory, not its .git directory"));
        auto commit = resolve(ref, repo);
        objects = repo / "objects";
        if (worktree) {
            for (auto name : {"MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "rebase-merge", "rebase-apply", "index.lock"})
                if (exists_any(repo / name))
                    throw runtime_error(tr("本地仓库存在冲突或未完成的 Git 操作：",
                        "Local repository has conflicts or an unfinished Git operation: ") + std::string(name));
            if (!fs::is_regular_file(fs::symlink_status(repo / "index")))
                throw runtime_error(tr("无法安全读取本地 Git 索引", "Cannot safely read the local Git index"));
            fs::copy_file(repo / "index", dir / "index");
            fs::remove(dir / "HEAD");
            write_file(dir / "HEAD", (ref == "HEAD" ? commit : resolve("HEAD", repo)) + "\n");
            auto status = command({"--work-tree=" + path.string(), "status", "--porcelain=v1", "--untracked-files=all",
                                   "--ignore-submodules=all"}, tr("无法检查本地工作区",
                                       "could not inspect the local working tree"));
            if (!status.empty())
                throw runtime_error(tr("本地仓库有未提交修改、未跟踪文件或冲突，请先处理后再同步",
                    "Resolve local changes, untracked files, or conflicts before syncing"));
        }
        return commit;
    }
};

struct File {
    std::string oid;
    int mode;
    size_t size = 0;
};
struct Snapshot {
    std::string repo, branch, subdir, commit;
    std::map<std::string, File> files;

    bool remote() const { return repo.starts_with("https://"); }
    void validate(const Git &git) const {
        if (repo.empty())
            throw runtime_error(tr("首次同步请指定 --repo 本地路径或 HTTPS 地址",
                "For the first sync, specify a local path or HTTPS URL with --repo"));
        if (!printable(repo) || repo.starts_with('-'))
            throw runtime_error(tr("无效的仓库地址", "Invalid repository address"));
        if (remote()) {
            auto end = repo.find('/', 8);
            auto host = repo.substr(8, end - 8);
            if (end == repo.npos || host.empty() || host.starts_with('-') || host.starts_with('.') ||
                host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:") != host.npos ||
                repo.find_first_of(" @\\?#") != repo.npos)
                throw runtime_error(tr("需要不含凭据或参数的 HTTPS 仓库地址",
                    "Specify an HTTPS repository URL without credentials or parameters"));
        } else if (!fs::path(repo).is_absolute()) {
            throw runtime_error(tr("仅支持本地 Git 仓库或 HTTPS 地址",
                "Only local Git repositories and HTTPS URLs are supported"));
        }
        if (!branch.empty()) {
            if (branch.starts_with('-') || !printable(branch))
                throw runtime_error(tr("无效的 Git 分支", "Invalid Git branch"));
            git.command({"check-ref-format", "refs/heads/" + branch}, tr("分支名无效", "branch name is invalid"));
        }
        if (subdir != ".")
            relative(subdir);
    }

    void load(const Git &git, const fs::path &cache, Reviewed &reviewed) {
        reviewed.emplace_back(cache, stamp(cache));
        if (!exists_any(cache))
            return;
        auto manifest = cache / "source.json";
        if (!fs::is_directory(fs::symlink_status(cache)) || !fs::is_regular_file(fs::symlink_status(manifest)) ||
            fs::file_size(manifest) > max_size)
            throw runtime_error(tr("离线快照路径冲突或清单损坏", "Offline snapshot path conflict or corrupt manifest"));
        reviewed.emplace_back(manifest, stamp(manifest));
        auto data = json::parse(read_file(manifest));
        repo = data.at("repo").get<std::string>();
        branch = data.at("branch").get<std::string>();
        subdir = data.at("subdir").get<std::string>();
        commit = data.at("commit").get<std::string>();
        validate(git);
        const auto &list = data.at("files");
        if (!object_id(commit) || !list.is_object() || list.empty() || list.size() > max_files)
            throw runtime_error(tr("离线快照清单无效", "Invalid offline snapshot manifest"));
        std::string paths, hashes;
        size_t total = 0;
        for (auto it = list.begin(); it != list.end(); ++it) {
            const auto &name = it.key();
            relative(name);
            auto path = cache / "files" / name;
            parents(path);
            File f{it.value().at("oid").get<std::string>(), it.value().at("mode").get<int>()};
            auto st = fs::symlink_status(path);
            if (!object_id(f.oid) || !fs::is_regular_file(st) || (f.mode != 0600 && f.mode != 0700) ||
                int(st.permissions()) != f.mode || !printable(path.native()))
                throw runtime_error(tr("离线快照文件缺失或已修改：", "Offline snapshot file missing or modified: ") + name);
            auto size = fs::file_size(path);
            if (size > max_size - total)
                throw runtime_error(tr("离线快照文件过大：", "Offline snapshot file too large: ") + name);
            total += size;
            paths += path.string() + "\n";
            hashes += f.oid + "\n";
            files.emplace(name, std::move(f));
        }
        size_t count = 0;
        for (const auto &e : fs::recursive_directory_iterator(cache)) {
            if (e.path() != manifest)
                reviewed.emplace_back(e.path(), stamp(e.path()));
            if (fs::is_directory(e.symlink_status()))
                continue;
            if (!fs::is_regular_file(e.symlink_status()) || ++count > files.size() + 1)
                throw runtime_error(tr("离线快照中有未跟踪文件或链接，拒绝覆盖",
                    "Refusing to overwrite an offline snapshot containing untracked files or links"));
        }
        if (git.batch({"hash-object", "--no-filters", "--stdin-paths"}, paths, tr("校验离线快照失败", "could not verify the offline snapshot")) != hashes)
            throw runtime_error(tr("离线快照有未提交修改或损坏，拒绝覆盖",
                "Refusing to overwrite a modified or corrupt offline snapshot"));
    }

    // Extract only committed regular blobs, without running checkout filters,
    // following links, or letting repository names become Git pathspecs.
    void fetch(Git &git, const fs::path &cache) {
        auto ref = branch.empty() ? "HEAD" : "refs/heads/" + branch;
        if (remote()) {
            git.command({"fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--depth=1", "--", repo, ref},
                        tr("获取远端分支失败，可用 --offline 读取上次同步的快照",
                            "could not fetch the remote branch. Use --offline for the last synced snapshot"), true);
            commit = git.resolve("FETCH_HEAD", git.dir);
        } else {
            repo = fs::canonical(repo).string();
            if (!printable(repo))
                throw runtime_error(tr("本地仓库路径含控制字符", "Local repository path contains control characters"));
            commit = git.local(repo, ref);
        }
        auto tree = commit + (subdir == "." ? "" : ":" + subdir);
        auto listing = git.command({"ls-tree", "-r", "-z", "-l", tree}, tr("无法读取配置子目录",
            "could not read the config subdirectory"));
        size_t total = 0;
        for (size_t pos = 0; pos < listing.size();) {
            auto end = listing.find('\0', pos), tab = listing.find('\t', pos);
            if (end == listing.npos || tab >= end)
                throw runtime_error(tr("Git 文件列表不完整", "Incomplete Git file list"));
            std::string name = listing.substr(tab + 1, end - tab - 1);
            relative(name);
            std::istringstream row(listing.substr(pos, tab - pos));
            std::string mode, type, oid;
            size_t size;
            if (!(row >> mode >> type >> oid >> size) || type != "blob" || !object_id(oid) ||
                (mode != "100644" && mode != "100755"))
                throw runtime_error(tr("配置只允许普通文件，不支持软链接或子模块：",
                    "Only regular files are allowed. Symlinks and submodules are not supported: ") + name);
            if (files.size() >= max_files || size > max_size - total)
                throw runtime_error(tr("配置超过 4096 个文件或 64 MiB，请用 --subdir 缩小范围",
                    "Configuration exceeds 4096 files or 64 MiB. Use --subdir to narrow the selection."));
            total += size;
            if (!files.emplace(std::move(name), File{std::move(oid), mode == "100755" ? 0700 : 0600, size}).second)
                throw runtime_error(tr("配置路径重复", "Duplicate config path"));
            pos = end + 1;
        }
        if (files.empty())
            throw runtime_error(tr("配置子目录为空", "Config subdirectory is empty"));
        std::string input;
        input.reserve(files.size() * 41);
        for (const auto &[name, f] : files)
            input.append(f.oid).push_back('\n');
        auto contents = git.batch({"cat-file", "--batch"}, input, tr("读取配置内容失败", "could not read config contents"));
        std::string_view remaining(contents);
        fs::create_directory(cache);
        fs::permissions(cache, fs::perms::owner_all);
        json list = json::object();
        for (const auto &[name, f] : files) {
            const auto size = f.size;
            auto header = f.oid + " blob " + std::to_string(size) + "\n";
            if (!remaining.starts_with(header) || remaining.size() <= header.size() + size ||
                remaining[header.size() + size] != '\n')
                throw runtime_error(tr("Git 配置内容不完整：", "Incomplete config contents from Git: ") + name);
            write_file(cache / "files" / name, remaining.substr(header.size(), size), f.mode);
            remaining.remove_prefix(header.size() + size + 1);
            list[name] = {{"oid", f.oid}, {"mode", f.mode}};
        }
        json data{{"repo", repo}, {"branch", branch}, {"subdir", subdir}, {"commit", commit}, {"files", std::move(list)}};
        write_file(cache / "source.json", data.dump(2));
    }
};

fs::path target(const System &s, const std::string &name) {
    auto path = name.starts_with(".config/") ? s.config / name.substr(8) : s.home / name;
    if (overlap(path, s.state) || overlap(path, s.data) || overlap(path, s.config / "git") ||
        overlap(path, s.home / ".gitconfig") || overlap(path, s.home / ".git-credentials") ||
        path == s.config || name == ".config")
        throw runtime_error(tr("拒绝接管管理目录或 Git 配置：",
            "Refusing to take over a managed directory or Git configuration: ") + path.string());
    parents(path, &s);
    return path;
}

bool matches(const fs::path &source, const fs::path &dest, fs::file_status st, const File &file) {
    return fs::is_regular_file(st) && int(st.permissions()) == file.mode && deploy_detail::same_file(source, dest);
}
} // namespace sl::dot

export namespace sl {
int dotfiles_sync(const System &s, const std::string &repo, const std::string &branch,
                  const std::string &subdir, bool offline, bool dry, bool yes) {
    using namespace dot;
    Temp stage(fs::temp_directory_path());
    Git git(stage.path);
    auto cache = s.data / "dotfiles";
    parents(cache);
    Snapshot old;
    Reviewed reviewed;
    try {
        old.load(git, cache, reviewed);
    } catch (const nlohmann::json::exception &) {
        throw runtime_error(tr("离线快照清单损坏，拒绝覆盖：",
            "Refusing to overwrite a corrupt offline snapshot manifest: ") + cache.string());
    }
    auto location = repo;
    if (!location.empty() && !location.starts_with("https://")) {
        if (location.starts_with('-') || location.contains(':'))
            throw runtime_error(tr("仅支持本地 Git 仓库或 HTTPS 地址",
                "Only local Git repositories and HTTPS URLs are supported"));
        location = fs::absolute(location).lexically_normal().string();
    }
    bool reuse = location.empty() || location == old.repo;
    Snapshot incoming{location.empty() ? old.repo : location, branch.empty() && reuse ? old.branch : branch,
                      subdir.empty() ? (reuse && !old.subdir.empty() ? old.subdir : ".") : subdir, {}, {}};
    incoming.validate(git);
    bool cached = offline && reuse && incoming.branch == old.branch && incoming.subdir == old.subdir;
    if (offline && !cached && (incoming.remote() || repo.empty()))
        throw runtime_error(tr("没有匹配该仓库、分支和子目录的离线快照",
            "No offline snapshot matches this repository, branch, and subdirectory"));
    auto root = cached ? cache : stage.path / "snapshot";
    if (!cached)
        incoming.fetch(git, root);
    const auto &next = cached ? old : incoming;
    if (!next.remote() && (overlap(cache, next.repo) || overlap(s.state, next.repo)))
        throw runtime_error(tr("仓库与管理目录重叠", "Repository overlaps a managed directory"));
    std::cout << "Dotfiles · " << (cached ? tr("离线快照", "Offline snapshot") :
        tr("仓库", "Repository")) << " " << next.repo << " · "
              << (next.branch.empty() ? "HEAD" : next.branch) << " · " << next.subdir << '\n'
              << tr("  本地 ", "  Local ") << (old.commit.empty() ? tr("首次导入", "first import") : old.commit) << tr(" → 远端 ", " → Remote ") << next.commit << '\n';
    std::vector<Entry> changes;
    std::set<fs::path> targets;
    bool conflict = false;
    for (const auto &[name, f] : next.files) {
        auto dest = target(s, name), source = root / "files" / name;
        auto [it, inserted] = targets.insert(dest);
        if (!inserted || (it != targets.begin() && overlap(*std::prev(it), dest)) ||
            (std::next(it) != targets.end() && overlap(*std::next(it), dest)))
            throw runtime_error(tr("配置目标冲突：", "Conflicting config targets: ") + dest.string());
        if (!next.remote() && overlap(dest, next.repo))
            throw runtime_error(tr("目标与仓库重叠：", "Target overlaps the repository: ") + dest.string());
        reviewed.emplace_back(dest, stamp(dest));
        auto st = fs::symlink_status(dest);
        if (matches(source, dest, st, f))
            continue;
        auto previous = old.files.find(name);
        if (!fs::exists(st)) {
            std::cout << tr("  + 新增 ", "  + Add ") << dest << '\n';
        } else if ((!fs::is_regular_file(st) && !fs::is_symlink(st)) ||
                   (previous != old.files.end() && !matches(cache / "files" / name, dest, st, previous->second))) {
            std::cout << tr("  ! 本地修改或类型冲突，保留 ", "  ! Local changes or type conflict. Keep ") << dest << '\n';
            conflict = true;
            continue;
        } else {
            std::cout << (previous == old.files.end() ? tr("  ! 本地已有，备份后替换 ",
                "  ! Already exists locally. Back up and replace ") : tr("  ~ 远端修改，备份后更新 ",
                "  ~ Changed remotely. Back up and update "))
                      << dest << '\n';
        }
        changes.push_back({source, dest});
    }
    for (const auto &[name, f] : old.files)
        if (!next.files.contains(name))
            std::cout << tr("  - 远端已移除，保留本地 ", "  - Removed remotely. Keep local copy of ") << name << '\n';
    if (conflict)
        throw runtime_error(tr("存在本地修改或冲突，请先手动处理；未写入任何配置",
            "Resolve local changes or conflicts manually first. No configuration was written."));
    if (!cached && (old.commit != next.commit || old.repo != next.repo || old.branch != next.branch ||
                    old.subdir != next.subdir)) {
        std::cout << tr("  · 更新离线快照 ", "  · Update offline snapshot ") << cache << '\n';
        changes.push_back({root, cache});
    }
    if (changes.empty()) {
        progress(tr("已是最新，无需同步。", "Already up to date. No sync needed."));
        return 0;
    }
    if (dry || (!yes && !interactive())) {
        progress(tr("仅预览，确认后使用 --yes 同步。", "Preview only. Once reviewed, use --yes to sync."));
        return 0;
    }
    if (!confirm(yes))
        return 0;
    parents(s.state / "backups");
    Lock lock(s.state);
    for (const auto &[path, before] : reviewed) {
        parents(path, targets.contains(path) ? &s : nullptr);
        if (stamp(path) != before)
            throw runtime_error(tr("预览后文件发生变化，请重新同步：",
                "File changed after preview. Sync again: ") + path.string());
    }
    auto id = apply(s, changes, "copy");
    if (!id.empty())
        progress(tr("同步完成，备份：", "Sync complete. Backup: ") + id + tr("；可用 restore ", ". Run restore ") + id + tr(" 恢复。", " to restore."));
    return 0;
}
} // namespace sl
