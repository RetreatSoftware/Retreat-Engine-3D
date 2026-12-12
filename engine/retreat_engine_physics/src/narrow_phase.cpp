#include "retreat_engine_physics/narrow_phase.hpp"

#include "collide.hpp"

namespace retreat::engine_physics {

bool collide(const Placed& first, const Placed& second, const CollideInput& input, Manifold& out) {
    out = Manifold{};
    const bool first_box = first.shape.type == ShapeType::Cuboid;
    const bool second_box = second.shape.type == ShapeType::Cuboid;
    if (first_box && second_box) {
        return collide_box_box(first, second, input, out);
    }
    if (first_box) {
        // The first shape is a moving body (statics are always second), so it has no internal faces.
        return collide_box_round(first, second, input.margin, 0, out);
    }
    if (second_box) {
        const bool hit = collide_box_round(second, first, input.margin, input.second_internal, out);
        out.normal = -out.normal;
        return hit;
    }
    return collide_round_round(first, second, input.margin, out);
}

}  // namespace retreat::engine_physics
