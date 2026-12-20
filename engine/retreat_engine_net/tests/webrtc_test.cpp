// A real server and real clients over WebRTC on 127.0.0.1, in one process (native only; the browser client is
// covered by scripts/verify/cpp_net.mjs).
#include <gtest/gtest.h>
#include <httplib.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "peer.hpp"
#include "retreat_engine_net/signaling_http.hpp"
#include "retreat_engine_net/webrtc_client.hpp"
#include "retreat_engine_net/webrtc_server.hpp"

namespace {

using namespace retreat::engine_net;

using Bytes = std::vector<std::uint8_t>;

// Only a hang reaches this: a wait returns as soon as it is done. The check queue runs tests at below-normal
// priority, so on a busy PC a test can be starved for many seconds. A tight limit then fails a correct transport,
// all the more because the transport does not count its own stall as the peer's silence (liveness.hpp).
constexpr std::chrono::seconds patience{60};
constexpr std::int64_t patience_ms = std::chrono::milliseconds(patience).count();

struct Game {
    std::unique_ptr<WebRtcServer> server;
    std::unique_ptr<SignalingHttpServer> http;
    std::vector<ServerEvent> events;
    std::string url;

    explicit Game(std::int64_t idle_timeout_ms = default_idle_timeout_ms, std::size_t max_pending = 16) {
        WebRtcServerConfig config;
        config.max_pending = max_pending;
        config.bind_address = "127.0.0.1";
        config.idle_timeout_ms = idle_timeout_ms;
        config.handshake_timeout_ms = patience_ms;
        server = std::move(WebRtcServer::start(config).value());
        SignalingHttpConfig http_config;
        http_config.bind_address = "127.0.0.1";
        http = std::move(SignalingHttpServer::start(http_config, *server).value());
        url = "http://127.0.0.1:" + std::to_string(http->port());
    }

    [[nodiscard]] std::unique_ptr<ClientTransport> connect() const {
        WebRtcClientConfig config;
        config.signaling_url = url;
        config.handshake_timeout_ms = patience_ms;
        return connect_webrtc(config);
    }
};

// Polls until `done` or `patience` ran out. A client left out of `clients` neither reads nor sends heartbeats.
template <typename Done>
bool wait_for(Game& game, const std::vector<ClientTransport*>& clients, std::vector<ClientEvent>& seen, Done done) {
    const auto deadline = std::chrono::steady_clock::now() + patience;
    while (std::chrono::steady_clock::now() < deadline) {
        for (auto& event : game.server->poll()) {
            game.events.push_back(std::move(event));
        }
        for (ClientTransport* client : clients) {
            for (auto& event : client->poll()) {
                seen.push_back(std::move(event));
            }
        }
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

template <typename Event, typename Events>
std::vector<Event> only(const Events& events) {
    std::vector<Event> out;
    for (const auto& event : events) {
        if (const auto* wanted = std::get_if<Event>(&event)) {
            out.push_back(*wanted);
        }
    }
    return out;
}

// A real handshake (ICE, DTLS, SCTP) takes 0.2 s, over the limit of one test. So the run connects two clients to one
// server before its first test (a gtest environment, not part of any test's time) and each test that needs a plain
// connection takes one. The pair is not polled while it waits; a gap longer than `stall_gap_ms` is not counted as
// the peer's silence (liveness.hpp), and the default idle timeout is 30 s.
struct PooledClient {
    std::unique_ptr<ClientTransport> client;
    ConnectionId connection{};
};

class ConnectedPool final : public ::testing::Environment {
public:
    void SetUp() override {
        game_ = std::make_unique<Game>();
        for (int index = 0; index < 2; ++index) {
            auto client = game_->connect();
            std::vector<ClientEvent> seen;
            const std::size_t before = only<ServerConnected>(game_->events).size();
            const bool joined = wait_for(*game_, {client.get()}, seen, [&] {
                return only<ClientConnected>(seen).size() == 1 && only<ServerConnected>(game_->events).size() > before;
            });
            if (!joined) {
                return;
            }
            ready_.push_back(
                {.client = std::move(client), .connection = only<ServerConnected>(game_->events).back().connection});
        }
    }
    void TearDown() override {
        ready_.clear();
        game_.reset();
    }
    // The server of the pool, with no events left from the connecting.
    Game& game() {
        return *game_;
    }
    // The next connected client; empty when the run had none (the connecting failed).
    PooledClient take() {
        game_->events.clear();
        if (ready_.empty()) {
            return {};
        }
        PooledClient next = std::move(ready_.back());
        ready_.pop_back();
        return next;
    }

private:
    std::unique_ptr<Game> game_;
    std::vector<PooledClient> ready_;
};

ConnectedPool* const pool = [] {
    auto* environment = new ConnectedPool;  // NOLINT(cppcoreguidelines-owning-memory): gtest owns it
    ::testing::AddGlobalTestEnvironment(environment);
    return environment;
}();

TEST(WebRtc, BothChannelsCarryMessagesBothWaysAndACloseIsHeardAtOnce) {
    PooledClient pooled = pool->take();
    ASSERT_NE(pooled.client, nullptr) << "the run could not connect its clients";
    Game& game = pool->game();
    const auto& client = pooled.client;
    std::vector<ClientEvent> seen;
    const ConnectionId id = pooled.connection;
    EXPECT_EQ(client->send(Channel::Unreliable, Bytes(max_unreliable_message_bytes, 3)), SendOutcome::Sent);
    EXPECT_EQ(client->send(Channel::Reliable, Bytes(20'000, 4)), SendOutcome::Sent);
    EXPECT_EQ(client->send(Channel::Unreliable, Bytes(max_unreliable_message_bytes + 1, 3)), SendOutcome::TooLarge);
    ASSERT_TRUE(wait_for(game, {client.get()}, seen, [&] { return only<ServerPacket>(game.events).size() == 2; }));
    EXPECT_EQ(game.server->send(id, Channel::Unreliable, Bytes{5, 6}), SendOutcome::Sent);
    ASSERT_TRUE(wait_for(game, {client.get()}, seen, [&] { return !only<ClientPacket>(seen).empty(); }));
    EXPECT_EQ(only<ClientPacket>(seen).front().bytes, (Bytes{5, 6}));

    const auto before = std::chrono::steady_clock::now();
    client->close();
    ASSERT_TRUE(wait_for(game, {}, seen, [&] { return !only<ServerDisconnected>(game.events).empty(); }));
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(3));
    EXPECT_EQ(only<ServerDisconnected>(game.events).front().why.reason, CloseReason::Closed);
}

TEST(WebRtc, TheServerCanDisconnectAClientAndSaysNothingMoreAboutIt) {
    PooledClient pooled = pool->take();
    ASSERT_NE(pooled.client, nullptr) << "the run could not connect its clients";
    Game& game = pool->game();
    const auto& client = pooled.client;
    std::vector<ClientEvent> seen;
    game.server->disconnect(pooled.connection);
    ASSERT_TRUE(wait_for(game, {client.get()}, seen, [&] { return !only<ClientDisconnected>(seen).empty(); }));
    EXPECT_TRUE(game.events.empty());
}

TEST(WebRtc, ATakenUdpPortIsRefusedAtStartAndAServerKeepsItsOwn) {
    const Game game;
    WebRtcServerConfig config;
    config.bind_address = "127.0.0.1";
    config.udp_port = game.server->udp_port();
    const auto second = WebRtcServer::start(config);
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, NetErrorCode::Port);

    // Nobody has connected yet, and the port is already bound.
    const SOCKET other = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(game.server->udp_port());
    ASSERT_EQ(inet_pton(AF_INET, "127.0.0.1", &address.sin_addr), 1);
    EXPECT_NE(::bind(other, reinterpret_cast<const sockaddr*>(&address), sizeof(address)), 0);
    closesocket(other);
}

// A website's relay or a game server that answers the offer with a fixed status: counts the offers it gets.
class FakeSignaling {
public:
    explicit FakeSignaling(int busy_answers, int then_status) {
        server_.Post("/rtc", [this, busy_answers, then_status](const httplib::Request&, httplib::Response& response) {
            const int number = ++offers;
            response.status = number <= busy_answers ? 503 : then_status;
            response.set_content("said no", "text/plain");
        });
        port_ = server_.bind_to_any_port("127.0.0.1");
        thread_ = std::thread([this] { server_.listen_after_bind(); });
        server_.wait_until_ready();
    }
    FakeSignaling(const FakeSignaling&) = delete;
    FakeSignaling& operator=(const FakeSignaling&) = delete;
    FakeSignaling(FakeSignaling&&) = delete;
    FakeSignaling& operator=(FakeSignaling&&) = delete;
    ~FakeSignaling() {
        server_.stop();
        thread_.join();
    }
    [[nodiscard]] std::string url() const {
        return "http://127.0.0.1:" + std::to_string(port_);
    }
    std::atomic<int> offers{0};

private:
    httplib::Server server_;
    int port_ = 0;
    std::thread thread_;
};

// What the client reports once its connection failed.
Disconnect failure_of(const FakeSignaling& site, std::int64_t retry_wait_ms) {
    WebRtcClientConfig config;
    config.signaling_url = site.url();
    config.retry_wait_ms = retry_wait_ms;
    const auto client = connect_webrtc(config);
    const auto deadline = std::chrono::steady_clock::now() + patience;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto failed = only<ClientDisconnected>(client->poll());
        if (!failed.empty()) {
            return failed.front().why;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return {};
}

// (The handshake itself is not repeated here: a real one takes 0.2 s. A server that answers 503 is asked again with
// the same offer, until it gives an answer.)
TEST(WebRtc, AClientAsksAgainWhileTheServerIsBusyAndStopsAtItsAnswer) {
    const FakeSignaling site(2, 400);
    const Disconnect why = failure_of(site, 2);
    EXPECT_EQ(site.offers.load(), 3);
    EXPECT_EQ(why.reason, CloseReason::Failed);
    EXPECT_NE(why.text.find("400"), std::string::npos) << why.text;
}

TEST(WebRtc, AServerThatRefusesTheOfferIsAFailedConnectionAndABadOfferIsAnError) {
    const FakeSignaling site(0, 500);
    const Disconnect why = failure_of(site, 2);
    EXPECT_EQ(site.offers.load(), 1) << "only a busy server is asked again";
    EXPECT_EQ(why.reason, CloseReason::Failed);
    const auto answer = pool->game().server->accept_offer("not an offer");
    ASSERT_FALSE(answer.has_value());
    EXPECT_EQ(answer.error().code, NetErrorCode::BadOffer);
}

TEST(MessageQueue, APeerThatIsNotOpenYetGetsASmallBudget) {
    TransportStats stats;
    MessageQueue early;
    const Bytes one(1, 1);
    for (std::size_t index = 0; index < max_early_messages; ++index) {
        ASSERT_TRUE(early.push(Channel::Reliable, one, false, stats));
    }
    EXPECT_FALSE(early.push(Channel::Reliable, one, false, stats));
    MessageQueue large;
    const Bytes biggest(max_reliable_message_bytes, 1);
    ASSERT_TRUE(large.push(Channel::Reliable, biggest, false, stats));
    EXPECT_FALSE(large.push(Channel::Reliable, one, false, stats));
}

TEST(MessageQueue, ReliableMessagesAreBoundedInBytesAndUnreliableOnesDropTheOldest) {
    TransportStats stats;
    MessageQueue queue;
    const Bytes biggest(max_reliable_message_bytes, 1);
    for (std::size_t held = 0; held < max_queued_reliable_bytes; held += biggest.size()) {
        ASSERT_TRUE(queue.push(Channel::Reliable, biggest, true, stats));
    }
    EXPECT_FALSE(queue.push(Channel::Reliable, biggest, true, stats));
    (void)queue.take_all();
    EXPECT_TRUE(queue.push(Channel::Reliable, biggest, true, stats));
    for (std::size_t index = 0; index <= max_queued_unreliable; ++index) {
        ASSERT_TRUE(queue.push(Channel::Unreliable, Bytes{2, 2}, true, stats));
    }
    EXPECT_EQ(stats.receive_dropped, 1U);
}

TEST(WebRtc, AnHttpsAddressIsAFailedConnectionNotACrash) {
    WebRtcClientConfig config;
    config.signaling_url = "https://127.0.0.1:1";
    const auto client = connect_webrtc(config);
    const auto events = client->poll();
    ASSERT_EQ(only<ClientDisconnected>(events).size(), 1U);
    EXPECT_EQ(only<ClientDisconnected>(events).front().why.reason, CloseReason::Failed);
}

TEST(WebRtc, SignalingRefusesARequestAnotherPageCouldSendWithoutAsking) {
    const Game game;
    httplib::Client http(game.url);
    const auto response = http.Post("/rtc", "v=0", "text/plain");
    ASSERT_TRUE(response);
    EXPECT_EQ(response->status, 415);
}

// A runtime must never start while the last one is still cleaning up (N7, `peer.cpp`): eight threads take and drop
// uses, so some start one just as another ends the last.
TEST(Runtime, ANewUseWaitsForTheCleanupOfTheLastOne) {
    const std::uint64_t before = runtime_overlaps();
    std::vector<std::jthread> threads;
    threads.reserve(8);
    for (int index = 0; index < 8; ++index) {
        threads.emplace_back([] {
            for (int round = 0; round < 40; ++round) {
                const auto use = acquire_runtime();
            }
        });
    }
    threads.clear();
    EXPECT_EQ(runtime_overlaps(), before);
}

}  // namespace
