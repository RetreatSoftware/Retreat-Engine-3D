#include "text_edit.hpp"

#include <algorithm>

namespace retreat::engine_ui {
namespace {

bool continues(char byte) {
    return (static_cast<unsigned char>(byte) & 0xC0U) == 0x80U;
}

std::size_t next(std::string_view text, std::size_t at) {
    if (at >= text.size()) {
        return text.size();
    }
    ++at;
    while (at < text.size() && continues(text[at])) {
        ++at;
    }
    return at;
}

std::size_t previous(std::string_view text, std::size_t at) {
    if (at == 0) {
        return 0;
    }
    --at;
    while (at > 0 && continues(text[at])) {
        --at;
    }
    return at;
}

}  // namespace

std::size_t clamp_caret(std::string_view text, std::size_t caret) {
    caret = std::min(caret, text.size());
    while (caret > 0 && caret < text.size() && continues(text[caret])) {
        --caret;
    }
    return caret;
}

void insert_text(TextEdit& edit, std::string_view typed, std::size_t max_chars) {
    edit.caret = clamp_caret(edit.text, edit.caret);
    auto count = static_cast<std::size_t>(std::ranges::count_if(edit.text, [](char c) { return !continues(c); }));
    for (std::size_t at = 0; at < typed.size();) {
        const std::size_t end = next(typed, at);
        const auto first = static_cast<unsigned char>(typed[at]);
        if (first >= 0x20U && first != 0x7FU && !continues(typed[at])) {
            if (count >= max_chars) {
                return;
            }
            edit.text.insert(edit.caret, typed.substr(at, end - at));
            edit.caret += end - at;
            ++count;
        }
        at = end;
    }
}

void erase_before(TextEdit& edit) {
    edit.caret = clamp_caret(edit.text, edit.caret);
    const std::size_t from = previous(edit.text, edit.caret);
    edit.text.erase(from, edit.caret - from);
    edit.caret = from;
}

void erase_after(TextEdit& edit) {
    edit.caret = clamp_caret(edit.text, edit.caret);
    edit.text.erase(edit.caret, next(edit.text, edit.caret) - edit.caret);
}

void caret_left(TextEdit& edit) {
    edit.caret = previous(edit.text, clamp_caret(edit.text, edit.caret));
}

void caret_right(TextEdit& edit) {
    edit.caret = next(edit.text, clamp_caret(edit.text, edit.caret));
}

}  // namespace retreat::engine_ui
