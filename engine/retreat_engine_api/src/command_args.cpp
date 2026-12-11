#include "retreat_engine_api/command_args.hpp"

namespace retreat::engine_api {

std::expected<void, CommandError> CommandArgs::expect_count(std::size_t expected) const {
    if (values_.size() == expected) {
        return {};
    }
    return std::unexpected(wrong_count(expected));
}

std::span<const std::string> CommandArgs::rest(std::size_t from) const {
    if (from >= values_.size()) {
        return {};
    }
    return std::span<const std::string>(values_).subspan(from);
}

CommandError CommandArgs::failure(std::string_view message) const {
    return command_failed_error(id_, message);
}

CommandError CommandArgs::wrong_count(std::size_t expected) const {
    return wrong_argument_count_error(id_, usage_, expected, values_.size());
}

}  // namespace retreat::engine_api
