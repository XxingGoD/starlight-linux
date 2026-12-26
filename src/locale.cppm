module;
#include <cstdlib>
#include <string_view>
export module starlight.locale;

namespace sl {
bool use_english = [] {
    auto lang = std::getenv("STARLIGHT_LANG");
    return lang && std::string_view(lang) == "en";
}();
}

export namespace sl {
bool english() { return use_english; }
void set_english(bool en) {
    use_english = en;
    // Keep independently launched previews and installers in the same language.
    setenv("STARLIGHT_LANG", en ? "en" : "zh", 1);
}
const char *tr(const char *zh, const char *en) { return english() ? en : zh; }
} // namespace sl
