// The sandbox installs into an app, with and without its stand-in menu.
#include "retreat_engine_sandbox/sandbox.hpp"

#include <gtest/gtest.h>

#include "retreat_engine_api/command_registry.hpp"

namespace retreat::engine_sandbox {
namespace {

bool knows_menu(const SandboxParts& parts) {
    engine_api::App app;
    install_sandbox(app, parts);
    return app.world().resource<engine_api::CommandRegistry>().contains("menu.toggle");
}

TEST(Sandbox, TheStandInMenuCanBeLeftToTheMenuModule) {
    EXPECT_TRUE(knows_menu({}));
    EXPECT_FALSE(knows_menu({.demo_menu = false}));
}

}  // namespace
}  // namespace retreat::engine_sandbox
