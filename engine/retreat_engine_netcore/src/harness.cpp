#include "retreat_engine_netcore/harness.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_netcore/commands.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"

namespace retreat::engine_netcore {
namespace {

void finish_and_start(engine_api::App& app) {
    if (const auto finished = app.finish(); !finished.has_value()) {
        throw engine_api::FatalError(finished.error().message);
    }
    app.run_schedule(engine_api::Schedule::Startup);
}

void run_tick(engine_api::App& app) {
    app.run_schedule(engine_api::Schedule::PreUpdate);
    app.run_fixed_tick();
}

}  // namespace

std::unique_ptr<engine_api::App> NetHarness::make_machine(HarnessGame game) const {
    auto app = std::make_unique<engine_api::App>();
    engine_core::install_engine_commands(*app, 0);
    app->world().resource<engine_core::EngineLog>().echo_to_stderr = false;
    engine_physics_app::install_physics_app(*app);
    install_net_commands(*app);
    game(*app);
    return app;
}

NetHarness::NetHarness(const HarnessConfig& config, std::uint32_t client_count, HarnessGame game)
    : network_(std::make_shared<engine_net::LoopbackNetwork>(config.up, config.down, config.seed)) {
    server_app_ = make_machine(game);
    install_server(*server_app_,
                   ServerConfig{.allowed_commands = config.allowed_commands,
                                .state_interval_ticks = config.state_interval_ticks,
                                .limits = config.limits,
                                .goodbye_delay_ticks = ServerConfig{}.goodbye_delay_ticks,
                                .send_budget_bytes = config.send_budget_bytes},
                   network_->server());
    finish_and_start(*server_app_);
    for (std::uint32_t index = 0; index < client_count; ++index) {
        std::unique_ptr<engine_api::App> app = make_machine(game);
        install_client(*app,
                       ClientConfig{.margin_ticks = config.margin_ticks,
                                    .nonce = 1000 + index,
                                    .token = std::nullopt,
                                    .reconnect_window_ticks = ClientConfig{}.reconnect_window_ticks,
                                    .reconnect_retry_ticks = ClientConfig{}.reconnect_retry_ticks},
                       [network = network_] { return network->connect(); });
        auto runner = std::make_unique<engine_core::AppRunner>(*app);
        if (const auto started = runner->start(); !started.has_value()) {
            throw engine_api::FatalError(started.error().message);
        }
        runners_.push_back(std::move(runner));
        clocks_.emplace_back();
        client_apps_.push_back(std::move(app));
    }
}

void NetHarness::tick_server() {
    network_->set_tick(++tick_);
    run_tick(*server_app_);
}

void NetHarness::step() {
    tick_server();
    for (std::size_t index = 0; index < client_apps_.size(); ++index) {
        engine_api::App& app = *client_apps_[index];
        ClientClock& clock = clocks_[index];
        clock.owed_ticks += clock.frames.speed * static_cast<double>(client(index).pacing().time_scale());
        if (tick_ % std::max<std::uint64_t>(clock.frames.every_ticks, 1) != 0) {
            continue;
        }
        // A little slack, so adding 0.9 ten times makes nine whole ticks.
        const double whole = std::floor(clock.owed_ticks + 1.0e-9);
        clock.owed_ticks -= whole;
        const std::uint64_t ticks = std::min(static_cast<std::uint64_t>(whole), clock.frames.max_ticks_per_frame);
        app.run_schedule(engine_api::Schedule::PreUpdate);
        for (std::uint64_t done = 0; done < ticks; ++done) {
            app.run_fixed_tick();
        }
    }
}

void NetHarness::run_frame(engine_api::DurationNs frame_ns) {
    const engine_api::DurationNs tick_ns = server_app_->world().resource<engine_api::FixedTime>().timestep_ns();
    owed_server_ns_ += frame_ns;
    while (owed_server_ns_ >= tick_ns) {
        owed_server_ns_ -= tick_ns;
        tick_server();
    }
    for (std::size_t index = 0; index < client_apps_.size(); ++index) {
        ClientClock& clock = clocks_[index];
        clock.owed_ns += frame_ns;
        if (!clock.frozen) {
            runners_[index]->update(std::exchange(clock.owed_ns, 0));
        }
    }
}

void NetHarness::run(std::uint64_t ticks) {
    for (std::uint64_t count = 0; count < ticks; ++count) {
        step();
    }
}

NetServer& NetHarness::server() {
    return server_app_->world().resource<NetServer>();
}

NetClient& NetHarness::client(std::size_t index) {
    return client_apps_.at(index)->world().resource<NetClient>();
}

bool NetHarness::all_joined() {
    for (std::size_t index = 0; index < client_apps_.size(); ++index) {
        if (!client(index).joined()) {
            return false;
        }
    }
    return true;
}

bool NetHarness::run_until_joined(std::uint64_t limit) {
    for (std::uint64_t count = 0; count < limit && !all_joined(); ++count) {
        step();
    }
    return all_joined();
}

}  // namespace retreat::engine_netcore
