#include "retreat_engine_api/animation_playback.hpp"

#include <algorithm>
#include <cmath>

#include "retreat_engine_api/float_text.hpp"

namespace retreat::engine_api {

namespace {

// The share of a layer at full weight, so its blend stays finite.
constexpr float full_layer_share = 1.0F - 1.0e-5F;

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

// Rust's `{:?}` of `Option<f32>` holding a value.
std::string some_text(float value) {
    std::string text = float_text(value);
    if (std::isfinite(value) && text.find('.') == std::string::npos) {
        text += ".0";
    }
    return "Some(" + text + ")";
}

}  // namespace

ClipPlayback ClipPlayback::once(std::string clip) {
    return {.clip = std::move(clip)};
}

ClipPlayback ClipPlayback::loop(std::string clip) {
    return {.clip = std::move(clip), .looping = true};
}

std::expected<void, std::string> AnimationPlayback::validate() const {
    for (std::size_t index = 0; index < clips.size(); ++index) {
        const ClipPlayback& clip = clips[index];
        if (blank(clip.clip)) {
            return std::unexpected("an animation clip name must not be empty");
        }
        if (!(std::isfinite(clip.weight) && clip.weight >= 0.0F && clip.weight <= 1.0F)) {
            return std::unexpected("weight of clip `" + clip.clip + "` must be from 0 to 1, got " +
                                   float_text(clip.weight));
        }
        if (!(std::isfinite(clip.speed) && clip.speed >= 0.0F && clip.speed <= max_clip_speed)) {
            return std::unexpected("speed of clip `" + clip.clip + "` must be from 0 to " + float_text(max_clip_speed) +
                                   ", got " + float_text(clip.speed));
        }
        if (clip.time && !(std::isfinite(*clip.time) && *clip.time >= 0.0F)) {
            return std::unexpected("time of clip `" + clip.clip + "` must be 0 or more seconds, got " +
                                   some_text(*clip.time));
        }
        if (clip.mask && blank(*clip.mask)) {
            return std::unexpected("mask of clip `" + clip.clip + "` must be a mask name or None, got an empty name");
        }
        const auto before = clips.begin() + static_cast<std::ptrdiff_t>(index);
        if (std::any_of(clips.begin(), before,
                        [&clip](const ClipPlayback& other) { return other.clip == clip.clip; })) {
            return std::unexpected("clip `" + clip.clip + "` is listed twice; list each clip once");
        }
    }
    return {};
}

std::expected<void, std::string> AnimationSetup::validate() const {
    if (masks.size() > max_bone_masks) {
        return std::unexpected("at most " + std::to_string(max_bone_masks) + " bone masks, got " +
                               std::to_string(masks.size()));
    }
    for (std::size_t index = 0; index < masks.size(); ++index) {
        const BoneMask& mask = masks[index];
        if (blank(mask.name)) {
            return std::unexpected("bone mask " + std::to_string(index) + " has no name");
        }
        if (mask.joints.empty()) {
            return std::unexpected("bone mask `" + mask.name + "` lists no joints");
        }
        const auto before = masks.begin() + static_cast<std::ptrdiff_t>(index);
        if (std::any_of(masks.begin(), before, [&mask](const BoneMask& other) { return other.name == mask.name; })) {
            return std::unexpected("bone mask `" + mask.name + "` is listed twice");
        }
    }
    return {};
}

std::optional<std::size_t> AnimationSetup::layer_of(const std::optional<std::string>& mask) const {
    if (!mask) {
        return 0;
    }
    for (std::size_t index = 0; index < masks.size(); ++index) {
        if (masks[index].name == *mask) {
            return index + 1;
        }
    }
    return std::nullopt;
}

float masked_layer_weight(float clip_weight, float layer_weight) {
    if (layer_weight <= 0.0F || clip_weight <= 0.0F) {
        return 0.0F;
    }
    const float share = std::min(layer_weight, full_layer_share);
    return (clip_weight / layer_weight) * share / (1.0F - share);
}

}  // namespace retreat::engine_api
