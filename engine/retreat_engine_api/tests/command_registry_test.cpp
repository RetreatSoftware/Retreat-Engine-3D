// Ports of command_registry.rs tests, and what the C++ registry adds (no nested commands, null handlers).
#include "retreat_engine_api/command_registry.hpp"

#include <gtest/gtest.h>

#include <tuple>

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_api {
namespace {

// Counts how often the `test.count` command ran.
struct TestCounter {
    std::uint32_t total = 0;
};

CommandResult count_command(World& world, const CommandArgs& args) {
    if (auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto amount = args.parse<std::uint32_t>(0, "amount");
    if (!amount) {
        return std::unexpected(amount.error());
    }
    world.resource<TestCounter>().total += *amount;
    return CommandOutcome::proceed();
}

CommandResult pause_command(World& /*world*/, const CommandArgs& /*args*/) {
    return CommandOutcome::wait(2);
}

CommandResult nested_command(World& world, const CommandArgs& /*args*/) {
    return run_command_line(world, "test.pause");
}

struct Fixture {
    App app;
    World& world = app.world();

    Fixture() {
        world.insert_resource(TestCounter{});
        register_command(app, "test.count", "test.count <amount>", &count_command);
        register_command(app, "test.pause", "test.pause", &pause_command);
        register_command(app, "test.nested", "test.nested", &nested_command);
    }
};

TEST(CommandRegistry, runs_the_handler_with_its_arguments) {
    Fixture fixture;
    EXPECT_EQ(run_command_line(fixture.world, "test.count 5"), CommandResult(CommandOutcome::proceed()));
    EXPECT_EQ(run_command_line(fixture.world, "test.count 2"), CommandResult(CommandOutcome::proceed()));
    EXPECT_EQ(fixture.world.resource<TestCounter>().total, 7U);
}

TEST(CommandRegistry, returns_the_handler_outcome) {
    Fixture fixture;
    EXPECT_EQ(run_command_line(fixture.world, "test.pause"), CommandResult(CommandOutcome::wait(2)));
}

TEST(CommandRegistry, an_unknown_command_lists_the_known_ids) {
    Fixture fixture;
    const auto result = run_command_line(fixture.world, "test.cuont 1");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), unknown_command_error("test.cuont", {"test.count", "test.nested", "test.pause"}));
}

TEST(CommandRegistry, argument_errors_come_back_from_the_handler_and_change_no_state) {
    Fixture fixture;
    const auto result = run_command_line(fixture.world, "test.count many");
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("usage: test.count <amount>"), std::string::npos) << result.error().message;
    EXPECT_EQ(fixture.world.resource<TestCounter>().total, 0U);
}

TEST(CommandRegistry, blank_lines_and_comments_do_nothing) {
    Fixture fixture;
    EXPECT_EQ(run_command_line(fixture.world, "# note"), CommandResult(CommandOutcome::proceed()));
    EXPECT_EQ(run_command_line(fixture.world, ""), CommandResult(CommandOutcome::proceed()));
}

TEST(CommandRegistry, registering_an_id_twice_is_fatal_and_names_the_id) {
    Fixture fixture;
    try {
        register_command(fixture.app, "test.count", "test.count <amount>", &count_command);
        FAIL() << "expected FatalError";
    } catch (const FatalError& error) {
        EXPECT_NE(std::string(error.what()).find("`test.count` is registered twice"), std::string::npos)
            << error.what();
    }
}

TEST(CommandRegistry, an_id_with_spaces_or_no_text_or_a_null_handler_is_fatal) {
    Fixture fixture;
    EXPECT_THROW(register_command(fixture.app, "test count", "x", &count_command), FatalError);
    EXPECT_THROW(register_command(fixture.app, "", "x", &count_command), FatalError);
    EXPECT_THROW(register_command(fixture.app, "test.null", "x", nullptr), FatalError);
}

TEST(CommandRegistry, registering_after_finish_is_fatal) {
    Fixture fixture;
    ASSERT_TRUE(fixture.app.finish());
    EXPECT_THROW(register_command(fixture.app, "test.late", "x", &count_command), FatalError);
}

TEST(CommandRegistry, creates_the_registry_and_lists_sorted_ids) {
    Fixture fixture;
    EXPECT_EQ(fixture.world.resource<CommandRegistry>().ids(),
              (std::vector<std::string>{"test.count", "test.nested", "test.pause"}));
    EXPECT_EQ(fixture.world.resource<CommandRegistry>().usage_of("test.count"), "test.count <amount>");
}

TEST(CommandRegistry, a_command_that_runs_another_command_is_fatal_and_the_registry_recovers) {
    Fixture fixture;
    EXPECT_THROW(std::ignore = run_command_line(fixture.world, "test.nested"), FatalError);
    // The guard cleared the running flag: the next command runs.
    EXPECT_TRUE(run_command_line(fixture.world, "test.count 1").has_value());
}

TEST(CommandRegistry, running_without_a_registry_is_fatal_and_says_how_to_fix_it) {
    App app;
    try {
        std::ignore = run_command_line(app.world(), "wait 1");
        FAIL() << "expected FatalError";
    } catch (const FatalError& error) {
        EXPECT_NE(std::string(error.what()).find("install_engine_commands"), std::string::npos) << error.what();
    }
}

}  // namespace
}  // namespace retreat::engine_api
