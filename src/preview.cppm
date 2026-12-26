module;
#include <charconv>
#include <cctype>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
export module starlight.preview;
import starlight.locale;

export namespace sl {
struct Ink {
    int fg = -1, bg = -1;
    bool bold = false;
};

struct PreviewLine {
    std::string text;
    int number = 0; // Metadata has no source line number.

    // Keep the source byte-for-byte. Both terminal renderers consume these runs,
    // before wrapping, so a continuation never has to guess its syntax again.
    template<class Emit> void highlight(Emit emit) const {
        constexpr Ink label{0x54d2f8, -1, true}, title{0xe2c4ff, -1, true}, path{0x67ddad};
        constexpr Ink section{0xffc777, -1, true}, comment{0x94a3b8}, key{0x82caff};
        constexpr Ink literal{0xb1e594}, number_ink{0xffb477}, keyword{0xd3a1ff, -1, true};
        constexpr Ink variable{0xff97bd}, symbol{0x89b4ca}, option{0x66e1dc};
        std::string_view s = text;
        if (!number) {
            constexpr std::string_view left = "── ", right = " ──";
            const std::string_view separator = tr("：", ":");
            if (s.starts_with(left) && s.ends_with(right)) {
                emit(left, label);
                emit(s.substr(left.size(), s.size() - left.size() - right.size()), Ink{path.fg, -1, true});
                emit(right, label);
            } else if (s.starts_with("  /")) {
                emit(s, path);
            } else if (s.starts_with("…") || s.starts_with(tr("（", "(")) || s.starts_with("[") ||
                       s.starts_with(tr("无法", "Cannot"))) {
                emit(s, section);
            } else if (auto colon = s.find(separator); colon != s.npos) {
                auto split = colon + separator.size();
                emit(s.substr(0, split), label);
                emit(s.substr(split), s.starts_with(tr("个人配置", "Personal configuration")) ? title
                                     : s.starts_with(tr("说明", "Description")) ? Ink{} : path);
            } else {
                emit(s, Ink{});
            }
            return;
        }
        auto take = [&](size_t n, Ink ink) {
            emit(s.substr(0, n), ink);
            s.remove_prefix(n);
        };
        auto word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c >= 128; };
        auto variable_size = [&](std::string_view value) {
            if (value.starts_with("${")) {
                auto close = value.find('}');
                if (close != value.npos)
                    return close + 1;
            }
            size_t n = 1;
            while (n < value.size() && word(value[n]))
                ++n;
            return n;
        };
        bool first = true;
        while (!s.empty()) {
            char c = s.front();
            if (c == ' ' || c == '\t') {
                auto n = s.find_first_not_of(" \t");
                take(n == s.npos ? s.size() : n, {});
                continue;
            }
            if (c == '#' && !first && s.size() >= 7 && (s.size() == 7 || !word(s[7]))) {
                unsigned rgb;
                auto [end, ec] = std::from_chars(s.data() + 1, s.data() + 7, rgb, 16);
                if (ec == std::errc{} && end == s.data() + 7) {
                    auto brightness = 299 * (rgb >> 16) + 587 * ((rgb >> 8) & 255) + 114 * (rgb & 255);
                    take(7, {brightness >= 128000 ? 0x101417 : 0xffffff, int(rgb), true});
                    continue;
                }
            }
            if (c == '#' || (first && c == ';') || s.starts_with("//") || s.starts_with("<!--") ||
                (s.starts_with("--") && (s.size() == 2 || !word(s[2])))) {
                emit(s, comment);
                break;
            }
            if (first && c == '[') {
                auto end = s.find(s.starts_with("[[") ? "]]" : "]");
                if (end != s.npos) {
                    take(end + (s.starts_with("[[") ? 2 : 1), section);
                    first = false;
                    continue;
                }
            }
            bool leading = first;
            first = false;
            if (c == '"' || c == '\'' || c == '`') {
                size_t n = 1;
                while (n < s.size()) {
                    char current = s[n++];
                    if (current == c)
                        break;
                    if (current == '\\' && n < s.size())
                        ++n;
                }
                auto next = s.find_first_not_of(" \t", n);
                if (next != s.npos && (s[next] == ':' || s[next] == '=')) {
                    take(n, key);
                    continue;
                }
                // Shell and prompt variables may occur inside quoted strings.
                for (size_t k = 1; k < n;) {
                    auto len = s[k] == '$' ? variable_size(s.substr(k, n - k)) : 0;
                    if (len > 1) {
                        if (k)
                            take(k, literal);
                        n -= k;
                        take(len, variable);
                        n -= len;
                        k = 0;
                    } else {
                        k += s[k] == '\\' ? 2 : 1;
                    }
                }
                if (n)
                    take(n, literal);
            } else if (c == '$') {
                take(variable_size(s), variable);
            } else if (word(c) || c == '-' || c == '+') {
                size_t n = 1;
                while (n < s.size() && (word(s[n]) || s[n] == '-' || s[n] == '.'))
                    ++n;
                auto token = s.substr(0, n);
                auto next = s.find_first_not_of(" \t", n);
                auto digit = [](unsigned char ch) { return std::isdigit(ch); };
                Ink ink;
                if (next != s.npos && (s[next] == '=' || s[next] == ':'))
                    ink = key;
                else if (digit(c) || ((c == '-' || c == '+') && n > 1 && digit(s[1])))
                    ink = number_ink;
                else if (token == "true" || token == "yes" || token == "on")
                    ink = {0x67ddad, -1, true};
                else if (token == "false" || token == "no" || token == "off" || token == "null" || token == "nil")
                    ink = {0xff8c9e, -1, true};
                else if (token == "if" || token == "else" || token == "then" || token == "end" || token == "fi" ||
                         token == "for" || token == "in" || token == "do" || token == "done" || token == "function" ||
                         token == "return" || token == "local" || token == "export" || token == "and" || token == "or")
                    ink = keyword;
                else if (c == '-' && n > 1)
                    ink = option;
                else if (leading || (next != s.npos && s[next] == '('))
                    ink = key;
                take(n, ink);
            } else {
                take(1, symbol);
            }
        }
    }
};

struct Preview {
    std::vector<PreviewLine> lines;
    void print(bool colored) const {
        for (auto &line : lines) {
            if (!colored) {
                std::cout << line.text << '\n';
                continue;
            }
            line.highlight([](std::string_view part, Ink ink) {
                if (part.empty())
                    return;
                auto rgb = [](int code, int value) {
                    std::cout << "\033[" << code << ";2;" << (value >> 16) << ';' << ((value >> 8) & 255)
                              << ';' << (value & 255) << 'm';
                };
                if (ink.bold)
                    std::cout << "\033[1m";
                if (ink.fg >= 0)
                    rgb(38, ink.fg);
                if (ink.bg >= 0)
                    rgb(48, ink.bg);
                std::cout << part;
                if (ink.bold || ink.fg >= 0 || ink.bg >= 0)
                    std::cout << "\033[0m";
            });
            std::cout << '\n';
        }
    }
};
} // namespace sl
