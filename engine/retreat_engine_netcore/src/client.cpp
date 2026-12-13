#include "retreat_engine_netcore/client.hpp"

#include <algorithm>
#include <format>
#include <utility>
#include <variant>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/quit_hooks.hpp"
#include "retreat_engine_core/store_install.hpp"

namespace retreat::engine_netcore {
namespace {

using engine_api::NetClientIdentity;
using engine_api::NetCommandSender;
using engine_api::NetConnectionState;
using engine_api::NetInputQueue;
using engine_api::NetInputTick;
using engine_api::NetLink;
using engine_api::NetLocalClient;
using engine_api::World;
using engine_net::Channel;

constexpr std::size_t max_rejected_lines = 256;

void client_receive(World& world) {
    world.resource<NetClient>().receive(world);
}
void client_before_tick(World& world) {
    world.resource<NetClient>().before_tick(world);
}
void client_after_tick(World& world) {
    world.resource<NetClient>().after_tick(world);
}
void close_on_quit(World& world) {
    world.resource<NetClient>().close(world);
}

}  // namespace

NetClient::NetClient(ClientConfig config, engine_net::ConnectClientTransport connect)
    : config_(std::move(config)), connect_(std::move(connect)) {
    open_transport();
}

void NetClient::open_transport() {
    transport_ = std::make_unique<engine_net::DeferredClientTransport>(connect_);
    connected_ = false;
    hello_first_sent_at_.reset();
}

void NetClient::reconnect_later(std::uint64_t at_step) {
    transport_.reset();
    next_attempt_step_ = at_step;
}

void NetClient::give_up(World& world, std::string why) {
    phase_ = Phase::Over;
    lost_at_step_.reset();
    next_attempt_step_.reset();
    if (transport_ != nullptr) {
        transport_->close();
        transport_.reset();
    }
    world.resource<NetLocalClient>().client_id.reset();
    engine_core::log_error(world, std::format("net client: {}", why));
    auto& state = world.resource<NetConnectionState>();
    state.link = NetLink::Lost;
    state.message = std::move(why);
}

void NetClient::close(World& world) {
    if (phase_ == Phase::Over) {
        return;
    }
    phase_ = Phase::Over;
    next_attempt_step_.reset();
    lost_at_step_.reset();
    if (transport_ != nullptr) {
        transport_->close();
    }
    world.resource<NetLocalClient>().client_id.reset();
    auto& state = world.resource<NetConnectionState>();
    state.link = NetLink::Offline;
    state.message = "this client left";
}

void NetClient::on_disconnect(World& world, const std::string& why) {
    if (phase_ == Phase::Running) {
        phase_ = Phase::Connecting;
        resume_of_ = id_;
        lost_at_step_ = steps_;
        unacknowledged_ = UnacknowledgedInputs{};
        pending_inputs_.clear();
        world.resource<NetLocalClient>().client_id.reset();
        auto& state = world.resource<NetConnectionState>();
        state.link = NetLink::Reconnecting;
        state.message = std::format("the connection was lost ({}); joining again", why);
        engine_core::log_info(world, std::format("net client: {}", state.message));
        reconnect_later(steps_);
    } else if (lost_at_step_.has_value() && !connected_) {
        reconnect_later(steps_ + config_.reconnect_retry_ticks);
    } else {
        give_up(world, std::format("the connection to the server ended: {}", why));
    }
}

bool NetClient::drop_link(World& world) {
    if (phase_ != Phase::Running || transport_ == nullptr) {
        return false;
    }
    transport_->close();
    on_disconnect(world, "net.drop_link");
    return true;
}

void NetClient::on_packet(World& world, const std::vector<std::uint8_t>& bytes) {
    stats_.bytes_received += bytes.size();
    const std::expected<ServerMessage, engine_net::WireError> message = decode_server_message(bytes);
    if (!message.has_value()) {
        ++undecodable_packets_;
        return;
    }
    if (const Welcome* welcome = std::get_if<Welcome>(&*message)) {
        if (phase_ != Phase::Connecting || welcome->nonce != config_.nonce) {
            return;
        }
        const std::uint64_t round_trip = steps_ - hello_first_sent_at_.value_or(steps_);
        round_trip_ = round_trip;
        const std::int64_t start = static_cast<std::int64_t>(welcome->tick + round_trip) + config_.margin_ticks;
        id_ = welcome->client_id;
        tick_ = static_cast<std::uint64_t>(std::max<std::int64_t>(start, 0));
        pending_inputs_.clear();
        phase_ = Phase::Running;
        lost_at_step_.reset();
        next_attempt_step_.reset();
        world.resource<NetLocalClient>().client_id = id_;
        auto& state = world.resource<NetConnectionState>();
        state.link = NetLink::Joined;
        state.message.clear();
        ++state.joins;
    } else if (const State* state = std::get_if<State>(&*message)) {
        if (phase_ == Phase::Running) {
            ++stats_.states_received;
            unacknowledged_.acknowledge(state->inputs_received);
        }
    } else {
        give_up(world, engine_netcore::goodbye_text(std::get<Goodbye>(*message).reason));
    }
}

void NetClient::receive(World& world) {
    if (transport_ == nullptr) {
        return;
    }
    for (const engine_net::ClientEvent& event : transport_->poll()) {
        if (std::holds_alternative<engine_net::ClientConnected>(event)) {
            connected_ = true;
        } else if (const auto* packet = std::get_if<engine_net::ClientPacket>(&event)) {
            on_packet(world, packet->bytes);
        } else {
            on_disconnect(world, std::get<engine_net::ClientDisconnected>(event).why.text);
        }
        // A Goodbye or a lost connection ends this transport: the rest of its events mean nothing.
        if (transport_ == nullptr) {
            return;
        }
    }
}

void NetClient::send_hello(World& world) {
    if (hello_first_sent_at_.has_value() && (steps_ - *hello_first_sent_at_) % hello_resend_ticks != 0) {
        return;
    }
    if (!hello_first_sent_at_.has_value()) {
        // The round trip is measured from the first Hello, so Hellos wait for the connection (a browser needs
        // seconds to open one).
        hello_first_sent_at_ = steps_;
    }
    const auto& identity = world.resource<NetClientIdentity>();
    const std::vector<std::uint8_t> bytes =
        encode_client_message(Hello{.nonce = config_.nonce,
                                    .token = identity.token.has_value() ? identity.token : config_.token,
                                    .resume_of = resume_of_});
    if (transport_->send(Channel::Unreliable, bytes) == engine_net::SendOutcome::Sent) {
        stats_.bytes_sent += bytes.size();
    }
}

void NetClient::before_tick(World& world) {
    if (phase_ == Phase::Connecting) {
        if (lost_at_step_.has_value() && steps_ - *lost_at_step_ >= config_.reconnect_window_ticks) {
            give_up(world, "the connection to the server was lost and could not be made again");
        } else if (next_attempt_step_.has_value() && steps_ >= *next_attempt_step_) {
            next_attempt_step_.reset();
            ++stats_.reconnects;
            open_transport();
        }
    }
    if (phase_ == Phase::Connecting && transport_ != nullptr && world.resource<NetClientIdentity>().ready()) {
        transport_->start();
        if (connected_) {
            send_hello(world);
        }
    }
    ++steps_;
    if (phase_ != Phase::Running) {
        // Input made while not joined is dropped, also what modules queued: it would otherwise pile up and go out as
        // one oversized Input on joining.
        world.resource<NetInputQueue>().lines.clear();
        pending_inputs_.clear();
        return;
    }
    std::vector<std::string> lines = std::move(pending_inputs_);
    pending_inputs_.clear();
    auto& queue = world.resource<NetInputQueue>();
    std::ranges::move(queue.lines, std::back_inserter(lines));
    queue.lines.clear();
    world.resource<NetInputTick>().tick = tick_ + 1;
    for (const std::string& line : lines) {
        // The client predicts its own commands as if it were the sender.
        world.resource<NetCommandSender>().client_id = id_;
        const engine_api::CommandResult result = engine_api::run_command_line(world, line);
        world.resource<NetCommandSender>().client_id.reset();
        if (!result.has_value()) {
            rejected_lines_.push_back(std::format("`{}`: {}", line, result.error().message));
            if (rejected_lines_.size() > max_rejected_lines) {
                rejected_lines_.pop_front();
            }
        }
    }
    world.resource<NetInputTick>().tick = 0;
    current_inputs_ = std::move(lines);
}

void NetClient::after_tick(World& world) {
    if (phase_ != Phase::Running || transport_ == nullptr) {
        return;
    }
    ++tick_;
    // Kept and repeated until the server acknowledges it (input_resend.hpp).
    if (const auto kept = unacknowledged_.push(tick_, std::move(current_inputs_)); !kept.has_value()) {
        engine_core::log_error(world, std::format("net client: {}", kept.error()));
    }
    current_inputs_.clear();
    const std::vector<std::uint8_t> bytes = encode_client_message(unacknowledged_.message(tick_));
    if (transport_->send(Channel::Unreliable, bytes) == engine_net::SendOutcome::Sent) {
        stats_.bytes_sent += bytes.size();
    }
}

void install_client(engine_api::App& app, const ClientConfig& config, engine_net::ConnectClientTransport connect) {
    engine_api::add_net_contract(app);
    World& world = app.world();
    world.resource<NetInputQueue>().accepting = true;
    world.resource<NetConnectionState>().link = NetLink::Connecting;
    engine_core::remove_record_store(world);
    // The limit is far below the maximum, so setting it cannot fail.
    if (const auto set = world.resource<engine_api::VirtualTime>().set_max_frame_delta_ns(client_max_frame_ns); !set) {
        engine_core::log_error(world, "net client: the longest frame could not be raised");
    }
    app.insert_resource(NetClient(config, std::move(connect)));
    app.add_system(engine_api::Schedule::PreUpdate, engine_api::system_desc("net.client_receive", &client_receive));
    app.add_system(engine_api::Schedule::FixedFirst,
                   engine_api::system_desc("net.client_before_tick", &client_before_tick));
    app.add_system(engine_api::Schedule::FixedLast,
                   engine_api::system_desc("net.client_after_tick", &client_after_tick));
    engine_core::add_quit_hook(app, &close_on_quit);
}

}  // namespace retreat::engine_netcore
