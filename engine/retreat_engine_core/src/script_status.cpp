#include "retreat_engine_core/script_status.hpp"

#include <string_view>

namespace retreat::engine_core {

namespace {

void append_unicode_escape(std::string& out, unsigned code_point) {
    constexpr std::string_view digits = "0123456789abcdef";
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) {
        out += digits[(code_point >> static_cast<unsigned>(shift)) & 0xFU];
    }
}

// Escapes text for a JSON string: quotes, backslashes and control characters, as Rust's `is_control()` sees them
// (U+0000-U+001F, U+007F and the C1 range U+0080-U+009F, which UTF-8 writes as 0xC2 0x80-0x9F).
std::string json_escape(const std::string& text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char character = text[index];
        const auto byte = static_cast<unsigned char>(character);
        switch (character) {
            case '"':
                escaped += "\\\"";
                break;
            case '\\':
                escaped += "\\\\";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            default:
                if (byte < 0x20U || byte == 0x7FU) {
                    append_unicode_escape(escaped, byte);
                } else if (byte == 0xC2U && index + 1 < text.size() &&
                           static_cast<unsigned char>(text[index + 1]) >= 0x80U &&
                           static_cast<unsigned char>(text[index + 1]) <= 0x9FU) {
                    append_unicode_escape(escaped, static_cast<unsigned char>(text[index + 1]));
                    ++index;
                } else {
                    escaped += character;
                }
        }
    }
    return escaped;
}

}  // namespace

std::string script_status_json(const std::optional<ScriptProgress>& progress) {
    if (!progress) {
        return R"({"script":"none"})";
    }
    switch (progress->kind) {
        case ScriptProgress::Kind::Running:
            return R"({"script":"running","line":)" + std::to_string(progress->last_line) + "}";
        case ScriptProgress::Kind::Passed:
            return R"({"script":"passed"})";
        case ScriptProgress::Kind::Failed:
            return R"({"script":"failed","failure":")" + json_escape(progress->failure) + R"("})";
    }
    return R"({"script":"none"})";
}

}  // namespace retreat::engine_core
