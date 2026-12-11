#include "retreat_engine_api/app.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using retreat::engine_api::App;
using retreat::engine_api::AppErrorCode;
using retreat::engine_api::FatalError;
using retreat::engine_api::FixedTime;
using retreat::engine_api::Schedule;
using retreat::engine_api::set_desc;
using retreat::engine_api::system_desc;
using retreat::engine_api::TickContext;
using retreat::engine_api::TickKind;
using retreat::engine_api::World;

struct Log {
    std::vector<std::string> lines;
};

void say_a(World& world) {
    world.resource<Log>().lines.emplace_back("a");
}
void say_b(World& world) {
    world.resource<Log>().lines.emplace_back("b");
}
void say_kind(World& world) {
    const auto& context = world.resource<const TickContext>();
    const auto& time = world.resource<const FixedTime>();
    world.resource<Log>().lines.push_back(std::to_string(time.tick()) + (context.is_live() ? "live" : "other"));
}
void spawn_probe(World& world) {
    if (!world.spawn_named("probe")) {
        world.resource<Log>().lines.emplace_back("spawn failed");
    }
}
void see_probe(World& world) {
    const bool found = world.find_by_name("probe").has_value();
    world.resource<Log>().lines.emplace_back(found ? "sees probe" : "no probe");
}

void install_demo(App& app) {
    app.add_system(Schedule::Update, system_desc("demo.b", &say_b, {"demo.a"}));
    app.add_system(Schedule::Update, system_desc("demo.a", &say_a));
}

TEST(App, systems_run_in_the_computed_order_not_registration_order) {
    App app;
    app.insert_resource(Log{});
    app.install("demo", install_demo);
    ASSERT_TRUE(app.finish());
    EXPECT_EQ(app.system_order(Schedule::Update), (std::vector<std::string>{"demo.a", "demo.b"}));
    app.run_schedule(Schedule::Update);
    EXPECT_EQ(app.world().resource<Log>().lines, (std::vector<std::string>{"a", "b"}));
}

TEST(App, a_system_is_exclusive_and_the_next_one_sees_its_changes) {
    App app;
    app.insert_resource(Log{});
    app.add_system(Schedule::Update, system_desc("spawn", &spawn_probe));
    app.add_system(Schedule::Update, system_desc("see", &see_probe, {"spawn"}));
    ASSERT_TRUE(app.finish());
    app.run_schedule(Schedule::Update);
    EXPECT_EQ(app.world().resource<Log>().lines, (std::vector<std::string>{"sees probe"}));
}

TEST(App, a_second_install_of_a_plugin_is_an_error_from_finish) {
    App app;
    app.insert_resource(Log{});
    app.install("demo", install_demo);
    app.install("demo", install_demo);
    const auto finished = app.finish();
    ASSERT_FALSE(finished);
    EXPECT_NE(finished.error().message.find("plugin `demo` is installed twice"), std::string::npos);
    EXPECT_FALSE(app.is_finished());
}

TEST(App, duplicate_ids_and_missing_functions_are_collected_and_reported_together) {
    App app;
    app.add_system(Schedule::Update, system_desc("dup", &say_a));
    app.add_system(Schedule::Update, system_desc("dup", &say_b));
    app.declare_set(Schedule::Update, set_desc("dup"));
    app.add_system(Schedule::Update, system_desc("nofn", nullptr));
    const auto finished = app.finish();
    ASSERT_FALSE(finished);
    EXPECT_EQ(finished.error().code, AppErrorCode::DuplicateSystem);
    EXPECT_NE(finished.error().message.find("`dup` is registered twice"), std::string::npos);
    EXPECT_NE(finished.error().message.find("`nofn` has no function"), std::string::npos);
}

TEST(App, registering_after_finish_or_running_before_it_is_fatal) {
    App app;
    EXPECT_THROW(app.run_schedule(Schedule::Update), FatalError);
    ASSERT_TRUE(app.finish());
    EXPECT_THROW(app.add_system(Schedule::Update, system_desc("late", &say_a)), FatalError);
}

TEST(App, a_reference_to_a_system_of_another_schedule_is_unknown) {
    App app;
    app.add_system(Schedule::FixedUpdate, system_desc("fixed", &say_a));
    app.add_system(Schedule::Update, system_desc("frame", &say_b, {"fixed"}));
    EXPECT_FALSE(app.finish());
}

TEST(App, a_tick_before_finish_is_fatal_and_changes_nothing) {
    App app;
    EXPECT_THROW(app.run_fixed_tick(TickKind::Replay), FatalError);
    EXPECT_EQ(app.world().resource<const FixedTime>().tick(), 0U);
    EXPECT_TRUE(app.world().resource<const TickContext>().is_live());
}

TEST(App, a_fixed_tick_runs_first_update_last_with_the_tick_counted_and_kind_set) {
    App app;
    app.insert_resource(Log{});
    app.add_system(Schedule::FixedUpdate, system_desc("kind", &say_kind));
    ASSERT_TRUE(app.finish());
    app.run_fixed_tick();
    app.run_fixed_tick(TickKind::Replay);
    EXPECT_EQ(app.world().resource<Log>().lines, (std::vector<std::string>{"1live", "2other"}));
    EXPECT_TRUE(app.world().resource<const TickContext>().is_live());
    EXPECT_EQ(app.world().resource<const FixedTime>().tick(), 2U);
}

}  // namespace
