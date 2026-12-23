module;
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>
export module starlight.environment;
import starlight.core;

namespace sl {
struct SearchPath {
    Strings directories;
    std::size_t duplicates = 0, relative = 0;
    void add(std::string_view component) {
        if (!component.starts_with('/')) {
            ++relative;
            return;
        }
        while (component.size() > 1 && component.back() == '/')
            component.remove_suffix(1);
        if (std::ranges::contains(directories, component))
            ++duplicates;
        else
            directories.emplace_back(component);
    }
    void parse(std::string_view value) {
        for (;;) {
            auto i = value.find(':');
            add(value.substr(0, i));
            if (i == value.npos)
                break;
            value.remove_prefix(i + 1);
        }
    }
};
std::string quoted_path(std::string_view value, bool fish) {
    std::string out = "'";
    for (char c : value) {
        if (c == '\'')
            out += fish ? "\\'" : "'\\''";
        else if (fish && c == '\\')
            out += "\\\\";
        else
            out += c;
    }
    return out + "'";
}
} // namespace sl
export namespace sl {
// Emit a shell statement only on explicit request. No startup files are rewritten.
void print_path(const System &s, const std::string &shell) {
    bool fish = shell == "fish";
    if (!fish && shell != "sh" && shell != "bash" && shell != "zsh" && !shell.empty())
        throw runtime_error("--shell 支持 sh、bash、zsh 或 fish");
    SearchPath path;
    path.add(s.bin.native());
    path.parse(env("PATH"));
    for (auto dir : {".xlings/bin", ".xlings/subos/current/bin", ".cargo/bin", "go/bin",
                     ".local/share/pnpm", ".npm-global/bin", ".dotnet/tools"}) {
        auto p = s.home / dir;
        if (!p.native().contains(':') && fs::is_directory(p))
            path.add(p.native());
    }
    std::string line;
    for (auto &dir : path.directories) {
        if (dir.find_first_of("\n\r") != dir.npos)
            throw runtime_error("PATH 目录不能包含换行符");
        if (!line.empty())
            line += fish ? ' ' : ':';
        line += fish ? quoted_path(dir, true) : dir;
    }
    if (fish)
        std::cout << "set -gx PATH " << line;
    else if (shell.empty())
        std::cout << line;
    else
        std::cout << "export PATH=" << quoted_path(line, false);
    std::cout << '\n';
}
void doctor(const System &s, const Strings &names) {
    SearchPath path;
    path.parse(env("PATH"));
    std::cout << s.description() << "\nPATH · 独立目录 " << path.directories.size() << " · 重复 "
              << path.duplicates << " · 空或相对路径 " << path.relative << '\n';
    if (!std::ranges::contains(path.directories, s.bin.string()))
        progress("用户命令目录未在 PATH 中：" + s.bin.string());
    else if (path.directories.front() != s.bin.string())
        progress("用户命令目录不在首位：" + s.bin.string());
    for (auto &name : names)
        if (name.empty() || name.contains('/'))
            throw runtime_error("诊断参数应为命令名：" + name);
    std::map<std::string, Strings> found;
    std::size_t broken = 0, conflicts = 0;
    auto inspect = [&](const fs::path &file) {
        std::error_code ec;
        auto status = fs::status(file, ec);
        if (ec) {
            if (fs::is_symlink(fs::symlink_status(file, ec))) {
                ++broken;
                progress("无法解析链接：" + file.string());
            }
            return;
        }
        if (!fs::is_regular_file(status) || access(file.c_str(), X_OK))
            return;
        auto &list = found[file.filename().string()];
        for (const auto &other : list)
            if (fs::equivalent(file, other, ec))
                return;
        list.push_back(file.string());
    };
    std::set<fs::path> scanned;
    for (auto &dir : path.directories) {
        std::error_code ec;
        auto real = fs::canonical(dir, ec);
        if (ec || !fs::is_directory(real, ec)) {
            progress("目录不可用：" + dir);
            continue;
        }
        if (!scanned.insert(real).second)
            continue;
        if (!names.empty()) {
            for (auto &name : names)
                inspect(fs::path(dir) / name);
        } else {
            fs::directory_iterator it(dir, ec), end;
            for (; !ec && it != end; it.increment(ec))
                inspect(it->path());
            if (ec)
                progress("目录读取失败：" + dir);
        }
    }
    for (auto &name : names)
        if (!found.contains(name))
            progress("未找到：" + name);
    for (auto &[name, files] : found) {
        if (files.size() > 1)
            ++conflicts;
        else if (names.empty())
            continue;
        std::cout << (files.size() > 1 ? "冲突 " : "可用 ") << name << " → " << files.front() << '\n';
        for (std::size_t i = 1; i < files.size(); ++i)
            progress("被遮蔽：" + files[i]);
    }
    std::cout << "命令冲突 " << conflicts << " · 无法解析链接 " << broken
              << " · 仅检查 PATH 中的文件，未修改环境。\n";
}
} // namespace sl
