// The game of the harness tests: `test.mark <word>` records who ran which word, `test.fail` fails.
#pragma once

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_netcore/harness.hpp"

namespace retreat::engine_netcore::testing {

struct Marks {
    std::vector<std::string> lines;  // "<sender or ->:<word>"
};

// What a module heard of joins and leaves, in order.
struct Heard {
    std::vector<std::uint32_t> joined;
    std::vector<std::uint32_t> left;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> rejoined;
};

inline engine_api::CommandResult mark_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto word = args.parse<std::string>(0, "word");
    if (!word) {
        return std::unexpected(word.error());
    }
    const auto sender = world.resource<engine_api::NetCommandSender>().client_id;
    world.resource<Marks>().lines.push_back(
        std::format("{}:{}", sender.has_value() ? std::to_string(*sender) : "-", *word));
    return engine_api::CommandOutcome::proceed();
}

inline void listen(engine_api::World& world) {
    using engine_api::TickMessages;
    auto& heard = world.resource<Heard>();
    for (const auto& message : world.resource<TickMessages<engine_api::NetClientJoined>>().read()) {
        heard.joined.push_back(message.client_id);
    }
    for (const auto& message : world.resource<TickMessages<engine_api::NetClientLeft>>().read()) {
        heard.left.push_back(message.client_id);
    }
    for (const auto& message : world.resource<TickMessages<engine_api::NetClientRejoined>>().read()) {
        heard.rejoined.emplace_back(message.client_id, message.previous_client_id);
    }
}

inline void add_test_game(engine_api::App& app) {
    app.world().init_resource<Marks>();
    app.world().init_resource<Heard>();
    engine_api::register_command(app, "test.mark", "test.mark <word>", &mark_command);
    app.add_system(engine_api::Schedule::FixedUpdate, engine_api::system_desc("test.listen", &listen));
}

inline HarnessConfig config(std::uint32_t latency = 0, std::uint32_t jitter = 0, float loss = 0.0F) {
    HarnessConfig result;
    result.up = {.latency_ticks = latency, .jitter_ticks = jitter, .loss = loss};
    result.down = result.up;
    result.allowed_commands = {"test.mark"};
    return result;
}

inline std::vector<std::string>& marks(engine_api::App& app) {
    return app.world().resource<Marks>().lines;
}

// Ticks until `done` or `limit`; the result of `done`.
template <class Done>
bool run_until(NetHarness& harness, std::uint64_t limit, Done done) {
    for (std::uint64_t count = 0; count < limit && !done(); ++count) {
        harness.step();
    }
    return done();
}

}  // namespace retreat::engine_netcore::testing
