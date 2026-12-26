module;
#include <cerrno>
#include <iostream>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>
export module starlight.clipboard;
import starlight.core;
import starlight.locale;

namespace sl {
// Pass the exact bytes on stdin, never in a process argument or a named file.
bool clipboard_helper(const Strings &command, std::string_view data) {
    if (executable(command.front()).empty())
        return false;
    struct Input {
        int fd = memfd_create("starlight-copy", MFD_CLOEXEC);
        ~Input() { if (fd >= 0) close(fd); }
    } input;
    if (input.fd < 0)
        return false;
    while (!data.empty()) {
        auto n = write(input.fd, data.data(), data.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        data.remove_prefix(n);
    }
    return lseek(input.fd, 0, SEEK_SET) == 0 && run(command, true, nullptr, input.fd) == 0;
}

// Write-only OSC 52 works over SSH when enabled by the terminal. There is no
// acknowledgement, so report sending the request, not clipboard success.
void terminal_copy(std::string_view data) {
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output = "\033]52;c;";
    output.reserve(8 + (data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        auto byte = [&](size_t j) { return j < data.size() ? static_cast<unsigned char>(data[j]) : 0; };
        auto n = (byte(i) << 16) | (byte(i + 1) << 8) | byte(i + 2);
        output += alphabet[n >> 18];
        output += alphabet[(n >> 12) & 63];
        output += i + 1 < data.size() ? alphabet[(n >> 6) & 63] : '=';
        output += i + 2 < data.size() ? alphabet[n & 63] : '=';
    }
    std::cout << output << '\a' << std::flush;
}
} // namespace sl

export namespace sl {
std::string copy_text(std::string_view data) {
    if (data.empty())
        return tr("请先拖选或按空格选行", "Drag to select text or press Space to select a line first");
    if ((!env("WAYLAND_DISPLAY").empty() && clipboard_helper({"wl-copy", "--type", "text/plain;charset=utf-8"}, data)) ||
        (!env("DISPLAY").empty() && (clipboard_helper({"xclip", "-selection", "clipboard", "-in"}, data) ||
                                    clipboard_helper({"xsel", "--clipboard", "--input"}, data))))
        return tr("已复制到剪贴板", "Copied to clipboard");
    terminal_copy(data);
    return tr("已发送 OSC 52 · 需终端允许复制", "OSC 52 sent · Your terminal must allow copying");
}
} // namespace sl
