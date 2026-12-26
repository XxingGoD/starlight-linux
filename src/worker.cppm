module;
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <memory>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>
export module starlight.worker;
import starlight.core;
import starlight.locale;

namespace sl::worker {
// The waiter owns no UI state. Reserve it before spawning so that even closing
// the view immediately, or failing to allocate a thread, cannot leave a zombie.
struct Child {
    std::atomic<pid_t> pid{0};
    std::atomic<int> result{-1};
    int fd = memfd_create("starlight-output", MFD_CLOEXEC);

    ~Child() {
        if (fd >= 0)
            close(fd);
    }
    void reap() {
        pid.wait(0);
        const pid_t id = pid.load();
        if (id < 0)
            return;
        int st;
        while (waitpid(id, &st, 0) < 0)
            if (errno != EINTR) {
                result = 256; // Distinct from every process exit code.
                return;
            }
        result = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    }
};

pid_t spawn(int fd, char **argv, char **envp) {
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions))
        return -1;
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr)) {
        posix_spawn_file_actions_destroy(&actions);
        return -1;
    }
    // Disconnect the controlling terminal as well as the three standard FDs.
    pid_t pid;
    bool ok = !posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID) &&
              !posix_spawn_file_actions_adddup2(&actions, fd, STDOUT_FILENO) &&
              !posix_spawn_file_actions_adddup2(&actions, fd, STDERR_FILENO) &&
              !posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) &&
              !posix_spawn(&pid, "/proc/self/exe", &actions, &attr, argv, envp);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    return ok ? pid : -1;
}

// Skip CSI styling/cursor commands and terminal strings (including OSC links).
void escape(std::string_view &s) {
    if (s.empty())
        return;
    char kind = s.front();
    s.remove_prefix(1);
    if (kind == '[') {
        while (!s.empty()) {
            unsigned char c = s.front();
            s.remove_prefix(1);
            if (c >= 0x40 && c <= 0x7e)
                break;
        }
    } else if (std::string_view("]PX^_").contains(kind)) {
        while (!s.empty()) {
            if (s.starts_with("\033\\")) {
                s.remove_prefix(2);
                break;
            }
            char c = s.front();
            s.remove_prefix(1);
            if (c == '\a')
                break;
        }
    }
}

void clean(std::string_view s, std::string &out) {
    out.clear();
    if (s.size() > 4096) {
        s.remove_prefix(s.size() - 4096);
        while (!s.empty() && (s.front() & 0xc0) == 0x80)
            s.remove_prefix(1);
        out = "…";
    }
    while (!s.empty()) {
        unsigned char c = s.front();
        if (c < 0x80) {
            s.remove_prefix(1);
            if (c == 0x1b)
                escape(s);
            else if (c == '\t')
                out += ' ';
            else if (c >= ' ' && c != 0x7f)
                out += c;
            continue;
        }
        // Validate UTF-8 independently of LC_CTYPE. A snapshot can begin or
        // end inside a character; the next read includes the complete suffix.
        size_t n = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        bool valid = c >= 0xc2 && c <= 0xf4 && n <= s.size();
        for (size_t i = 1; valid && i < n; ++i)
            valid = (s[i] & 0xc0) == 0x80;
        if (valid) {
            unsigned char b = s[1];
            valid = !(c == 0xe0 && b < 0xa0) && !(c == 0xed && b >= 0xa0) &&
                    !(c == 0xf0 && b < 0x90) && !(c == 0xf4 && b >= 0x90);
        }
        if (!valid) {
            out += "�";
            s.remove_prefix(1);
            continue;
        }
        if (c != 0xc2 || static_cast<unsigned char>(s[1]) >= 0xa0) // Exclude C1 controls.
            out.append(s.substr(0, n));
        s.remove_prefix(n);
    }
}

bool render_tail(std::string_view data, Strings &lines) {
    size_t count = 0;
    bool truncated = false;
    while (!data.empty() && count < 256) {
        if (data.ends_with('\n'))
            data.remove_suffix(1);
        if (data.ends_with('\r'))
            data.remove_suffix(1);
        size_t begin = data.find_last_of("\r\n") + 1;
        if (count == lines.size())
            lines.emplace_back();
        truncated |= data.size() - begin > 4096;
        clean(data.substr(begin), lines[count++]);
        data.remove_suffix(data.size() - begin);
    }
    lines.resize(count);
    std::reverse(lines.begin(), lines.end());
    return truncated || !data.empty();
}
} // namespace sl::worker

export namespace sl {
class Worker {
    std::shared_ptr<worker::Child> child;
    Strings output;
    int code = 0;
    off_t seen = 0;
    bool truncated = false;

    // A pipe would either block the installer or deliver SIGPIPE on UI exit.
    // pread never moves the shared write cursor and skips any backlog in O(1).
    bool refresh() {
        struct stat info;
        if (fstat(child->fd, &info))
            return read_error();
        if (info.st_size == seen)
            return false;
        char buf[65536];
        off_t start = std::max<off_t>(0, info.st_size - static_cast<off_t>(sizeof buf));
        size_t bytes = info.st_size - start;
        for (size_t pos = 0; pos < bytes;) {
            auto n = pread(child->fd, buf + pos, bytes - pos, start + pos);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return read_error();
            pos += n;
        }
        seen = info.st_size;
        truncated = worker::render_tail({buf, bytes}, output) || start != 0;
        return true;
    }
    bool read_error() {
        truncated = true;
        output.emplace_back(tr("无法读取后台命令输出", "Cannot read background command output"));
        close(child->fd);
        child->fd = -1;
        return true;
    }

  public:
    Worker() = default;
    Worker(const Worker &) = delete;
    Worker &operator=(const Worker &) = delete;

    bool running() const { return code == -1; }
    bool complete_output() const { return !truncated; }
    int status() const { return code; }
    const Strings &lines() const { return output; }

    void start(const Strings &args) {
        if (running())
            return;
        char name[] = "starlight";
        std::vector<char *> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(name);
        for (const auto &arg : args)
            argv.push_back(const_cast<char *>(arg.c_str()));
        argv.push_back(nullptr);

        char plain[] = "NO_COLOR=1", background[] = "STARLIGHT_BACKGROUND=1";
        std::vector<char *> envp{plain, background};
        for (char **p = environ; *p; ++p) {
            std::string_view entry(*p);
            if (!entry.starts_with("NO_COLOR=") && !entry.starts_with("STARLIGHT_BACKGROUND=") &&
                !entry.starts_with("FORCE_COLOR=") && !entry.starts_with("CLICOLOR_FORCE="))
                envp.push_back(*p);
        }
        envp.push_back(nullptr);

        output.clear();
        seen = 0;
        truncated = false;
        code = 125;
        auto job = std::make_shared<worker::Child>();
        if (job->fd < 0) {
            output.emplace_back(tr("无法创建后台输出文件", "Cannot create background output file"));
            return;
        }
        try {
            std::thread(&worker::Child::reap, job).detach();
        } catch (const std::system_error &) {
            output.emplace_back(tr("无法启动后台等待线程", "Cannot start child waiter thread"));
            return;
        }
        job->pid = worker::spawn(job->fd, argv.data(), envp.data());
        job->pid.notify_one();
        if (job->pid < 0) {
            output.emplace_back(tr("无法启动后台命令", "Cannot start background command"));
            return;
        }
        child = std::move(job);
        code = -1;
    }

    bool poll() {
        if (!running())
            return false;
        // Observe completion before reading so the final snapshot includes all writes.
        int result = child->result.load();
        bool changed = child->fd >= 0 && refresh();
        if (result < 0)
            return changed;
        if (result == 256) {
            output.emplace_back(tr("无法获取子进程状态", "Cannot get child process status"));
            result = 125;
        }
        code = result;
        child.reset();
        return true;
    }
};
} // namespace sl
