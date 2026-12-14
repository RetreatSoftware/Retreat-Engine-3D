#include "retreat_engine_animation/pose.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace retreat::engine_animation {

using engine_assets::AnimationPath;
using engine_assets::Interpolation;

namespace {

// A clip that does not loop holds this far before its end.
constexpr float end_hold_margin = 1.0e-4F;

CurveValue normalized(CurveValue q) {
    const float length = std::sqrt((q[0] * q[0]) + (q[1] * q[1]) + (q[2] * q[2]) + (q[3] * q[3]));
    if (length <= 0.0F) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    for (float& part : q) {
        part /= length;
    }
    return q;
}

// Spherical interpolation the short way round (glam's, which Bevy uses).
CurveValue slerp(const CurveValue& from, CurveValue to, float t) {
    float dot = (from[0] * to[0]) + (from[1] * to[1]) + (from[2] * to[2]) + (from[3] * to[3]);
    if (dot < 0.0F) {
        dot = -dot;
        for (float& part : to) {
            part = -part;
        }
    }
    float from_share = 1.0F - t;
    float to_share = t;
    if (dot < 0.9995F) {
        const float angle = std::acos(dot);
        const float sine = std::sin(angle);
        from_share = std::sin((1.0F - t) * angle) / sine;
        to_share = std::sin(t * angle) / sine;
    }
    CurveValue out{};
    for (std::size_t i = 0; i < 4; ++i) {
        out[i] = (from[i] * from_share) + (to[i] * to_share);
    }
    return normalized(out);
}

CurveValue mix(const CurveValue& from, const CurveValue& to, float t, bool rotation) {
    if (rotation) {
        return slerp(from, to, t);
    }
    CurveValue out{};
    for (std::size_t i = 0; i < 4; ++i) {
        out[i] = from[i] + ((to[i] - from[i]) * t);
    }
    return out;
}

// One property while the layers are folded into it.
struct Accumulator {
    CurveValue value{};
    float weight = 0.0F;  // 0: nothing yet
};

void add(Accumulator& into, const CurveValue& value, float weight, bool rotation) {
    if (into.weight <= 0.0F) {
        into = {.value = value, .weight = weight};
        return;
    }
    into.weight += weight;
    into.value = mix(into.value, value, weight / into.weight, rotation);
}

/// The path of names from each of `roots` to the nodes below it (empty for every other node).
std::vector<std::string> node_paths(const engine_assets::ModelData& data, std::span<const std::uint32_t> roots) {
    std::vector<std::string> paths(data.nodes.size());
    std::vector<std::pair<std::uint32_t, std::string>> pending;
    for (const std::uint32_t root : roots) {
        pending.emplace_back(root, std::string());
    }
    while (!pending.empty()) {
        const auto [index, above] = std::move(pending.back());
        pending.pop_back();
        paths[index] = above + "/" + data.nodes[index].name;
        for (const std::uint32_t child : data.nodes[index].children) {
            pending.emplace_back(child, paths[index]);
        }
    }
    return paths;
}

}  // namespace

float clip_pose_time(float time, float duration, bool looping) {
    if (duration <= 0.0F) {
        return 0.0F;
    }
    if (looping) {
        const float rest = std::fmod(time, duration);
        return rest < 0.0F ? rest + duration : rest;
    }
    return std::clamp(time, 0.0F, std::max(duration - end_hold_margin, 0.0F));
}

bool one_shot_finished(const engine_api::ClipPlayback& clip, float time, float duration) {
    return !clip.looping && !clip.time && time >= duration;
}

CurveValue sample_channel(const engine_assets::AnimationChannel& channel, float time) {
    const bool cubic = channel.interpolation == Interpolation::CubicSpline;
    const std::size_t per_key = cubic ? 3 : 1;
    const auto value_at = [&channel, per_key, cubic](std::size_t key) -> const CurveValue& {
        return channel.values[(key * per_key) + (cubic ? 1 : 0)];
    };
    const std::vector<float>& times = channel.times;
    const auto after = std::ranges::upper_bound(times, time);
    if (after == times.begin()) {
        return value_at(0);
    }
    if (after == times.end()) {
        return value_at(times.size() - 1);
    }
    const auto next = static_cast<std::size_t>(after - times.begin());
    const std::size_t key = next - 1;
    if (channel.interpolation == Interpolation::Step) {
        return value_at(key);
    }
    const float span = times[next] - times[key];
    const float t = span > 0.0F ? (time - times[key]) / span : 0.0F;
    const bool rotation = channel.path == AnimationPath::Rotation;
    if (!cubic) {
        return mix(value_at(key), value_at(next), t, rotation);
    }
    // glTF's Hermite spline: tangents are per second.
    const float t2 = t * t;
    const float t3 = t2 * t;
    CurveValue out{};
    for (std::size_t i = 0; i < 4; ++i) {
        out[i] = (((2.0F * t3) - (3.0F * t2) + 1.0F) * value_at(key)[i]) +
                 ((t3 - (2.0F * t2) + t) * span * channel.values[(key * 3) + 2][i]) +
                 (((-2.0F * t3) + (3.0F * t2)) * value_at(next)[i]) + ((t3 - t2) * span * channel.values[next * 3][i]);
    }
    return rotation ? normalized(out) : out;
}

std::vector<LayerWeight> layer_weights(std::span<const engine_api::ClipPlayback> clips,
                                       const engine_api::AnimationSetup& setup) {
    std::vector<LayerWeight> out;
    out.reserve(clips.size());
    std::vector<float> sums(setup.masks.size() + 1, 0.0F);
    for (const engine_api::ClipPlayback& clip : clips) {
        const std::size_t layer = setup.layer_of(clip.mask).value_or(0);
        sums[layer] += clip.weight;
        out.push_back({.layer = layer, .weight = clip.weight});
    }
    for (LayerWeight& entry : out) {
        if (entry.layer != 0) {
            entry.weight = engine_api::masked_layer_weight(entry.weight, sums[entry.layer]);
        }
    }
    return out;
}

std::vector<NodePose> blend_pose(std::span<const PlayingClip> clips, std::span<const std::uint32_t> node_masks,
                                 std::size_t node_count, std::size_t mask_count) {
    std::vector<std::array<Accumulator, 3>> nodes(node_count);
    for (std::size_t layer = 0; layer <= mask_count; ++layer) {
        for (const PlayingClip& clip : clips) {
            if (clip.layer.layer != layer || clip.layer.weight <= 0.0F || clip.animation == nullptr) {
                continue;
            }
            for (const engine_assets::AnimationChannel& channel : clip.animation->channels) {
                if (channel.node >= node_count) {
                    continue;
                }
                if (layer != 0 &&
                    (channel.node >= node_masks.size() || (node_masks[channel.node] & (1U << (layer - 1))) == 0)) {
                    continue;
                }
                add(nodes[channel.node][static_cast<std::size_t>(channel.path)], sample_channel(channel, clip.time),
                    clip.layer.weight, channel.path == AnimationPath::Rotation);
            }
        }
        // The blend so far is one result of weight 1 for the layer above.
        for (auto& node : nodes) {
            for (Accumulator& property : node) {
                if (property.weight > 0.0F) {
                    property.weight = 1.0F;
                }
            }
        }
    }
    std::vector<NodePose> out(node_count);
    for (std::size_t node = 0; node < node_count; ++node) {
        const auto& [translation, rotation, scale] = nodes[node];
        if (translation.weight > 0.0F) {
            out[node].translation = translation.value;
        }
        if (rotation.weight > 0.0F) {
            out[node].rotation = rotation.value;
        }
        if (scale.weight > 0.0F) {
            out[node].scale = scale.value;
        }
    }
    return out;
}

std::expected<std::vector<std::vector<std::uint32_t>>, std::string> match_clip_nodes(
    const engine_assets::ModelData& model, const engine_assets::ModelData& clips) {
    std::vector<bool> animated(clips.nodes.size(), false);
    for (const engine_assets::ModelAnimation& clip : clips.animations) {
        for (const engine_assets::AnimationChannel& channel : clip.channels) {
            animated[channel.node] = true;
        }
    }
    std::vector<std::uint32_t> roots = clips.roots;
    std::ranges::sort(roots);
    std::optional<std::uint32_t> root;
    std::vector<std::string> clip_paths;
    for (const std::uint32_t candidate : roots) {
        clip_paths = node_paths(clips, std::span(&candidate, 1));
        for (std::size_t i = 0; i < clips.nodes.size() && !root; ++i) {
            if (animated[i] && !clip_paths[i].empty()) {
                root = candidate;
            }
        }
        if (root) {
            break;
        }
    }
    if (!root) {
        return std::unexpected("its clip file has no animated node tree");
    }
    const std::string& root_name = clips.nodes[*root].name;
    const std::vector<std::string> in_scene = node_paths(model, model.roots);
    std::optional<std::uint32_t> start;
    for (std::uint32_t i = 0; i < model.nodes.size() && !start; ++i) {
        if (model.nodes[i].name == root_name && !in_scene[i].empty()) {
            start = i;
        }
    }
    if (!start) {
        return std::unexpected("the clip file's root node `" + root_name +
                               "` is not in the model (the files must share their node tree)");
    }
    const std::vector<std::string> model_paths = node_paths(model, std::span(&*start, 1));
    std::multimap<std::string, std::uint32_t> by_path;
    for (std::uint32_t i = 0; i < model.nodes.size(); ++i) {
        if (!model_paths[i].empty()) {
            by_path.emplace(model_paths[i], i);
        }
    }
    std::vector<std::vector<std::uint32_t>> matched(clips.nodes.size());
    for (std::size_t i = 0; i < clips.nodes.size(); ++i) {
        const auto [first, last] = by_path.equal_range(clip_paths[i]);
        for (auto found = first; found != last; ++found) {
            matched[i].push_back(found->second);
        }
    }
    return matched;
}

}  // namespace retreat::engine_animation
