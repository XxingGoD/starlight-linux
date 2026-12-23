module;
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <unistd.h>
#include <vector>
export module starlight.tasks;
import starlight.core;
import starlight.packages;
import starlight.presets;
import starlight.lifecycle;
import starlight.transfers;
import tomlplusplus;

export namespace sl {
struct TaskOptions {
    int jobs = 3, retries = 2;
    fs::path directory;
    std::string checkpoint;
};
} // namespace sl

namespace sl::tasks {
using Steps = std::vector<Step>;
volatile sig_atomic_t interrupted = 0;
void interrupt(int) { interrupted = 1; }

// A crash may leave a running status behind. The directory lock, not the
// status string or a reusable PID, is authoritative for live control requests.
bool active(const fs::path &path) {
    int fd = open(path.c_str(), O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        throw runtime_error("无法读取任务目录：" + path.string());
    bool locked = flock(fd, LOCK_SH | LOCK_NB) != 0;
    int error = errno;
    close(fd);
    if (locked && error != EWOULDBLOCK)
        throw runtime_error("无法读取任务锁");
    return locked;
}
std::vector<fs::path> directories(const System &s) {
    auto root = s.state / "tasks";
    std::vector<fs::path> result;
    if (fs::is_directory(fs::symlink_status(root)))
        for (auto &entry : fs::directory_iterator(root))
            if (fs::is_directory(entry.symlink_status()) && !entry.path().filename().native().starts_with('.') &&
                fs::is_regular_file(fs::symlink_status(entry.path() / "state")))
                result.push_back(entry.path());
    std::ranges::sort(result, std::greater{});
    return result;
}
fs::path locate(const System &s, const Strings &args) {
    for (auto &dir : directories(s))
        if (args.empty() || args.front() == "latest" || dir.filename() == args.front())
            return dir;
    throw runtime_error("未找到安装任务");
}
std::string status(const fs::path &dir) {
    auto state = read_file(dir / "state");
    if (state == "运行中" && !active(dir))
        return "已中断";
    return state;
}

// Use the same manifest parser and target checks as `apply` on every resume.
// Save the entire resolved order so a newly installed parent cannot hide a step.
std::string selection(const System &s, const PlanInput &plan, const Steps &steps) {
    toml::table t;
    toml::array packages, configs, scripts, dotfiles;
    for (auto &step : steps)
        packages.push_back(step.item.id);
    for (auto &id : plan.configs)
        configs.push_back(id);
    for (auto &id : plan.scripts)
        scripts.push_back(id);
    for (auto &d : plan.local) {
        toml::table entry;
        entry.insert("source", d.source.string());
        entry.insert("target", d.target.lexically_relative(s.config).string());
        entry.insert("template", d.render);
        dotfiles.push_back(std::move(entry));
    }
    t.insert("packages", std::move(packages));
    t.insert("configs", std::move(configs));
    t.insert("scripts", std::move(scripts));
    t.insert("dotfiles", std::move(dotfiles));
    t.insert("mode", plan.mode);
    t.insert("bootstrap", plan.bootstrap);
    t.insert("with_deps", plan.with_deps);
    std::ostringstream out;
    out << t;
    return out.str();
}
std::string inputs(const System &s, const Steps &steps) {
    std::ostringstream out;
    auto append = [&](const std::string &text) { out << text.size() << ':' << text; };
    for (const auto *p : {&s.home, &s.config, &s.data, &s.bin})
        append(p->native());
    append(s.arch);
    append(s.distro);
    for (auto &step : steps) {
        const auto &i = step.item;
        for (const auto *field : {&i.id, &i.origin, &i.pkg, &i.binary, &i.alias, &i.npm, &i.url,
                                  &i.digest, &i.source_digest, &i.category})
            append(*field);
        out << i.upstream << i.raw << i.deps.size() << ':';
        for (auto &dep : i.deps)
            append(dep);
    }
    return out.str();
}
fs::path create(const System &s, const PlanInput &plan, const Steps &steps) {
    using namespace std::chrono;
    Temp temp(s.state / "tasks");
    write_file(temp.path / "plan.toml", selection(s, plan, steps));
    write_file(temp.path / "inputs", inputs(s, steps));
    write_file(temp.path / "task.log", "");
    auto now = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
    auto dir = temp.path.parent_path() / (std::to_string(now) + "-" + temp.path.native().substr(temp.path.native().size() - 6));
    fs::rename(temp.path, dir);
    temp.keep = true;
    return dir;
}
struct Journal {
    fs::path dir;
    Lock lock;
    std::ofstream stream;
    size_t done = 0, total;
    std::map<std::string, std::string> errors;

    Journal(const fs::path &path, size_t count) : dir(path), lock(dir), total(count) {
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        stream.open(dir / "task.log", std::ios::app);
        progress("任务 " + dir.filename().string() + " · 日志 " + (dir / "task.log").string());
    }
    void report(const std::string &id, const std::string &message, int tint = 81) {
        auto line = id + " · " + message;
        stream << '[' << done << '/' << total << "] " << line << std::endl;
        if (color())
            line = "\033[38;5;" + std::to_string(tint) + "m" + line + "\033[0m";
        meter(done, total, line);
    }
    void state(const std::string &value) {
        Temp temp(dir);
        write_file(temp.path / "state", value);
        fs::rename(temp.path / "state", dir / "state");
        report("任务", value, value == "失败" ? 203 : 115);
    }
    void checkpoint() {
        if (exists_any(dir / "cancel")) {
            state("已取消");
            throw runtime_error("已取消剩余任务；已完成的项目未回滚");
        }
        if (interrupted || exists_any(dir / "pause")) {
            state("已暂停");
            throw runtime_error("任务已暂停。继续：starlight task resume " + dir.filename().string());
        }
    }
    void fail(const std::string &id, const std::string &why) {
        errors.emplace(id, why);
        ++done;
        report(id, "失败：" + why, 203);
    }
    void complete(const std::string &id, bool skipped) {
        auto marker = dir / "confirmed" / id;
        if (!exists_any(marker))
            write_file(marker, "");
        ++done;
        report(id, skipped ? "跳过（已安装）" : "完成", skipped ? 246 : 115);
    }
};

void execute(const System &s, const PlanInput &plan, const Steps &steps, const std::vector<fs::path> &dest,
             const TaskOptions &options, Journal &log) {
    for (auto &step : steps)
        log.report(step.item.id, "等待", 246);
    log.checkpoint();
    if (std::ranges::any_of(steps, [](auto &step) { return !step.item.installed; }))
        prepare_manager(s);
    std::optional<Temp> cache;
    std::vector<Transfer> requests;
    std::map<std::string, fs::path> files;
    for (auto &step : steps) {
        const auto &i = step.item;
        if (i.installed || i.category.starts_with("security/") || !needs_download(s, step))
            continue;
        if (!cache)
            cache.emplace(s.data / "packages");
        auto &file = files[i.id] = cache->path / i.id;
        requests.push_back({i.id, i.url, i.digest, file});
    }
    if (!requests.empty()) {
        Strings tools;
        if (executable("curl").empty())
            tools.push_back("curl");
        if (executable("sha256sum").empty() || executable("sha512sum").empty())
            tools.push_back("coreutils");
        if (s.manager == "apt" && !fs::exists("/etc/ssl/certs/ca-certificates.crt") && env("SSL_CERT_FILE").empty())
            tools.push_back("ca-certificates");
        log.checkpoint();
        native(s, tools);
        fetch_releases(requests, options.jobs, options.retries,
            [&](const Transfer &t, const std::string &text, bool failed) {
                if (failed)
                    log.fail(t.id, text);
                else
                    log.report(t.id, text);
            }, [&] { log.checkpoint(); });
    }
    // `plan` is topologically ordered. Do not run installers in download workers.
    for (const auto &step : steps) {
        log.checkpoint();
        const auto &i = step.item;
        if (log.errors.contains(i.id)) {
            InstallRecord(s, i).failure(log.errors.at(i.id));
            continue;
        }
        if (installed(s, i)) {
            log.complete(i.id, true);
            continue;
        }
        auto failed = std::ranges::find_if(i.deps, [&](const auto &dep) { return log.errors.contains(dep); });
        if (failed != i.deps.end()) {
            log.fail(i.id, "跳过，依赖失败：" + *failed);
            continue;
        }
        log.report(i.id, "安装", 221);
        InstallRecord record(s, i);
        try {
            auto file = files.find(i.id);
            install_one(s, step, file == files.end() ? fs::path{} : file->second);
        } catch (const std::exception &e) {
            record.failure(e.what());
            log.fail(i.id, e.what());
            continue;
        }
        record.success();
        log.complete(i.id, false);
    }
    log.checkpoint();
    if (!dest.empty()) {
        if (!log.errors.empty()) {
            log.fail("配置与脚本", "跳过，软件安装失败");
        } else {
            log.report("配置与脚本", "部署", 221);
            try {
                configure(s, plan, dest);
                ++log.done;
                log.report("配置与脚本", "完成", 115);
            } catch (const std::exception &e) {
                log.fail("配置与脚本", e.what());
            }
        }
    }
    if (!log.errors.empty()) {
        for (auto &[id, reason] : log.errors)
            log.report("失败摘要", id + "：" + reason, 203);
        log.state("失败");
        throw runtime_error("查看日志：" + (log.dir / "task.log").string() + "；重试：starlight task retry " + log.dir.filename().string());
    }
    log.state("完成");
}
} // namespace sl::tasks

export namespace sl {
void task_command(const System &s, std::string_view action, const Strings &args) {
    if (action == "list") {
        for (const auto &dir : tasks::directories(s))
            std::cout << dir.filename().string() << '\t' << tasks::status(dir) << '\t' << (dir / "task.log").string() << '\n';
        return;
    }
    auto dir = tasks::locate(s, args);
    if (action == "log") {
        auto file = dir / "task.log";
        std::cout << file.string() << '\n' << std::ifstream(file).rdbuf();
        return;
    }
    if (!tasks::active(dir) || tasks::status(dir) != "运行中")
        throw runtime_error("任务不在运行中");
    write_file(dir / action, "");
    progress(action == "pause" ? "已请求暂停，等待当前事务结束" : "已请求取消，等待当前事务结束");
}
PlanInput resume_plan(const System &s, const Strings &args, bool retry, TaskOptions &options) {
    auto dir = tasks::locate(s, args);
    auto status = tasks::status(dir);
    if (tasks::active(dir) || status == "完成")
        throw runtime_error("任务已完成或正在运行");
    if (retry && status != "失败")
        throw runtime_error("仅失败任务可重试；中断或暂停的任务请使用 task resume");
    options.directory = dir;
    options.checkpoint = read_file(dir / "state");
    return manifest(s, dir / "plan.toml");
}
void validate_resume(const System &s, const std::vector<Step> &steps, const TaskOptions &options) {
    if (options.directory.empty())
        return;
    if (tasks::inputs(s, steps) != read_file(options.directory / "inputs"))
        throw runtime_error("平台、目录或软件定义已变化，请重新规划安装");
    for (auto &step : steps)
        if (!step.item.installed && exists_any(options.directory / "confirmed" / step.item.id))
            throw runtime_error("已确认项目不再可用，请重新规划安装：" + step.item.id);
}
void run_tasks(const System &s, const PlanInput &plan, const std::vector<Step> &steps,
               const std::vector<fs::path> &dest, const TaskOptions &options) {
    auto dir = options.directory.empty() ? tasks::create(s, plan, steps) : options.directory;
    tasks::Journal log(dir, steps.size() + !dest.empty());
    if (!options.directory.empty()) {
        if (options.checkpoint != read_file(dir / "state"))
            throw runtime_error("任务状态已变化，请重新预览");
        for (auto marker : {"pause", "cancel"})
            fs::remove(dir / marker);
    }
    for (int signal : {SIGINT, SIGTERM, SIGQUIT, SIGHUP})
        std::signal(signal, tasks::interrupt);
    log.state("运行中");
    try {
        tasks::execute(s, plan, steps, dest, options, log);
    } catch (const std::exception &e) {
        if (read_file(dir / "state") == "运行中") {
            log.report("失败摘要", e.what(), 203);
            log.state("失败");
        }
        throw;
    }
}
} // namespace sl
