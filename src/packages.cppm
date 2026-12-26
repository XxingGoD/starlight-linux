module;
#include <algorithm>
#include <cstdio>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>
export module starlight.packages;
import starlight.core;
import starlight.locale;
import starlight.transfers;
import tomlplusplus;

export namespace sl {
struct Item : Option {
    std::string binary, alias, pkg, url, digest, verify = "--version";
    std::string source_url, source_digest;
    Strings deps;
    std::string manager, alternative, npm;
    std::string origin = "内置";
    bool upstream = false, raw = false;
};
struct Step {
    Item item;
    std::string source;
    bool upstream;
};
std::string field(const toml::table &t, std::string_view key, std::string fallback = {}) {
    return t[key].value<std::string>().value_or(fallback);
}
Strings strings(const toml::table &t, std::string_view key) {
    Strings out;
    if (!t.contains(key))
        return out;
    auto a = t[key].as_array();
    if (!a)
        throw runtime_error(std::string(key) + tr(" 需要数组", " must be an array"));
    for (auto &v : *a) {
        auto s = v.value<std::string>();
        if (!s || s->empty())
            throw runtime_error(std::string(key) + tr(" 包含空值或非字符串", " contains an empty or non-string value"));
        out.push_back(*s);
    }
    return out;
}
 std::string shell_quote(const std::string &value) {
     std::string out = "'";
     for (char c : value) {
         if (c == '\'')
             out += "'\\''";
         else
             out += c;
     }
     return out + "'";
 }
std::string json_escape(const std::string &value) {
    std::string out;
    for (char c : value) {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    return out;
}
std::string ida_install_dir() {
    const std::string home = env("HOME");
    if (home.empty())
        return {};
    fs::path dir = env("IDAUSR");
    if (dir.empty())
        dir = fs::path(home) / ".idapro";
    std::error_code ec;
    auto config = dir / "ida-config.json";
    if (!fs::is_regular_file(config, ec))
        return {};
    std::string text;
    try {
        text = read_file(config);
    } catch (...) {
        return {};
    }
    auto key = text.find("\"ida-install-dir\"");
    if (key == std::string::npos)
        return {};
    auto colon = text.find(':', key);
    if (colon == std::string::npos)
        return {};
    auto quote = text.find('"', colon);
    if (quote == std::string::npos)
        return {};
    auto end = text.find('"', quote + 1);
    if (end == std::string::npos)
        return {};
    return text.substr(quote + 1, end - quote - 1);
}
bool has_ida_binary(const fs::path &dir) {
    for (const char *name : {"ida", "idat", "ida64", "idat64"}) {
        std::error_code ec;
        auto path = dir / name;
        if (fs::is_regular_file(path, ec) && access(path.c_str(), X_OK) == 0)
            return true;
    }
    return false;
}
bool ida_installed() {
    if (!executable("ida").empty() || !executable("idat").empty())
        return true;
    auto dir = ida_install_dir();
    if (!dir.empty() && has_ida_binary(dir))
        return true;
    const std::string home = env("HOME");
    if (home.empty())
        return false;
    auto root = fs::path(home) / "CtfTools";
    std::error_code ec;
    if (has_ida_binary(root / "IDA9.5"))
        return true;
    if (!fs::is_directory(root, ec))
        return false;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename().string().starts_with("IDA") &&
            has_ida_binary(it->path()))
            return true;
    }
    return false;
}
bool pwncli_works(const fs::path &p) {
    return !p.empty() && access(p.c_str(), X_OK) == 0 && fs::is_regular_file(p) &&
           !run({p.string(), "--version"}, true);
}
fs::path pwncli_local(const System &s) {
    for (const char *rel : {"CtfTools/.venv/bin/pwncli", "CtfTools/PwnVenv/bin/pwncli"}) {
        auto candidate = s.home / rel;
        if (pwncli_works(candidate))
            return candidate;
    }
    return {};
}
fs::path pwncli_existing(const System &s, const Item &i) {
    auto found = executable(i.binary);
    if (!found.empty() && pwncli_works(found))
        return found;
    return pwncli_local(s);
}
bool installed(const System &s, const Item &i) {
    if (i.id == "ida")
        return ida_installed();
    if (i.id == "pwncli") {
        auto found = executable(i.binary);
        return !found.empty() && pwncli_works(found);
    }
    if (i.binary.empty()) {
        if (i.manager == "apt")
            return capture({"dpkg-query", "-W", "-f=${db:Status-Status}", i.pkg}) == "installed";
        if (i.manager == "dnf")
            return !run({"rpm", "-q", i.pkg}, true);
        return i.manager == "pacman" && !run({"pacman", "-Q", i.pkg}, true);
    }
    auto p = executable(i.binary);
    if (p.empty()) {
        if (i.id == "docker-compose" && !executable("docker").empty())
            return !run({"docker", "compose", "version"}, true);
        return !executable(i.alternative).empty();
    }
    // Several distros ship an unrelated C preprocessor named mcpp.
    if (i.id == "mcpp")
        return capture({p, "--version"}).starts_with("mcpp ");
    if (i.id != "neovim")
        return true;
    int major = 0, minor = 0;
    // Newer Neovim creates $XDG_STATE_HOME/nvim/logs even for --version.
    auto v = capture({"/usr/bin/env", "NVIM_LOG_FILE=/dev/null", p, "--version"});
    return sscanf(v.c_str(), "NVIM v%d.%d", &major, &minor) == 2 && (major > 0 || minor >= 12);
}
std::string_view project_page(std::string_view id) {
    // Options borrow their URL from this table, not from the transient package catalog.
    static const auto pages = toml::parse(asset("internal/packages/homepages.toml"));
    return pages[id].value<std::string_view>().value();
}
std::vector<Item> catalog(const System &s, bool probe = true) {
    auto data = toml::parse(asset("internal/packages/catalog.toml"));
    auto pins = toml::parse(asset("internal/packages/releases.toml"));
    std::vector<Item> items;
    for (auto &row : *data["item"].as_array()) {
        auto &t = *row.as_table();
        Item i;
        i.id = field(t, "id");
        i.homepage = project_page(i.id);
        i.name = field(t, "name");
        i.description = field(t, "description");
        i.category = field(t, "category");
        i.manager = s.manager;
        auto variant = [&](const std::string &key, std::string fallback) {
            if (s.arch == "arm64" && t.contains("arm64_" + key))
                return field(t, "arm64_" + key);
            return field(t, key, std::move(fallback));
        };
        i.binary = variant("binary", i.id);
        i.alias = field(t, "alias");
        i.alternative = field(t, "alternative");
        i.verify = field(t, "verify", "--version");
        i.pkg = variant("package", i.id);
        if (s.manager == "apt")
            i.pkg = variant("apt", std::move(i.pkg));
        i.pkg = variant(s.distro, std::move(i.pkg));
        i.deps = strings(t, "deps");
        i.installed = probe && installed(s, i);
        auto pin = pins[i.id].as_table();
        if (pin && pin->contains("npm")) {
            i.npm = field(*pin, "npm");
            i.hint = "npm · " + i.npm;
        } else if (pin && pin->contains("url")) {
            i.url = field(*pin, "url");
            i.digest = field(*pin, "digest");
            i.upstream = (*pin)["upstream"].value_or(false);
            i.raw = (*pin)["raw"].value_or(false);
        } else if (pin) {
            i.digest = field(*pin, s.arch);
            i.upstream = (*pin)["upstream"].value_or(false);
            i.raw = (*pin)["raw"].value_or(false);
            i.url = "https://github.com/" + field(*pin, "path");
            auto replace = [&](std::string key, std::string value) {
                if (auto pos = i.url.find(key); pos != std::string::npos)
                    i.url.replace(pos, key.size(), value);
            };
            replace("{arch}", s.arch == "arm64" ? "aarch64" : "x86_64");
            replace("{machine}", s.arch == "arm64" ? "arm64" : "x86_64");
            replace("{mixed}", s.arch == "arm64" ? "aarch64" : "amd64");
            replace("{goarch}", s.arch);
            replace("{x64}", s.arch == "arm64" ? "arm64" : "x64");
            i.source_url = field(*pin, "source_path");
            if (!i.source_url.empty())
                i.source_url = "https://github.com/" + i.source_url;
            i.source_digest = field(*pin, "source_digest");
        }
        if (i.npm.empty()) {
            const std::string digest = i.digest.size() == 128 ? "SHA512" : "SHA256";
            i.hint = i.upstream ? "GitHub (" + digest + ")" : s.manager + " " + i.pkg +
                     (i.digest.empty() ? "" : " / GitHub (" + digest + ")");
        }
        if (i.id == "ida")
            i.hint = "hexrays.su Torrent · IDA 9.5";
        if (i.id == "burpsuite")
            i.hint = "本地 CtfTools/BurpSuitePro";
        if (i.id == "pwncli")
            i.hint = "PyPI · pwncli 1.6 (SHA256)";
        if (i.id == "ifda")
            i.hint = "GitHub (SHA256) · 源码构建 · Python/Go/C++ · moria";
        if (i.category.contains('/') && !i.binary.empty() && i.binary != i.id)
            i.hint += tr(" · 命令 ", " · command ") + i.binary;
        for (auto &dep : i.deps)
            i.hint += " · " + dep;
        items.push_back(std::move(i));
    }
    return items;
}
std::vector<Step> plan(const System &s, const std::vector<Item> &all, const Strings &ids) {
    std::vector<Step> out;
    std::map<std::string, const Item *> by;
    for (auto &i : all)
        if (i.id.empty() || !by.emplace(i.id, &i).second)
            throw runtime_error(tr("软件 ID 重复或为空", "Duplicate or empty software ID"));
    std::map<std::string, int> state;
    auto visit = [&](auto &&visit, const std::string &id) -> void {
        if (!by.contains(id))
            throw runtime_error(tr("未知软件：", "Unknown software: ") + id);
        if (state[id] == 1)
            throw runtime_error(tr("软件依赖成环：", "Dependency cycle: ") + id);
        if (state[id] == 2)
            return;
        state[id] = 1;
        auto &i = *by.at(id);
        if (!i.installed)
            for (auto &dep : i.deps)
                visit(visit, dep);
        bool upstream = i.upstream || (!i.digest.empty() && i.id == "neovim" &&
                        (s.manager == "apt" || !executable(i.binary).empty()));
        std::string source = "已安装";
        if (!i.installed) {
            if (i.id == "ida")
                source = "hexrays.su (Torrent)";
            else if (i.id == "burpsuite")
                source = "本地 CtfTools/BurpSuitePro";
            else if (i.id == "pwncli")
                source = pwncli_local(s).empty() ? "PyPI (SHA256)" : "复用已有 pwncli";
            else if (i.id == "ifda")
                source = "GitHub (SHA256) · 源码构建";
            else if (s.manager == "仅配置")
                throw runtime_error(tr("当前发行版不支持安装：", "Installation is not supported on this distribution: ") + id);
            else if (upstream && i.digest.empty())
                throw runtime_error(i.name + tr(" 暂不支持架构：", " is unavailable for architecture: ") + s.arch);
            else if (!executable(i.alias).empty())
                source = "链接 " + i.alias + " → " + i.binary;
            else if (!i.npm.empty())
                source = "npm · " + i.npm + "（用户目录）";
            else {
                const std::string digest = i.digest.size() == 128 ? "SHA512" : "SHA256";
                if (upstream)
                    source = "GitHub (" + digest + ")";
                else
                    source = s.manager + " " + i.pkg +
                             (i.digest.empty() ? "" : " / GitHub (" + digest + ")");
            }
        }
        out.push_back({i, source, upstream});
        state[id] = 2;
    };
    for (auto &id : ids)
        visit(visit, id);
    return out;
}
} // namespace sl
export namespace sl {
void admin(Strings args) {
    if (geteuid() != 0) {
        if (env("STARLIGHT_BACKGROUND") == "1")
            args.insert(args.begin(), {"sudo", "-n", "--"});
        else
            args.insert(args.begin(), {"sudo", "--"});
    }
    // The child inherits the mask. Deliver terminal interrupts to the parent
    // only after the package database transaction has returned.
    sigset_t blocked, previous;
    sigemptyset(&blocked);
    for (int signal : {SIGINT, SIGQUIT, SIGHUP, SIGTERM})
        sigaddset(&blocked, signal);
    if (sigprocmask(SIG_BLOCK, &blocked, &previous))
        throw runtime_error(tr("无法保护系统软件事务", "Cannot protect system package transaction"));
    try {
        checked(args);
    } catch (...) {
        sigprocmask(SIG_SETMASK, &previous, nullptr);
        throw;
    }
    sigprocmask(SIG_SETMASK, &previous, nullptr);
}
void native(const System &s, const Strings &names) {
    if (names.empty())
        return;
    Strings cmd = s.manager == "apt"   ? Strings{"apt-get", "install", "-y", "--no-install-recommends"}
                  : s.manager == "dnf" ? Strings{"dnf", "install", "-y"}
                                       : Strings{"pacman", "-S", "--needed", "--noconfirm"};
    cmd.insert(cmd.end(), names.begin(), names.end());
    progress(s.manager + tr(" · 安装 ", " · Installing ") + std::to_string(names.size()) + tr(" 项", " package(s)"));
    admin(cmd);
}
bool available(const System &s, const Item &i) {
    if (s.manager == "apt") {
        auto v = capture({"env", "LC_ALL=C", "apt-cache", "policy", i.pkg});
        return v.contains("Candidate: ") && !v.contains("Candidate: (none)");
    }
    if (s.manager == "dnf")
        return !run({"dnf", "-q", "list", "--available", i.pkg}, true);
    return !run({"pacman", "-Si", i.pkg}, true);
}
} // namespace sl
namespace sl {
void publish(const System &s, const Item &i, Temp &stage, const std::vector<Entry> &links) {
    fs::create_directories(s.bin);
    size_t count = 0;
    try {
        for (auto &e : links) {
            if (exists_any(e.target))
                throw runtime_error(tr("拒绝覆盖：", "Refusing to overwrite: ") + e.target.string());
            fs::create_symlink(e.source, e.target);
            ++count;
        }
        if (!installed(s, i))
            throw runtime_error(tr("安装后未找到可用命令：", "No usable command after installation: ") + i.id);
    } catch (...) {
        while (count)
            fs::remove(links[--count].target);
        throw;
    }
    stage.keep = true;
}
export void npm_install(const System &s, const Item &i) {
    Temp stage(s.data / "packages");
    progress("npm · " + i.npm);
    checked({"npm", "install", "--global", "--prefix", stage.path, "--no-audit", "--no-fund",
             "--engine-strict", "--include=optional", "--ignore-scripts", "--registry=https://registry.npmjs.org/",
             "--", i.npm});
    // The pinned Claude wrapper needs its native executable linked, not npm lifecycle scripts.
    if (i.id == "claude")
        checked({"node", stage.path / "lib/node_modules/@anthropic-ai/claude-code/install.cjs"});
    publish(s, i, stage, {{stage.path / "bin" / i.binary, s.bin / i.binary}});
}
void pwncli_install(const System &s, const Item &i) {
    auto target = s.bin / i.binary;
    auto status = fs::symlink_status(target);
    bool present = fs::exists(status);
    bool dangling = fs::is_symlink(status) && !fs::exists(target);
    auto existing = pwncli_existing(s, i);
    if (!existing.empty()) {
        if (dangling) {
            fs::remove(target);
            progress("移除失效链接：" + target.string());
            present = false;
        }
        if (present) {
            std::error_code ec;
            if (fs::equivalent(existing, target, ec) && !ec) {
                if (!installed(s, i))
                    throw runtime_error("pwncli 不可用：" + target.string());
                return;
            }
            throw runtime_error(tr("拒绝覆盖：", "Refusing to overwrite: ") + target.string());
        }
        fs::create_directories(target.parent_path());
        fs::create_symlink(existing, target);
        if (!installed(s, i)) {
            fs::remove(target);
            throw runtime_error("复用 pwncli 后仍不可用：" + existing.string());
        }
        progress("复用已有 pwncli：" + existing.string());
        return;
    }
    if (dangling) {
        fs::remove(target);
        progress("移除失效链接：" + target.string());
        present = false;
    }
    if (present)
        throw runtime_error(tr("拒绝覆盖：", "Refusing to overwrite: ") + target.string());
    if (i.url.empty() || i.digest.size() != 64)
        throw runtime_error("pwncli 缺少 wheel 下载配置");
    Strings tools;
    for (const char *name : {"curl", "sha256sum", "python3"}) {
        if (executable(name).empty())
            tools.push_back(std::string(name) == "sha256sum" ? "coreutils" : name);
    }
    native(s, tools);
    Temp stage(s.data / "packages");
    auto file = stage.path / "pwncli-1.6-py3-none-any.whl";
    progress("下载 pwncli · PyPI");
    checked({"curl", "-q", color() ? "-fL#" : "-fsSL", "--proto", "=https", "--proto-redir", "=https",
             "--connect-timeout", "15", "--max-time", "3600", "--max-filesize", "4294967296", "--retry",
             "2", "-o", file, i.url});
    auto hash = capture({"sha256sum", "--", file});
    if (!hash.starts_with(i.digest + " "))
        throw runtime_error("pwncli SHA256 校验失败");
    progress("SHA256 校验通过 · pwncli");
    auto venv = stage.path / "venv";
    checked({"python3", "-m", "venv", venv.string()});
    auto python = venv / "bin" / "python";
    checked({python.string(), "-m", "pip", "install", "--no-input", "--disable-pip-version-check",
             "--progress-bar", "off", file.string()});
    auto entry = venv / "bin" / "pwncli";
    if (!fs::exists(entry) || run({entry, "--version"}, true))
        throw runtime_error("pwncli 安装后不可用");
    publish(s, i, stage, {{entry, s.bin / i.binary}});
}
export void release(const System &s, const Item &i, const fs::path &download = {}, Strings commands = {}) {
    if (i.id == "pwncli") {
        pwncli_install(s, i);
        return;
    }
    bool zip = i.url.ends_with(".zip");
    if (i.digest.size() != 64 && i.digest.size() != 128)
        throw runtime_error(tr("发行包摘要长度无效：", "Invalid release digest length: ") + i.id);
    const bool sha512 = i.digest.size() == 128;
    const std::string sum = sha512 ? "sha512sum" : "sha256sum";
    Strings tools;
    auto require = [&](const std::string &name) {
        if (executable(name).empty())
            tools.push_back(name == "sha256sum" || name == "sha512sum" ? "coreutils" : name);
    };
    require("curl");
    require(sum);
    if (!i.raw) {
        require(zip ? "unzip" : "tar");
        if (!zip)
            require("gzip");
    }
    if (i.id == "satty")
        tools.push_back(s.manager == "apt" ? "libadwaita-1-0" : "libadwaita");
    if (s.manager == "apt" && !fs::exists("/etc/ssl/certs/ca-certificates.crt") &&
        env("SSL_CERT_FILE").empty())
        tools.push_back("ca-certificates");
    native(s, tools);
    Temp stage(s.data / "packages");
    auto file = stage.path / "download", root = stage.path / "tree";
    fs::create_directory(root);
    if (download.empty()) {
        fetch_release({i.id, i.url, i.digest, file});
    } else {
        // Prefetched releases are already verified and live on this filesystem.
        fs::rename(download, file);
    }
    if (i.raw) {
        fs::permissions(file, fs::perms::owner_all);
        fs::rename(file, root / i.binary);
    } else {
        if (zip)
            checked({"unzip", "-q", file, "-d", root});
        else
            checked({"tar", "--no-same-owner", "--no-same-permissions", "-xzf", file, "-C", root});
        fs::remove(file);
    }
    if (i.id == "srk-toolbox") {
        fs::path page;
        for (auto &entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file() && entry.path().extension() == ".html" &&
                entry.path().filename().string().starts_with("SRK_Toolbox_")) {
                page = entry.path();
                break;
            }
        if (page.empty())
            throw runtime_error("SRK Toolbox 缺少 HTML 入口");
        write_file(root / "srk-toolbox",
                   "#!/bin/sh\nexec xdg-open " + shell_quote(page.string()) + " \"$@\"\n", 0700);
    } else if (i.id == "antsword") {
        if (i.source_url.empty() || i.source_digest.size() != 64)
            throw runtime_error("antSword 缺少源码下载配置");
        auto source_zip = stage.path / "source.zip";
        checked({"curl", "-q", color() ? "-fL#" : "-fsSL", "--proto", "=https", "--proto-redir",
                 "=https", "--connect-timeout", "15", "--max-time", "3600", "--max-filesize",
                 "4294967296", "--retry", "2", "-o", source_zip, i.source_url});
        auto source_hash = capture({"sha256sum", "--", source_zip});
        if (!source_hash.starts_with(i.source_digest + " "))
            throw runtime_error("antSword 源码 SHA256 校验失败");
        auto source_root = root / "antsword-source";
        fs::create_directory(source_root);
        checked({"unzip", "-q", source_zip, "-d", source_root});
        fs::remove(source_zip);
        fs::path workdir, loader;
        for (auto &entry : fs::recursive_directory_iterator(source_root))
            if (entry.is_regular_file() && entry.path().filename() == "package.json" &&
                fs::is_regular_file(entry.path().parent_path() / "app.js")) {
                workdir = entry.path().parent_path();
                break;
            }
        for (auto &entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file() && entry.path().filename() == "AntSword") {
                loader = entry.path();
                break;
            }
        if (workdir.empty() || loader.empty())
            throw runtime_error("antSword 加载器或源码不完整");
        auto resources = loader.parent_path() / "resources";
        if (!fs::is_directory(resources))
            throw runtime_error("antSword 缺少 resources 目录");
        auto settings = resources / ".antSword.json";
        if (exists_any(settings))
            fs::remove(settings);
        write_file(settings, "{\"workdir\":\"" + json_escape(workdir.string()) + "\"}\n", 0600);
        write_file(root / "antsword",
                   "#!/bin/sh\nexec " + shell_quote(loader.string()) + " \"$@\"\n", 0700);
     } else if (i.id == "libc-tool") {
         fs::path source;
         for (auto &entry : fs::recursive_directory_iterator(root))
             if (entry.is_regular_file() && entry.path().filename() == "install.sh" &&
                 fs::is_regular_file(entry.path().parent_path() / "pyproject.toml")) {
                 source = entry.path().parent_path();
                 break;
             }
         if (source.empty())
             throw runtime_error("libc_tool 源码缺少 install.sh");
         auto prefix = stage.path / "prefix";
         auto venv = stage.path / "venv";
         progress("安装 libc_tool · Python 虚拟环境");
         checked({"bash", (source / "install.sh").string(), "--skip-system-deps", "--without-db",
                  "--without-core", "--no-zstd", "--venv", venv.string(), "--prefix", prefix.string()});
         auto entry_bin = prefix / "bin" / "libc-tool";
         if (!fs::exists(entry_bin))
             throw runtime_error("libc_tool 安装后缺少入口");
         auto launcher = "#!/bin/sh\nexec " +
                         shell_quote((venv / "bin" / "libc-tool").string()) + " \"$@\"\n";
         write_file(root / "libc-tool", launcher, 0700);
         write_file(root / "libc_tool", launcher, 0700);
     } else if (i.id == "ifda") {
         if (i.source_url.empty() || i.source_digest.size() != 64)
             throw runtime_error("IFDA 缺少 moria 源码下载配置");
         fs::path source;
         for (auto &entry : fs::recursive_directory_iterator(root)) {
             if (!entry.is_regular_file() || entry.path().filename() != "pyproject.toml")
                 continue;
             auto candidate = entry.path().parent_path();
             if (fs::is_regular_file(candidate / "ifda/cli.py") &&
                 fs::is_regular_file(candidate / "service/go.mod")) {
                 source = candidate;
                 break;
             }
         }
         if (source.empty())
             throw runtime_error("IFDA 源码目录不完整");
         progress("下载 IFDA · moria 源码");
         auto moria_zip = stage.path / "moria-source.zip";
         checked({"curl", "-q", color() ? "-fL#" : "-fsSL", "--proto", "=https", "--proto-redir", "=https",
                  "--connect-timeout", "15", "--max-time", "3600", "--max-filesize", "4294967296", "--retry",
                  "2", "-o", moria_zip, i.source_url});
         auto moria_hash = capture({"sha256sum", "--", moria_zip});
         if (!moria_hash.starts_with(i.source_digest + " "))
             throw runtime_error("IFDA moria 源码 SHA256 校验失败");
         auto moria_root = root / "moria-source";
         fs::create_directories(moria_root);
         checked({"unzip", "-q", moria_zip, "-d", moria_root});
         fs::remove(moria_zip);
         fs::path moria_source;
         for (auto &entry : fs::recursive_directory_iterator(moria_root))
             if (entry.is_regular_file() && entry.path().filename() == "CMakeLists.txt" &&
                 fs::is_regular_file(entry.path().parent_path() / "src/main.cpp")) {
                 moria_source = entry.path().parent_path();
                 break;
             }
         if (moria_source.empty())
             throw runtime_error("IFDA moria 源码不完整");
         auto moria_build = source / "moria/build";
         fs::create_directories(moria_build);
         progress("构建 IFDA · moria");
         checked({"cmake", "-S", moria_source.string(), "-B", moria_build.string(), "-DCMAKE_BUILD_TYPE=Release",
                  "-DMORIA_OPTIONAL_CODECS=ON"});
         checked({"cmake", "--build", moria_build.string(), "--parallel"});
         auto moria_bin = moria_build / "moria";
         if (!fs::is_regular_file(moria_bin) || run({moria_bin, "--version"}, true))
             throw runtime_error("IFDA moria 构建结果不可用");
         auto venv = source / ".venv";
         progress("安装 IFDA · Python 虚拟环境");
         checked({"python3", "-m", "venv", venv.string()});
         auto python = venv / "bin/python";
         checked({python.string(), "-m", "pip", "install", "--no-input", "--disable-pip-version-check",
                  "--progress-bar", "off", "-e", source.string(), "gsutil"});
         auto py_entry = venv / "bin/ifda";
         if (!fs::is_regular_file(py_entry) && !fs::is_symlink(py_entry))
             throw runtime_error("IFDA Python 入口缺失");
         progress("构建 IFDA · Go 服务");
         auto service_dir = source / "service";
         auto service_build = stage.path / "ifda-service.bin";
         checked({"go", "-C", service_dir.string(), "build", "-o", service_build.string(), "."});
         if (!fs::is_regular_file(service_build) || access(service_build.c_str(), X_OK))
             throw runtime_error("IFDA Go 服务构建结果不可用");
         auto venv_bin = (venv / "bin").string();
         auto ifda_launcher = "#!/bin/sh\nexport IFDA_PYTHON=" +
                              shell_quote(python.string()) + "\nexport IFDA_MORIA=" +
                              shell_quote(moria_bin.string()) + "\nexport PATH=" +
                              shell_quote(venv_bin) + ":\"$PATH\"\nexec " +
                              shell_quote(py_entry.string()) + " \"$@\"\n";
         auto service_launcher = "#!/bin/sh\nexport IFDA_PYTHON=" +
                                 shell_quote(python.string()) + "\nexport IFDA_MORIA=" +
                                 shell_quote(moria_bin.string()) + "\nexport PATH=" +
                                 shell_quote(venv_bin) + ":\"$PATH\"\nexec " +
                                 shell_quote(service_build.string()) + " -core " +
                                 shell_quote(source.string()) + " \"$@\"\n";
         write_file(root / "ifda", ifda_launcher, 0700);
         write_file(root / "ifda-service", service_launcher, 0700);
     }
    std::vector<Entry> links;
    if (commands.empty()) {
        commands.push_back(i.binary);
        if (i.id == "yazi" && executable("ya").empty())
            commands.push_back("ya");
        if (i.id == "uv" && executable("uvx").empty())
            commands.push_back("uvx");
         if (i.id == "libc-tool")
             commands.push_back("libc_tool");
         if (i.id == "ifda")
             commands.push_back("ifda-service");
    }
    for (auto &name : commands) {
        auto filename = i.id == "gdu" ? "gdu_linux_" + s.arch : name;
        fs::path bin = root / filename;
        if (!fs::is_regular_file(fs::symlink_status(bin))) {
            bin.clear();
            for (auto &entry : fs::recursive_directory_iterator(root))
                if (entry.path().filename() == filename && fs::is_regular_file(entry.symlink_status())) {
                    bin = entry.path();
                    break;
                }
        }
        if (bin.empty() || (!i.verify.empty() && run({bin, i.verify}, true)))
            throw runtime_error(tr("发行包不可用：", "Release unavailable: ") + name);
        links.push_back({bin, s.bin / name});
    }
    publish(s, i, stage, links);
}
void burpsuite_install(const System &s, const Item &i) {
    auto dir = s.home / "CtfTools" / "BurpSuitePro";
    fs::path launcher;
    for (const char *name : {"CN_Burp.sh", "EN_Burp.sh", "BurpSuitePro"}) {
        auto candidate = dir / name;
        if (fs::is_regular_file(candidate)) {
            launcher = candidate;
            break;
        }
    }
    if (launcher.empty())
        throw runtime_error("未找到本地 BurpSuitePro：~/CtfTools/BurpSuitePro");
    Temp stage(s.data / "packages");
    auto bin = stage.path / "burp";
    write_file(bin,
               "#!/bin/sh\ncd " + shell_quote(dir.string()) + " && exec " +
                   shell_quote(launcher.string()) + " \"$@\"\n",
               0700);
    publish(s, i, stage, {{bin, s.bin / "burp"}});
}
void ida_install(const System &s) {
    if (ida_installed())
        return;
    Temp work(fs::temp_directory_path());
    auto script = work.path / "ida-install";
    write_file(script, asset("bin/ida-install"), 0700);
    progress("下载并安装 IDA · hexrays.su Torrent");
    checked({"python3", script, "--version", "9.5"});
}
bool expose(const System &s, const Item &i) {
    auto alias = executable(i.alias);
    if (alias.empty())
        return false;
    fs::create_directories(s.bin);
    fs::create_symlink(alias, s.bin / i.binary);
    progress(i.alias + " → " + i.binary);
    return true;
}
} // namespace sl
export namespace sl {
void prepare_manager(const System &s) {
    if (s.manager == "apt") {
        bool lists = false;
        fs::path dir = "/var/lib/apt/lists";
        if (fs::exists(dir))
            for (auto &f : fs::directory_iterator(dir))
                lists |= f.path().filename().string().contains("Packages");
        if (!lists)
            admin({"apt-get", "update"});
    }
    if (s.manager == "pacman" && !fs::exists("/var/lib/pacman/sync/core.db"))
        admin({"pacman", "-Sy", "--noconfirm"});
}

bool needs_download(const System &s, const Step &step) {
    const auto &i = step.item;
    return !i.digest.empty() && executable(i.alias).empty() && (step.upstream || !available(s, i));
}

void install_one(const System &s, const Step &step, const fs::path &download = {}) {
    const auto &i = step.item;
    if (installed(s, i) || expose(s, i))
        return;
    if (i.id == "ida") {
        ida_install(s);
        if (!installed(s, i))
            throw runtime_error("安装后未找到 IDA 可执行文件");
    } else if (i.id == "burpsuite") {
        burpsuite_install(s, i);
    } else if (!i.npm.empty()) {
        npm_install(s, i);
    } else if (!download.empty() || needs_download(s, step)) {
        release(s, i, download);
    } else {
        Strings names{i.pkg};
        // Debian now splits the CLI from docker.io; older releases bundle both.
        if (i.id == "docker" && s.manager == "apt") {
            Item cli;
            cli.pkg = "docker-cli";
            if (available(s, cli))
                names.push_back(cli.pkg);
        }
        native(s, names);
        if (!installed(s, i) && !expose(s, i)) {
            if (i.digest.empty())
                throw runtime_error(tr("安装后未找到：", "Not found after installation: ") + i.id);
            release(s, i);
        }
    }
}
} // namespace sl
