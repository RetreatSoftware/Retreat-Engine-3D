// The arguments of one command call, with helpers that turn mistakes into clear errors.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/command_error.hpp"
#include "retreat_engine_api/command_parse.hpp"

namespace retreat::engine_api {

// What a command handler receives: its arguments as text, plus its id and usage so that every error it returns
// can say which command failed and how to call it correctly.
class CommandArgs {
public:
    CommandArgs(std::string id, std::string usage, std::vector<std::string> values)
        : id_(std::move(id)), usage_(std::move(usage)), values_(std::move(values)) {}

    // The id of the command being run, e.g. `wait`.
    [[nodiscard]] const std::string& id() const {
        return id_;
    }
    [[nodiscard]] std::size_t count() const {
        return values_.size();
    }

    // Fails unless the command got exactly `expected` arguments. Call it first in a handler.
    [[nodiscard]] std::expected<void, CommandError> expect_count(std::size_t expected) const;

    // Reads argument `index` (0-based) as `T`. `name` is the placeholder in the usage (`frames` for
    // `wait <frames>`) and appears in the error message. A missing argument is a count error.
    template <class T>
    [[nodiscard]] std::expected<T, CommandError> parse(std::size_t index, std::string_view name) const {
        if (index >= values_.size()) {
            return std::unexpected(wrong_count(index + 1));
        }
        auto parsed = parse_command_value<T>(values_[index]);
        if (!parsed) {
            return std::unexpected(invalid_argument_error(id_, usage_, name, values_[index], parsed.error()));
        }
        return *std::move(parsed);
    }

    // Every argument from `from` on (empty when there are fewer). For commands whose last argument is a whole
    // command line (`net.send physics.push a 1 0 0`). Valid as long as this object.
    [[nodiscard]] std::span<const std::string> rest(std::size_t from) const;

    // Builds the error for a command that ran but did not succeed.
    [[nodiscard]] CommandError failure(std::string_view message) const;

private:
    [[nodiscard]] CommandError wrong_count(std::size_t expected) const;

    std::string id_;
    std::string usage_;
    std::vector<std::string> values_;
};

}  // namespace retreat::engine_api
