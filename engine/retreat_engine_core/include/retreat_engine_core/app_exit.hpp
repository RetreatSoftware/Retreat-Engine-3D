// How a running app asks to end. The driver (the native loop, E3) reads this after every frame and exits with
// `code`; in the browser the page stays up and nobody reads it (see platform_traits.hpp).
#pragma once

#include "retreat_engine_api/world.hpp"

namespace retreat::engine_core {

struct AppExitRequest {
    bool requested = false;
    // 0 success, 1 failure. A failure is never turned back into a success by a later request.
    int code = 0;
};

void request_exit_success(engine_api::World& world);
void request_exit_failure(engine_api::World& world);

}  // namespace retreat::engine_core
