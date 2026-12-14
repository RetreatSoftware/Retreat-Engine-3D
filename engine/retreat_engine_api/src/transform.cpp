#include "retreat_engine_api/transform.hpp"

#include <cmath>
#include <vector>

namespace retreat::engine_api {

using coresdk_math::Mat3;
using coresdk_math::Vec3;

namespace {

Mat3 product(const Mat3& a, const Mat3& b) {
    const Mat3 columns = coresdk_math::transposed(b);
    const auto row = [&columns](Vec3 r) {
        return Vec3{coresdk_math::dot(r, columns.row0), coresdk_math::dot(r, columns.row1),
                    coresdk_math::dot(r, columns.row2)};
    };
    return {row(a.row0), row(a.row1), row(a.row2)};
}

void write(World& world, Entity entity, const GlobalTransform& global) {
    world.add<GlobalTransform>(entity, global);
    for (const Entity child : world.children_of(entity)) {
        if (const auto* local = world.try_get<const Transform>(child)) {
            write(world, child, compose(global, *local));
        }
    }
}

}  // namespace

GlobalTransform global_from(const Transform& local) {
    const Mat3 rotation = coresdk_math::mat3_from_quat(local.rotation);
    const auto scaled = [&local](Vec3 row) {
        return Vec3{row.x * local.scale.x, row.y * local.scale.y, row.z * local.scale.z};
    };
    return {.linear = {scaled(rotation.row0), scaled(rotation.row1), scaled(rotation.row2)},
            .translation = local.translation};
}

GlobalTransform compose(const GlobalTransform& parent, const Transform& local) {
    const GlobalTransform own = global_from(local);
    return {.linear = product(parent.linear, own.linear), .translation = apply(parent, own.translation)};
}

Vec3 apply(const GlobalTransform& transform, Vec3 point) {
    return transform.linear * point + transform.translation;
}

coresdk_math::Quat look_rotation(Vec3 direction, Vec3 up) {
    const auto unit = [](Vec3 v) {
        const float length = std::sqrt(coresdk_math::dot(v, v));
        return length > 0.0F && std::isfinite(length) ? v * (1.0F / length) : Vec3{};
    };
    const Vec3 back = unit(direction * -1.0F);
    if (coresdk_math::dot(back, back) == 0.0F) {
        return {};
    }
    Vec3 right = unit(coresdk_math::cross(up, back));
    if (coresdk_math::dot(right, right) == 0.0F) {
        // Looking along `up` (a sun straight overhead): any axis across the view will do, as in Bevy.
        const Vec3 other = std::abs(back.x) < 0.9F ? Vec3{1.0F, 0.0F, 0.0F} : Vec3{0.0F, 0.0F, 1.0F};
        right = unit(coresdk_math::cross(other, back));
    }
    const Vec3 above = coresdk_math::cross(back, right);
    // Shepperd: the columns of the matrix are right, above, back; take the largest component first.
    const float trace = right.x + above.y + back.z;
    coresdk_math::Quat q{};
    if (trace > 0.0F) {
        const float s = 2.0F * std::sqrt(trace + 1.0F);
        q.x = (above.z - back.y) / s;
        q.y = (back.x - right.z) / s;
        q.z = (right.y - above.x) / s;
        q.w = 0.25F * s;
    } else if (right.x > above.y && right.x > back.z) {
        const float s = 2.0F * std::sqrt(1.0F + right.x - above.y - back.z);
        q.x = 0.25F * s;
        q.y = (above.x + right.y) / s;
        q.z = (back.x + right.z) / s;
        q.w = (above.z - back.y) / s;
    } else if (above.y > back.z) {
        const float s = 2.0F * std::sqrt(1.0F + above.y - right.x - back.z);
        q.x = (above.x + right.y) / s;
        q.y = 0.25F * s;
        q.z = (back.y + above.z) / s;
        q.w = (back.x - right.z) / s;
    } else {
        const float s = 2.0F * std::sqrt(1.0F + back.z - right.x - above.y);
        q.x = (back.x + right.z) / s;
        q.y = (back.y + above.z) / s;
        q.z = 0.25F * s;
        q.w = (right.y - above.x) / s;
    }
    return q;
}

void propagate_transforms(World& world) {
    std::vector<Entity> roots;
    world.for_each_unordered<const Transform>([&](Entity entity, const Transform&) {
        if (!world.has<Transform>(world.parent_of(entity))) {
            roots.push_back(entity);
        }
    });
    for (const Entity root : roots) {
        write(world, root, global_from(world.get<const Transform>(root)));
    }
}

}  // namespace retreat::engine_api
