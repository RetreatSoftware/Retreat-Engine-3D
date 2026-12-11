#include "retreat_engine_api/command_error.hpp"

namespace retreat::engine_api {

CommandError unknown_command_error(std::string_view id, const std::vector<std::string>& known_ids) {
    std::string joined;
    for (std::size_t index = 0; index < known_ids.size(); ++index) {
        if (index > 0) {
            joined += ", ";
        }
        joined += known_ids[index];
    }
    std::string message = "unknown command `";
    message += id;
    message += "`; known commands: ";
    message += joined;
    message += ". Check the spelling, or register the command with `app.register_command(...)`";
    return CommandError{.code = CommandErrorCode::UnknownCommand, .id = std::string(id), .message = std::move(message)};
}

CommandError wrong_argument_count_error(std::string_view id, std::string_view usage, std::size_t expected,
                                        std::size_t found) {
    std::string message = "`";
    message += id;
    message += "` takes " + std::to_string(expected) + " argument(s) but got " + std::to_string(found) + "; usage: ";
    message += usage;
    return CommandError{
        .code = CommandErrorCode::WrongArgumentCount, .id = std::string(id), .message = std::move(message)};
}

CommandError invalid_argument_error(std::string_view id, std::string_view usage, std::string_view name,
                                    std::string_view value, std::string_view reason) {
    std::string message = "`";
    message += id;
    message += "`: argument <";
    message += name;
    message += "> = `";
    message += value;
    message += "` is invalid (";
    message += reason;
    message += "); usage: ";
    message += usage;
    return CommandError{
        .code = CommandErrorCode::InvalidArgument, .id = std::string(id), .message = std::move(message)};
}

CommandError command_failed_error(std::string_view id, std::string_view message) {
    std::string text = "`";
    text += id;
    text += "` failed: ";
    text += message;
    return CommandError{.code = CommandErrorCode::Failed, .id = std::string(id), .message = std::move(text)};
}

}  // namespace retreat::engine_api
