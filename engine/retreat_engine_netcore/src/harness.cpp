#include "retreat_engine_netcore/harness.hpp"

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
        finish_and_start(*app);
        client_apps_.push_back(std::move(app));
    }
}

void NetHarness::step() {
    network_->set_tick(++tick_);
    run_tick(*server_app_);
    for (const std::unique_ptr<engine_api::App>& app : client_apps_) {
        run_tick(*app);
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
