#include "retreat_engine_net/transport.hpp"

#include <utility>

namespace retreat::engine_net {

DeferredClientTransport::DeferredClientTransport(ConnectClientTransport connect) : connect_(std::move(connect)) {}

std::vector<ClientEvent> DeferredClientTransport::poll() {
    return inner_ ? inner_->poll() : std::vector<ClientEvent>{};
}

SendOutcome DeferredClientTransport::send(Channel channel, std::span<const std::uint8_t> bytes) {
    return inner_ ? inner_->send(channel, bytes) : SendOutcome::NotConnected;
}

bool DeferredClientTransport::unreliable_backlogged() const {
    return inner_ && inner_->unreliable_backlogged();
}

TransportStats DeferredClientTransport::stats() const {
    return inner_ ? inner_->stats() : TransportStats{};
}

void DeferredClientTransport::start() {
    if (!inner_ && connect_) {
        inner_ = connect_();
        connect_ = nullptr;
    }
}

void DeferredClientTransport::close() {
    if (inner_) {
        inner_->close();
    }
}

}  // namespace retreat::engine_net
