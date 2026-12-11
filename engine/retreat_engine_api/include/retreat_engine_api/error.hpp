// Errors of the engine core. A failure the caller can cause or recover from is a std::expected with one of
// the error types below; FatalError (an exception) is only for a bug that stops start-up or a system:
// a missing resource, a despawned entity used as if alive, registering after finish().
#pragma once

#include <stdexcept>
#include <string>

namespace retreat::engine_api {

class FatalError final : public std::runtime_error {
public:
    explicit FatalError(const std::string& message) : std::runtime_error(message) {}
};

}  // namespace retreat::engine_api
