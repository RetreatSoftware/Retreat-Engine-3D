// The platform adapter's contract (port of platform_link.rs; engine CLAUDE.md "Platform adapter and deferred
// identity"): how a game SERVER reports facts to the platform (Retreat-Website's server API). One PlatformCall per
// endpoint, knowing no game. Games never change a balance; they declare item types and boards, say "player P
// obtained or used an item" and "player P reached score V", and may list a player's items.
//
// PlatformLink (a resource, always present) `submit`s calls and never blocks; the answer arrives as a
// PlatformReplied message, readable for one tick. Without a platform every call answers `no_platform`, so modules
// submit without checking. A browser or client is never linked.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/tick_messages.hpp"

namespace retreat::engine_api {

struct PlatformItemType {
    std::string type_key;  // ^[a-z][a-z0-9_]*$, at most 40 characters (the platform checks it)
    std::string name;      // shown on the website, 1-60 characters
    bool tradable = false;
    [[nodiscard]] bool operator==(const PlatformItemType&) const = default;
};

enum class PlatformBoardOrder : std::uint8_t { HigherIsBetter, LowerIsBetter };
enum class PlatformBoardScope : std::uint8_t { AllTime, Weekly };

struct PlatformBoard {
    std::string board_key;
    std::string name;
    PlatformBoardOrder order = PlatformBoardOrder::HigherIsBetter;
    PlatformBoardScope scope = PlatformBoardScope::AllTime;
    std::int64_t min_value = 0;  // inclusive bounds; the platform refuses other values
    std::int64_t max_value = 0;
    [[nodiscard]] bool operator==(const PlatformBoard&) const = default;
};

// Every write is idempotent: by schema_version for declarations, by idempotency_key otherwise.
struct DeclareItemTypes {
    std::uint32_t schema_version = 0;
    std::vector<PlatformItemType> types;
    [[nodiscard]] bool operator==(const DeclareItemTypes&) const = default;
};
struct GrantItem {
    std::string player_id;
    std::string type_key;
    std::string idempotency_key;
    std::optional<std::string> attributes;  // a JSON object as text, at most 4096 bytes; none is {}
    [[nodiscard]] bool operator==(const GrantItem&) const = default;
};
struct ConsumeItem {
    std::string player_id;
    std::int64_t item_id = 0;
    std::string idempotency_key;
    [[nodiscard]] bool operator==(const ConsumeItem&) const = default;
};
struct ListItems {
    std::string player_id;
    [[nodiscard]] bool operator==(const ListItems&) const = default;
};
struct DeclareBoards {
    std::uint32_t schema_version = 0;
    std::vector<PlatformBoard> boards;
    [[nodiscard]] bool operator==(const DeclareBoards&) const = default;
};
struct ReportScore {
    std::string player_id;
    std::string board_key;
    std::int64_t value = 0;
    std::string idempotency_key;
    [[nodiscard]] bool operator==(const ReportScore&) const = default;
};

using PlatformCall = std::variant<DeclareItemTypes, GrantItem, ConsumeItem, ListItems, DeclareBoards, ReportScore>;

// Names of the call kinds, in the order of PlatformCall's alternatives.
inline constexpr std::array<std::string_view, std::variant_size_v<PlatformCall>> platform_call_kinds{
    "declare_item_types", "grant_item", "consume_item", "list_items", "declare_boards", "report_score"};

[[nodiscard]] std::string_view platform_call_kind(const PlatformCall& call);

// The platform's refusal code (`player_unknown`, `server_key_revoked`, ...) or the backend's own (`no_platform`,
// `platform_unreachable`).
struct PlatformError {
    std::string code;
    std::string message;
    [[nodiscard]] bool operator==(const PlatformError&) const = default;
};

inline constexpr std::string_view platform_error_no_platform = "no_platform";

// A finished call: the platform's JSON answer in `answer`, or `error`.
struct PlatformReply {
    PlatformCall call;
    std::string answer;
    std::optional<PlatformError> error;
};

struct PlatformReplied {
    PlatformReply reply;
};

// Where calls go. submit must not block; take_replies hands each finished call over once.
class PlatformBackend {
public:
    PlatformBackend() = default;
    PlatformBackend(const PlatformBackend&) = delete;
    PlatformBackend& operator=(const PlatformBackend&) = delete;
    PlatformBackend(PlatformBackend&&) = delete;
    PlatformBackend& operator=(PlatformBackend&&) = delete;
    virtual ~PlatformBackend() = default;

    virtual void submit(PlatformCall call) = 0;
    [[nodiscard]] virtual std::vector<PlatformReply> take_replies() = 0;
    [[nodiscard]] virtual bool is_linked() const = 0;  // true for a real platform
};

// The default backend: every call fails with no_platform.
class NoPlatform final : public PlatformBackend {
public:
    void submit(PlatformCall call) override;
    [[nodiscard]] std::vector<PlatformReply> take_replies() override;
    [[nodiscard]] bool is_linked() const override {
        return false;
    }

private:
    std::vector<PlatformReply> replies_;
};

// For tests: keeps the calls; fill `replies` to answer.
class RecordingPlatform final : public PlatformBackend {
public:
    void submit(PlatformCall call) override {
        calls.push_back(std::move(call));
    }
    [[nodiscard]] std::vector<PlatformReply> take_replies() override {
        return std::exchange(replies, {});
    }
    [[nodiscard]] bool is_linked() const override {
        return true;
    }

    std::vector<PlatformCall> calls;
    std::vector<PlatformReply> replies;
};

struct PlatformLink {
    std::unique_ptr<PlatformBackend> backend = std::make_unique<NoPlatform>();
    // Differs on every server start: part of idempotency keys of per-run events.
    std::string run_id = "no-platform";

    void submit(PlatformCall call) const {
        backend->submit(std::move(call));
    }
    [[nodiscard]] bool is_linked() const {
        return backend->is_linked();
    }
};

struct PlatformKindCount {
    std::uint64_t ok = 0;
    std::uint64_t failed = 0;
};

struct PlatformStats {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    std::map<std::string, PlatformKindCount, std::less<>> by_kind;

    [[nodiscard]] PlatformKindCount of_kind(std::string_view kind) const;
};

// Registers the resources and the two systems: "platform.hand_over" (PreUpdate: finished calls become messages and
// stats) and "platform.publish_messages" (FixedFirst). Safe to call more than once.
void add_platform_contract(App& app);

}  // namespace retreat::engine_api
