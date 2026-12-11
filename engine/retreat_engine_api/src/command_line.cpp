#include "retreat_engine_api/command_line.hpp"

#include <cstddef>
#include <cstdint>

namespace retreat::engine_api {

namespace {

// Decodes the UTF-8 sequence at `text[index]`. Malformed bytes decode as themselves (never whitespace).
struct Decoded {
    std::uint32_t code_point = 0;
    std::size_t length = 1;
};

Decoded decode_at(std::string_view text, std::size_t index) {
    const auto byte = static_cast<std::uint8_t>(text[index]);
    std::size_t length = 1;
    std::uint32_t code_point = byte;
    if (byte >= 0xF0U) {
        length = 4;
        code_point = byte & 0x07U;
    } else if (byte >= 0xE0U) {
        length = 3;
        code_point = byte & 0x0FU;
    } else if (byte >= 0xC0U) {
        length = 2;
        code_point = byte & 0x1FU;
    }
    if (length == 1 || index + length > text.size()) {
        return Decoded{.code_point = byte, .length = 1};
    }
    for (std::size_t offset = 1; offset < length; ++offset) {
        const auto next = static_cast<std::uint8_t>(text[index + offset]);
        if ((next & 0xC0U) != 0x80U) {
            return Decoded{.code_point = byte, .length = 1};
        }
        code_point = (code_point << 6U) | (next & 0x3FU);
    }
    return Decoded{.code_point = code_point, .length = length};
}

// Unicode White_Space, the set Rust's `char::is_whitespace` uses.
bool is_white_space(std::uint32_t code_point) {
    if (code_point >= 0x09 && code_point <= 0x0D) {
        return true;
    }
    if (code_point >= 0x2000 && code_point <= 0x200A) {
        return true;
    }
    switch (code_point) {
        case 0x20:
        case 0x85:
        case 0xA0:
        case 0x1680:
        case 0x2028:
        case 0x2029:
        case 0x202F:
        case 0x205F:
        case 0x3000:
            return true;
        default:
            return false;
    }
}

// The length of the whitespace character at `index`, or 0 when it is not whitespace.
std::size_t white_space_length_at(std::string_view text, std::size_t index) {
    const Decoded decoded = decode_at(text, index);
    return is_white_space(decoded.code_point) ? decoded.length : 0;
}

}  // namespace

std::string_view trim_start_white_space(std::string_view text) {
    std::size_t index = 0;
    while (index < text.size()) {
        const std::size_t skip = white_space_length_at(text, index);
        if (skip == 0) {
            break;
        }
        index += skip;
    }
    return text.substr(index);
}

std::string_view trim_white_space(std::string_view text) {
    text = trim_start_white_space(text);
    // Walk forward to find where the trailing whitespace run starts (UTF-8 cannot be scanned backwards cheaply).
    std::size_t index = 0;
    std::size_t end_of_content = 0;
    while (index < text.size()) {
        const Decoded decoded = decode_at(text, index);
        index += decoded.length;
        if (!is_white_space(decoded.code_point)) {
            end_of_content = index;
        }
    }
    return text.substr(0, end_of_content);
}

std::optional<SplitText> split_once_white_space(std::string_view text) {
    std::size_t index = 0;
    while (index < text.size()) {
        if (const std::size_t length = white_space_length_at(text, index); length > 0) {
            return SplitText{.before = text.substr(0, index), .after = text.substr(index + length)};
        }
        index += decode_at(text, index).length;
    }
    return std::nullopt;
}

std::optional<ParsedCommandLine> parse_command_line(std::string_view line) {
    ParsedCommandLine parsed;
    bool have_id = false;
    std::size_t index = 0;
    while (index < line.size()) {
        if (const std::size_t skip = white_space_length_at(line, index); skip > 0) {
            index += skip;
            continue;
        }
        const std::size_t word_start = index;
        while (index < line.size() && white_space_length_at(line, index) == 0) {
            index += decode_at(line, index).length;
        }
        const std::string_view word = line.substr(word_start, index - word_start);
        if (!have_id) {
            // The first word decides: a comment line starts with '#' after the leading whitespace.
            if (word.front() == command_comment_prefix) {
                return std::nullopt;
            }
            parsed.id = std::string(word);
            have_id = true;
        } else {
            parsed.args.emplace_back(word);
        }
    }
    if (!have_id) {
        return std::nullopt;
    }
    return parsed;
}

}  // namespace retreat::engine_api
