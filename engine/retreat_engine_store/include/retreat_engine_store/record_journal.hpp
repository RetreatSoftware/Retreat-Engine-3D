// The commit journal of the file record backend: `<folder>/journal.json`, the changes of the commit in progress as
// JSON (`[{"put":{"owner":..,"part":..,"text":..}},{"delete":{"owner":..,"part":..}}]`, keys sorted). Same text as the
// Rust build, so either build can finish a commit the other was interrupted in.
#pragma once

#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_store/record_store.hpp"

namespace retreat::engine_store {

[[nodiscard]] std::string encode_journal(std::span<const RecordChange> changes);
// The error is the reason only (`not valid JSON: ...`, `a change has no text `owner``).
[[nodiscard]] std::expected<std::vector<RecordChange>, std::string> decode_journal(std::string_view text);

}  // namespace retreat::engine_store
