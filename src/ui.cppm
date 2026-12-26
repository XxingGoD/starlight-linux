module;
#include <algorithm>
#include <array>
#include <stop_token>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/string.hpp>
#include <ftxui/screen/terminal.hpp>
export module starlight.ui;
import starlight.core;
import starlight.preview;
import starlight.clipboard;
import starlight.locale;
import starlight.manager;
import starlight.preferences;
import starlight.worker;
namespace sl {
std::map<std::string, std::string, std::less<>> custom_categories;
}
export namespace sl {
void register_category(const std::string &id, const std::string &label) {
    custom_categories.emplace(id, label);
}
std::string_view parent_category(std::string_view id) { return id.substr(0, id.find('/')); }
std::string_view category_label(std::string_view id) {
    static const std::map<std::string_view, std::string_view> tags = {
        {"security/debug", "本地调试"},      {"security/monitor", "日志监控"},
        {"security/privacy", "加密隐私"},    {"security/files", "文件分析"},
        {"security/protection", "终端防护"}, {"security/forensics", "取证恢复"},
        {"security/traffic", "流量分析"},   {"security/exploit", "漏洞利用"},
        {"security/network", "网络攻防"},   {"security/reverse", "逆向分析"},
        {"security/crypto", "密码口令"},
        {"base", "基础工具"},         {"security", "网络安全"}, {"terminal", "终端工具"},
        {"development", "开发环境"},  {"editors", "编辑器"},    {"office", "办公软件"},
        {"multimedia", "多媒体"},     {"cli", "命令行工具"},    {"tui", "终端界面"},
        {"cpp", "C++ 开发"},          {"ai", "AI 工具"},        {"containers", "容器"},
        {"virtualization", "虚拟化"}, {"shell", "Shell"},       {"monitor", "系统监控"},
        {"theme", "主题外观"},        {"desktop", "桌面环境"},  {"files", "文件管理"}};
    if (auto it = tags.find(id); it != tags.end())
        return it->second;
    auto it = custom_categories.find(id);
    return it == custom_categories.end() ? id : it->second;
}
class CatalogFilter {
    std::string_view category;
    std::string needle;
    Strings terms;
    static void fold(std::string &s) {
        for (char &c : s)
            if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
    }

  public:
    CatalogFilter(std::string_view path, std::string q) : category(path), needle(std::move(q)) {
        fold(needle);
        if (needle.find_first_of(" \t\r\n") != needle.npos) {
            std::istringstream words(needle);
            for (std::string word; words >> word;)
                terms.push_back(std::move(word));
            if (terms.empty())
                needle.clear();
        }
    }
    bool operator()(const Option &o, std::string *cached = nullptr) const {
        auto parent = parent_category(o.category);
        if (!category.empty() && category != o.category && category != parent)
            return false;
        if (needle.empty())
            return true;
        std::string scratch;
        auto &index = cached ? *cached : scratch;
        if (index.empty()) {
            index = o.name + " " + o.id + " " + o.description + " " + o.category + " ";
            index += category_label(o.category);
            index += ' ';
            index += o.hint;
            if (parent != o.category) {
                index += ' ';
                index += category_label(parent);
                if (parent == "security")
                    index += " 网安";
            }
            fold(index);
        }
        // Flat categories retain literal phrase matching. A classified item can
        // match different words in its parent, group, name and description.
        if (parent == o.category || terms.empty())
            return index.contains(needle);
        return std::ranges::all_of(terms, [&](const auto &word) { return index.contains(word); });
    }
};
} // namespace sl

namespace sl {
using namespace ftxui;
std::string_view display_category(std::string_view id) {
    return english() && !custom_categories.contains(id) ? id.substr(id.find('/') + 1) : category_label(id);
}
std::string breadcrumb(std::string_view id) {
    std::string title;
    auto parent = parent_category(id);
    if (parent != id) {
        title = display_category(parent);
        title += " / ";
    }
    title += display_category(id);
    return title;
}
Element artwork(int w, bool rgb) {
    std::istringstream input(banner(w, rgb));
    Elements lines;
    for (std::string line; std::getline(input, line);) {
        Elements row;
        Color current = Color::Default;
        size_t at = 0;
        while (at < line.size()) {
            auto esc = line.find('\033', at);
            if (esc != at)
                row.push_back(text(line.substr(at, esc - at)) | ftxui::color(current));
            if (esc == line.npos)
                break;
            int r, g, b;
            if (std::sscanf(line.c_str() + esc, "\033[38;2;%d;%d;%dm", &r, &g, &b) == 3)
                current = Color::RGB(r, g, b);
            else
                current = Color::Default;
            at = line.find('m', esc) + 1;
        }
        lines.push_back(hbox(std::move(row)));
    }
    return vbox(std::move(lines)) | hcenter;
}
std::string source_label(const std::string &id) {
    if (id == "内置") return tr("内置", "Built-in");
    if (id == "本地插件") return tr("本地插件", "Local plugin");
    if (english() && id.starts_with("索引:")) return "Index: " + id.substr(std::string_view("索引:").size());
    return id;
}
struct Panel {
    const std::vector<Option> &items;
    Page page;
    const Manager &manager;
    const char *title(bool brief = false) const { return caption(page, brief); }
    std::string key(int i) const {
        return (page == Page::apps ? "apps:" : page == Page::config ? "config:" : "scripts:") + items[i].id;
    }
    int status = 0, source = 0;
    Strings sources{""};
    std::optional<Strings> updates;
    std::vector<std::string_view> tree;
    std::set<std::string_view> folded;
    bool collapsed = false;
    const char *state_label() const {
        switch (status) {
        case 1: return tr("已安装", "Installed");
        case 2: return tr("未安装", "Not installed");
        case 3: return tr("可更新", "Updatable");
        default: return tr("全部状态", "Any status");
        }
    }
    bool matches(const Option &o) const {
        if (source && manager.origins.at(o.id) != sources[source]) return false;
        return !status || (status == 1 && o.installed) || (status == 2 && !o.installed) ||
               (status == 3 && updates && std::ranges::contains(*updates, o.id));
    }
    void cycle_status() {
        if (status == 2 && page == Page::apps && !updates)
            updates = manager.updates();
        status = (status + 1) % (page == Page::apps ? 4 : 3);
        filter();
    }
    Box tab;
    std::vector<std::string_view> categories;
    Strings search_index;
    std::vector<bool> selected;
    std::string query;
    int checked = 0, pos = 0, cat = 0;
    struct Search {
        std::string query;
        int pos, cat;
    };
    std::optional<Search> before_search;
    std::vector<int> visible;
    Panel(const std::vector<Option> &opts, Page id, const Manager &service, std::string_view scope)
        : items(opts), page(id), manager(service), categories{scope}, selected(opts.size()) {
        auto add = [&](std::string_view id) {
            if (!std::ranges::contains(categories, id))
                categories.push_back(id);
        };
        for (const auto &i : items) {
            if (scope.empty())
                add(parent_category(i.category));
            add(i.category);
            if (page == Page::apps) {
                const auto &origin = manager.origins.at(i.id);
                if (!std::ranges::contains(sources, origin)) sources.push_back(origin);
            }
        }
        tree = categories;
        filter();
    }
    bool group(std::string_view id) const {
        return std::ranges::any_of(tree, [&](auto path) { return path != id && parent_category(path) == id; });
    }
    void fold() {
        auto parent = parent_category(categories[cat]);
        if (!group(parent)) {
            collapsed = !collapsed;
            return;
        }
        if (!folded.erase(parent)) folded.insert(parent);
        categories.clear();
        for (auto path : tree)
            if (!path.contains('/') || !folded.contains(parent_category(path))) categories.push_back(path);
        cat = int(std::ranges::find(categories, parent) - categories.begin());
        filter();
    }
    std::string category(int i, bool full = false) const {
        if (categories[i].empty())
            return std::string(tr("全部", "All ")) + title(true);
        return full ? breadcrumb(categories[i]) : std::string(display_category(categories[i]));
    }
    void filter() {
        visible.clear();
        pos = 0;
        if (!query.empty() && search_index.empty())
            search_index.resize(items.size());
        const CatalogFilter match(categories[cat], query);
        for (int j = 0; j < int(items.size()); ++j)
            if (matches(items[j]) && match(items[j], search_index.empty() ? nullptr : &search_index[j]))
                visible.push_back(j);
    }
    void begin_search() {
        if (!before_search)
            before_search.emplace(query, pos, cat);
    }
    void cancel_search() {
        query = std::move(before_search->query);
        cat = before_search->cat;
        filter();
        move(before_search->pos);
        before_search.reset();
    }
    void change_category(int delta) {
        int n = int(categories.size());
        cat = (cat + n + delta) % n;
        filter();
    }
    void move(int delta) { pos = std::clamp(pos + delta, 0, std::max(0, int(visible.size()) - 1)); }
    void toggle(int i) {
        selected[i] = !selected[i];
        checked += selected[i] ? 1 : -1;
    }
    void all() {
        bool clear = std::ranges::all_of(visible, [&](int i) { return bool(selected[i]); });
        for (int i : visible) {
            checked += int(!clear) - int(selected[i]);
            selected[i] = !clear;
        }
    }
    Strings result() const {
        Strings out;
        out.reserve(checked);
        for (size_t i = 0; i < items.size(); ++i)
            if (selected[i])
                out.push_back(items[i].id);
        return out;
    }
};

// Keep wide characters intact when a description or a long dependency list wraps.
void append_lines(Elements &rows, std::string_view line, int width, int limit, Color ink) {
    if (width < 4 || string_width(line) <= width) {
        rows.push_back(text(line) | ftxui::color(ink));
        return;
    }
    auto cells = Utf8ToGlyphs(line);
    int length = int(cells.size());
    for (int at = 0; at < length && limit > 0; --limit) {
        bool truncate = limit == 1 && length - at > width;
        int end = std::min(at + width - int(truncate), length);
        if (end < length && cells[end].empty())
            --end;
        // Prefer a space or path separator to a break inside a package name.
        if (!truncate && end < length && cells[end].size() == 1 && cells[end] != " ") {
            int split = end;
            while (split > at && cells[split - 1].size() == 1 && cells[split - 1] != " " &&
                   cells[split - 1] != "/")
                --split;
            if (split > at)
                end = split;
        }
        std::string part;
        while (at < end)
            part += cells[at++];
        while (at < length && cells[at] == " ")
            ++at;
        if (truncate)
            part += "…";
        rows.push_back(text(part) | ftxui::color(ink));
    }
}
struct ViewRow {
    struct Part {
        std::string_view value;
        Ink ink;
        int width;
    };
    int number; // -1 for a wrapped source line, 0 for metadata.
    size_t source, begin;
    std::vector<Part> parts;
};
constexpr int gutter = 6;
constexpr std::string_view tab_spaces = "    ";

// Parts always borrow the unexpanded source. Tabs occupy four cells on screen
// but just one byte when copied. Wrapping never inserts a source newline.
std::vector<ViewRow> wrap_preview(const Preview &preview, int width, bool rgb) {
    std::vector<ViewRow> rows;
    rows.reserve(preview.lines.size());
    for (size_t source = 0; source < preview.lines.size(); ++source) {
        const auto &line = preview.lines[source];
        rows.emplace_back(line.number, source, 0);
        const int columns = width - (line.number ? gutter : 0);
        int remaining = columns;
        size_t pos = 0;
        auto next_row = [&] {
            rows.emplace_back(line.number ? -1 : 0, source, pos);
            remaining = columns;
        };
        auto add = [&](std::string_view part, Ink ink, int cells) {
            if (part.empty())
                return;
            rows.back().parts.emplace_back(part, ink, cells);
            pos += part.size();
            remaining -= cells;
        };
        auto append = [&](std::string_view part, Ink ink) {
            while (!part.empty()) {
                if (part.front() == '\t') {
                    if (remaining < int(tab_spaces.size()))
                        next_row();
                    add(part.substr(0, 1), ink, tab_spaces.size());
                    part.remove_prefix(1);
                    continue;
                }
                auto run = part.substr(0, part.find('\t'));
                part.remove_prefix(run.size());
                int length = string_width(run);
                if (length <= remaining) {
                    add(run, ink, length);
                    continue;
                }
                auto cells = Utf8ToGlyphs(run);
                size_t bytes = 0;
                int used = 0;
                for (size_t i = 0; i < cells.size(); ++i) {
                    if (cells[i].empty())
                        continue;
                    int size = i + 1 < cells.size() && cells[i + 1].empty() ? 2 : 1;
                    if (used + size > remaining) {
                        add(run.substr(0, bytes), ink, used);
                        run.remove_prefix(bytes);
                        bytes = used = 0;
                        next_row();
                    }
                    bytes += cells[i].size();
                    used += size;
                }
                add(run, ink, used);
            }
        };
        if (rgb)
            line.highlight(append);
        else
            append(line.text, {});
    }
    return rows;
}

struct Hit {
    size_t line, begin, end;
};
Hit hit_test(const ViewRow &row, int column) {
    size_t pos = row.begin;
    for (const auto &[value, ink, width] : row.parts) {
        if (column < width) {
            if (value == "\t")
                return {row.source, pos, pos + 1};
            auto cells = Utf8ToGlyphs(value);
            // The second cell of a wide glyph belongs to the same character.
            size_t at = std::max(0, column);
            if (at && cells[at].empty())
                --at;
            for (size_t k = 0; k < at; ++k)
                pos += cells[k].size();
            return {row.source, pos, pos + cells[at].size()};
        }
        column -= width;
        pos += value.size();
    }
    return {row.source, pos, pos};
}

struct TextSelection {
    std::optional<Hit> anchor;
    Hit cursor{};
    bool dragging = false;
    std::string message;

    void start(Hit hit, bool drag) {
        anchor = cursor = hit;
        dragging = drag;
        message.clear();
    }
    void mouse(const Mouse &m, const Box &box, const std::vector<ViewRow> &rows, int &offset, int height) {
        bool press = m.button == Mouse::Left && m.motion == Mouse::Pressed;
        if (rows.empty() || (!dragging && !press))
            return;
        if (press && !box.Contain(m.x, m.y))
            return;
        if (m.motion == Mouse::Released)
            dragging = false;
        if (m.y < box.y_min && offset > 0)
            --offset;
        if (m.y > box.y_max && offset + height < int(rows.size()))
            ++offset;
        int row = offset + std::clamp(m.y - box.y_min, 0, height - 1);
        if (row >= int(rows.size()) || !rows[row].number) {
            if (press)
                *this = {};
            return;
        }
        auto hit = hit_test(rows[row], m.x - box.x_min - gutter);
        if (press)
            start(hit, true);
        else
            cursor = hit;
    }
    void select_lines(const Preview &preview, size_t first, bool all) {
        const auto &lines = preview.lines;
        while (first < lines.size() && !lines[first].number)
            ++first;
        if (first == lines.size()) {
            message = tr("没有可选文本", "No selectable text");
            return;
        }
        start({first, 0, lines[first].text.size()}, false);
        if (all) {
            auto last = lines.size() - 1;
            while (!lines[last].number)
                --last;
            cursor = {last, 0, lines[last].text.size()};
        }
    }
    void extend(const Preview &preview, int delta, const std::vector<ViewRow> &rows, int &offset, int height) {
        const auto &lines = preview.lines;
        for (int i = int(cursor.line) + delta; i >= 0 && i < int(lines.size()); i += delta) {
            if (!lines[i].number)
                continue;
            cursor = {size_t(i), 0, lines[i].text.size()};
            auto target = std::ranges::lower_bound(rows, cursor.line, {}, &ViewRow::source);
            int row = int(target - rows.begin());
            offset = std::clamp(offset, row - height + 1, row);
            break;
        }
    }
    std::pair<size_t, size_t> range(size_t line, size_t length) const {
        if (!anchor)
            return {};
        auto first = *anchor, last = cursor;
        if (first.line > last.line || (first.line == last.line && first.begin > last.begin))
            std::swap(first, last);
        if (line < first.line || line > last.line)
            return {};
        return {line == first.line ? first.begin : 0, line == last.line ? last.end : length};
    }
    std::string selected(const Preview &preview) const {
        std::string out;
        if (!anchor)
            return out;
        size_t first = std::min(anchor->line, cursor.line), last = std::max(anchor->line, cursor.line);
        for (size_t k = first; k <= last; ++k) {
            auto &line = preview.lines[k];
            if (!line.number)
                continue;
            if (k != first)
                out += '\n';
            auto [from, to] = range(k, line.text.size());
            out.append(line.text, from, to - from);
        }
        return out;
    }
};

Element preview_row(const ViewRow &row, bool rgb, const TextSelection &selection, size_t length) {
    auto tone = [](int value) { return Color::RGB(value >> 16, (value >> 8) & 255, value & 255); };
    Elements spans;
    if (row.number) {
        auto number = row.number < 0 ? std::string{} : std::to_string(row.number);
        auto prefix = text(std::string(3 - number.size(), ' ') + number + " │ ");
        spans.push_back(rgb ? prefix | ftxui::color(tone(0x8497ad)) : prefix | dim);
    }
    auto paint = [&](std::string_view value, Ink ink, bool marked) {
        if (value.empty())
            return;
        auto span = text(value == "\t" ? tab_spaces : value);
        if (marked) {
            spans.push_back(rgb ? span | bgcolor(tone(0x96dafe)) | ftxui::color(tone(0x10263b)) : span | inverted);
            return;
        }
        if (ink.fg >= 0)
            span |= ftxui::color(tone(ink.fg));
        if (ink.bg >= 0)
            span |= bgcolor(tone(ink.bg));
        if (ink.bold)
            span |= bold;
        spans.push_back(std::move(span));
    };
    auto [from, to] = selection.range(row.source, length);
    size_t pos = row.begin;
    for (auto [value, ink, width] : row.parts) {
        if (!row.number || pos >= to || pos + value.size() <= from) {
            paint(value, ink, false);
        } else {
            size_t a = std::max(from, pos) - pos, b = std::min(to - pos, value.size());
            paint(value.substr(0, a), ink, false);
            paint(value.substr(a, b - a), ink, true);
            paint(value.substr(b), ink, false);
        }
        pos += value.size();
    }
    return spans.empty() ? text("") : hbox(std::move(spans));
}
Elements details(const Panel &p, int w, int h, Color accent, Color ok) {
    Elements rows;
    if (p.visible.empty() || h < 5)
        return rows;
    int row = p.visible[p.pos];
    const auto &item = p.items[row];
    bool package = item.target.empty();
    if (h >= 9) {
        Elements heading{text(item.name) | bold | ftxui::color(accent)};
        if (item.name != item.id)
            heading.push_back(text("  [" + item.id + "]"));
        if (w >= 50)
            heading.push_back(text("  ·  " + breadcrumb(item.category)) | dim);
        heading.push_back(filler());
        if (p.selected[row])
            heading.push_back(text(tr("已勾选  ", "Selected  ")) | ftxui::color(ok));
        if (package)
            heading.push_back(text(item.installed ? tr("已安装", "Installed") : tr("未安装", "Not installed")));
        rows.push_back(hbox(std::move(heading)));
    }
    append_lines(rows, item.description, w, h >= 14 ? 2 : 1, Color::Default);
    if (!package && h >= 10)
        append_lines(rows, tr("目标：", "Target: ") + item.target, w, h >= 12 ? 2 : 1, Color::Default);
    Elements links;
    if (h >= (package ? 10 : 11)) {
        auto url = item.homepage;
        auto caption = url.starts_with("https://github.com/") ? tr("GitHub：", "GitHub: ") : tr("官网：", "Website: ");
        // Keep the complete link target even when the scheme won't fit on screen.
        if (int(url.size()) > w)
            url.remove_prefix(8);
        if (string_width(caption) + int(url.size()) <= w)
            links.push_back(hbox({text(caption) | dim, text(url)}));
        else
            append_lines(links, url, w, h >= 14 ? 2 : 1, accent);
        for (auto &line : links)
            line |= ftxui::hyperlink(item.homepage) | underlined | ftxui::color(accent);
    }
    if (h >= 7) {
        int lines = std::clamp(h - int(rows.size() + links.size()) - 6, 1, 3);
        if (package)
            append_lines(rows, tr("来源 / 依赖：", "Source / dependencies: ") + item.hint, w, lines, accent);
        else
            append_lines(rows, item.hint, w, lines, accent);
    }
    for (auto &line : links)
        rows.push_back(std::move(line));
    return rows;
}

void erase_character(std::string &s) {
    if (s.empty()) return;
    size_t pos = s.size() - 1;
    while (pos && (s[pos] & 192) == 128) --pos;
    s.resize(pos);
}

// All application state lives on the event loop. Wake it only while a child
// is running; idle pickers must not consume CPU or redraw over text selection.
struct Wakeup {
    std::mutex mutex;
    std::condition_variable_any signal;
    bool busy = false;
    std::jthread timer;
    explicit Wakeup(App &screen) : timer([this, &screen](std::stop_token stop) {
        std::unique_lock lock(mutex);
        while (signal.wait(lock, stop, [&] { return busy; }) && !stop.stop_requested()) {
            if (!signal.wait_for(lock, stop, std::chrono::milliseconds(160), [&] { return !busy; }) && !stop.stop_requested())
                screen.PostEvent(Event::Custom);
        }
    }) {}
    void watch(bool enabled) {
        std::lock_guard lock(mutex);
        if (busy != enabled) {
            busy = enabled;
            signal.notify_one();
        }
    }
};

struct Hub {
    const Manager &service;
    Preferences prefs;
    std::array<Panel *, 3> &tabs;
    int count;
    int &active;
    Wakeup wake;
    Worker inspect, install;
    bool launched = false;
    enum class Menu { none, sections, actions, global, favorites, recent } menu = Menu::none;
    Page section = Page::apps;
    std::vector<Action> commands = actions();
    struct Result { int tab, index; }; // Negative tab denotes an action or section.
    std::vector<Result> rows;
    int cursor = 0, first = 0, scroll = 0, capacity = 1;
    Box area;
    std::string query, title;
    bool editing = false;
    Strings document, pending;
    Worker *output = nullptr;

    Hub(const System &s, const Manager &manager, std::array<Panel *, 3> &panels, int n, int &index, App &screen)
        : service(manager), prefs(s, manager.dry), tabs(panels), count(n), active(index), wake(screen) {}
    void refresh() {
        inspect.poll();
        bool finished = install.poll() && !install.running();
        wake.watch(inspect.running() || install.running());
        if (finished) {
            service.refresh();
            for (int i = 0; i < count; ++i) {
                auto &p = *tabs[i];
                p.updates.reset();
                if (!p.status) continue;
                if (p.status == 3) p.updates = service.updates();
                int current = p.visible.empty() ? -1 : p.visible[p.pos];
                p.filter();
                auto at = std::ranges::find(p.visible, current);
                if (at != p.visible.end()) p.pos = int(at - p.visible.begin());
            }
        }
    }
    void close_document() {
        title.clear(); document.clear(); pending.clear(); output = nullptr; scroll = 0;
    }
    void show(std::string heading, Strings lines) {
        close_document();
        title = std::move(heading);
        document = std::move(lines);
    }
    std::string status() const {
        if (!launched) return {};
        if (install.running()) return tr("[运行中]", "[Running]");
        return install.status() ? tr("[失败]", "[Failed]") : tr("[完成]", "[Done]");
    }
    void run(const std::string &name, const Strings &args, bool review) {
        if (inspect.running()) {
            show(name, {tr("请等待上一个查询完成", "Wait for the previous query to finish")});
            return;
        }
        if (review && install.running()) {
            show(tr("后台任务", "Background job"), {});
            output = &install;
            return;
        }
        show(name, {});
        output = &inspect;
        auto cmd = args;
        if (review) {
            if (!service.dry) pending = args;
            cmd.push_back("--dry-run");
        }
        inspect.start(cmd);
        refresh();
    }
    bool ready() const {
        return !pending.empty() && output == &inspect && inspect.status() == 0 &&
               !inspect.lines().empty() && inspect.complete_output();
    }
    void details(const Panel &p, int index) {
        const auto &item = p.items[index];
        Strings lines{item.name + "  [" + item.id + "]", breadcrumb(item.category), item.description,
                      item.installed ? tr("已安装", "Installed") : tr("未安装", "Not installed")};
        if (p.page == Page::apps)
            lines.push_back(tr("来源：", "Source: ") + source_label(service.origins.at(item.id)));
        else lines.push_back(tr(tr("目标：", "Target: "), "Target: ") + item.target);
        lines.push_back(item.hint);
        if (!item.homepage.empty()) lines.emplace_back(item.homepage);
        show(tr("项目详情", "Item details"), std::move(lines));
    }
    void language() {
        prefs.set_language(!english());
        commands = actions();
        for (int t = 0; t < count; ++t) tabs[t]->search_index.clear();
    }
    void open(Menu which, bool reset = true) {
        menu = which;
        rows.clear();
        if (reset) {
            cursor = 0;
            editing = which == Menu::global;
            if (editing) query.clear();
        }
        if (which == Menu::sections) {
            for (int i = 0; i <= int(Page::settings); ++i) rows.push_back({-1, i});
            cursor = int(section);
        } else if (which == Menu::actions) {
            for (int i = 0; i < int(commands.size()); ++i)
                if (commands[i].page == section) rows.push_back({-1, i});
        } else if (which == Menu::recent) {
            for (const auto &id : prefs.recent())
                for (int t = 0; t < count; ++t) {
                    auto &p = *tabs[t];
                    for (int i = 0; i < int(p.items.size()); ++i)
                        if (p.key(i) == id) { rows.push_back({t, i}); break; }
                }
        } else if (which == Menu::favorites || which == Menu::global) {
            CatalogFilter match({}, query);
            for (int t = 0; t < count; ++t) {
                auto &p = *tabs[t];
                if (p.search_index.empty()) p.search_index.resize(p.items.size());
                for (int i = 0; i < int(p.items.size()); ++i) {
                    if (which == Menu::favorites ? prefs.favorite(p.key(i)) : match(p.items[i], &p.search_index[i]))
                        rows.push_back({t, i});
                }
            }
            if (which == Menu::global && service.wizard) {
                for (int i = 0; i < int(commands.size()); ++i) {
                    const auto &cmd = commands[i];
                    Option o{cmd.command.empty() ? "" : cmd.command.front(), cmd.name, caption(cmd.page), {}};
                    if (match(o)) rows.push_back({-1, i});
                }
            }
        }
        cursor = std::clamp(cursor, 0, std::max(0, int(rows.size()) - 1));
    }
    void choose_result() {
        if (rows.empty()) return;
        auto [tab, i] = rows[cursor];
        if (menu == Menu::sections) {
            section = Page(i);
            if (i < count) {
                active = i;
                open(Menu::none);
            } else open(Menu::actions);
        } else if (tab >= 0) {
            auto &p = *tabs[tab];
            auto row = std::ranges::find(p.visible, i);
            if (row == p.visible.end()) {
                // A deliberate jump may reveal an item outside the local scope.
                p.cat = p.status = p.source = 0;
                p.query.clear();
                p.filter();
                row = std::ranges::find(p.visible, i);
            }
            p.before_search.reset();
            p.pos = int(row - p.visible.begin());
            active = tab;
            open(Menu::none);
        } else {
            const auto &action = commands[i];
            switch (action.kind) {
            case Action::inspect:
            case Action::review: run(action.name, action.command, action.kind == Action::review); break;
            case Action::live:
                show(action.name, {});
                if (launched) { output = &install; scroll = 1000000; }
                break;
            case Action::theme: prefs.set_theme(action.command.front()); break;
            case Action::language: language(); break;
            case Action::palette:
                show(action.name, {"$XDG_CONFIG_HOME/starlight/ui.toml", tr("未设置 XDG 时使用 ~/.config", "Default XDG config root: ~/.config"),
                    "theme = 'custom'", "accent = '#54d2f8'", "success = '#67ddad'", "highlight = '#1d3142'",
                    tr("保存后重启并选择自定义。", "Restart and select Custom after saving.")});
                break;
            }
        }
    }
    std::string label(Result result) const {
        auto [t, i] = result;
        if (menu == Menu::sections) return caption(Page(i));
        if (t >= 0) {
            const auto &p = *tabs[t];
            return std::string(prefs.favorite(p.key(i)) ? "* " : "  ") + p.title(true) + " · " + p.items[i].name;
        }
        const auto &a = commands[i];
        std::string prefix;
        if (menu == Menu::global) prefix = std::string(caption(a.page)) + " · ";
        if (a.kind == Action::theme) prefix += prefs.theme == a.command.front() ? "[x] " : "[ ] ";
        if (a.kind == Action::review) prefix += tr("预览 · ", "Review · ");
        return prefix + a.name;
    }
    Element render(int w, int h, Color accent) {
        int width = std::clamp(w - 2, 4, 94);
        capacity = std::max(1, h - 5);
        Elements content;
        std::string heading, footer;
        if (!title.empty()) {
            heading = title;
            const auto &lines = output ? output->lines() : document;
            Elements wrapped;
            for (const auto &line : lines) append_lines(wrapped, line, width - 2, 4096, Color::Default);
            if (output && !output->complete_output()) heading += tr(" · 输出已截断", " · Output truncated");
            if (output && output->running()) heading += tr(" · 运行中", " · Running");
            else if (output && output->status()) heading += tr(" · 失败 ", " · Failed ") + std::to_string(output->status());
            else if (output == &install) heading += status();
            if (wrapped.empty()) wrapped.push_back(text(output && output->running() ? "..." : tr("暂无记录", "No records")));
            int last = std::max(0, int(wrapped.size()) - capacity);
            scroll = std::clamp(scroll, 0, last);
            for (int k = scroll; k < std::min(scroll + capacity, int(wrapped.size())); ++k) content.push_back(std::move(wrapped[k]));
            if (ready()) footer = scroll == last ? tr("y 确认后台执行 · Esc 取消", "y Confirm background job · Esc Cancel") : tr("↓ / End 查看完整计划", "↓ / End Review full plan");
            else if (!pending.empty() && !inspect.running() && !inspect.status()) footer = tr("计划不完整，请使用命令行", "Incomplete plan; use the CLI");
            else footer = tr("↑↓ 滚动 · Esc 返回", "↑↓ Scroll · Esc Back");
            at_end = scroll == last;
        } else {
            switch (menu) {
            case Menu::sections: heading = tr("管理中心", "Management center"); break;
            case Menu::actions: heading = caption(section); break;
            case Menu::global: heading = tr("全局搜索", "Global search"); break;
            case Menu::favorites: heading = tr("收藏夹", "Favorites"); break;
            case Menu::recent: heading = tr("最近使用", "Recent"); break;
            default: break;
            }
            if (service.dry) heading += tr(" · 只读", " · Dry run");
            if (menu == Menu::global) {
                content.push_back(hbox({text("/ "), text(query), text(editing ? "▏" : "") | focus}) | xframe);
                --capacity;
            }
            capacity = std::max(1, capacity);
            first = std::clamp(cursor - capacity / 2, 0, std::max(0, int(rows.size()) - capacity));
            Elements list;
            for (int i = first; i < std::min(first + capacity, int(rows.size())); ++i) {
                auto line = text((i == cursor ? "> " : "  ") + label(rows[i]));
                list.push_back(i == cursor ? line | inverted | bold : line);
            }
            if (rows.empty()) list.push_back(text(tr("未找到结果", "No results")));
            content.push_back(vbox(std::move(list)) | reflect(area));
            footer = tr("↑↓ 移动 · Enter 打开 · Esc 返回", "↑↓ Move · Enter Open · Esc Back");
        }
        content.push_back(separator());
        content.push_back(text(footer) | ftxui::color(accent) | bold);
        return window(text(" " + heading + " ") | bold | ftxui::color(accent), vbox(std::move(content))) | size(WIDTH, EQUAL, width) | center;
    }
    bool at_end = false;
    bool event(Event e, const std::string &key) {
        const bool click = e.is_mouse() && e.mouse().button == Mouse::Left && e.mouse().motion == Mouse::Pressed;
        const bool up = e == Event::ArrowUp || (e.is_mouse() && e.mouse().button == Mouse::WheelUp);
        const bool down = e == Event::ArrowDown || (e.is_mouse() && e.mouse().button == Mouse::WheelDown);
        if (!title.empty()) {
            if (key == "y" && ready() && at_end) {
                pending.push_back("--yes");
                install.start(pending);
                launched = true;
                refresh();
                close_document();
                open(Menu::none);
            } else if (key == "q" || key == "d" || e == Event::Escape) close_document();
            else if (up || key == "k") --scroll;
            else if (down || key == "j") ++scroll;
            else if (e == Event::PageDown) scroll += capacity;
            else if (e == Event::PageUp) scroll -= capacity;
            else if (e == Event::Home) scroll = 0;
            else if (e == Event::End) scroll = 1000000;
            return true;
        }
        if (service.wizard && (e == Event::F2 || e == Event::F3)) {
            section = tabs[active]->page;
            open(e == Event::F2 ? Menu::sections : Menu::global);
            return true;
        }
        if (menu == Menu::none) return false;
        if (e == Event::Escape || (!editing && key == "q")) {
            open(menu == Menu::actions && service.wizard ? Menu::sections : Menu::none);
        } else if (up || down || (!editing && (key == "j" || key == "k"))) {
            cursor = std::clamp(cursor + (up || key == "k" ? -1 : 1), 0, std::max(0, int(rows.size()) - 1));
        } else if (e.is_mouse()) {
            auto m = e.mouse();
            if (area.Contain(m.x, m.y) && !rows.empty()) {
                cursor = std::min(first + m.y - area.y_min, int(rows.size()) - 1);
                if (click) choose_result();
            }
        } else if (e == Event::Home) cursor = 0;
        else if (e == Event::End) cursor = std::max(0, int(rows.size()) - 1);
        else if (e == Event::Return) choose_result();
        else if (editing) {
            if (e == Event::CtrlU) query.clear();
            else if (e == Event::Backspace) erase_character(query);
            else if (key.empty()) return true;
            else query += key;
            cursor = 0;
            open(menu, false);
        } else if (!rows.empty() && rows[cursor].tab >= 0 && key == "f") {
            auto [t, i] = rows[cursor];
            prefs.toggle(tabs[t]->key(i));
            open(menu, false);
        }
        return true;
    }
};
Element shortcut_help(int w, int h, int &offset, Color accent, bool pages, bool viewer) {
    struct Shortcut {
        std::string_view keys, action;
        bool show = true;
    };
    const Shortcut shortcuts[] = {
        {"↑ ↓ / k j", tr("移动光标", "Move cursor")},           {"← → / h l", tr("切换分类", "Change category")},
        {"Tab / Shift+Tab", tr("切换页面", "Switch tabs"), pages}, {"Space", tr("勾选或取消", "Toggle selection")},
        {"a", tr("全选或取消当前结果", "Toggle visible results")},           {"Enter", tr("查看安装计划", "Review plan")},
        {"v", tr("查看个人配置内容", "Preview configuration"), viewer},
        {"F2 / m", tr("管理中心", "Management center"), pages},
        {"F3 / g", tr("全局搜索", "Global search"), pages},
        {"c", tr("折叠 / 展开分类", "Fold / expand categories")},
        {"d", tr("项目详情", "Item details")},
        {"i / s", tr("状态 / 软件来源", "Status / software source")},
        {"x", tr("清除筛选与搜索", "Clear filters and search")},
        {"f / F / r", tr("收藏 / 收藏夹 / 最近", "Star / favorites / recent")},
        {"b / t", tr("后台计划 / 任务", "Background plan / tasks")},
        {"L", tr("切换语言", "Switch language")},
        {tr("/ 或 Ctrl+F", "/ or Ctrl+F"), tr("开始搜索", "Search category")},          {"Backspace", tr("删除一个字符", "Delete character")},
        {"Ctrl+U", tr("清空搜索", "Clear search")},              {"Enter / Esc", tr("确认或取消搜索", "Accept or cancel search")},
        {"Esc / q", tr("退出选择", "Exit picker")},             {"Ctrl+C", tr("直接退出", "Exit immediately")},
    };
    const int count = int(std::ranges::count_if(shortcuts, &Shortcut::show));
    int lines = std::clamp(h - 3, 1, count);
    offset = std::clamp(offset, 0, count - lines);
    Elements rows;
    int i = 0;
    for (auto [keys, action, show] : shortcuts) {
        if (!show || i++ < offset)
            continue;
        rows.push_back(hbox({text(keys) | bold | ftxui::color(accent) | size(WIDTH, EQUAL, w < 40 ? 15 : 19),
                             text(action) | xflex}));
        if (int(rows.size()) == lines)
            break;
    }
    rows.push_back(text(lines == count ? tr("F1 / Esc 关闭", "F1 / Esc Close") : tr("↑↓ 滚动  F1 / Esc 关闭", "↑↓ Scroll  F1 / Esc Close")) | hcenter | bold);
    return window(text(tr(" 快捷键帮助 ", " Keyboard shortcuts ")) | bold, vbox(std::move(rows)) |
                  size(WIDTH, EQUAL, std::clamp(w - 2, 1, 54))) | clear_under | center;
}
} // namespace sl
export namespace sl {
Selection choose(const System &s, const std::vector<Option> &options, const std::vector<Option> &configs,
                 const std::vector<Option> &scripts, std::string_view category, const Manager &manager,
                 std::function<Preview(const std::string &)> viewer = {}) {
    using namespace ftxui;
    if (!interactive())
        throw runtime_error(tr("请选择交互终端，或指定软件、配置、脚本或 --profile", "Use a terminal or specify software, configurations, scripts or --profile"));
    Panel software(options, Page::apps, manager, category), profile(configs, Page::config, manager, category),
        tools(scripts, Page::scripts, manager, category);
    std::array<Panel *, 3> tabs{&software, &profile, &tools};
    int n = int(std::ranges::remove_if(tabs, [](auto p) { return p->items.empty(); }).begin() -
                tabs.begin());
    if (!n)
        return {};
    auto any = [&] { return software.checked || profile.checked || tools.checked; };
    int active = 0;
    bool accepted = false, help = false, rgb = sl::color();
    bool viewing = false;
    int help_offset = 0, view_offset = 0, view_width = 0, view_rows = 1;
    std::string view_title;
    Preview view_text;
    std::vector<ViewRow> view_lines;
    TextSelection selection;
    Box view_box;
    auto screen = App::Fullscreen();
    screen.TrackMouse(true);
    Hub hub(s, manager, tabs, n, active, screen);
    auto tone = [&](int value) {
        return rgb ? Color::RGB(value >> 16, (value >> 8) & 255, value & 255) : Color::Default;
    };
    auto toggle = [&](Panel &panel) {
        if (panel.visible.empty()) return;
        int i = panel.visible[panel.pos];
        panel.toggle(i);
        if (panel.selected[i]) hub.prefs.remember(panel.key(i));
    };
    int start = 0, cat_start = 0;
    bool sidebar = false;
    Box previous, next, categories, entries, search_box, help_button, menu_button, global_button;
    auto component = Renderer([&] {
        auto [w, h] = Terminal::Size();
        auto accent = tone(hub.prefs.accent), ok = tone(hub.prefs.success);
        if (!hub.title.empty() || hub.menu != Hub::Menu::none)
            return hub.render(w, h, accent);
        // A wide glyph from the picker can straddle the viewer border. Render
        // the preview on its own rather than compositing over the picker.
        if (viewing) {
            int box_w = std::clamp(w - 4, 16, 120);
            int inner_w = box_w - 4;
            if (view_width != inner_w) {
                view_lines = wrap_preview(view_text, inner_w, rgb);
                view_width = inner_w;
            }
            view_rows = std::max(1, h - 6);
            view_offset = std::clamp(view_offset, 0, std::max(0, int(view_lines.size()) - view_rows));
            Elements content;
            int end = std::min(view_offset + view_rows, int(view_lines.size()));
            for (int k = view_offset; k < end; ++k) {
                const auto &row = view_lines[k];
                content.push_back(preview_row(row, rgb, selection, view_text.lines[row.source].text.size()));
            }
            std::string range = std::to_string(view_offset + 1) + "–" + std::to_string(end) + "/" +
                                std::to_string(view_lines.size());
            std::string keys;
            if (!selection.message.empty())
                keys = selection.message;
            else if (selection.anchor)
                keys = inner_w >= 52 ? tr("y 复制 · ↑↓ 扩选 · 空格 清除 · q 关闭", "y Copy · ↑↓ Extend · Space Clear · q Close") : tr("y 复制 · 空格 清除", "y Copy · Space Clear");
            else
                keys = inner_w >= 76 ? tr("拖选 / 空格选行 · a 全选 · y 复制 · PgUp/PgDn 翻页 · Esc 关闭", "Drag / Space Select · a All · y Copy · PgUp/PgDn Scroll · Esc Close")
                     : inner_w >= 42 ? tr("拖选 / 空格选行 · y 复制 · q 关闭", "Drag / Space Select · y Copy · q Close") : tr("拖选 · y 复制", "Drag · y Copy");
            auto footer = hbox({text(" " + keys) | ftxui::color(accent) | xflex,
                                text(range + " ") | ftxui::color(ok) | bold});
            return window(text(tr(" 配置内容 · ", " Configuration · ") + view_title + " ") | bold | ftxui::color(accent),
                          vbox({vbox(std::move(content)) | flex | reflect(view_box), separator(), footer})) |
                   size(WIDTH, EQUAL, box_w) | center;
        }
        auto &p = *tabs[active];
        bool big = w >= 78 && h >= 26;
        Elements page;
        if (h >= 10)
            page.push_back(artwork(big ? w : 32, rgb));
        if (h >= 16)
            page.push_back(text(s.description()) | hcenter | dim);
        Elements headings;
        for (int i = 0; i < n; ++i) {
            auto &t = *tabs[i];
            if (w < 42 && i != active) continue;
            auto heading = text(std::string(i == active ? "›" : " ") + t.title(w < 62) + " " +
                                std::to_string(t.checked) + " ");
            if (i == active)
                heading = heading | bold | ftxui::color(accent);
            headings.push_back(heading | reflect(t.tab));
        }
        headings.push_back(filler());
        const bool can_view = viewer && &p == &profile;
        if (manager.wizard) {
            headings.push_back(text(w >= 70 ? tr(" F2 管理 ", " F2 Menu ") : " F2 ") | reflect(menu_button));
            headings.push_back(text(w >= 70 ? tr(" F3 全局 ", " F3 Find ") : "F3 ") | reflect(global_button));
        }
        if (can_view && w >= (n > 1 ? 86 : 34))
            headings.push_back(text(tr(" v 查看配置 ", " v Preview ")) | dim);
        headings.push_back(text(tr(" F1 帮助 ", " F1 Help ")) | ftxui::color(accent) | reflect(help_button));
        page.push_back(hbox(std::move(headings)));
        auto query = p.before_search ? hbox({text(p.query), text("▏") | focus}) | xframe | ftxui::color(accent)
                                    : p.query.empty() ? text(w >= 56 ? tr("搜索名称、分类或描述", "Search name, category or description") : tr("搜索", "Search")) | dim
                                                      : text(p.query);
        page.push_back(hbox({text("‹ ") | reflect(previous), text(p.category(p.cat, w >= 56)) | bold,
                             text(" › ") | reflect(next), query | xflex | reflect(search_box),
                             text(std::to_string(p.visible.empty() ? 0 : p.pos + 1) + "/" +
                                  std::to_string(p.visible.size()))}));
        if (p.status || p.source || p.collapsed || hub.launched) {
            std::string filters;
            if (hub.launched) filters += "t " + hub.status() + " ";
            if (p.status) filters += std::string(p.state_label()) + " ";
            if (p.source) filters += source_label(p.sources[p.source]) + " ";
            if (p.status || p.source) filters += tr("x 清除 ", "x Clear ");
            if (p.collapsed) filters += tr("c 展开分类", "c Expand categories");
            page.push_back(text(filters) | ftxui::color(accent));
        }
        if (h >= 10)
            page.push_back(separator());
        auto footer = details(p, w, h, accent, ok);
        int room = h - int(page.size()) - (big ? 7 : 0) - (h >= 10) - 2;
        if (int(footer.size()) > room) footer.resize(std::max(0, room));
        int count = std::max(1, h - int(page.size()) - (big ? 7 : 0) - int(footer.size()) - (h >= 10));
        auto offset = [&](int pos, int length) {
            return std::clamp(pos - count / 2, 0, std::max(0, length - count));
        };
        start = offset(p.pos, int(p.visible.size()));
        Elements rows, cats;
        sidebar = !p.collapsed && w >= 70 && p.categories.size() > 1;
        if (sidebar) {
            cat_start = offset(p.cat, int(p.categories.size()));
            for (int i = cat_start; i < std::min(cat_start + count, int(p.categories.size())); ++i) {
                auto id = p.categories[i];
                auto indent = id.contains('/') ? "  " : !p.group(id) ? "" : p.folded.contains(id) ? "+ " : "- ";
                auto e = text(std::string(p.cat == i ? "› " : "  ") + indent + p.category(i));
                cats.push_back(p.cat == i ? e | ftxui::color(accent) | bold : e);
            }
        }
        for (int k = start; k < std::min(start + count, int(p.visible.size())); ++k) {
            const auto &i = p.items[p.visible[k]];
            bool mark = p.selected[p.visible[k]];
            const bool focused = k == p.pos;
            auto cursor = text(focused ? "> " : "  ") | ftxui::color(accent) | bold;
            auto name = text(std::string(mark ? "[x] " : "[ ] ") + i.name);
            if (mark)
                name = name | ftxui::color(ok) | bold;
            else if (focused)
                name = name | ftxui::color(accent) | bold;
            Elements fields{cursor, w >= 60 ? name | size(WIDTH, EQUAL, 22) : name | xflex};
            if (w >= 60)
                fields.push_back(text(i.description) | xflex);
            if (hub.prefs.favorite(p.key(p.visible[k]))) fields.push_back(text(" * ") | bold | ftxui::color(accent));
            if (i.installed)
                fields.push_back(text(tr(" 已安装 ", " Installed ")) | ftxui::color(ok));
            auto line = hbox(std::move(fields));
            if (focused)
                line = rgb && Terminal::ColorSupport() >= Terminal::Palette256
                    ? line | bgcolor(tone(hub.prefs.highlight)) | ftxui::color(Color::White) : line | inverted;
            rows.push_back(std::move(line));
        }
        if (rows.empty())
            rows.push_back(text(tr("未找到结果，试试其他关键词或分类", "No results. Try another query or category.")));
        auto list = vbox(std::move(rows)) | flex | reflect(entries);
        if (sidebar)
            list = hbox({vbox(std::move(cats)) | size(WIDTH, EQUAL, 15) | reflect(categories),
                         separator(), list});
        page.push_back(list | flex);
        if (h >= 10)
            page.push_back(separator());
        if (!footer.empty())
            page.push_back(vbox(std::move(footer)));
        auto body = vbox(std::move(page));
        return help ? dbox({body | dim, shortcut_help(w, h, help_offset, accent, n > 1, can_view)}) : body;
    });
    auto handle = [&](Event e) {
        if (e == Event::Custom) {
            hub.refresh();
            return true;
        }
        auto &p = *tabs[active];
        std::string key = e.is_character() ? e.character() : "";
        if (e == Event::CtrlC) {
            screen.Exit();
            return true;
        }
        if (viewing) {
            bool up = e == Event::ArrowUp || key == "k";
            bool down = e == Event::ArrowDown || key == "j";
            if (!e.is_mouse())
                selection.message.clear();
            if (e == Event::Escape || key == "q" || key == "v") {
                viewing = false;
                selection = {};
                view_lines.clear();
                view_text.lines.clear();
            } else if (key == "y" || key == "c") {
                selection.message = copy_text(selection.selected(view_text));
            } else if (key == "a") {
                selection.select_lines(view_text, 0, true);
            } else if (key == " ") {
                if (selection.anchor)
                    selection = {};
                else
                    selection.select_lines(view_text, view_lines.empty() ? 0 : view_lines[view_offset].source, false);
            } else if (selection.anchor && (up || down)) {
                selection.extend(view_text, up ? -1 : 1, view_lines, view_offset, view_rows);
            } else if (up || down)
                view_offset += up ? -1 : 1;
            else if (e == Event::PageUp)
                view_offset -= view_rows;
            else if (e == Event::PageDown)
                view_offset += view_rows;
            else if (e == Event::Home)
                view_offset = 0;
            else if (e == Event::End)
                view_offset = std::max(0, int(view_lines.size()) - view_rows);
            else if (e.is_mouse()) {
                auto m = e.mouse();
                if (m.button == Mouse::WheelUp)
                    --view_offset;
                else if (m.button == Mouse::WheelDown)
                    ++view_offset;
                else
                    selection.mouse(m, view_box, view_lines, view_offset, view_rows);
            }
            view_offset = std::clamp(view_offset, 0, std::max(0, int(view_lines.size()) - view_rows));
            return true;
        }
        if (!help && hub.event(e, key)) return true;
        if (e == Event::F1) {
            help = !help;
            help_offset = 0;
            return true;
        }
        if (help) {
            if (e == Event::Escape || key == "q")
                help = false;
            else if (e == Event::ArrowUp || key == "k")
                --help_offset;
            else if (e == Event::ArrowDown || key == "j")
                ++help_offset;
            else if (e.is_mouse()) {
                auto m = e.mouse();
                if (m.button == Mouse::WheelUp || m.button == Mouse::WheelDown)
                    help_offset += m.button == Mouse::WheelUp ? -1 : 1;
                else if (m.button == Mouse::Left && m.motion == Mouse::Pressed)
                    help = false;
            }
            return true;
        }
        if (e == Event::CtrlF || (!p.before_search && key == "/")) {
            p.begin_search();
            return true;
        }
        if (e == Event::CtrlU) {
            p.query.clear();
            p.filter();
            return true;
        }
        if (e == Event::Tab || e == Event::TabReverse) {
            active = (active + n + (e == Event::Tab ? 1 : -1)) % n;
            return true;
        }
        if (e.is_mouse()) {
            auto m = e.mouse();
            auto hit = [&](const Box &box) { return box.Contain(m.x, m.y); };
            bool over_categories = sidebar && hit(categories);
            if (m.button == Mouse::WheelUp || m.button == Mouse::WheelDown) {
                int delta = m.button == Mouse::WheelUp ? -1 : 1;
                if (over_categories || hit(previous) || hit(next))
                    p.change_category(delta);
                else
                    p.move(delta);
            } else if (m.motion == Mouse::Moved && hit(entries)) {
                int row = start + m.y - entries.y_min;
                if (row < int(p.visible.size())) p.pos = row;
            } else if (m.button == Mouse::Left && m.motion == Mouse::Pressed) {
                if (manager.wizard && (hit(menu_button) || hit(global_button))) {
                    hub.section = p.page;
                    hub.open(hit(menu_button) ? Hub::Menu::sections : Hub::Menu::global);
                    return true;
                }
                if (hit(help_button)) {
                    help = true;
                    help_offset = 0;
                    return true;
                }
                if (hit(search_box)) {
                    p.begin_search();
                    return true;
                }
                for (int i = 0; i < n; ++i)
                    if ((Terminal::Size().dimx >= 42 || active == i) && hit(tabs[i]->tab)) {
                        active = i;
                        return true;
                    }
                p.before_search.reset();
                if (hit(previous) || hit(next))
                    p.change_category(hit(previous) ? -1 : 1);
                else if (over_categories) {
                    int row = cat_start + m.y - categories.y_min;
                    if (row < int(p.categories.size())) {
                        p.cat = row;
                        if (p.group(p.categories[row]) && m.x < categories.x_min + 4) p.fold();
                        else p.filter();
                    }
                } else if (hit(entries)) {
                    int row = start + m.y - entries.y_min;
                    if (row < int(p.visible.size())) {
                        p.pos = row;
                        toggle(p);
                    }
                }
            }
            return true;
        }
        if (p.before_search) {
            if (e == Event::Escape || e == Event::Return) {
                if (e == Event::Escape)
                    p.cancel_search();
                else
                    p.before_search.reset();
                return true;
            }
            if (e == Event::Backspace)
                erase_character(p.query);
            else if (!key.empty())
                p.query += key;
            else
                return true;
            p.filter();
            return true;
        }
        if (e == Event::Escape || key == "q")
            screen.Exit();
        else if (e == Event::Return) {
            if (any()) {
                accepted = true;
                screen.Exit();
            }
        } else if (key == " ") toggle(p);
        else if (key == "c") p.fold();
        else if (key == "L") hub.language();
        else if (key == "i") p.cycle_status();
        else if (key == "s" && &p == &software) {
            p.source = (p.source + 1) % int(p.sources.size());
            p.filter();
        } else if (key == "x") {
            p.query.clear();
            p.status = p.source = p.cat = 0;
            p.filter();
        } else if (key == "d" && !p.visible.empty()) hub.details(p, p.visible[p.pos]);
        else if (key == "f" && !p.visible.empty()) hub.prefs.toggle(p.key(p.visible[p.pos]));
        else if (key == "F") hub.open(Hub::Menu::favorites);
        else if (key == "r") hub.open(Hub::Menu::recent);
        else if (key == "m" && manager.wizard) {
            hub.section = p.page;
            hub.open(Hub::Menu::sections);
        } else if (key == "g" && manager.wizard) hub.open(Hub::Menu::global);
        else if (key == "t") {
            hub.section = Page::tasks;
            hub.open(Hub::Menu::actions);
        } else if (key == "b") {
            if (!any()) hub.show(tr("后台计划", "Background plan"), {tr("请先勾选项目", "Select items first")});
            else hub.run(tr("后台计划", "Background plan"), manager.setup({software.result(), profile.result(), tools.result()}), true);
        } else if (key == "a")
            p.all();
        else if (key == "v" && viewer && tabs[active] == &profile && !p.visible.empty()) {
            const auto &item = p.items[p.visible[p.pos]];
            view_title = item.name;
            try {
                view_text = viewer(item.id);
            } catch (const std::exception &error) {
                view_text.lines = {{std::string(tr("无法查看配置：", "Cannot preview configuration: ")) + error.what()}};
            }
            viewing = true;
            view_offset = 0;
            view_width = 0;
        } else if (key == "j" || e == Event::ArrowDown)
            p.move(1);
        else if (key == "k" || e == Event::ArrowUp)
            p.move(-1);
        else if (e == Event::ArrowLeft || key == "h")
            p.change_category(-1);
        else if (e == Event::ArrowRight || key == "l")
            p.change_category(1);
        return true;
    };
    component |= CatchEvent([&](Event e) {
        try {
            return handle(std::move(e));
        } catch (const std::exception &error) {
            hub.show(tr("操作失败", "Action failed"), {error.what()});
            return true;
        }
    });
    screen.Loop(component);
    return accepted ? Selection{software.result(), profile.result(), tools.result()} : Selection{};
}
} // namespace sl
