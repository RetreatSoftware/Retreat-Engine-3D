#include "retreat_engine_api/analog_input.hpp"

#include <algorithm>

#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_api/input_actions.hpp"

namespace retreat::engine_api {

float AnalogInput::axis(std::string_view id) const {
    const auto found = axes_.find(id);
    return found == axes_.end() ? 0.0F : found->second.value;
}

std::vector<InputAxis> AnalogInput::declared_axes() const {
    std::vector<InputAxis> out;
    out.reserve(axes_.size());
    for (const auto& [id, entry] : axes_) {
        out.push_back(entry.declared);
    }
    return out;
}

void AnalogInput::add_axis(InputAxis axis) {
    if (axis.id.empty() || std::ranges::any_of(axis.id, [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); })) {
        throw FatalError("register_axis: invalid axis id `" + axis.id + "`; an id is one word like `walk_x`");
    }
    if (axes_.contains(axis.id)) {
        throw FatalError("register_axis: axis `" + axis.id + "` is registered twice; axis ids must be unique");
    }
    std::string id = axis.id;
    Entry entry;
    entry.declared = std::move(axis);
    axes_.emplace(std::move(id), std::move(entry));
}

void AnalogInput::add_look(coresdk_math::Vec2 delta) {
    pending_look_ = coresdk_math::Vec2{pending_look_.x + delta.x, pending_look_.y + delta.y};
}

std::expected<void, std::string> AnalogInput::force_axis(std::string_view id, std::optional<float> value) {
    if (value.has_value() && !(*value >= -1.0F && *value <= 1.0F)) {
        return std::unexpected("an axis value is between -1 and 1, got " + float_text(*value));
    }
    const auto found = axes_.find(id);
    if (found == axes_.end()) {
        std::string ids;
        for (const auto& [name, entry] : axes_) {
            ids += ids.empty() ? "" : ", ";
            ids += name;
        }
        return std::unexpected("no axis `" + std::string(id) + "`; axes: " + ids);
    }
    found->second.forced = value;
    return {};
}

void register_axis(App& app, InputAxis axis) {
    add_input_contract(app);
    app.world().init_resource<AnalogInput>().add_axis(std::move(axis));
}

}  // namespace retreat::engine_api
