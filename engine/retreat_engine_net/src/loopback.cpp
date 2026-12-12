#include "retreat_engine_net/loopback.hpp"

#include <array>
#include <utility>
#include <vector>

namespace retreat::engine_net {

namespace {

// The two channels of one direction.
struct Direction {
    SimulatedLink<std::vector<std::uint8_t>> unreliable;
    SimulatedLink<std::vector<std::uint8_t>> reliable;

    Direction(LinkConditions conditions, std::uint64_t seed)
        : unreliable(LinkKind::Unreliable, conditions, seed), reliable(LinkKind::Reliable, conditions, ~seed) {}

    [[nodiscard]] SimulatedLink<std::vector<std::uint8_t>>& of(Channel channel) {
        return channel == Channel::Unreliable ? unreliable : reliable;
    }
    void set_conditions(LinkConditions conditions) {
        unreliable.set_conditions(conditions);
        reliable.set_conditions(conditions);
    }
    void set_down(std::uint64_t tick, bool down) {
        unreliable.set_down(tick, down);
        reliable.set_down(tick, down);
    }
};

struct Connection {
    Direction up;
    Direction down;
    bool server_announced = false;
    bool client_announced = false;
    // Set when the connection ended; the `report_` flags say which end still has to hear it.
    bool closed = false;
    bool report_to_server = false;
    bool report_to_client = false;
    Disconnect why;
};

constexpr std::array<Channel, 2> channels{Channel::Unreliable, Channel::Reliable};

}  // namespace

struct LoopbackState {
    std::uint64_t now = 0;
    std::vector<Connection> connections;
    LinkConditions up;
    LinkConditions down;
    std::uint64_t seed = 0;
    bool is_down = false;
    TransportStats server_stats;
    std::vector<TransportStats> client_stats;

    [[nodiscard]] Connection* open_connection(ConnectionId id) {
        if (id >= connections.size() || connections[id].closed) {
            return nullptr;
        }
        return &connections[id];
    }

    void end(ConnectionId id, const Disconnect& why, bool tell_server, bool tell_client) {
        if (Connection* connection = open_connection(id)) {
            connection->closed = true;
            connection->report_to_server = tell_server && connection->server_announced;
            connection->report_to_client = tell_client;
            connection->why = why;
        }
    }

    SendOutcome send(Direction& direction, Channel channel, std::span<const std::uint8_t> bytes,
                     TransportStats& stats) const {
        if (bytes.size() > max_message_bytes(channel)) {
            ++stats.oversized;
            return SendOutcome::TooLarge;
        }
        stats.bytes_sent += bytes.size();
        direction.of(channel).send(now, {bytes.begin(), bytes.end()});
        return SendOutcome::Sent;
    }
};

namespace {

class LoopbackServer final : public ServerTransport {
public:
    explicit LoopbackServer(std::shared_ptr<LoopbackState> state) : state_(std::move(state)) {}

    std::vector<ServerEvent> poll() override {
        std::vector<ServerEvent> events;
        for (ConnectionId id = 0; id < state_->connections.size(); ++id) {
            Connection& connection = state_->connections[id];
            if (connection.closed) {
                if (std::exchange(connection.report_to_server, false)) {
                    events.emplace_back(ServerDisconnected{.connection = id, .why = connection.why});
                }
                continue;
            }
            if (!std::exchange(connection.server_announced, true)) {
                events.emplace_back(ServerConnected{.connection = id});
            }
            for (const Channel channel : channels) {
                for (auto& bytes : connection.up.of(channel).deliver(state_->now)) {
                    state_->server_stats.bytes_received += bytes.size();
                    events.emplace_back(ServerPacket{.from = id, .channel = channel, .bytes = std::move(bytes)});
                }
            }
        }
        return events;
    }

    SendOutcome send(ConnectionId to, Channel channel, std::span<const std::uint8_t> bytes) override {
        Connection* connection = state_->open_connection(to);
        if (connection == nullptr) {
            return SendOutcome::NotConnected;
        }
        return state_->send(connection->down, channel, bytes, state_->server_stats);
    }

    [[nodiscard]] bool unreliable_backlogged(ConnectionId to) const override {
        const Connection* connection = state_->open_connection(to);
        return state_->is_down && connection != nullptr && connection->down.unreliable.waiting() > 0;
    }

    void disconnect(ConnectionId id) override {
        state_->end(id, {.reason = CloseReason::Closed, .text = "the server closed the connection"}, false, true);
        // Also forget a disconnect not yet reported: nothing more is said about this id.
        if (id < state_->connections.size()) {
            state_->connections[id].report_to_server = false;
        }
    }

    [[nodiscard]] TransportStats stats() const override {
        return state_->server_stats;
    }

private:
    std::shared_ptr<LoopbackState> state_;
};

class LoopbackClient final : public ClientTransport {
public:
    LoopbackClient(std::shared_ptr<LoopbackState> state, ConnectionId id) : state_(std::move(state)), id_(id) {}

    std::vector<ClientEvent> poll() override {
        std::vector<ClientEvent> events;
        Connection& connection = state_->connections[id_];
        if (connection.closed) {
            if (std::exchange(connection.report_to_client, false)) {
                events.emplace_back(ClientDisconnected{.why = connection.why});
            }
            return events;
        }
        if (!std::exchange(connection.client_announced, true)) {
            events.emplace_back(ClientConnected{});
        }
        for (const Channel channel : channels) {
            for (auto& bytes : connection.down.of(channel).deliver(state_->now)) {
                state_->client_stats[id_].bytes_received += bytes.size();
                events.emplace_back(ClientPacket{.channel = channel, .bytes = std::move(bytes)});
            }
        }
        return events;
    }

    SendOutcome send(Channel channel, std::span<const std::uint8_t> bytes) override {
        Connection* connection = state_->open_connection(id_);
        if (connection == nullptr) {
            return SendOutcome::NotConnected;
        }
        return state_->send(connection->up, channel, bytes, state_->client_stats[id_]);
    }

    [[nodiscard]] bool unreliable_backlogged() const override {
        const Connection* connection = state_->open_connection(id_);
        return state_->is_down && connection != nullptr && connection->up.unreliable.waiting() > 0;
    }

    [[nodiscard]] TransportStats stats() const override {
        return state_->client_stats[id_];
    }

    void close() override {
        state_->end(id_, {.reason = CloseReason::Closed, .text = "the client quit"}, true, false);
    }

private:
    std::shared_ptr<LoopbackState> state_;
    ConnectionId id_;
};

}  // namespace

LoopbackNetwork::LoopbackNetwork(LinkConditions up, LinkConditions down, std::uint64_t seed)
    : state_(std::make_shared<LoopbackState>()) {
    state_->up = up;
    state_->down = down;
    state_->seed = seed;
}

void LoopbackNetwork::set_tick(std::uint64_t tick) {
    state_->now = tick;
}

std::unique_ptr<ServerTransport> LoopbackNetwork::server() {
    return std::make_unique<LoopbackServer>(state_);
}

std::unique_ptr<ClientTransport> LoopbackNetwork::connect() {
    const auto id = static_cast<ConnectionId>(state_->connections.size());
    const std::uint64_t seed = state_->seed + (std::uint64_t{id} * 2U);
    state_->connections.push_back(
        Connection{.up = Direction(state_->up, seed), .down = Direction(state_->down, seed + 1U), .why = {}});
    state_->connections.back().up.set_down(state_->now, state_->is_down);
    state_->connections.back().down.set_down(state_->now, state_->is_down);
    state_->client_stats.emplace_back();
    return std::make_unique<LoopbackClient>(state_, id);
}

void LoopbackNetwork::disconnect(ConnectionId id) {
    state_->end(id, {.reason = CloseReason::Failed, .text = "the network failed"}, true, true);
}

void LoopbackNetwork::set_conditions(LinkConditions up, LinkConditions down) {
    state_->up = up;
    state_->down = down;
    for (Connection& connection : state_->connections) {
        connection.up.set_conditions(up);
        connection.down.set_conditions(down);
    }
}

void LoopbackNetwork::set_down(bool down) {
    state_->is_down = down;
    for (Connection& connection : state_->connections) {
        connection.up.set_down(state_->now, down);
        connection.down.set_down(state_->now, down);
    }
}

}  // namespace retreat::engine_net
