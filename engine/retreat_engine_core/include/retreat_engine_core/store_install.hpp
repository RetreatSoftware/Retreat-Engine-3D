// Saves and server records in the app: creates the SaveStore / RecordStore resources on the right backend and registers
// the `save.*` and `records.*` commands (port of the Rust `storage.rs` and `records.rs`).
//
// Which save backend: under a command script (a CommandScript resource, so install the script first) the store is in
// memory, so a run starts empty and leaves nothing behind; interactive play uses the platform backend
// (`make_platform_save_backend`: files natively, localStorage in the browser). `save.use_platform_backend` lets a
// script test the real one. An app or test that already inserted a SaveStore keeps it.
//
// Which record backend: `record_location` (below). A network client never has records: its install calls
// `remove_record_store`.
//
// Commands: `save.write <module> <version> <json>` (the JSON has no spaces: arguments split on whitespace),
// `save.read|delete <module>`, `save.list`, `save.status`, `save.use_platform_backend`,
// `assert.save_version <module> <version>`, `assert.save_field <module> <field> <json>`, `assert.save_absent <module>`;
// `records.write <owner> <part> <version> <json>`, `records.read|delete <owner> <part>`, `records.list <owner>`,
// `records.status`, `assert.record_field <owner> <part> <field> <json>`, `assert.record_absent <owner> <part>`.
#pragma once

#include <filesystem>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/world.hpp"
#include "retreat_engine_core/launch_options.hpp"

namespace retreat::engine_core {

// Where an app keeps its records.
struct RecordLocation {
    // False: in memory. True: files in `directory`.
    bool files = false;
    std::filesystem::path directory;

    [[nodiscard]] bool operator==(const RecordLocation&) const = default;
};

// The folder records go to natively when the launch names none.
inline constexpr const char* default_records_directory = "records";

// The pure rule (Rust `LaunchOptions::record_location`): `--records-dir <dir>` when given and the platform has a file
// system; otherwise memory under a command script (a run starts empty and leaves nothing) and where there is no file
// system (a browser), and files in `records/` for interactive native play and servers. `has_file_system` comes from the
// platform layer.
[[nodiscard]] RecordLocation record_location(const LaunchOptions& options, bool has_file_system);

// Install id `engine.saves`. Needs the engine commands installed (logging).
void install_engine_saves(engine_api::App& app);

// Install id `engine.records`. FatalError, naming the folder, when the record folder cannot be opened (a server that
// cannot keep its records must not start as if it could).
void install_engine_records(engine_api::App& app, const RecordLocation& location);

// A network client never decides anything that is saved: removes its RecordStore.
void remove_record_store(engine_api::World& world);

}  // namespace retreat::engine_core
