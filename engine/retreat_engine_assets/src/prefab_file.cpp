#include "retreat_engine_assets/prefab_file.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <nlohmann/json.hpp>
#include <optional>

#include "retreat_engine_api/float_text.hpp"

namespace retreat::engine_assets {

namespace {

using Json = nlohmann::json;

constexpr std::string_view expected_shape =
    R"(expected {"bounds_min", "bounds_max", "parts": [{"model", "translation", "rotation", "scale"}]})";

template <std::size_t N>
std::optional<std::array<float, N>> numbers_of(const Json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_array() || found->size() != N) {
        return std::nullopt;
    }
    std::array<float, N> values{};
    for (std::size_t i = 0; i < N; ++i) {
        if (!(*found)[i].is_number()) {
            return std::nullopt;
        }
        values[i] = static_cast<float>((*found)[i].template get<double>());
    }
    return values;
}

std::unexpected<std::string> not_a_prefab(std::string_view why) {
    return std::unexpected(std::format("not a prefab file ({}); {}", why, expected_shape));
}

std::expected<PrefabPartFile, std::string> part_of(const Json& json) {
    if (!json.is_object()) {
        return not_a_prefab("a part is not an object");
    }
    PrefabPartFile part;
    const auto model = json.find("model");
    const auto translation = numbers_of<3>(json, "translation");
    const auto rotation = numbers_of<4>(json, "rotation");
    const auto scale = numbers_of<3>(json, "scale");
    if (model == json.end() || !model->is_string()) {
        return not_a_prefab("a part has no `model` string");
    }
    if (!translation || !rotation || !scale) {
        return not_a_prefab("a part's `translation`, `rotation` or `scale` is missing or not a list of numbers");
    }
    part.model = model->get<std::string>();
    part.translation = *translation;
    part.rotation = *rotation;
    part.scale = *scale;
    return part;
}

std::expected<void, std::string> check_part(const PrefabPartFile& part, std::size_t index) {
    const auto finite = [](float value) { return std::isfinite(value); };
    if (!std::ranges::all_of(part.translation, finite) || !std::ranges::all_of(part.rotation, finite) ||
        !std::ranges::all_of(part.scale, finite)) {
        return std::unexpected(std::format("part {} (`{}`) has a number that is not finite", index, part.model));
    }
    float squared = 0.0F;
    for (const float value : part.rotation) {
        squared += value * value;
    }
    const float length = std::sqrt(squared);
    if (std::abs(length - 1.0F) > 1.0e-3F) {
        return std::unexpected(
            std::format("part {} (`{}`) has a rotation of length {}; it must be a unit quaternion [x, y, z, w]", index,
                        part.model, engine_api::float_text(length)));
    }
    if (std::ranges::any_of(part.scale, [](float value) { return value <= 0.0F; })) {
        return std::unexpected(std::format("part {} (`{}`) has scale [{}, {}, {}]; every axis must be positive", index,
                                           part.model, engine_api::float_text(part.scale[0]),
                                           engine_api::float_text(part.scale[1]),
                                           engine_api::float_text(part.scale[2])));
    }
    std::string lower = part.model;
    std::ranges::transform(lower, lower.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    if (!lower.ends_with(".gltf") && !lower.ends_with(".glb")) {
        return std::unexpected(std::format("part {} model `{}` is not a .gltf or .glb file", index, part.model));
    }
    return {};
}

}  // namespace

engine_api::Transform PrefabPartFile::transform() const {
    const float length = std::sqrt((rotation[0] * rotation[0]) + (rotation[1] * rotation[1]) +
                                   (rotation[2] * rotation[2]) + (rotation[3] * rotation[3]));
    const float inverse = length > 0.0F ? 1.0F / length : 0.0F;
    return {.translation = {translation[0], translation[1], translation[2]},
            .rotation = {rotation[0] * inverse, rotation[1] * inverse, rotation[2] * inverse, rotation[3] * inverse},
            .scale = {scale[0], scale[1], scale[2]}};
}

std::expected<PrefabFile, std::string> parse_prefab_file(std::span<const std::uint8_t> bytes) {
    const Json json = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return not_a_prefab(json.is_discarded() ? "not JSON" : "not a JSON object");
    }
    const auto bounds_min = numbers_of<3>(json, "bounds_min");
    const auto bounds_max = numbers_of<3>(json, "bounds_max");
    const auto parts = json.find("parts");
    if (!bounds_min || !bounds_max || parts == json.end() || !parts->is_array()) {
        return not_a_prefab("`bounds_min`, `bounds_max` or `parts` is missing or of the wrong type");
    }
    PrefabFile file{.bounds_min = *bounds_min, .bounds_max = *bounds_max};
    for (const Json& entry : *parts) {
        auto part = part_of(entry);
        if (!part) {
            return std::unexpected(part.error());
        }
        file.parts.push_back(std::move(*part));
    }
    if (file.parts.empty()) {
        return std::unexpected(std::string("the prefab has no parts"));
    }
    for (std::size_t i = 0; i < file.parts.size(); ++i) {
        if (const auto checked = check_part(file.parts[i], i); !checked) {
            return std::unexpected(checked.error());
        }
    }
    return file;
}

}  // namespace retreat::engine_assets
