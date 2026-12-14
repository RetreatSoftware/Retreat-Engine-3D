#include "retreat_engine_core/engine_install.hpp"

#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/simulation_rng.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/builtin_commands.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_core {

namespace {

void install_once(engine_api::App& app, std::uint64_t seed) {
    engine_api::World& world = app.world();
    world.init_resource<EngineLog>();
    world.init_resource<AppExitRequest>();
    world.init_resource<PendingCommandWork>();
    world.insert_resource(engine_api::SimulationSeed{.value = seed});
    world.insert_resource(engine_api::SimulationRng::from_seed(seed));
    // Physics and input order against this set in every app, with or without a script, so it always exists.
    app.declare_set(engine_api::Schedule::FixedUpdate, engine_api::set_desc(std::string(command_script_set)));
    const std::string propagate(engine_api::transform_propagate_set);
    app.declare_set(engine_api::Schedule::PostUpdate, engine_api::set_desc(propagate));
    app.add_system(
        engine_api::Schedule::PostUpdate,
        engine_api::system_desc("transform.propagate_system", &engine_api::propagate_transforms, {}, {}, {propagate}));
    engine_api::register_net_state<engine_api::NetPose>(world);
    app.add_system(engine_api::Schedule::FixedLast,
                   engine_api::system_desc("net.pose_sync", &engine_api::sync_net_poses));
    install_builtin_commands(app);
}

}  // namespace

void install_engine_commands(engine_api::App& app, std::uint64_t seed) {
    app.install("engine.commands", &install_once, seed);
}

}  // namespace retreat::engine_core
