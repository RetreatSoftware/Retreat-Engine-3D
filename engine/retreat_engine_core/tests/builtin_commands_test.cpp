// The built-in commands (`wait`, `quit`, `assert.entity_exists`) and the engine install (seed, RNG, resources).
// Ports: command_script_runner.rs `assert_entity_exists_rejects_duplicate_names`; entity_names.rs rules.
#include <gtest/gtest.h>

#include <algorithm>

#include "retreat_engine_api/simulation_rng.hpp"
#include "script_fixture.hpp"

namespace retreat::engine_core {
namespace {

using testing::ScriptedApp;

engine_api::CommandResult run(ScriptedApp& scripted, std::string_view line) {
    return engine_api::run_command_line(scripted.app.world(), line);
}

TEST(BuiltinCommands, wait_takes_one_whole_number_and_idles_the_script_that_long) {
    ScriptedApp scripted("");
    EXPECT_EQ(run(scripted, "wait 4"), engine_api::CommandResult(engine_api::CommandOutcome::wait(4)));
    EXPECT_EQ(run(scripted, "wait").error().message, "`wait` takes 1 argument(s) but got 0; usage: wait <frames>");
    EXPECT_EQ(run(scripted, "wait 1 2").error().message, "`wait` takes 1 argument(s) but got 2; usage: wait <frames>");
    EXPECT_EQ(run(scripted, "wait soon").error().message,
              "`wait`: argument <frames> = `soon` is invalid (invalid digit found in string); usage: wait <frames>");
    EXPECT_EQ(run(scripted, "wait -1").error().code, engine_api::CommandErrorCode::InvalidArgument);
}

TEST(BuiltinCommands, quit_takes_no_arguments) {
    ScriptedApp scripted("");
    EXPECT_EQ(run(scripted, "quit now").error().message, "`quit` takes 0 argument(s) but got 1; usage: quit");
    EXPECT_FALSE(scripted.app.world().resource<AppExitRequest>().requested);
    EXPECT_TRUE(run(scripted, "quit").has_value());
    EXPECT_TRUE(scripted.app.world().resource<QuitRequested>().pending);
    EXPECT_EQ(scripted.app.world().resource<AppExitRequest>().requested, script_end_exits_app);
}

TEST(BuiltinCommands, assert_entity_exists_needs_exactly_one_entity_with_the_name) {
    ScriptedApp scripted("");
    engine_api::World& world = scripted.app.world();
    EXPECT_EQ(run(scripted, "assert.entity_exists cube").error().message,
              "`assert.entity_exists` failed: no entity is named `cube`");
    ASSERT_TRUE(world.spawn_named("cube").has_value());
    EXPECT_TRUE(run(scripted, "assert.entity_exists cube").has_value());
    // Two entities with one name: the lookup fails instead of acting on the wrong one.
    const engine_api::Entity other = world.spawn();
    ASSERT_TRUE(world.set_name(other, "cube").has_value());
    EXPECT_EQ(run(scripted, "assert.entity_exists cube").error().message,
              "`assert.entity_exists` failed: 2 entities are named `cube`; give each entity a unique Name");
    EXPECT_EQ(run(scripted, "assert.entity_exists").error().message,
              "`assert.entity_exists` takes 1 argument(s) but got 0; usage: assert.entity_exists <name>");
}

TEST(BuiltinCommands, a_command_that_creates_a_named_entity_checks_the_name_is_free) {
    ScriptedApp scripted("");
    engine_api::World& world = scripted.app.world();
    const engine_api::CommandArgs args("model.spawn", "model.spawn <name>", {"fox"});
    ASSERT_TRUE(world.spawn_named("fox").has_value());
    const auto taken = engine_api::ensure_name_is_free_for_command(world, args, "fox");
    ASSERT_FALSE(taken.has_value());
    EXPECT_EQ(taken.error().message, "`model.spawn` failed: an entity is already named `fox`; choose another name");
    EXPECT_TRUE(engine_api::ensure_name_is_free_for_command(world, args, "owl").has_value());
}

TEST(BuiltinCommands, the_registered_ids_are_the_ones_the_rust_build_has_for_this_stage) {
    ScriptedApp scripted("");
    const auto ids = scripted.app.world().resource<engine_api::CommandRegistry>().ids();
    for (const char* id : {"wait", "quit", "assert.entity_exists"}) {
        EXPECT_TRUE(std::ranges::find(ids, id) != ids.end()) << id;
    }
}

TEST(EngineInstall, the_seed_reaches_the_shared_rng_and_the_derived_streams) {
    ScriptedApp scripted("", 7);
    engine_api::World& world = scripted.app.world();
    EXPECT_EQ(world.resource<engine_api::SimulationSeed>().value, 7U);
    auto expected = coresdk_rng::RetreatRng::from_seed(7);
    EXPECT_EQ(world.resource<engine_api::SimulationRng>().rng.next_u64(), expected.next_u64());
    EXPECT_EQ(world.resource<engine_api::SimulationSeed>().stream("a", "b").next_u64(),
              engine_api::SimulationSeed{7}.stream("a", "b").next_u64());
}

TEST(EngineInstall, installing_twice_is_reported_by_finish) {
    engine_api::App app;
    install_engine_commands(app, 0);
    install_engine_commands(app, 0);
    const auto finished = app.finish();
    ASSERT_FALSE(finished.has_value());
    EXPECT_EQ(finished.error().code, engine_api::AppErrorCode::DuplicatePlugin);
}

}  // namespace
}  // namespace retreat::engine_core
