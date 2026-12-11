#include "collide_box.hpp"

namespace retreat::physics {

bool collide(const Placed& a, const Placed& b, float margin, std::uint8_t previous_axis, Manifold& out) {
    out = Manifold{};
    const bool a_box = a.shape.type == ShapeType::Cuboid;
    const bool b_box = b.shape.type == ShapeType::Cuboid;
    if (a_box && b_box) {
        return collide_box_box(a, b, margin, previous_axis, out);
    }
    if (a_box) {
        return collide_box_round(a, b, margin, out);
    }
    if (b_box) {
        const bool hit = collide_box_round(b, a, margin, out);
        out.normal = -out.normal;
        return hit;
    }
    return collide_round_round(a, b, margin, out);
}

}  // namespace retreat::physics
