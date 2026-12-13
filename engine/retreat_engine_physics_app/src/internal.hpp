// Shared inside the library.
#pragma once

#include <expected>
#include <string>

#include "retreat_engine_api/physics_queries.hpp"
#include "retreat_engine_api/world.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"

namespace retreat::engine_physics_app {

[[nodiscard]] engine_physics::Shape to_library_shape(const engine_api::PhysicsShape& shape);
// Logs a physics set-up or step error and fails the running script.
void report_error(engine_api::World& world, const std::string& message);
// For library calls on ids the engine holds: a refusal is an engine bug or a non-finite value, so it is reported.
void expect_done(engine_api::World& world, const std::expected<void, engine_physics::PhysicsError>& done);
// `ActiveMapZones` applied to every tagged entity and its fixed body.
void apply_map_zones(engine_api::World& world);
// The retirement, purge and creation of bodies at the start of a tick's physics.
void run_lifecycle(engine_api::World& world);
void run_physics_step(engine_api::World& world);
void step_characters(engine_api::World& world);
[[nodiscard]] engine_api::PhysicsCaster physics_caster();
void register_physics_commands(engine_api::App& app);
void register_query_commands(engine_api::App& app);

}  // namespace retreat::engine_physics_app
