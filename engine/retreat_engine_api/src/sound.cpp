#include "retreat_engine_api/sound.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/number_text.hpp"

namespace retreat::engine_api {

using coresdk_math::Vec3;

std::expected<void, SoundError> SoundPlayback::validate() const {
    if (std::ranges::all_of(path, [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); })) {
        return std::unexpected(
            SoundError{.code = SoundErrorCode::EmptyPath, .message = "sound path must not be empty"});
    }
    if (!(std::isfinite(volume) && volume >= 0.0F && volume <= max_sound_volume)) {
        return std::unexpected(SoundError{.code = SoundErrorCode::BadVolume,
                                          .message = "sound volume must be from 0 to " +
                                                     display_number(max_sound_volume) + ", got " +
                                                     display_number(volume)});
    }
    return {};
}

std::expected<void, SoundError> SoundPosition::validate() const {
    if (!(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z))) {
        return std::unexpected(SoundError{.code = SoundErrorCode::BadPosition,
                                          .message = "sound position must be finite, got [" +
                                                     display_number(position.x) + ", " + display_number(position.y) +
                                                     ", " + display_number(position.z) + "]"});
    }
    if (!(std::isfinite(reach) && reach > sound_full_volume_distance)) {
        return std::unexpected(SoundError{.code = SoundErrorCode::BadReach,
                                          .message = "sound reach must be above " +
                                                     display_number(sound_full_volume_distance) + ", got " +
                                                     display_number(reach)});
    }
    return {};
}

SoundMix spatial_mix(const SoundListener& listener, const SoundPosition& source) {
    const Vec3 offset = source.position - listener.position;
    const float distance = coresdk_math::length(offset);
    const float span =
        coresdk_math::max_of(source.reach - sound_full_volume_distance, std::numeric_limits<float>::epsilon());
    const float left_to_go = coresdk_math::clamp((source.reach - distance) / span, 0.0F, 1.0F);
    // As glam's try_normalize: no direction when the reciprocal of the length is not finite and positive.
    const float reciprocal = 1.0F / distance;
    const float pan = std::isfinite(reciprocal) && reciprocal > 0.0F
                          ? coresdk_math::clamp(coresdk_math::dot(offset * reciprocal, listener.right), -1.0F, 1.0F)
                          : 0.0F;
    return SoundMix{.gain = left_to_go * left_to_go, .pan = pan};
}

void add_sound_contract(App& app) {
    World& world = app.world();
    world.init_resource<SoundEvents>();
    world.init_resource<NetViewTick>();
    world.init_resource<NetSimulatedTick>();
}

}  // namespace retreat::engine_api
