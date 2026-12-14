// One-shot effects: each id once per machine, as a sphere that grows over its lifetime. Requests are taken after
// every tick (replayed ones included); ages advance only on ticks that are not replays.
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

#include "internal.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visual_effects.hpp"
#include "retreat_engine_api/visuals.hpp"
#include "retreat_engine_core/once_queue.hpp"

namespace retreat::engine_visuals {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::VisualEffect;
using engine_api::World;

namespace {

constexpr std::string_view effect_name_prefix = "effect/";

/// A resource: what this machine knows about effects.
struct EffectLog {  // NOLINT(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
    engine_core::OnceQueue<VisualEffect> queue;
    std::uint64_t played = 0;
};

struct ActiveEffect {
    VisualEffect effect;
    std::uint32_t age = 0;
};

/// It grows fast, then slower, to the full radius.
engine_api::SphereVisual sphere_at(const VisualEffect& effect, std::uint32_t age) {
    const auto life = static_cast<float>(effect.ticks > 0 ? effect.ticks : 1);
    const float progress = static_cast<float>(age + 1) / life;
    return {.radius = effect.radius * std::sqrt(progress < 1.0F ? progress : 1.0F),
            .color = effect.color,
            .glow = effect.glow};
}

void take_requests(World& world) {
    auto& requests = world.resource<engine_api::VisualEffects>().requests;
    const std::uint64_t tick = world.resource<const engine_api::NetSimulatedTick>().tick;
    auto& log = world.resource<EffectLog>();
    for (VisualEffect& effect : requests) {
        const std::string id = effect.id;
        const engine_api::EffectTime time = effect.time;
        log.queue.add(id, time, tick, std::move(effect));
    }
    requests.clear();
}

void age_effects(World& world) {
    auto& log = world.resource<EffectLog>();
    const bool replay = world.resource<const engine_api::TickContext>().kind == engine_api::TickKind::Replay;
    if (!replay) {
        log.queue.live_tick();
        for (const Entity entity : world.holders_of<ActiveEffect>()) {
            auto& active = world.get<ActiveEffect>(entity);
            if (++active.age >= active.effect.ticks) {
                world.despawn(entity);
            } else {
                world.add<engine_api::SphereVisual>(entity, sphere_at(active.effect, active.age));
            }
        }
    }
    for (VisualEffect& effect : log.queue.take_due(world.resource<const engine_api::NetViewTick>().view)) {
        ++log.played;
        const Entity entity = world.spawn();
        if (!world.set_name(entity, std::string(effect_name_prefix) + effect.id)) {
            world.clear_name(entity);
        }
        world.add<engine_api::Transform>(entity, engine_api::Transform{.translation = effect.position});
        world.add<engine_api::SphereVisual>(entity, sphere_at(effect, 0));
        world.add<ActiveEffect>(entity, ActiveEffect{.effect = std::move(effect)});
    }
}

CommandResult play_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(9); !count) {
        return std::unexpected(count.error());
    }
    const auto id = args.parse<std::string>(0, "id");
    if (!id) {
        return std::unexpected(id.error());
    }
    constexpr std::array<std::string_view, 7> names{"x", "y", "z", "radius", "r", "g", "b"};
    std::array<float, 7> numbers{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto value = args.parse<float>(i + 1, names[i]);
        if (!value) {
            return std::unexpected(value.error());
        }
        numbers[i] = *value;
    }
    const auto ticks = args.parse<std::uint32_t>(8, "ticks");
    if (!ticks) {
        return std::unexpected(ticks.error());
    }
    const bool placed = std::isfinite(numbers[0]) && std::isfinite(numbers[1]) && std::isfinite(numbers[2]);
    if (!(placed && std::isfinite(numbers[3]) && numbers[3] > 0.0F)) {
        return std::unexpected(args.failure("the position is finite and the radius positive"));
    }
    world.resource<engine_api::VisualEffects>().play({.id = *id,
                                                      .position = {numbers[0], numbers[1], numbers[2]},
                                                      .radius = numbers[3],
                                                      .color = {numbers[4], numbers[5], numbers[6]},
                                                      .glow = 1.0F,
                                                      .ticks = *ticks});
    return CommandOutcome::proceed();
}

CommandResult assert_played_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint64_t>(0, "count");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const std::uint64_t played = world.resource<const EffectLog>().played;
    if (played != *expected) {
        return std::unexpected(
            args.failure(std::to_string(played) + " effects were played, expected " + std::to_string(*expected)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_visible_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto id = args.parse<std::string>(0, "id");
    if (!id) {
        return std::unexpected(id.error());
    }
    for (const Entity entity : world.holders_of<ActiveEffect>()) {
        if (world.get<const ActiveEffect>(entity).effect.id == *id) {
            return CommandOutcome::proceed();
        }
    }
    return std::unexpected(args.failure("no effect `" + *id + "` is showing"));
}

}  // namespace

void register_effects(engine_api::App& app) {
    engine_api::add_visual_effect_contract(app);
    app.world().init_resource<EffectLog>();
    app.add_system(engine_api::Schedule::FixedLast, engine_api::system_desc("visuals.take_effects", &take_requests));
    app.add_system(engine_api::Schedule::FixedLast,
                   engine_api::system_desc("visuals.age_effects", &age_effects, {"visuals.take_effects"}));
    engine_api::register_command(app, "effect.play", "effect.play <id> <x> <y> <z> <radius> <r> <g> <b> <ticks>",
                                 &play_command);
    engine_api::register_command(app, "assert.effects_played", "assert.effects_played <count>", &assert_played_command);
    engine_api::register_command(app, "assert.effect_visible", "assert.effect_visible <id>", &assert_visible_command);
}

}  // namespace retreat::engine_visuals
