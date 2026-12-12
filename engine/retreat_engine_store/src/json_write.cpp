// The serde_json compact writer over nlohmann::json (see json_text.hpp).
#include <charconv>
#include <cmath>
#include <string_view>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

namespace {

void write_string(const std::string& text, std::string& out) {
    constexpr std::string_view hex_digits = "0123456789abcdef";
    out += '"';
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        switch (byte) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (byte < 0x20) {
                    out += "\\u00";
                    out += hex_digits[byte >> 4U];
                    out += hex_digits[byte & 0xFU];
                } else {
                    out += character;
                }
        }
    }
    out += '"';
}

template <class Integer>
void write_integer(Integer value, std::string& out) {
    char buffer[24];  // NOLINT(modernize-avoid-c-arrays,cppcoreguidelines-avoid-c-arrays)
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, result.ptr);
}

void write_value(const Json& value, std::string& out) {
    switch (value.type()) {
        case Json::value_t::null:
            out += "null";
            break;
        case Json::value_t::boolean:
            out += value.get<bool>() ? "true" : "false";
            break;
        case Json::value_t::number_unsigned:
            write_integer(value.get<std::uint64_t>(), out);
            break;
        case Json::value_t::number_integer:
            write_integer(value.get<std::int64_t>(), out);
            break;
        case Json::value_t::number_float: {
            const double number = value.get<double>();
            out += std::isfinite(number) ? format_json_f64(number) : "null";
            break;
        }
        case Json::value_t::string:
            write_string(value.get_ref<const std::string&>(), out);
            break;
        case Json::value_t::array: {
            out += '[';
            bool first = true;
            for (const Json& item : value) {
                if (!first) {
                    out += ',';
                }
                first = false;
                write_value(item, out);
            }
            out += ']';
            break;
        }
        case Json::value_t::object: {
            out += '{';
            bool first = true;
            for (const auto& [key, item] : value.items()) {
                if (!first) {
                    out += ',';
                }
                first = false;
                write_string(key, out);
                out += ':';
                write_value(item, out);
            }
            out += '}';
            break;
        }
        case Json::value_t::binary:
        case Json::value_t::discarded:
            out += "null";
            break;
    }
}

}  // namespace

std::string write_json_text(const Json& value) {
    std::string out;
    write_value(value, out);
    return out;
}

}  // namespace retreat::engine_store
