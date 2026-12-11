#include "retreat_engine_core/app_exit.hpp"

namespace retreat::engine_core {

void request_exit_success(engine_api::World& world) {
    world.init_resource<AppExitRequest>().requested = true;
}

void request_exit_failure(engine_api::World& world) {
    auto& request = world.init_resource<AppExitRequest>();
    request.requested = true;
    request.code = 1;
}

}  // namespace retreat::engine_core
