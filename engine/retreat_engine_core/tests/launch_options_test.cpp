// Ports of the launch_options.rs tests (all but the record location and the JSON server offer, which belong to
// the record store and the web page tasks).
#include "retreat_engine_core/launch_options.hpp"

#include <gtest/gtest.h>

#include <array>

namespace retreat::engine_core {
namespace {

std::expected<LaunchOptions, LaunchError> parse(std::vector<std::string> args) {
    return LaunchOptions::parse(args);
}

std::expected<LaunchOptions, LaunchError> url(std::vector<std::pair<std::string, std::string>> pairs) {
    return LaunchOptions::from_url_query_pairs(pairs);
}

::testing::AssertionResult fails_with(const std::expected<LaunchOptions, LaunchError>& result, std::string_view text) {
    if (result.has_value()) {
        return ::testing::AssertionFailure() << "expected an error containing `" << text << "`, got options";
    }
    if (result.error().message.find(text) == std::string::npos) {
        return ::testing::AssertionFailure() << "`" << text << "` not in: " << result.error().message;
    }
    return ::testing::AssertionSuccess();
}

TEST(LaunchOptions, no_arguments_give_the_defaults) {
    const auto options = parse({});
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(*options, LaunchOptions{});
    EXPECT_EQ(options->seed, default_seed);
}

TEST(LaunchOptions, reads_commands_file_and_seed_in_any_order) {
    LaunchOptions expected;
    expected.commands_file = "scripts/verify/a.cmds";
    expected.seed = 42;
    EXPECT_EQ(parse({"--commands", "scripts/verify/a.cmds", "--seed", "42"}), expected);
    EXPECT_EQ(parse({"--seed", "42", "--commands", "scripts/verify/a.cmds"}), expected);
}

TEST(LaunchOptions, no_render_needs_headless) {
    const auto options = parse({"--headless", "--no-render"});
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_TRUE(options->no_render);
    EXPECT_TRUE(fails_with(parse({"--no-render"}), "--no-render only makes sense with --headless"));
}

TEST(LaunchOptions, reads_headless_and_software_renderer_switches) {
    const auto options = parse({"--headless", "--software-renderer"});
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_TRUE(options->headless);
    EXPECT_TRUE(options->software_renderer);
    EXPECT_FALSE(options->commands_file.has_value());
}

TEST(LaunchOptions, a_flag_without_a_value_is_an_error) {
    EXPECT_TRUE(fails_with(parse({"--commands"}), "--commands needs a value"));
    EXPECT_TRUE(fails_with(parse({"--records-dir"}), "--records-dir needs a value"));
    EXPECT_TRUE(fails_with(parse({"--connect"}), "--connect needs a value"));
}

TEST(LaunchOptions, a_seed_that_is_not_a_number_is_an_error_with_the_reason) {
    EXPECT_TRUE(fails_with(parse({"--seed", "-1"}), "--seed `-1` is not a whole number"));
    EXPECT_TRUE(fails_with(parse({"--seed", "-1"}), "from 0 to 18446744073709551615: invalid digit found in string"));
    EXPECT_TRUE(fails_with(parse({"--seed", "18446744073709551616"}), "number too large to fit in target type"));
    const auto biggest = parse({"--seed", "18446744073709551615"});
    if (!biggest.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(biggest->seed, 18446744073709551615ULL);
}

TEST(LaunchOptions, an_unknown_argument_is_an_error_with_the_usage) {
    EXPECT_TRUE(fails_with(parse({"--fast"}), "unknown launch argument `--fast`"));
    EXPECT_TRUE(fails_with(parse({"--fast"}), "usage:"));
}

TEST(LaunchOptions, the_play_token_comes_from_the_fragment) {
    EXPECT_EQ(play_token_of_fragment("#play_token=rpt1.ab.cd"), std::optional<std::string>("rpt1.ab.cd"));
    EXPECT_EQ(play_token_of_fragment("#x=1&play_token=rpt1%2Eab"), std::optional<std::string>("rpt1.ab"));
    EXPECT_EQ(play_token_of_fragment(""), std::nullopt);
    EXPECT_EQ(play_token_of_fragment("#play_token="), std::nullopt);
    EXPECT_EQ(play_token_of_fragment("#other=1"), std::nullopt);
}

TEST(LaunchOptions, identity_token_and_offer_file_need_their_side) {
    const auto client = parse({"--connect", "https://127.0.0.1:5000", "--identity-token", "t1"});
    if (!client.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(client->identity_token, std::optional<std::string>("t1"));
    const auto server = parse({"--server", "0", "--server-offer-file", "o.json"});
    if (!server.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(server->server_offer_file, std::optional<std::string>("o.json"));
    EXPECT_TRUE(fails_with(parse({"--identity-token", "t1"}), "only makes sense with --connect"));
    EXPECT_TRUE(fails_with(parse({"--server-offer-file", "o.json"}), "only makes sense with --server"));
}

TEST(LaunchOptions, url_query_gives_commands_and_seed) {
    const auto options = url({{"commands", "scripts/verify/a.cmds"}, {"seed", "7"}});
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(options->commands_file, std::optional<std::string>("scripts/verify/a.cmds"));
    EXPECT_EQ(options->seed, 7U);
    EXPECT_EQ(url({}), LaunchOptions{});
}

TEST(LaunchOptions, url_query_rejects_unknown_keys_and_bad_seeds) {
    EXPECT_TRUE(fails_with(url({{"headless", "1"}}), "unknown URL launch option `headless`"));
    EXPECT_TRUE(fails_with(url({{"seed", "x"}}), "seed `x` is not a whole number"));
    EXPECT_TRUE(fails_with(url({{"seed", "x"}}), "usage: page URL"));
}

TEST(LaunchOptions, sound_is_muted_for_scripts_and_headless_unless_asked) {
    EXPECT_FALSE(parse({})->sound_muted());
    EXPECT_TRUE(parse({"--commands", "a.cmds"})->sound_muted());
    EXPECT_TRUE(parse({"--headless"})->sound_muted());
    EXPECT_FALSE(parse({"--commands", "a.cmds", "--sound"})->sound_muted());
    EXPECT_FALSE(parse({"--headless", "--sound"})->sound_muted());
    EXPECT_TRUE(parse({"--sound"})->sound);
}

TEST(LaunchOptions, the_module_list_comes_from_the_flag_the_url_or_a_script_line) {
    const std::vector<std::string> two{"players", "menu"};
    EXPECT_TRUE(LaunchOptions{}.modules.empty());
    EXPECT_EQ(parse({"--modules", "players,menu"})->modules, two);
    EXPECT_EQ(url({{"modules", " players, menu,"}})->modules, two);
    EXPECT_EQ(retreat::engine_core::modules_of_script("# a check\r\n# modules: players, menu\r\nquit\r\n"), two);
    EXPECT_TRUE(retreat::engine_core::modules_of_script("quit\n").empty());
}

TEST(LaunchOptions, the_lean_scene_option_comes_from_the_flag_or_the_url) {
    EXPECT_FALSE(LaunchOptions{}.lean_scene);
    EXPECT_TRUE(parse({"--lean-scene"})->lean_scene);
    EXPECT_TRUE(url({{"lean_scene", "1"}})->lean_scene);
    EXPECT_FALSE(url({{"lean_scene", "0"}})->lean_scene);
}

TEST(LaunchOptions, the_url_sound_option_turns_real_playback_on) {
    EXPECT_TRUE(url({{"commands", "a.cmds"}})->sound_muted());
    const auto loud = url({{"commands", "a.cmds"}, {"sound", "1"}});
    EXPECT_TRUE(loud->sound && !loud->sound_muted());
    EXPECT_FALSE(url({{"sound", "0"}})->sound);
}

TEST(LaunchOptions, reads_the_network_options) {
    const auto server = parse({"--server", "4433", "--real-time"});
    if (!server.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(server->net, (NetLaunch{.mode = NetLaunch::Mode::Server, .port = 4433, .url = {}, .cert_hash = {}}));
    EXPECT_TRUE(server->real_time);
    const auto client = parse({"--connect", "https://127.0.0.1:4433", "--cert-hash", "ab"});
    if (!client.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(client->net.mode, NetLaunch::Mode::Client);
    EXPECT_EQ(client->net.url, "https://127.0.0.1:4433");
    EXPECT_EQ(client->net.cert_hash, std::optional<std::string>("ab"));
    // The order of --connect and --cert-hash does not matter.
    const auto reversed = parse({"--cert-hash", "ab", "--connect", "https://h:1"});
    if (!reversed.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(reversed->net.cert_hash, std::optional<std::string>("ab"));
    EXPECT_EQ(parse({})->net.mode, NetLaunch::Mode::Off);
}

TEST(LaunchOptions, network_option_mistakes_are_explained) {
    EXPECT_TRUE(fails_with(parse({"--cert-hash", "ab"}), "--cert-hash only makes sense with --connect"));
    EXPECT_TRUE(fails_with(parse({"--server", "port"}), "not a UDP port"));
    EXPECT_TRUE(fails_with(parse({"--server", "70000"}), "number too large to fit in target type"));
}

TEST(LaunchOptions, reads_the_network_options_from_the_url) {
    const auto options = url({{"connect", "https://127.0.0.1:4433"}, {"cert_hash", "ab"}, {"real_time", "1"}});
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_TRUE(options->real_time);
    EXPECT_EQ(options->net.url, "https://127.0.0.1:4433");
    EXPECT_EQ(options->net.cert_hash, std::optional<std::string>("ab"));
    EXPECT_TRUE(fails_with(url({{"cert_hash", "ab"}}), "cert_hash only makes sense with connect"));
}

TEST(LaunchOptions, reads_the_web_serving_options) {
    const auto server = parse({"--server", "5000", "--serve-web", "target/web"});
    if (!server.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(server->web, (WebServeLaunch{.directory = "target/web", .port = default_web_port, .lan_address = {}}));
    const auto chosen =
        parse({"--serve-web", "web", "--web-port", "0", "--lan-address", "192.168.1.9", "--server", "0"});
    if (!chosen.has_value()) {
        FAIL() << "expected a value";
    }
    if (!chosen->web.has_value()) {
        FAIL() << "expected web serving";
    }
    EXPECT_EQ(chosen->web->port, 0U);
    EXPECT_EQ(chosen->web->lan_address, std::optional<std::string>("192.168.1.9"));
    EXPECT_TRUE(fails_with(parse({"--serve-web", "web"}), "only makes sense with --server"));
    EXPECT_TRUE(fails_with(parse({"--server", "0", "--web-port", "1"}), "only make sense with --serve-web"));
    EXPECT_TRUE(fails_with(parse({"--lan-address", "here"}), "not an IP address"));
}

TEST(LaunchOptions, ip_addresses_are_checked_like_rusts_ip_parser) {
    for (const char* good : {"192.168.1.9", "0.0.0.0", "::1", "::", "fe80::1", "2001:db8::ff00:42:8329",
                             "1:2:3:4:5:6:7:8", "::ffff:192.0.2.1"}) {
        EXPECT_TRUE(is_ip_address(good)) << good;
    }
    for (const char* bad : {"", "here", "1.2.3", "1.2.3.4.5", "256.1.1.1", "01.2.3.4", "1:2:3:4:5:6:7", "1::2::3", ":1",
                            "1:", "12345::1", "g::1", "1.2.3.4:80"}) {
        EXPECT_FALSE(is_ip_address(bad)) << bad;
    }
}

TEST(LaunchOptions, a_served_page_joins_its_server_unless_the_url_chose_one) {
    const std::string id(32, 'a');
    auto relayed = url({});
    if (!relayed.has_value()) {
        FAIL() << "expected a value";
    }
    relayed->join_offered_server(ServerOffer{.server_id = id});
    EXPECT_EQ(relayed->net.mode, NetLaunch::Mode::Client);
    EXPECT_EQ(relayed->net.url, "/api/v1/relay/" + id);
    auto own = url({});
    own->join_offered_server(ServerOffer{.server_id = std::nullopt});
    EXPECT_EQ(own->net.mode, NetLaunch::Mode::Client);
    EXPECT_EQ(own->net.url, "");
    auto chosen = url({{"connect", "https://other:1"}});
    const LaunchOptions before = *chosen;
    chosen->join_offered_server(ServerOffer{.server_id = id});
    EXPECT_EQ(*chosen, before);
}

TEST(LaunchOptions, a_server_offer_names_a_relay_id_or_the_own_origin) {
    const std::string id(32, '0');
    const auto relayed = parse_server_offer(R"({"server_id":")" + id + R"("})");
    ASSERT_TRUE(relayed.has_value() && relayed->has_value());
    EXPECT_EQ(relayed.value_or(std::nullopt).value_or(ServerOffer{}).server_id, id);
    const auto own = parse_server_offer(R"({"server_id":null})");
    ASSERT_TRUE(own.has_value() && own->has_value());
    EXPECT_FALSE(own.value_or(std::nullopt).value_or(ServerOffer{}).server_id.has_value());
    const auto none = parse_server_offer("null\n");
    ASSERT_TRUE(none.has_value());
    EXPECT_FALSE(none->has_value());
    EXPECT_FALSE(parse_server_offer(R"({"server_id":"../x"})").has_value());
    EXPECT_FALSE(parse_server_offer("{").has_value());
}

TEST(LaunchOptions, only_a_deterministic_script_runs_headless_frames_back_to_back) {
    EXPECT_EQ(LaunchOptions::headless_frame_wait(true, false), std::chrono::nanoseconds::zero());
    for (const auto [script, real_time] : {std::pair{false, false}, std::pair{false, true}, std::pair{true, true}}) {
        const auto wait = LaunchOptions::headless_frame_wait(script, real_time);
        EXPECT_EQ(wait, std::chrono::nanoseconds(7'812'500));
    }
}

TEST(LaunchOptions, bots_need_a_server_and_a_script_and_never_draw) {
    const auto options =
        parse({"--connect", "https://127.0.0.1:9", "--commands", "bot.cmds", "--bots", "32", "--bot-first", "33"});
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(options->bots, (std::optional<BotsLaunch>(BotsLaunch{.count = 32, .first = 33})));
    EXPECT_TRUE(options->headless && options->no_render && options->real_time);
    const auto one = parse({"--connect", "https://127.0.0.1:9", "--commands", "b.cmds", "--bots", "1"});
    if (!one.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(one->bots, (std::optional<BotsLaunch>(BotsLaunch{.count = 1, .first = 1})));
    EXPECT_TRUE(fails_with(parse({"--commands", "b.cmds", "--bots", "2"}), "--bots needs --connect"));
    EXPECT_TRUE(fails_with(parse({"--connect", "https://127.0.0.1:9", "--bots", "2"}), "--commands"));
    EXPECT_TRUE(
        fails_with(parse({"--connect", "https://127.0.0.1:9", "--commands", "b.cmds", "--bots", "0"}), "from 1 to 64"));
    EXPECT_TRUE(fails_with(parse({"--connect", "https://127.0.0.1:9", "--commands", "b.cmds", "--bot-first", "3"}),
                           "only makes sense with --bots"));
}

TEST(LaunchOptions, from_main_args_skips_the_program_path) {
    const std::array<const char*, 4> argv = {"retreat_app.exe", "--seed", "5", "--headless"};
    const auto options = LaunchOptions::from_main_args(4, argv.data());
    if (!options.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(options->seed, 5U);
    EXPECT_TRUE(options->headless);
}

TEST(LaunchOptions, the_gpu_choice_comes_from_the_url) {
    EXPECT_EQ(LaunchOptions{}.gpu, GpuChoice::Auto);
    EXPECT_EQ(url({{"gpu", "webgl2"}})->gpu, GpuChoice::WebGl2);
    EXPECT_EQ(url({{"gpu", "webgpu"}})->gpu, GpuChoice::WebGpu);
    EXPECT_EQ(url({{"gpu", "auto"}})->gpu, GpuChoice::Auto);
    const auto bad = url({{"gpu", "vulkan"}});
    ASSERT_FALSE(bad.has_value());
    EXPECT_NE(bad.error().message.find("vulkan"), std::string::npos);
}

}  // namespace
}  // namespace retreat::engine_core
