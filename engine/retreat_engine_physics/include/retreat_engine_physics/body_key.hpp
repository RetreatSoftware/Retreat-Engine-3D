// The stable key of a body: the one thing the solve order may depend on.
//
// Why: ids follow add order and free lists, which differ between the server and a client that creates its
// bodies in another order (or lacks some through interest). Contacts solved in id order would then differ
// and the client would be corrected for ever (spike P, finding 1). The Rust build ordered proxies by entity
// `Name`; the key is that name (later it may also be built from a replicated network id).
//
// Keys compare by unsigned bytes (std::string::compare uses char_traits<char>, which compares as unsigned
// char), the same order as the engine's `for_each_named_in_name_order`.
#pragma once

#include <compare>
#include <string>
#include <utility>

namespace retreat::engine_physics {

class BodyKey {
public:
    BodyKey() = default;
    explicit BodyKey(std::string text) : text_(std::move(text)) {}

    [[nodiscard]] const std::string& text() const {
        return text_;
    }
    [[nodiscard]] bool empty() const {
        return text_.empty();
    }
    [[nodiscard]] std::strong_ordering operator<=>(const BodyKey& other) const {
        const int result = text_.compare(other.text_);
        return result < 0 ? std::strong_ordering::less
                          : (result > 0 ? std::strong_ordering::greater : std::strong_ordering::equal);
    }
    [[nodiscard]] bool operator==(const BodyKey& other) const {
        return text_ == other.text_;
    }

private:
    std::string text_;
};

}  // namespace retreat::engine_physics
