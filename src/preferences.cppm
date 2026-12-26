module;
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
export module starlight.preferences;
import starlight.core;
import starlight.locale;
import tomlplusplus;

namespace sl::prefs {
constexpr size_t max_bytes = 1024 * 1024, max_recent = 24;

struct File {
    int fd;
    explicit File(int value) : fd(value) {}
    File(File &&other) : fd(std::exchange(other.fd, -1)) {}
    ~File() { if (fd >= 0) ::close(fd); }
};

// Pin every parent, including newly created XDG directories. Never resolve a
// checked path a second time for a write, even if an ancestor is replaced.
File directory(const fs::path &path, bool create) {
    constexpr int flags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    File dir(::open("/", flags));
    if (dir.fd < 0 || !path.is_absolute() || !path.has_filename())
        throw runtime_error(tr("界面状态目录无效", "Invalid UI state directory"));
    for (const auto &part : path.relative_path()) {
        if (part == "..")
            throw runtime_error(tr("界面状态目录无效", "Invalid UI state directory"));
        int child = ::openat(dir.fd, part.c_str(), flags);
        if (child < 0 && errno == ENOENT) {
            if (!create)
                return File(-1);
            if (!::mkdirat(dir.fd, part.c_str(), 0700) || errno == EEXIST)
                child = ::openat(dir.fd, part.c_str(), flags);
        }
        if (child < 0)
            throw runtime_error(std::string(tr("无法安全打开界面状态目录：", "Cannot safely open UI state directory: ")) + path.string());
        ::close(std::exchange(dir.fd, child));
    }
    return dir;
}

[[noreturn]] void invalid() {
    throw runtime_error(tr("界面状态 starlight/ui.toml 无效，已拒绝覆盖",
                           "Invalid UI state in starlight/ui.toml; refusing to overwrite it"));
}

toml::table read_table(int dir, const char *name) {
    // Config may be a user's dotfile link. State must be a private regular file.
    const int flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY;
    File file(::openat(dir, name, dir == AT_FDCWD ? flags : flags | O_NOFOLLOW));
    if (file.fd < 0 && errno == ENOENT)
        return {};
    struct stat st{};
    if (file.fd < 0 || ::fstat(file.fd, &st) || !S_ISREG(st.st_mode) ||
        (dir != AT_FDCWD && st.st_nlink != 1) || size_t(st.st_size) > max_bytes)
        invalid();
    std::string text(size_t(st.st_size), '\0');
    for (size_t pos = 0; pos < text.size();) {
        auto n = ::read(file.fd, text.data() + pos, text.size() - pos);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            invalid();
        pos += n;
    }
    try {
        return toml::parse(text);
    } catch (const toml::parse_error &) {
        invalid();
    }
}

toml::table config(const System &s) {
    try {
        return read_table(AT_FDCWD, (s.config / "starlight/ui.toml").c_str());
    } catch (const runtime_error &) {
        return {};
    }
}

bool known_theme(std::string_view id) {
    return id == "default" || id == "amber" || id == "violet" || id == "custom";
}

void check_key(std::string_view key) {
    auto colon = key.find(':');
    if (!colon || colon == key.npos || colon + 1 == key.size() || key.rfind(':') != colon ||
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._+:") != key.npos)
        invalid();
}

struct State {
    std::set<std::string> favorites;
    Strings recent;
    std::string language, theme;
};

State read_state(int dir) {
    State state;
    auto t = read_table(dir, "ui.toml");
    for (const auto &[field, node] : t) {
        auto name = field.str();
        if (name == "language") {
            state.language = node.value_or(std::string{});
            if (state.language != "zh" && state.language != "en")
                invalid();
        } else if (name == "theme") {
            state.theme = node.value_or(std::string{});
            if (!known_theme(state.theme))
                invalid();
        } else {
            auto list = node.as_array();
            if (!list || (name != "favorites" && name != "recent"))
                invalid();
            for (const auto &item : *list) {
                auto key = item.value_or(std::string{});
                check_key(key);
                if (name == "favorites") {
                    if (!state.favorites.insert(std::move(key)).second)
                        invalid();
                } else {
                    if (state.recent.size() == max_recent || std::ranges::contains(state.recent, key))
                        invalid();
                    state.recent.push_back(std::move(key));
                }
            }
        }
    }
    return state;
}

// Opening the CLI or TUI is read-only and tolerates bad preferences. A write
// always uses the strict reader again under the lock, never these defaults.
State saved(const System &s) {
    try {
        auto dir = directory(s.state, false);
        if (dir.fd >= 0)
            return read_state(dir.fd);
    } catch (const runtime_error &) {
        return {};
    }
    return {};
}

void publish(int dir, const State &state) {
    toml::table t;
    if (!state.language.empty())
        t.insert("language", state.language);
    if (!state.theme.empty())
        t.insert("theme", state.theme);
    toml::array favorites, recent;
    for (const auto &key : state.favorites)
        favorites.push_back(key);
    for (const auto &key : state.recent)
        recent.push_back(key);
    t.insert("favorites", std::move(favorites));
    t.insert("recent", std::move(recent));
    std::ostringstream out;
    out << t << '\n';
    if (!out || out.view().size() > max_bytes)
        invalid();

    auto tmp = ".ui.toml." + std::to_string(::getpid());
    File file(::openat(dir, tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (file.fd < 0)
        throw runtime_error(tr("无法创建临时界面状态文件", "Cannot create temporary UI state file"));
    auto bytes = out.view();
    while (!bytes.empty()) {
        auto n = ::write(file.fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        bytes.remove_prefix(n);
    }
    if (!bytes.empty() || ::fsync(file.fd) || ::close(std::exchange(file.fd, -1)) ||
        ::renameat(dir, tmp.c_str(), dir, "ui.toml")) {
        ::unlinkat(dir, tmp.c_str(), 0);
        throw runtime_error(tr("无法保存界面状态 starlight/ui.toml", "Cannot save UI state to starlight/ui.toml"));
    }
}

void apply_language(std::string_view language) {
    if (language == "zh" || language == "en")
        set_english(language == "en");
}

struct Palette {
    int accent = 0x54d2f8, success = 0x67ddad, highlight = 0x1d3142;
};

bool color(const toml::table &t, std::string_view name, int &target) {
    auto s = t[name].value_or(std::string_view{});
    if (s.size() != 7 || s.front() != '#')
        return false;
    unsigned rgb;
    auto end = s.data() + s.size();
    auto result = std::from_chars(s.data() + 1, end, rgb, 16);
    if (result.ec != std::errc{} || result.ptr != end)
        return false;
    target = int(rgb);
    return true;
}
} // namespace sl::prefs

export namespace sl {
void load_language(const System &s) {
    if (!env("STARLIGHT_LANG").empty())
        return;
    auto language = prefs::saved(s).language;
    if (language.empty())
        language = prefs::config(s)["language"].value_or(std::string{});
    prefs::apply_language(language);
}

class Preferences {
    fs::path directory;
    bool dry_run, shared_config;
    prefs::State state;
    prefs::Palette custom;

    void apply_theme(const std::string &id) {
        theme = id;
        prefs::Palette p;
        if (id == "amber")
            p = {0xffc46b, 0xb4e47c, 0x413020};
        else if (id == "violet")
            p = {0xc8a4ff, 0x72e6cf, 0x33294b};
        else if (id == "custom")
            p = custom;
        accent = p.accent;
        success = p.success;
        highlight = p.highlight;
    }

    template <class Change> void update(Change change) {
        if (dry_run) {
            change(state);
            return;
        }
        if (shared_config)
            throw runtime_error(tr("界面配置与状态文件不能相同", "UI config and state must be separate files"));
        auto dir = prefs::directory(directory, true);
        // Do not take the installation lock: a task may run while the UI is live.
        prefs::File lock(::openat(dir.fd, ".ui.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600));
        struct stat st{};
        if (lock.fd < 0 || ::fstat(lock.fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
            ::flock(lock.fd, LOCK_EX))
            throw runtime_error(tr("无法锁定界面状态", "Cannot lock UI state"));
        auto next = prefs::read_state(dir.fd);
        if (change(next))
            prefs::publish(dir.fd, next);
        state = std::move(next);
    }

  public:
    std::string theme;
    int accent, success, highlight;

    Preferences(const System &s, bool dry)
        : directory(s.state), dry_run(dry), shared_config(s.config / "starlight" == s.state), state(prefs::saved(s)) {
        auto t = prefs::config(s);
        if (env("STARLIGHT_LANG").empty())
            prefs::apply_language(state.language.empty() ? t["language"].value_or(std::string{}) : state.language);
        bool colors = prefs::color(t, "accent", custom.accent);
        colors |= prefs::color(t, "success", custom.success);
        colors |= prefs::color(t, "highlight", custom.highlight);
        auto id = t["theme"].value_or(std::string{});
        if (!prefs::known_theme(id))
            id = colors ? "custom" : "default";
        apply_theme(state.theme.empty() ? id : state.theme);
    }

    bool favorite(const std::string &key) const { return state.favorites.contains(key); }
    const Strings &recent() const { return state.recent; }

    void toggle(const std::string &key) {
        prefs::check_key(key);
        // Apply the user's intended change, not a second inversion of a newer value.
        bool remove = favorite(key);
        update([&](prefs::State &next) {
            return remove ? next.favorites.erase(key) != 0 : next.favorites.insert(key).second;
        });
    }

    void remember(const std::string &key) {
        prefs::check_key(key);
        update([&](prefs::State &next) {
            auto &items = next.recent;
            if (!items.empty() && items.front() == key)
                return false;
            auto it = std::ranges::find(items, key);
            if (it == items.end()) {
                items.insert(items.begin(), key);
                if (items.size() > prefs::max_recent)
                    items.pop_back();
            } else {
                std::rotate(items.begin(), it, it + 1);
            }
            return true;
        });
    }

    void set_theme(const std::string &id) {
        if (!prefs::known_theme(id))
            throw runtime_error(tr("未知界面主题", "Unknown UI theme"));
        update([&](prefs::State &next) { return std::exchange(next.theme, id) != id; });
        apply_theme(id);
    }

    void set_language(bool en) {
        const char *id = en ? "en" : "zh";
        update([&](prefs::State &next) { return std::exchange(next.language, id) != id; });
        set_english(en);
    }
};
} // namespace sl
