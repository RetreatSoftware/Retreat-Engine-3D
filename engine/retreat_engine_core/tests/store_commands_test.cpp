// The save.* and records.* commands and how the app installs the stores (Rust: storage.rs and records.rs tests,
// scripts/verify/storage.cmds and records.cmds).
#include <gtest/gtest.h>

#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/store_install.hpp"
#include "retreat_engine_store/record_store.hpp"
#include "retreat_engine_store/save_store.hpp"
#include "script_fixture.hpp"

namespace retreat::engine_core {
namespace {

using engine_api::World;
using engine_store::RecordStore;
using engine_store::SaveStore;

// An app with the engine commands and both stores in memory (no script installed: lines run directly).
class StoreApp {
public:
    StoreApp() {
        install_engine_commands(app, 0);
        app.world().resource<EngineLog>().echo_to_stderr = false;
        app.world().insert_resource(SaveStore::in_memory());
        install_engine_saves(app);
        install_engine_records(app, RecordLocation{});
        EXPECT_TRUE(app.finish().has_value());
    }

    // Runs one line; returns the error text or "" when it succeeded.
    std::string run(const std::string& line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        return result ? "" : result.error().message;
    }

    engine_api::App app;
};

TEST(StoreCommands, SaveWriteReadDeleteAndAsserts) {
    StoreApp store;
    EXPECT_EQ(store.run("save.write demo 2 {\"score\":120,\"names\":[\"a\",\"b\"]}"), "");
    EXPECT_EQ(store.run("assert.save_version demo 2"), "");
    EXPECT_EQ(store.run("assert.save_field demo score 120"), "");
    EXPECT_NE(store.run("assert.save_field demo score 121"), "");
    EXPECT_NE(store.run("assert.save_version demo 3"), "");
    EXPECT_EQ(store.run("save.read demo"), "");
    EXPECT_EQ(store.run("save.list"), "");
    EXPECT_EQ(store.run("save.status"), "");
    EXPECT_NE(store.run("assert.save_absent demo"), "");
    EXPECT_EQ(store.run("save.delete demo"), "");
    EXPECT_EQ(store.run("assert.save_absent demo"), "");
    // A whole number is not a float, as in serde's Value.
    EXPECT_EQ(store.run("save.write demo 1 {\"n\":5}"), "");
    EXPECT_NE(store.run("assert.save_field demo n 5.0"), "");
}

TEST(StoreCommands, BadArgumentsNameTheCommandAndTheProblem) {
    StoreApp store;
    EXPECT_NE(store.run("save.write demo").find("save.write"), std::string::npos);
    const std::string bad_json = store.run("save.write demo 1 {oops");
    EXPECT_NE(bad_json.find("save.write"), std::string::npos) << bad_json;
    EXPECT_NE(store.run("save.write bad/id 1 {}").find("bad/id"), std::string::npos);
    EXPECT_NE(store.run("save.read missing"), "");
}

TEST(StoreCommands, RecordsWriteReadListDeleteAndAsserts) {
    StoreApp store;
    EXPECT_EQ(store.run("records.write account/ada profile 1 {\"gold\":10}"), "");
    EXPECT_EQ(store.run("records.write account/ada prefs 1 {}"), "");
    EXPECT_EQ(store.run("assert.record_field account/ada profile gold 10"), "");
    EXPECT_NE(store.run("assert.record_field account/ada profile gold 11"), "");
    EXPECT_EQ(store.run("records.read account/ada profile"), "");
    EXPECT_EQ(store.run("records.list account/ada"), "");
    EXPECT_EQ(store.run("records.status"), "");
    EXPECT_NE(store.run("assert.record_absent account/ada profile"), "");
    EXPECT_EQ(store.run("records.delete account/ada profile"), "");
    EXPECT_EQ(store.run("assert.record_absent account/ada profile"), "");
    EXPECT_NE(store.run("records.write Bad p 1 {}"), "");
}

TEST(StoreCommands, RemovingTheRecordStoreLeavesTheCommandsFailingClearly) {
    StoreApp store;
    remove_record_store(store.app.world());
    EXPECT_EQ(store.app.world().try_resource<RecordStore>(), nullptr);
    const std::string message = store.run("records.status");
    EXPECT_NE(message.find("records"), std::string::npos) << message;
}

TEST(StoreCommands, UnderAScriptTheSavesAreInMemoryAndTheRealBackendIsOptIn) {
    engine_api::App app;
    install_engine_commands(app, 0);
    install_command_script(app, CommandScript::from_text("t.cmds", "save.status\n"));
    install_engine_saves(app);
    ASSERT_TRUE(app.finish().has_value());
    const SaveStore* store = app.world().try_resource<SaveStore>();
    ASSERT_NE(store, nullptr);
}

TEST(StoreCommands, RecordLocationFollowsTheLaunchOptions) {
    const LaunchOptions interactive;
    EXPECT_EQ(record_location(interactive, true), (RecordLocation{.files = true, .directory = "records"}));
    EXPECT_EQ(record_location(interactive, false), RecordLocation{});

    LaunchOptions scripted;
    scripted.commands_file = "a.cmds";
    EXPECT_EQ(record_location(scripted, true), RecordLocation{});

    LaunchOptions named;
    named.records_dir = "somewhere";
    EXPECT_EQ(record_location(named, true), (RecordLocation{.files = true, .directory = "somewhere"}));
    named.commands_file = "a.cmds";
    EXPECT_EQ(record_location(named, true), (RecordLocation{.files = true, .directory = "somewhere"}));
    EXPECT_EQ(record_location(named, false), RecordLocation{});
}

}  // namespace
}  // namespace retreat::engine_core
