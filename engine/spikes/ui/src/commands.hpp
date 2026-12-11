// Stub command registry and one-line-per-frame script runner (spike for task U; task E2 builds the real
// ones). Ids are `area.verb`; a handler gets the words after the id.
#pragma once

#include <expected>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace retreat_spike_ui {

using CommandArgs = std::vector<std::string>;
using CommandResult = std::expected<void, std::string>;
using CommandHandler = std::function<CommandResult(const CommandArgs&)>;

class CommandRegistry {
public:
    /// False when the id is already registered.
    bool add(const std::string& id, CommandHandler&& handler);

    /// Runs `<id> <word> <word> ...`, split by `split_words`.
    [[nodiscard]] CommandResult run(std::string_view line) const;

private:
    std::map<std::string, CommandHandler, std::less<>> handlers_;
};

/// Words separated by spaces; a part in double quotes is one word, in which \ keeps the next
/// character (\" is a quote).
[[nodiscard]] std::vector<std::string> split_words(std::string_view line);

/// `word` in double quotes, so that `split_words` returns it unchanged.
[[nodiscard]] std::string quote_word(std::string_view word);

/// The command lines of a script: `#` comments and blank lines removed.
[[nodiscard]] std::vector<std::string> script_lines(std::string_view text);

}  // namespace retreat_spike_ui
