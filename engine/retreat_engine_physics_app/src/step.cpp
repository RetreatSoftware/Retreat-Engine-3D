// `physics.step`: what a tick does to the bodies after the controllers have spoken.
#include <string>
#include <vector>

#include "internal.hpp"
#include "retreat_engine_api/character_motion.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_core/engine_log.hpp"

namespace retreat::engine_physics_app {
namespace {

using engine_api::Entity;
using engine_api::PhysicsBody;
using engine_api::PhysicsTeleport;
using engine_api::PhysicsVelocityChange;
using engine_api::PhysicsVelocitySet;
using engine_api::World;

void apply_intangibility(World& world) {
    auto& scene = world.resource<PhysicsScene>();
    for (const BodyEntry& entry : *scene.bodies) {
        if (scene.world.bodies().is_live(entry.body)) {
            expect_done(world, scene.world.set_intangible(entry.body, world.has<engine_api::Intangible>(entry.entity)));
        }
    }
}

// Teleport, then set, then change, body by body in name order. A request waits until the body exists.
void apply_motion_requests(World& world) {
    std::vector<Entity> pending;
    world.for_each_named_in_name_order<const PhysicsBody>([&](Entity entity, const PhysicsBody&) {
        if (world.has<PhysicsLink>(entity) &&
            (world.has<PhysicsTeleport>(entity) || world.has<PhysicsVelocitySet>(entity) ||
             world.has<PhysicsVelocityChange>(entity))) {
            pending.push_back(entity);
        }
    });
    auto& physics = world.resource<PhysicsScene>().world;
    for (const Entity entity : pending) {
        const engine_physics::BodyId body = world.get<PhysicsLink>(entity).body;
        const std::string name(world.name_of(entity).value_or("?"));
        const auto* teleport = world.try_get<const PhysicsTeleport>(entity);
        const auto* set = world.try_get<const PhysicsVelocitySet>(entity);
        const auto* change = world.try_get<const PhysicsVelocityChange>(entity);
        if (body.is_static()) {
            engine_core::log_info(world, "a motion request on a fixed body was ignored (`" + name + "`)");
        } else {
            std::expected<void, engine_physics::PhysicsError> applied;
            if (teleport != nullptr) {
                applied = physics.teleport(body, teleport->position);
                // A teleported character stands on nothing until the next probe.
                if (world.has<engine_api::CharacterGround>(entity)) {
                    world.add<engine_api::CharacterGround>(entity);
                }
            }
            if (applied && (set != nullptr || change != nullptr)) {
                coresdk_math::Vec3 velocity = set != nullptr ? set->value : physics.bodies().moving(body).linear;
                if (change != nullptr) {
                    velocity = velocity + change->value;
                }
                applied = physics.set_linear_velocity(body, velocity);
            }
            if (!applied) {
                report_error(world, "`" + name + "`: " + engine_physics::describe(applied.error()));
            }
        }
        world.remove<PhysicsTeleport>(entity);
        world.remove<PhysicsVelocitySet>(entity);
        world.remove<PhysicsVelocityChange>(entity);
    }
}

}  // namespace

void sync_body_readouts(World& world) {
    auto& scene = world.resource<PhysicsScene>();
    const auto& bodies = scene.world.bodies();
    for (const BodyEntry& entry : *scene.bodies) {
        if (entry.body.is_static() || !bodies.is_live(entry.body) || !world.is_alive(entry.entity)) {
            continue;
        }
        const engine_physics::MovingBody& body = bodies.moving(entry.body);
        if (auto* transform = world.try_get<engine_api::Transform>(entry.entity)) {
            transform->translation = body.position;
            transform->rotation = body.rotation;
        }
        if (auto* velocity = world.try_get<engine_api::PhysicsVelocity>(entry.entity)) {
            velocity->linear = body.linear;
            velocity->angular = body.angular;
        }
    }
}

void run_physics_step(World& world) {
    apply_intangibility(world);
    step_characters(world);
    apply_motion_requests(world);
    if (const auto stepped = world.resource<PhysicsScene>().world.step(); !stepped) {
        report_error(world, stepped.error().message);
    }
    sync_body_readouts(world);
}

}  // namespace retreat::engine_physics_app
