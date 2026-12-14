#include "boxes.hpp"

#include <cstdint>
#include <expected>
#include <format>
#include <string>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/simulation_rng.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"

namespace retreat::sandbox {
namespace {

namespace api = engine_api;

// Height boxes are dropped from.
constexpr float drop_height = 3.5F;
// Boxes land within this distance of the center, on x and z.
constexpr float drop_spread = 1.5F;
constexpr float min_box_size = 0.3F;
constexpr float max_box_size = 0.7F;

// The next box is `box_<count + 1>`, skipping names already taken.
struct DroppedBoxCount {
    std::uint32_t count = 0;
};

api::CommandResult drop_box_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    auto& dropped = world.resource<DroppedBoxCount>();
    std::string name;
    do {
        name = std::format("box_{}", ++dropped.count);
    } while (world.find_by_name(name).has_value());
    // The Rust order of draws: x, z, size.
    auto& rng = world.resource<api::SimulationRng>().rng;
    const auto x = rng.range_f32(-drop_spread, drop_spread);
    const auto z = rng.range_f32(-drop_spread, drop_spread);
    const auto size = rng.range_f32(min_box_size, max_box_size);
    if (!x || !z || !size) {
        return std::unexpected(args.failure("the drop ranges are empty"));
    }
    if (const auto spawned = engine_physics_app::spawn_physics_box(world, args, name, {*x, drop_height, *z}, *size);
        !spawned) {
        return std::unexpected(spawned.error());
    }
    return api::CommandOutcome::proceed();
}

}  // namespace

void install_drop_box(api::App& app) {
    app.insert_resource(DroppedBoxCount{});
    api::register_command(app, "sandbox.drop_box", "sandbox.drop_box", &drop_box_command);
    api::register_action(app,
                         {.id = "drop_box", .command_line = "sandbox.drop_box", .default_keys = {api::InputKey::B}});
}

}  // namespace retreat::sandbox
