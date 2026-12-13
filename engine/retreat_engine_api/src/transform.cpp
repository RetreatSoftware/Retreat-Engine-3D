#include "retreat_engine_api/transform.hpp"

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
