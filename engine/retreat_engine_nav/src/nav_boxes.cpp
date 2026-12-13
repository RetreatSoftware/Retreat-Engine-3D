#include "retreat_engine_nav/nav_boxes.hpp"

#include <cstdint>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"

namespace retreat::engine_nav {

std::vector<NavBox> nav_boxes_from_world(engine_api::World& world) {
    std::vector<NavBox> found;
    world.for_each_named_in_name_order<const engine_api::PhysicsBody, const engine_api::Transform>(
        [&world, &found](engine_api::Entity entity, const engine_api::PhysicsBody& body,
                         const engine_api::Transform& transform) {
            if (body.kind != engine_api::PhysicsBodyKind::Fixed ||
                body.shape.type != engine_api::PhysicsShapeType::Cuboid ||
                world.has<engine_api::RetiredEntity>(entity)) {
                return;
            }
            const Vec3 center = transform.translation + rotate(transform.rotation, body.shape_offset);
            const Vec3 half = body.shape.half_extents;
            NavBox box;
            for (std::uint32_t corner = 0; corner < 8; ++corner) {
                const Vec3 local{(corner & 1U) == 0 ? -half.x : half.x, (corner & 2U) == 0 ? -half.y : half.y,
                                 (corner & 4U) == 0 ? -half.z : half.z};
                const Vec3 point = center + rotate(transform.rotation, local);
                box = corner == 0
                          ? NavBox{point, point}
                          : NavBox{{coresdk_math::min_of(box.min.x, point.x), coresdk_math::min_of(box.min.y, point.y),
                                    coresdk_math::min_of(box.min.z, point.z)},
                                   {coresdk_math::max_of(box.max.x, point.x), coresdk_math::max_of(box.max.y, point.y),
                                    coresdk_math::max_of(box.max.z, point.z)}};
            }
            found.push_back(box);
        });
    return found;
}

}  // namespace retreat::engine_nav
