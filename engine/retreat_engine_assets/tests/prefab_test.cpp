// prefab.* and art zones without a window or GPU, on files held in memory. Ported from the Rust tests
// `prefab.rs` (parsing), `tests/engine/prefab_commands.rs` and `tests/engine/art_zones.rs`.
#include "retreat_engine_assets/prefab.hpp"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/art_zones.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_assets/fetch_backend.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/script_driver.hpp"

namespace retreat::engine_assets {
namespace {

using engine_api::ArtZone;
using engine_api::Entity;
using engine_api::HiddenByPrefab;
using engine_api::World;
using engine_core::PendingCommandWork;

const char* const empty_model = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
"nodes":[{"name":"marker"}]})";

std::string one_part(std::string_view rotation = "[0,0,0,1]", std::string_view scale = "[1,1,1]",
                     std::string_view model = "../models/empty.gltf") {
    return R"({"_doc":"ignored","bounds_min":[0,0,0],"bounds_max":[1,1,1],"parts":[{"model":")" + std::string(model) +
           R"(","translation":[1,2,3],"rotation":)" + std::string(rotation) + R"(,"scale":)" + std::string(scale) +
           "}]}";
}

std::map<std::string, std::string> files() {
    return {{"models/empty.gltf", empty_model},
            {"prefabs/one.prefab.json", one_part()},
            {"prefabs/empty.prefab.json", R"({"bounds_min":[0,0,0],"bounds_max":[0,0,0],"parts":[]})"},
            {"prefabs/kit.prefab.json",
             R"({"bounds_min":[0,0,0],"bounds_max":[1,1,1],"parts":[
{"model":"../models/a.gltf","translation":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
{"model":"../models/b.gltf","translation":[2,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]})"},
            {"models/a.gltf", empty_model},
            {"models/b.gltf", empty_model}};
}

FileReader reader_of(std::map<std::string, std::string> held) {
    // NOLINTNEXTLINE(bugprone-exception-escape): the implicit move of the captured map
    return [held = std::move(held)](const std::string& path) -> std::expected<Bytes, ReadError> {
        const auto found = held.find(path);
        if (found == held.end()) {
            return std::unexpected(ReadError("cannot read the file " + path, true));
        }
        return Bytes(found->second.begin(), found->second.end());
    };
}

struct Played {
    engine_api::App app;
    engine_core::ScriptRunSummary summary{};

    explicit Played(std::string_view script, bool drawn = true) {
        engine_core::install_engine_commands(app, 0);
        install_asset_commands(app, std::make_unique<SyncAssetBackend>(reader_of(files())), true);
        auto commands = engine_core::CommandScript::from_text("test.cmds", script);
        engine_core::install_command_script(app, std::move(commands));
        if (!drawn) {
            app.world().insert_resource(engine_api::NothingDrawn{});
        }
        EXPECT_TRUE(app.world().spawn_named("placeholder"));
        const auto ran = engine_core::run_script_headless(app, 1000);
        EXPECT_TRUE(ran);
        summary = ran.value_or(engine_core::ScriptRunSummary{});
    }
    [[nodiscard]] bool passed() const {
        return summary.outcome == engine_core::ScriptProgress::Kind::Passed;
    }
    [[nodiscard]] bool said(std::string_view text) const {
        return summary.failure.find(text) != std::string::npos;
    }
    bool placeholder_hidden() {
        return app.world().has<HiddenByPrefab>(app.world().find_by_name("placeholder").value_or(Entity{}));
    }
};

TEST(PrefabFile, a_valid_file_gives_its_parts_and_transforms) {
    const std::string text = one_part("[0,0,0,1]", "[1,2,1]");
    const auto file = parse_prefab_file(Bytes(text.begin(), text.end()));
    ASSERT_TRUE(file) << file.error();
    ASSERT_EQ(file->parts.size(), 1U);
    const engine_api::Transform transform = file->parts[0].transform();
    EXPECT_FLOAT_EQ(transform.translation.y, 2.0F);
    EXPECT_FLOAT_EQ(transform.scale.y, 2.0F);
}

TEST(PrefabFile, broken_files_say_what_is_wrong) {
    const auto error = [](const std::string& text) {
        const auto file = parse_prefab_file(Bytes(text.begin(), text.end()));
        return file ? std::string() : file.error();
    };
    EXPECT_NE(error("hello").find("not a prefab file"), std::string::npos);
    EXPECT_EQ(error(R"({"bounds_min":[0,0,0],"bounds_max":[0,0,0],"parts":[]})"), "the prefab has no parts");
    EXPECT_NE(error(one_part("[0,0,0,2]")).find("unit quaternion"), std::string::npos);
    EXPECT_NE(error(one_part("[0,0,0,1]", "[1,-2,1]")).find("every axis must be positive"), std::string::npos);
    EXPECT_NE(error(one_part("[0,0,0,1]", "[1,1,1]", "a.fbx")).find("is not a .gltf or .glb file"), std::string::npos);
}

TEST(PrefabCommands, a_prefab_is_placed_and_hides_its_placeholder) {
    Played run(
        "prefab.replace placeholder house prefabs/one.prefab.json 1 0 2 90\n"
        "assert.prefab house shown\nassert.position house 1 0 2\nquit\n");
    EXPECT_TRUE(run.passed()) << run.summary.failure;
    EXPECT_TRUE(run.placeholder_hidden());
    World& world = run.app.world();
    const auto house = world.find_by_name("house");
    ASSERT_TRUE(house);
    ASSERT_EQ(world.children_of(*house).size(), 1U) << "one entity per part";
}

TEST(PrefabCommands, a_missing_replacement_keeps_the_placeholder_and_the_script_goes_on) {
    Played run(
        "prefab.replace placeholder house licensed://nowhere/house.prefab.json 1 0 2 90\n"
        "assert.prefab house missing\nquit\n");
    EXPECT_TRUE(run.passed()) << run.summary.failure;
    EXPECT_FALSE(run.placeholder_hidden());
}

TEST(PrefabCommands, a_missing_prefab_without_placeholder_fails_the_line) {
    const Played run("prefab.spawn house prefabs/missing.prefab.json 0 0 0 0\nquit\n");
    EXPECT_TRUE(run.said("test.cmds:1: prefab `house` could not load `prefabs/missing.prefab.json`"))
        << run.summary.failure;
}

TEST(PrefabCommands, a_broken_prefab_file_fails_even_with_a_placeholder_and_in_the_background) {
    const Played held("prefab.replace placeholder house prefabs/empty.prefab.json 0 0 0 0\nquit\n");
    EXPECT_TRUE(held.said("the prefab has no parts")) << held.summary.failure;
    const Played behind(
        "prefab.spawn_in_background house prefabs/empty.prefab.json 0 0 0 0\nprefab.wait_loaded\nquit\n");
    EXPECT_TRUE(behind.said("the prefab has no parts")) << behind.summary.failure;
}

TEST(PrefabCommands, an_app_that_never_draws_loads_nothing) {
    Played run(
        "prefab.replace placeholder house prefabs/empty.prefab.json 0 0 0 0\n"
        "assert.prefab house not_drawn\nquit\n",
        false);
    EXPECT_TRUE(run.passed()) << run.summary.failure;
    EXPECT_FALSE(run.placeholder_hidden());
}

TEST(PrefabCommands, bad_arguments_say_what_is_wrong) {
    EXPECT_TRUE(Played("prefab.spawn house prefabs/a.json 0 0 0 0\n").said("the file name must end in .prefab.json"));
    EXPECT_TRUE(Played("prefab.replace nobody house prefabs/a.prefab.json 0 0 0 0\n").said("`nobody`"));
    EXPECT_TRUE(Played("assert.prefab placeholder shown\n").said("`placeholder` is not a prefab"));
}

TEST(PrefabCommands, a_background_prefab_does_not_hold_the_next_line_and_wait_loaded_does) {
    const Played early(
        "prefab.spawn_in_background house prefabs/one.prefab.json 0 0 0 0\n"
        "assert.prefab house shown\nquit\n");
    EXPECT_TRUE(early.said("is loading, expected shown")) << early.summary.failure;
    const Played waited(
        "prefab.spawn_in_background house prefabs/one.prefab.json 0 0 0 0\n"
        "prefab.wait_loaded\nassert.prefab house shown\nprefab.wait_loaded\nquit\n");
    EXPECT_TRUE(waited.passed()) << waited.summary.failure;
}

// ---- progress while files arrive ----

/// Answers a fetch only once the test released that file.
class HeldFetcher : public Fetcher {
public:
    explicit HeldFetcher(std::shared_ptr<std::set<std::string>> released) : released_(std::move(released)) {}
    void start(std::uint64_t id, const std::string& path) override {
        asked_.emplace_back(id, path);
    }
    std::vector<Fetched> poll() override {
        std::vector<Fetched> out;
        std::erase_if(asked_, [&](const auto& asked) {
            if (!released_->contains(asked.second)) {
                return false;
            }
            out.push_back({.id = asked.first, .bytes = reader_of(files())(asked.second)});
            return true;
        });
        return out;
    }

private:
    std::shared_ptr<std::set<std::string>> released_;
    std::vector<std::pair<std::uint64_t, std::string>> asked_;
};

struct Frames {
    engine_api::App app;
    engine_core::AppRunner runner{app};

    void frame(int count = 1) {
        for (int i = 0; i < count; ++i) {
            runner.update(15'625'000);
        }
    }
    PendingCommandWork& pending() {
        return app.world().resource<PendingCommandWork>();
    }
    std::string run(std::string_view line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        return result ? std::string() : result.error().message;
    }
};

TEST(PrefabCommands, each_part_file_that_arrives_is_progress) {
    auto released = std::make_shared<std::set<std::string>>();
    Frames f;
    engine_core::install_engine_commands(f.app, 0);
    install_asset_commands(f.app, std::make_unique<FetchingAssetBackend>(std::make_unique<HeldFetcher>(released)),
                           true);
    ASSERT_TRUE(f.runner.start());
    ASSERT_EQ(f.run("prefab.spawn_in_background kit prefabs/kit.prefab.json 0 0 0 0"), "");
    ASSERT_EQ(f.run("prefab.wait_loaded"), "");
    released->insert("prefabs/kit.prefab.json");
    f.frame(3);
    const std::uint64_t waiting = f.pending().progress();
    EXPECT_TRUE(f.pending().is_busy());
    f.frame(5);
    EXPECT_EQ(f.pending().progress(), waiting) << "frames alone are not progress: nothing arrived";
    released->insert("models/a.gltf");
    f.frame(3);
    EXPECT_GT(f.pending().progress(), waiting) << "the first model file arrived";
    EXPECT_TRUE(f.pending().is_busy());
    released->insert("models/b.gltf");
    f.frame(3);
    EXPECT_FALSE(f.pending().is_busy());
    EXPECT_EQ(f.run("assert.prefab kit shown"), "");
}

// ---- art zones ----

std::vector<std::string>& freed_calls() {
    static std::vector<std::string> calls;
    return calls;
}

/// Spawns `<zone>/rock` with a child and `<zone>/lamp`.
void place_rocks(World& world, std::string_view zone) {
    const auto rock = world.spawn_named(std::string(zone) + "/rock");
    const auto part = world.spawn_named(std::string(zone) + "/rock_part");
    ASSERT_TRUE(rock && part);
    world.set_parent(*part, *rock);
    ASSERT_TRUE(world.spawn_named(std::string(zone) + "/lamp"));
}

void note_freed(World& /*world*/, std::string_view zone) {
    freed_calls().emplace_back(zone);
}

void place_house(World& world, std::string_view zone) {
    engine_core::dispatch_command_line(
        world, "test", "prefab.spawn_in_background " + std::string(zone) + "/house prefabs/one.prefab.json 0 0 0 0");
}

struct Zones : Frames {
    explicit Zones(bool hold_files = false) : released(std::make_shared<std::set<std::string>>()) {
        freed_calls().clear();
        engine_core::install_engine_commands(app, 0);
        std::unique_ptr<AssetBackend> backend;
        if (hold_files) {
            backend = std::make_unique<FetchingAssetBackend>(std::make_unique<HeldFetcher>(released));
        } else {
            backend = std::make_unique<SyncAssetBackend>(reader_of(files()));
        }
        install_asset_commands(app, std::move(backend), true);
        engine_api::register_art_zone(app.world(), "city", &place_rocks, &note_freed);
        engine_api::register_art_zone(app.world(), "cave", &place_rocks, &note_freed);
        engine_api::register_art_zone(app.world(), "vault", &place_house, &note_freed);
        EXPECT_TRUE(runner.start());
    }
    void want(std::set<std::string, std::less<>> zones) {
        app.world().resource<engine_api::WantedArtZones>().only = std::move(zones);
    }
    bool exists(std::string_view name) {
        return app.world().find_by_name(name).has_value();
    }
    ArtZoneStatus status(std::string_view zone) {
        return art_zone_status(app.world(), zone);
    }
    std::shared_ptr<std::set<std::string>> released;
};

TEST(ArtZones, wanted_zones_are_placed_and_tagged_and_unwanted_ones_freed_with_their_children) {
    Zones z;
    z.want({"city"});
    z.frame();
    EXPECT_TRUE(z.exists("city/rock") && z.exists("city/rock_part") && z.exists("city/lamp"));
    EXPECT_FALSE(z.exists("cave/rock"));
    EXPECT_EQ(z.app.world().count<ArtZone>(), 2U) << "roots only";
    EXPECT_EQ(z.status("city"), ArtZoneStatus::Ready);
    EXPECT_EQ(z.status("cave"), ArtZoneStatus::Unplaced);

    z.want({"cave"});
    z.frame();
    EXPECT_TRUE(z.exists("cave/rock_part"));
    EXPECT_FALSE(z.exists("city/rock") || z.exists("city/rock_part") || z.exists("city/lamp"));
    EXPECT_EQ(freed_calls(), std::vector<std::string>{"city"});

    z.want({"cave", "city"});
    z.frame();
    EXPECT_TRUE(z.exists("city/rock")) << "placing again after a free spawns the art again";
}

TEST(ArtZones, the_default_places_every_zone_and_a_kept_zone_stays_while_unwanted) {
    Zones z;
    z.frame(2);
    EXPECT_EQ(z.status("cave"), ArtZoneStatus::Ready);
    EXPECT_EQ(z.status("city"), ArtZoneStatus::Ready);
    ASSERT_EQ(z.run("art_zone.keep cave"), "");
    z.want({});
    z.frame();
    EXPECT_EQ(z.status("cave"), ArtZoneStatus::Ready);
    EXPECT_EQ(z.status("city"), ArtZoneStatus::Unplaced);
    ASSERT_EQ(z.run("art_zone.release cave"), "");
    z.frame();
    EXPECT_EQ(z.status("cave"), ArtZoneStatus::Unplaced);
    EXPECT_NE(z.run("art_zone.keep nowhere").find("`nowhere` is not a registered art zone"), std::string::npos);
}

TEST(ArtZones, art_placed_later_joins_its_zone_and_goes_with_it) {
    Zones z;
    z.want({"city"});
    z.frame();
    engine_api::place_in_art_zone(z.app.world(), "city",
                                  [](World& world) { ASSERT_TRUE(world.spawn_named("city/portal_arch")); });
    z.want({});
    z.frame();
    EXPECT_FALSE(z.exists("city/portal_arch"));
}

TEST(ArtZones, a_required_zone_still_loading_holds_the_script_until_its_art_is_there) {
    Zones z(true);
    z.want({});
    z.app.world().resource<engine_api::RequiredArtZones>().zones = {"vault"};
    z.frame(2);
    EXPECT_EQ(z.status("vault"), ArtZoneStatus::Loading);
    EXPECT_TRUE(z.app.world().has_resource<engine_api::ArtLoadingHold>());
    EXPECT_TRUE(z.pending().is_busy());
    EXPECT_EQ(z.run("assert.art_loading_hold on"), "");

    z.released->insert("prefabs/one.prefab.json");
    z.released->insert("models/empty.gltf");
    z.frame(5);
    EXPECT_EQ(z.status("vault"), ArtZoneStatus::Ready);
    EXPECT_FALSE(z.app.world().has_resource<engine_api::ArtLoadingHold>());
    EXPECT_FALSE(z.pending().is_busy());
    EXPECT_EQ(z.run("assert.art_zone vault ready"), "");

    z.app.world().resource<engine_api::RequiredArtZones>().zones.clear();
    z.frame();
    EXPECT_EQ(z.status("vault"), ArtZoneStatus::Unplaced);
    EXPECT_FALSE(z.exists("vault/house"));
}

TEST(ArtZones, nothing_is_placed_or_held_where_nothing_is_drawn) {
    Zones z;
    z.app.world().insert_resource(engine_api::NothingDrawn{});
    z.app.world().resource<engine_api::RequiredArtZones>().zones = {"city"};
    z.frame(2);
    EXPECT_FALSE(z.exists("city/rock"));
    EXPECT_FALSE(z.app.world().has_resource<engine_api::ArtLoadingHold>());
    EXPECT_EQ(z.run("assert.art_zone city unplaced"), "");
}

TEST(ArtZones, the_plan_and_the_hold_are_pure_rules) {
    engine_api::WantedArtZones wanted{.only = std::set<std::string, std::less<>>{"d1"}};
    ArtZonePlan plan = plan_art_zones({{"city", true}, {"d1", false}, {"d2", true}, {"d3", false}}, wanted, {}, {});
    EXPECT_EQ(plan.place, std::vector<std::string>{"d1"});
    EXPECT_EQ(plan.free, (std::vector<std::string>{"city", "d2"}));
    plan = plan_art_zones({{"city", true}, {"d1", false}}, {}, {}, {});
    EXPECT_EQ(plan.place, std::vector<std::string>{"d1"});
    EXPECT_TRUE(plan.free.empty());
    wanted.only = std::set<std::string, std::less<>>{};
    plan = plan_art_zones({{"city", true}, {"d1", false}, {"d2", true}}, wanted, {.zones = {"d1"}}, {.zones = {"d2"}});
    EXPECT_EQ(plan.place, std::vector<std::string>{"d1"});
    EXPECT_EQ(plan.free, std::vector<std::string>{"city"});

    const engine_api::RequiredArtZones required{.zones = {"city", "nothing_drawn_here"}};
    const auto registered = [](std::string_view zone) { return zone == "city"; };
    const auto all = [](ArtZoneStatus status) { return [status](std::string_view) { return status; }; };
    EXPECT_TRUE(hold_needed(required, registered, all(ArtZoneStatus::Loading)));
    EXPECT_TRUE(hold_needed(required, registered, all(ArtZoneStatus::Unplaced)));
    EXPECT_FALSE(hold_needed(required, registered, all(ArtZoneStatus::Ready)));
    EXPECT_FALSE(hold_needed({}, registered, all(ArtZoneStatus::Loading)));
}

}  // namespace
}  // namespace retreat::engine_assets
