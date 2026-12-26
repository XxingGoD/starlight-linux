module;
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <list>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
export module starlight.transfers;
import starlight.core;
import starlight.locale;

export namespace sl {
struct Transfer {
    const std::string &id, &url, &digest;
    fs::path file;
};
using TransferEvent = std::function<void(const Transfer &, const std::string &, bool)>;
} // namespace sl

namespace sl::transfers {
using Clock = std::chrono::steady_clock;
// Redirects may supply their own length. Only use the final successful response.
uint64_t content_length(const fs::path &path) {
    std::ifstream headers(path);
    bool success = false;
    uint64_t total = 0;
    for (std::string line; std::getline(headers, line);) {
        if (line.starts_with("HTTP/")) {
            success = line.contains(" 200");
            total = 0;
        } else if (success) {
            if (line == "\r" || line.empty())
                return total;
            std::ranges::transform(line, line.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
            if (line.starts_with("content-length:")) {
                auto start = line.find_first_not_of(" \t", 15);
                if (start != line.npos)
                    std::from_chars(line.data() + start, line.data() + line.size(), total);
            }
        }
    }
    return 0;
}

struct Download {
    const Transfer &request;
    fs::path headers;
    pid_t pid = -1;
    int attempts = 0;
    Clock::time_point start, last;
    uint64_t total = 0;

    explicit Download(const Transfer &t) : request(t), headers(t.file.string() + ".headers") {}
    Download(const Download &) = delete;
    ~Download() {
        // Only the read-only HTTPS fetcher belongs to this pool, never a package manager.
        if (pid > 0) {
            kill(pid, SIGTERM);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }
    void launch() {
        start = last = Clock::now();
        total = 0;
        ++attempts;
        pid = fork();
        if (pid < 0)
            throw runtime_error(tr("启动下载失败", "Failed to start download"));
        if (!pid) {
            execlp("curl", "curl", "-q", "-fsSL", "--proto", "=https", "--proto-redir", "=https",
                   "--connect-timeout", "15", "--max-time", "3600", "--max-filesize", "4294967296",
                   "-D", headers.c_str(), "-o", request.file.c_str(), "--", request.url.c_str(), (char *)nullptr);
            _exit(127);
        }
    }
    int result() {
        int status;
        auto rc = waitpid(pid, &status, WNOHANG);
        if (!rc || (rc < 0 && errno == EINTR))
            return -1;
        pid = -1;
        if (rc < 0)
            throw runtime_error(tr("读取下载状态失败", "Failed to read download status"));
        return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    void report(const TransferEvent &event, bool final) {
        using namespace std::chrono;
        auto now = Clock::now();
        if (!final && now - last < milliseconds(500))
            return;
        last = now;
        std::error_code ec;
        auto bytes = fs::file_size(request.file, ec);
        if (ec)
            return;
        if (!total)
            total = content_length(headers);
        auto elapsed = std::max<int64_t>(1, duration_cast<milliseconds>(now - start).count());
        uint64_t speed = bytes * 1000 / elapsed;
        std::string status = tr("下载 ", "Downloading ") + std::to_string(bytes) + " B · " + std::to_string(speed) + " B/s";
        if (total && total >= bytes) {
            status += " · " + std::to_string(bytes * 100 / total) + "%";
            if (speed)
                status += tr(" · 剩余 ", " · ETA ") + std::to_string((total - bytes + speed - 1) / speed) + " s";
        }
        event(request, status, false);
    }
};
} // namespace sl::transfers

export namespace sl {
void fetch_releases(const std::vector<Transfer> &requests, int limit, int retries,
                    const TransferEvent &event, const std::function<void()> &checkpoint) {
    std::list<transfers::Download> pool;
    auto next = requests.begin();
    while (next != requests.end() || !pool.empty()) {
        checkpoint();
        while (next != requests.end() && int(pool.size()) < limit) {
            auto &job = pool.emplace_back(*next++);
            event(job.request, tr("下载", "Downloading"), false);
            job.launch();
        }
        for (auto it = pool.begin(); it != pool.end();) {
            auto &job = *it;
            auto &t = job.request;
            int rc = job.result();
            if (rc < 0) {
                job.report(event, false);
                ++it;
                continue;
            }
            if (rc && job.attempts <= retries) {
                event(t, tr("下载重试 ", "Retrying download ") + std::to_string(job.attempts) + "/" + std::to_string(retries), false);
                job.launch();
                ++it;
                continue;
            }
            if (rc) {
                event(t, tr("curl 下载失败：", "curl download failed with exit code ") + std::to_string(rc), true);
            } else {
                job.report(event, true);
                const bool sha512 = t.digest.size() == 128;
                event(t, sha512 ? tr("校验 SHA512", "Verifying SHA512") : tr("校验 SHA256", "Verifying SHA256"), false);
                auto hash = capture({sha512 ? "sha512sum" : "sha256sum", "--", t.file});
                if ((!sha512 && t.digest.size() != 64) || !hash.starts_with(t.digest + " "))
                    event(t, tr("摘要校验失败", "Checksum verification failed"), true);
                else
                    event(t, tr("校验通过", "Checksum verified"), false);
            }
            it = pool.erase(it);
        }
        if (!pool.empty())
            poll(nullptr, 0, 100);
    }
}
void fetch_release(const Transfer &t) {
    fetch_releases({t}, 1, 2, [](const Transfer &request, const std::string &status, bool failed) {
        if (failed)
            throw runtime_error(request.id + tr("：", ": ") + status);
        progress(request.id + " · " + status);
    }, [] {});
}
} // namespace sl
