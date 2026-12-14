// Interest filtering (port of `net_interest.rs`): which replicated entities the server sends to which client. All of
// it is set on the server only and none of it is replicated, except NetServerDriven.
//
//  - NetInterestZone on a replicated entity: the place it is in (an area id). An entity without one is sent to
//    everybody (a match entity, an account session).
//  - NetViewer on a client's own character: that client looks from there (its zone and Transform). A client without a
//    viewer (a login screen) gets no zoned entity.
//  - NetInterestRadius (resource): how far a viewer sees inside its zone; empty is the whole zone.
//  - NetZoneWide on a zoned entity: every viewer of the zone gets it, however far.
//
// The rule is the pure is_interesting; the server applies it per client, together with NetPrivateTo (net_state.hpp),
// to bodies and replicated components alike. An entity that leaves a client's interest is removed from that client
// and made again when it comes back.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/net_state.hpp"

namespace retreat::engine_api {

struct NetInterestZone {  // NOLINT(bugprone-exception-escape): the implicit string move may allocate
    std::string zone;
};

struct NetViewer {
    std::uint32_t client_id = 0;
};

struct NetZoneWide {};

// A resource: metres a viewer sees zoned entities in its own zone, horizontal and vertical together.
struct NetInterestRadius {
    std::optional<float> radius;
};

// An entity a client already sees stays seen until this fraction beyond the radius (no flicker at the edge).
inline constexpr float interest_hysteresis = 0.1F;

// Where an entity or a viewer is, for is_interesting. `zone` points into the component that names it.
struct ZonePosition {
    std::string_view zone;
    coresdk_math::Vec3 position;
};

// Whether a client whose viewer is `viewer` (empty without one) should get an entity in `entity` (empty when it has
// no zone). `already_seen`: the client got it in the last state.
[[nodiscard]] bool is_interesting(const std::optional<ZonePosition>& entity, const std::optional<ZonePosition>& viewer,
                                  std::optional<float> radius, bool already_seen);

// On a replicated entity whose state only the server can know (an AI monster): clients never predict it and never
// correct for it, they take the server's newest values as they arrive. Registered by add_net_contract.
struct NetServerDriven {
    static constexpr NetStateInfo net{.id = "net.server_driven"};
};

}  // namespace retreat::engine_api
