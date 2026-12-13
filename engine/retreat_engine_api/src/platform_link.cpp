#include "retreat_engine_api/platform_link.hpp"

namespace retreat::engine_api {
namespace {

void hand_over(World& world) {
    auto& link = world.resource<PlatformLink>();
    for (PlatformReply& reply : link.backend->take_replies()) {
        PlatformKindCount& count = world.resource<PlatformStats>().by_kind[std::string(platform_call_kind(reply.call))];
        ++(reply.error.has_value() ? count.failed : count.ok);
        world.resource<TickMessages<PlatformReplied>>().write({.reply = std::move(reply)});
    }
}

void publish(World& world) {
    world.resource<TickMessages<PlatformReplied>>().publish();
}

}  // namespace

std::string_view platform_call_kind(const PlatformCall& call) {
    return platform_call_kinds.at(call.index());
}

void NoPlatform::submit(PlatformCall call) {
    replies_.push_back(
        {.call = std::move(call),
         .answer = {},
         .error = PlatformError{.code = std::string(platform_error_no_platform),
                                .message = "no platform is configured (start the server with RETREAT_PLATFORM_URL "
                                           "and RETREAT_PLATFORM_KEY)"}});
}

std::vector<PlatformReply> NoPlatform::take_replies() {
    return std::exchange(replies_, {});
}

PlatformKindCount PlatformStats::of_kind(std::string_view kind) const {
    const auto found = by_kind.find(kind);
    return found == by_kind.end() ? PlatformKindCount{} : found->second;
}

void add_platform_contract(App& app) {
    World& world = app.world();
    if (world.try_resource<PlatformStats>() != nullptr) {
        return;
    }
    world.init_resource<PlatformLink>();
    world.init_resource<PlatformStats>();
    world.init_resource<TickMessages<PlatformReplied>>();
    app.add_system(Schedule::PreUpdate, system_desc("platform.hand_over", &hand_over));
    app.add_system(Schedule::FixedFirst, system_desc("platform.publish_messages", &publish));
}

}  // namespace retreat::engine_api
