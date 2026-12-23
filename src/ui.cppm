module;
#include <algorithm>
#include <array>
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
std::string breadcrumb(std::string_view id) {
    std::string title;
    auto parent = parent_category(id);
    if (parent != id) {
        title = category_label(parent);
        title += " / ";
    }
    title += category_label(id);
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
struct Panel {
    const std::vector<Option> &items;
    const char *title, *short_title;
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
    Panel(const std::vector<Option> &opts, const char *name, const char *brief, std::string_view scope)
        : items(opts), title(name), short_title(brief), categories{scope}, selected(opts.size()) {
        auto add = [&](std::string_view id) {
            if (!std::ranges::contains(categories, id))
                categories.push_back(id);
        };
        for (const auto &i : items) {
            if (scope.empty())
                add(parent_category(i.category));
            add(i.category);
        }
        filter();
    }
    std::string category(int i, bool full = false) const {
        if (categories[i].empty())
            return std::string("全部") + short_title;
        return full ? breadcrumb(categories[i]) : std::string(category_label(categories[i]));
    }
    void filter() {
        visible.clear();
        pos = 0;
        if (!query.empty() && search_index.empty())
            search_index.resize(items.size());
        const CatalogFilter match(categories[cat], query);
        for (int j = 0; j < int(items.size()); ++j)
            if (match(items[j], search_index.empty() ? nullptr : &search_index[j]))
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
        pos = before_search->pos;
        before_search.reset();
    }
    void change_category(int delta) {
        int n = int(categories.size());
        cat = (cat + n + delta) % n;
        filter();
    }
    void move(int delta) { pos = std::clamp(pos + delta, 0, std::max(0, int(visible.size()) - 1)); }
    void toggle() {
        if (visible.empty())
            return;
        int i = visible[pos];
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
            message = "没有可选文本";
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
            heading.push_back(text("已勾选  ") | ftxui::color(ok));
        if (package)
            heading.push_back(text(item.installed ? "已安装" : "未安装"));
        rows.push_back(hbox(std::move(heading)));
    }
    append_lines(rows, item.description, w, h >= 14 ? 2 : 1, Color::Default);
    if (!package && h >= 10)
        append_lines(rows, "目标：" + item.target, w, h >= 12 ? 2 : 1, Color::Default);
    Elements links;
    if (h >= (package ? 10 : 11)) {
        auto url = item.homepage;
        auto caption = url.starts_with("https://github.com/") ? "GitHub：" : "官网：";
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
            append_lines(rows, "来源 / 依赖：" + item.hint, w, lines, accent);
        else
            append_lines(rows, item.hint, w, lines, accent);
    }
    for (auto &line : links)
        rows.push_back(std::move(line));
    return rows;
}
Element shortcut_help(int w, int h, int &offset, Color accent, bool pages, bool viewer) {
    struct Shortcut {
        std::string_view keys, action;
        bool show = true;
    };
    const Shortcut shortcuts[] = {
        {"↑ ↓ / k j", "移动光标"},           {"← → / h l", "切换分类"},
        {"Tab / Shift+Tab", "切换页面", pages}, {"Space", "勾选或取消"},
        {"a", "全选或取消当前结果"},           {"Enter", "查看安装计划"},
        {"v", "查看个人配置内容", viewer},
        {"/ 或 Ctrl+F", "开始搜索"},          {"Backspace", "删除一个字符"},
        {"Ctrl+U", "清空搜索"},              {"Enter / Esc", "确认或取消搜索"},
        {"Esc / q", "退出选择"},             {"Ctrl+C", "直接退出"},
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
    rows.push_back(text(lines == count ? "F1 / Esc 关闭" : "↑↓ 滚动  F1 / Esc 关闭") | hcenter | bold);
    return window(text(" 快捷键帮助 ") | bold, vbox(std::move(rows)) |
                  size(WIDTH, EQUAL, std::clamp(w - 2, 1, 44))) | clear_under | center;
}
} // namespace sl
export namespace sl {
Selection choose(const System &s, const std::vector<Option> &options, const std::vector<Option> &configs,
                 const std::vector<Option> &scripts, std::string_view category,
                 std::function<Preview(const std::string &)> viewer = {}) {
    using namespace ftxui;
    if (!interactive())
        throw runtime_error("请选择交互终端，或指定软件、配置、脚本或 --profile");
    Panel software(options, "软件中心", "软件", category), profile(configs, "个人配置", "配置", category),
        tools(scripts, "脚本工具", "脚本", category);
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
    auto accent = rgb ? Color::RGB(84, 210, 248) : Color::Default;
    auto ok = rgb ? Color::RGB(103, 221, 173) : Color::Default;
    auto screen = App::Fullscreen();
    screen.TrackMouse(true);
    int start = 0, cat_start = 0;
    bool sidebar = false;
    Box previous, next, categories, entries, search_box, help_button;
    auto component = Renderer([&] {
        auto [w, h] = Terminal::Size();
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
                keys = inner_w >= 52 ? "y 复制 · ↑↓ 扩选 · 空格 清除 · q 关闭" : "y 复制 · 空格 清除";
            else
                keys = inner_w >= 76 ? "拖选 / 空格选行 · a 全选 · y 复制 · PgUp/PgDn 翻页 · Esc 关闭"
                     : inner_w >= 42 ? "拖选 / 空格选行 · y 复制 · q 关闭" : "拖选 · y 复制";
            auto footer = hbox({text(" " + keys) | ftxui::color(accent) | xflex,
                                text(range + " ") | ftxui::color(ok) | bold});
            return window(text(" 配置内容 · " + view_title + " ") | bold | ftxui::color(accent),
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
            auto heading =
                text(std::string(i == active ? "›" : " ") + (w >= 45 ? t.title : t.short_title) + " " +
                     std::to_string(t.checked) + " ");
            if (i == active)
                heading = heading | bold | ftxui::color(accent);
            headings.push_back(heading | reflect(t.tab));
        }
        headings.push_back(filler());
        const bool can_view = viewer && &p == &profile;
        if (n > 1 && w >= 70)
            headings.push_back(text(" Tab 切换 ") | dim);
        if (can_view && w >= (n > 1 ? 60 : 34))
            headings.push_back(text(" v 查看配置 ") | dim);
        headings.push_back(text(" F1 帮助 ") | ftxui::color(accent) | reflect(help_button));
        page.push_back(hbox(std::move(headings)));
        auto query = p.before_search ? hbox({text(p.query), text("▏") | focus}) | xframe | ftxui::color(accent)
                                    : p.query.empty() ? text(w >= 56 ? "搜索名称、分类或描述" : "搜索") | dim
                                                      : text(p.query);
        page.push_back(hbox({text("‹ ") | reflect(previous), text(p.category(p.cat, w >= 56)) | bold,
                             text(" › ") | reflect(next), query | xflex | reflect(search_box),
                             text(std::to_string(p.visible.empty() ? 0 : p.pos + 1) + "/" +
                                  std::to_string(p.visible.size()))}));
        if (h >= 10)
            page.push_back(separator());
        auto footer = details(p, w, h, accent, ok);
        int count = std::max(1, h - int(page.size()) - (big ? 7 : 0) - int(footer.size()) - (h >= 10));
        auto offset = [&](int pos, int length) {
            return std::clamp(pos - count / 2, 0, std::max(0, length - count));
        };
        start = offset(p.pos, int(p.visible.size()));
        Elements rows, cats;
        sidebar = w >= 70 && p.categories.size() > 1;
        if (sidebar) {
            cat_start = offset(p.cat, int(p.categories.size()));
            for (int i = cat_start; i < std::min(cat_start + count, int(p.categories.size())); ++i) {
                auto indent = p.categories[i].contains('/') ? "  " : "";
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
            if (i.installed)
                fields.push_back(text(" 已安装 ") | ftxui::color(ok));
            auto line = hbox(std::move(fields));
            if (focused)
                line = rgb ? line | bgcolor(Color::RGB(29, 49, 66)) | ftxui::color(Color::White)
                           : line | inverted;
            rows.push_back(std::move(line));
        }
        if (rows.empty())
            rows.push_back(text("未找到结果，试试其他关键词或分类"));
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
    component |= CatchEvent([&](Event e) {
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
            } else if (m.button == Mouse::Left && m.motion == Mouse::Pressed) {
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
                    if (hit(tabs[i]->tab)) {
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
                        p.filter();
                    }
                } else if (hit(entries)) {
                    int row = start + m.y - entries.y_min;
                    if (row < int(p.visible.size())) {
                        p.pos = row;
                        p.toggle();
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
            if (e == Event::Backspace && !p.query.empty()) {
                size_t end = p.query.size() - 1;
                while (end && ((p.query[end] & 192) == 128))
                    --end;
                p.query.resize(end);
            } else if (!key.empty())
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
        } else if (key == " ")
            p.toggle();
        else if (key == "a")
            p.all();
        else if (key == "v" && viewer && tabs[active] == &profile && !p.visible.empty()) {
            const auto &item = p.items[p.visible[p.pos]];
            view_title = item.name;
            try {
                view_text = viewer(item.id);
            } catch (const std::exception &error) {
                view_text.lines = {{std::string("无法查看配置：") + error.what()}};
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
    });
    screen.Loop(component);
    return accepted ? Selection{software.result(), profile.result(), tools.result()} : Selection{};
}
} // namespace sl
