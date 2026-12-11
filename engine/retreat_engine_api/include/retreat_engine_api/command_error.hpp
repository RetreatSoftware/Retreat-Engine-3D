// Why a command could not run. Every message says what went wrong and how to fix it, so an agent can correct a
// script from the message alone. The message texts are those of the frozen Rust build
// (migration/reference/values/command_errors.json is the golden file).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace retreat::engine_api {

enum class CommandErrorCode : std::uint8_t {
    // No command is registered under this id.
    UnknownCommand,
    // The command got more or fewer arguments than it takes.
    WrongArgumentCount,
    // An argument could not be read as the type the command needs (`abc` as a number).
    InvalidArgument,
    // The command ran but did not succeed (an `assert.*` whose check failed).
    Failed
};

struct CommandError {
    CommandErrorCode code = CommandErrorCode::Failed;
    // The id of the command that failed (the unknown id for UnknownCommand).
    std::string id;
    // The complete text, as the script runner prints it after `file:line: `.
    std::string message;

    [[nodiscard]] bool operator==(const CommandError&) const = default;
};

// `known_ids` is the registry's sorted id list; it is joined with ", ".
[[nodiscard]] CommandError unknown_command_error(std::string_view id, const std::vector<std::string>& known_ids);
[[nodiscard]] CommandError wrong_argument_count_error(std::string_view id, std::string_view usage, std::size_t expected,
                                                      std::size_t found);
[[nodiscard]] CommandError invalid_argument_error(std::string_view id, std::string_view usage, std::string_view name,
                                                  std::string_view value, std::string_view reason);
[[nodiscard]] CommandError command_failed_error(std::string_view id, std::string_view message);

}  // namespace retreat::engine_api
