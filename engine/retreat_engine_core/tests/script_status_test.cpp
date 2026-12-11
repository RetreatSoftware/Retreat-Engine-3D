// Ports of the bridge_status.rs tests.
#include "retreat_engine_core/script_status.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_core {
namespace {

TEST(ScriptStatus, each_progress_has_its_json_shape) {
    EXPECT_EQ(script_status_json(std::nullopt), R"({"script":"none"})");
    EXPECT_EQ(script_status_json(ScriptProgress{.kind = ScriptProgress::Kind::Running, .last_line = 7, .failure = {}}),
              R"({"script":"running","line":7})");
    EXPECT_EQ(script_status_json(ScriptProgress{.kind = ScriptProgress::Kind::Passed, .last_line = 9, .failure = {}}),
              R"({"script":"passed"})");
}

TEST(ScriptStatus, failures_are_escaped_into_valid_json_strings) {
    const ScriptProgress failure{
        .kind = ScriptProgress::Kind::Failed, .last_line = 2, .failure = "a.cmds:2: `x` said \"no\"\\\nnext\x01"};
    EXPECT_EQ(script_status_json(failure),
              R"({"script":"failed","failure":"a.cmds:2: `x` said \"no\"\\\nnext\u0001"})");
}

}  // namespace
}  // namespace retreat::engine_core
