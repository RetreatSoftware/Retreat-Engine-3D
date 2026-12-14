// The editor of a one-line text field, pure: text and a byte caret that always sits on a UTF-8 boundary.
// (The browser's page <input> edits for itself; no selection and no IME composition natively.)
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace retreat::engine_ui {

struct TextEdit {
    std::string text;
    std::size_t caret = 0;
};

// The nearest boundary at or before `caret`, at most the text's end.
[[nodiscard]] std::size_t clamp_caret(std::string_view text, std::size_t caret);
// Puts `typed` at the caret, without control characters, while the text has fewer than `max_chars` code points.
void insert_text(TextEdit& edit, std::string_view typed, std::size_t max_chars);
void erase_before(TextEdit& edit);
void erase_after(TextEdit& edit);
void caret_left(TextEdit& edit);
void caret_right(TextEdit& edit);

}  // namespace retreat::engine_ui
