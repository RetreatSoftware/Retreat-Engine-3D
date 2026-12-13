#include "retreat_engine_site/http_platform.hpp"

#include <process.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <print>
#include <set>
#include <thread>
#include <utility>

#include "retreat_engine_api/net.hpp"
#include "retreat_engine_site/http.hpp"

namespace retreat::engine_site {

namespace {

using engine_api::NetIdentityDecision;
using engine_api::PlatformCall;
using engine_api::PlatformError;
using engine_api::PlatformReply;
using Clock = std::chrono::steady_clock;

struct Outcome {
    std::string answer;
    std::optional<PlatformError> error;
};

// One thread that runs queued requests in order, each with its retries.
class Worker {
public:
    using Done = std::function<void(Outcome)>;
    // Whether the answer is still wanted; asked before each attempt. Empty: always.
    using Wanted = std::function<bool()>;

    explicit Worker(HttpPlatformConfig config) : config_(std::move(config)), thread_([this] { run(); }) {}
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    Worker(Worker&&) = delete;
    Worker& operator=(Worker&&) = delete;
    // Sends what is queued for at most quit_grace, then gives up.
    ~Worker() {
        {
            std::unique_lock lock(mutex_);
            stopping_ = true;
            deadline_ = Clock::now() + config_.quit_grace;
            wake_.notify_all();
            wake_.wait_until(lock, deadline_, [this] { return finished_; });
            cancel_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

    void push(PlatformRequest request, Done done, Wanted wanted = {}) {
        {
            const std::scoped_lock lock(mutex_);
            jobs_.push_back({.request = std::move(request), .done = std::move(done), .wanted = std::move(wanted)});
        }
        wake_.notify_all();
    }

private:
    struct Job {
        PlatformRequest request;
        Done done;
        Wanted wanted;
    };

    void run() {
        std::unique_lock lock(mutex_);
        while (true) {
            wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (cancel_ || jobs_.empty()) {
                break;
            }
            const Job job = std::move(jobs_.front());
            jobs_.pop_front();
            lock.unlock();
            if (!job.wanted || job.wanted()) {
                job.done(send(job.request, job.wanted));
            }
            lock.lock();
        }
        finished_ = true;
        wake_.notify_all();
    }

    Outcome send(const PlatformRequest& request, const Wanted& wanted) {
        const std::string url = config_.platform.base_url + request.path;
        std::string last;
        std::size_t attempts = 0;
        while (true) {
            ++attempts;
            const auto sent = send_http(config_.platform, request, cancel_);
            if (sent && sent->status >= 200 && sent->status < 300) {
                return {.answer = sent->body, .error = std::nullopt};
            }
            if (sent && !status_is_retryable(sent->status)) {
                return {.answer = {}, .error = error_of(sent->status, sent->body)};
            }
            last = sent ? std::format("HTTP {}: {}", sent->status, sent->body.substr(0, 200)) : sent.error();
            if (attempts > config_.retry_delays.size() || !pause(config_.retry_delays[attempts - 1]) ||
                (wanted && !wanted())) {
                break;
            }
            std::println(stderr, "platform: {} failed ({}); sending it again with the same key", url, last);
        }
        return {.answer = {},
                .error = PlatformError{
                    .code = std::string(error_unreachable),
                    .message = std::format("{} gave no answer after {} attempts: {}", url, attempts, last)}};
    }

    // False when the app is closing and there is no time left to wait.
    bool pause(std::chrono::milliseconds delay) {
        std::unique_lock lock(mutex_);
        wake_.wait_until(lock, Clock::now() + delay, [this] { return cancel_.load(); });
        return !cancel_ && (!stopping_ || Clock::now() < deadline_);
    }

    HttpPlatformConfig config_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    bool stopping_ = false;
    bool finished_ = false;
    Clock::time_point deadline_;
    std::atomic<bool> cancel_ = false;
    std::thread thread_;  // last: it uses everything above
};

class HttpPlatform final : public engine_api::PlatformBackend {
public:
    explicit HttpPlatform(HttpPlatformConfig config) : worker_(std::move(config)) {}

    void submit(PlatformCall call) override {
        PlatformRequest request = request_of(call);
        worker_.push(std::move(request), [this, call = std::move(call)](Outcome outcome) {
            const std::string_view kind = engine_api::platform_call_kind(call);
            if (outcome.error) {
                std::println(stderr, "platform: {} refused: {}: {}", kind, outcome.error->code, outcome.error->message);
            } else {
                std::println("platform: {} ok: {}", kind, outcome.answer);
                std::fflush(stdout);
            }
            const std::scoped_lock lock(mutex_);
            replies_.push_back({.call = call, .answer = std::move(outcome.answer), .error = std::move(outcome.error)});
        });
    }
    std::vector<PlatformReply> take_replies() override {
        const std::scoped_lock lock(mutex_);
        return std::exchange(replies_, {});
    }
    bool is_linked() const override {
        return true;
    }

private:
    std::mutex mutex_;
    std::vector<PlatformReply> replies_;
    Worker worker_;  // last: its thread writes replies_ until it is destroyed
};

class HttpVerifier final : public TokenVerifier {
public:
    explicit HttpVerifier(HttpPlatformConfig config) : worker_(std::move(config)) {}

    void submit(std::uint32_t connection_id, std::string token, std::string idempotency_key) override {
        {
            const std::scoped_lock lock(mutex_);
            wanted_.insert(connection_id);
        }
        worker_.push(
            verify_request(token, idempotency_key),
            [this, connection_id](Outcome outcome) {
                NetIdentityDecision decision = outcome.error
                                                   ? NetIdentityDecision::deny(describe_refusal(*outcome.error))
                                                   : decision_of_verify(outcome.answer);
                const std::scoped_lock lock(mutex_);
                if (wanted_.erase(connection_id) != 0) {
                    decided_.emplace(connection_id, std::move(decision));
                }
            },
            [this, connection_id] {
                const std::scoped_lock lock(mutex_);
                return wanted_.contains(connection_id);
            });
    }
    std::optional<NetIdentityDecision> take(std::uint32_t connection_id) override {
        const std::scoped_lock lock(mutex_);
        const auto found = decided_.find(connection_id);
        if (found == decided_.end()) {
            return std::nullopt;
        }
        NetIdentityDecision decision = std::move(found->second);
        decided_.erase(found);
        return decision;
    }
    void cancel(std::uint32_t connection_id) override {
        const std::scoped_lock lock(mutex_);
        wanted_.erase(connection_id);
        decided_.erase(connection_id);
    }

private:
    std::mutex mutex_;
    std::set<std::uint32_t> wanted_;
    std::map<std::uint32_t, NetIdentityDecision> decided_;
    Worker worker_;  // last: its thread writes the maps until it is destroyed
};

}  // namespace

std::unique_ptr<engine_api::PlatformBackend> make_http_platform(HttpPlatformConfig config) {
    return std::make_unique<HttpPlatform>(std::move(config));
}

std::shared_ptr<TokenVerifier> make_http_verifier(HttpPlatformConfig config) {
    // A join is waiting: few retries, so one failing verify does not hold up the ones behind it, and nothing to
    // send once the server closes.
    if (config.retry_delays.size() > 2) {
        config.retry_delays.resize(2);
    }
    config.quit_grace = std::chrono::milliseconds(0);
    return std::make_shared<HttpVerifier>(std::move(config));
}

std::string new_run_id() {
    const auto since = std::chrono::system_clock::now().time_since_epoch();
    return std::format("run-{:x}-{:x}", std::chrono::duration_cast<std::chrono::nanoseconds>(since).count(), _getpid());
}

void install_platform(engine_api::App& app, const PlatformConfig& config) {
    std::println("retreat-platform: linked to {} (server key from {})", config.base_url, platform_key_variable);
    std::fflush(stdout);
    auto& link = app.world().resource<engine_api::PlatformLink>();
    link.run_id = new_run_id();
    link.backend = make_http_platform({.platform = config});
    app.world().resource<engine_api::NetIdentity>().check =
        std::make_unique<PlatformIdentityCheck>(make_http_verifier({.platform = config}), link.run_id);
}

}  // namespace retreat::engine_site
