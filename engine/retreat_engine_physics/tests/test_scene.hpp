// Short helpers shared by the narrow phase, cache and seam tests.
#pragma once

#include <gtest/gtest.h>

#include <string>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_physics/body_store.hpp"

namespace retreat::engine_physics::test {

[[nodiscard]] inline BodyDesc body(const std::string& name, BodyKind kind, Shape shape, coresdk_math::Vec3 position,
                                   coresdk_math::Quat rotation = {}, std::uint32_t zone = 0) {
    BodyDesc desc;
    desc.key = BodyKey(name);
    desc.kind = kind;
    desc.shape = shape;
    desc.position = position;
    desc.rotation = rotation;
    desc.zone = zone;
    return desc;
}

[[nodiscard]] inline BodyId add(BodyStore& store, const BodyDesc& desc) {
    const auto id = store.add(desc);
    EXPECT_TRUE(id.has_value()) << desc.key.text();
    return id.value_or(BodyId{});
}

}  // namespace retreat::engine_physics::test
