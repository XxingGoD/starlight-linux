module;
#include "assets.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
export module starlight.core;
import starlight.locale;

export namespace sl {
namespace fs = std::filesystem;
using Strings = std::vector<std::string>;
inline constexpr std::string_view version = "1.0.0";
using std::runtime_error;
struct System {
    std::string distro, name, arch, manager, session;
    fs::path home, config, state, data, bin;
    std::string description() const {
        return name + " · " + arch + " · " + (manager == "仅配置" && english() ? "config only" : manager) + " · " + session;
    }
};
struct Entry {
    fs::path source, target;
};
struct Option {
    std::string id, name, category, description;
    bool installed = false;
    std::string hint, target;
    std::string_view homepage;
};
struct Selection {
    Strings packages, configs, scripts;
};
std::string env(const char *name) {
    auto v = getenv(name);
    return v ? v : "";
}
bool exists_any(const fs::path &p) { return fs::exists(fs::symlink_status(p)); }
bool overlap(const fs::path &a, const fs::path &b) {
    return a == b || a.native().starts_with(b.native() + "/") ||
           b.native().starts_with(a.native() + "/");
}
std::string read_file(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw runtime_error(tr("无法读取：", "Cannot read: ") + p.string());
    in.exceptions(std::ios::badbit);
    return {std::istreambuf_iterator<char>(in), {}};
}
void write_file(const fs::path &p, std::string_view data, int mode = 0600) {
    fs::create_directories(p.parent_path());
    int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0)
        throw runtime_error(tr("不能创建或覆盖：", "Cannot create or overwrite: ") + p.string());
    while (!data.empty()) {
        auto n = write(fd, data.data(), data.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            close(fd);
            throw runtime_error(tr("写入失败：", "Write failed: ") + p.string());
        }
        data.remove_prefix(n);
    }
    if (close(fd))
        throw runtime_error(tr("写入失败：", "Write failed: ") + p.string());
}
struct Temp {
    fs::path path;
    bool keep = false;
    explicit Temp(const fs::path &parent) {
        fs::create_directories(parent);
        auto p = (parent / ".starlight-XXXXXX").string();
        if (!mkdtemp(p.data()))
            throw runtime_error(tr("创建临时目录失败：", "Cannot create temporary directory: ") + p);
        path = p;
    }
    Temp(const Temp &) = delete;
    ~Temp() {
        if (!keep) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
};
struct Lock {
    int fd;
    explicit Lock(const fs::path &p) {
        fs::create_directories(p);
        fd = open(p.c_str(), O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB)) {
            if (fd >= 0)
                close(fd);
            throw runtime_error(tr("无法获取安装锁：", "Cannot acquire installation lock: ") + p.string());
        }
    }
    Lock(const Lock &) = delete;
    ~Lock() { close(fd); }
};
std::string_view asset(std::string_view name) {
    for (auto [n, data] : resources())
        if (n == name)
            return data;
    throw runtime_error(tr("缺少内嵌资源：", "Missing embedded resource: ") + std::string(name));
}
auto all_assets() { return resources(); }
fs::path executable(std::string_view name) {
    if (name.empty())
        return {};
    std::istringstream paths(env("PATH"));
    for (std::string d; std::getline(paths, d, ':');) {
        if (!d.starts_with('/'))
            continue;
        auto p = fs::path(d) / name;
        if (access(p.c_str(), X_OK) == 0 && fs::is_regular_file(p))
            return p;
    }
    return {};
}
bool interactive() { return isatty(0) && isatty(1); }
bool confirm(bool yes) {
    if (yes)
        return true;
    if (!interactive())
        throw runtime_error(tr("非交互运行请先 --dry-run，确认后添加 --yes", "For non-interactive use, review --dry-run first, then add --yes"));
    std::cout << tr("\n  执行上述操作？ [y/N] ", "\n  Proceed with these changes? [y/N] ");
    std::string a;
    getline(std::cin, a);
    if (a == "y" || a == "Y" || a == "yes" || a == "是")
        return true;
    std::cout << tr("  已取消。\n", "  Canceled.\n");
    return false;
}
bool color() { return !getenv("NO_COLOR") && env("TERM") != "dumb" && isatty(1); }
int width() {
    winsize ws{};
    return !ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col ? ws.ws_col : 80;
}
std::string banner(int w, bool colored) {
    if (w < 78)
        return colored ? "\033[38;2;60;203;255mSTARLIGHT\033[0m" : "STARLIGHT";
    std::string b(asset("assets/banner.ansi"));
    if (b.ends_with('\n'))
        b.pop_back();
    if (!colored) {
        for (size_t i = 0; (i = b.find("\033[", i)) != std::string::npos;)
            b.erase(i, b.find('m', i) - i + 1);
    }
    return b;
}
void progress(const std::string &s) { std::cout << "  · " << s << std::endl; }
void meter(size_t done, size_t total, const std::string &label) {
    if (color() && total && (env("TERM").contains("256color") || !env("COLORTERM").empty())) {
        int pct = done * 100 / total;
        std::cout << "  ";
        for (int i = 0; i < 24; i++)
            std::cout << (i < done * 24 / total ? "\033[38;5;81m━" : "\033[38;5;240m─");
        std::cout << "\033[0m " << pct << "%  ";
    } else
        std::cout << "  [" << done << '/' << total << "] ";
    std::cout << label << std::endl;
}
System detect() {
    System s;
    s.home = env("HOME");
    if (!s.home.is_absolute())
        throw runtime_error(tr("HOME 必须是绝对路径", "HOME must be an absolute path"));
    auto dir = [&](const char *k, const char *def) {
        fs::path p = env(k);
        if (p.empty())
            p = s.home / def;
        if (!p.is_absolute())
            throw runtime_error(std::string(k) + tr(" 必须是绝对路径", " must be an absolute path"));
        return p.lexically_normal();
    };
    s.config = dir("XDG_CONFIG_HOME", ".config");
    s.bin = dir("XDG_BIN_HOME", ".local/bin");
    s.state = dir("XDG_STATE_HOME", ".local/state") / "starlight";
    s.data = dir("XDG_DATA_HOME", ".local/share") / "starlight";
    if (s.bin.string().contains(':'))
        throw runtime_error(tr("命令目录不能包含冒号", "The command directory cannot contain a colon"));
    std::ifstream os(fs::exists("/etc/os-release") ? "/etc/os-release" : "/usr/lib/os-release");
    for (std::string line; getline(os, line);) {
        auto n = line.find('=');
        if (n == std::string::npos)
            continue;
        auto v = line.substr(n + 1);
        if (v.size() > 1 && (v[0] == '\'' || v[0] == '"') && v.back() == v[0])
            v = v.substr(1, v.size() - 2);
        if (line.starts_with("ID="))
            s.distro = v;
        else if (line.starts_with("PRETTY_NAME="))
            s.name = v;
    }
    if (s.name.empty())
        s.name = s.distro.empty() ? "Linux" : s.distro;
    s.manager = s.distro == "arch"                               ? "pacman"
                : s.distro == "fedora"                           ? "dnf"
                : (s.distro == "ubuntu" || s.distro == "debian") ? "apt"
                                                                 : "仅配置";
#ifdef __aarch64__
    s.arch = "arm64";
#elif defined(__x86_64__)
    s.arch = "amd64";
#else
    s.arch = "unknown";
#endif
    s.session = env("XDG_CURRENT_DESKTOP");
    if (auto v = env("XDG_SESSION_TYPE"); !v.empty())
        s.session += (s.session.empty() ? "" : " ") + v;
    if (s.session.empty())
        s.session = "TTY";
    return s;
}
// Pass argv directly, including user filenames. Never concatenate a shell command.
int run(const Strings &args, bool quiet = false, std::string *output = nullptr, int input = -1) {
    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    int pipefd[2];
    if (output && pipe2(pipefd, O_CLOEXEC))
        throw runtime_error(tr("管道创建失败", "Cannot create pipe"));
    pid_t pid = fork();
    if (pid < 0) {
        if (output) {
            close(pipefd[0]);
            close(pipefd[1]);
        }
        throw runtime_error(tr("启动进程失败", "Cannot start process"));
    }
    if (!pid) {
        if (input >= 0 && dup2(input, STDIN_FILENO) < 0)
            _exit(126);
        if (quiet) {
            int d = open("/dev/null", O_WRONLY);
            dup2(d, 1);
            dup2(d, 2);
            close(d);
        }
        if (output) {
            dup2(pipefd[1], 1);
            close(pipefd[0]);
            close(pipefd[1]);
        }
        execvp(argv[0], argv.data());
        _exit(127);
    }
    if (output) {
        close(pipefd[1]);
        char buf[8192];
        for (;;) {
            auto n = read(pipefd[0], buf, sizeof buf);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            output->append(buf, n);
        }
        close(pipefd[0]);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR)
            throw runtime_error(tr("无法获取子进程状态", "Cannot read child status"));
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
std::string capture(const Strings &a) {
    std::string out;
    if (run(a, true, &out))
        return {};
    return out;
}
void checked(const Strings &a) {
    if (int rc = run(a))
        throw runtime_error(a.front() + tr(" 执行失败：", " failed: ") + std::to_string(rc));
}
} // namespace sl
