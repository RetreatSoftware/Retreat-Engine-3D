#include "retreat_engine_core/store_install.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_store/file_io.hpp"
#include "retreat_engine_store/file_record_backend.hpp"
#include "retreat_engine_store/platform_save.hpp"
#include "retreat_engine_store/record_store.hpp"
#include "retreat_engine_store/save_store.hpp"

namespace retreat::engine_core {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;
using engine_store::Json;
using engine_store::RecordBatch;
using engine_store::RecordKey;
using engine_store::RecordStore;
using engine_store::SaveStore;

namespace {

std::unexpected<CommandError> fail(const CommandArgs& args, const std::string& message) {
    return std::unexpected(args.failure(message));
}

std::expected<void, CommandError> count(const CommandArgs& args, std::size_t expected) {
    return args.expect_count(expected);
}

// `<json>` argument `index`, parsed.
std::expected<Json, CommandError> parse_json_argument(const CommandArgs& args, std::size_t index) {
    const auto text = args.parse<std::string>(index, "json");
    if (!text) {
        return std::unexpected(text.error());
    }
    auto parsed = engine_store::parse_json_text(*text);
    if (!parsed) {
        return fail(args, "<json> `" + *text + "` is not valid JSON: " + parsed.error().message);
    }
    return *std::move(parsed);
}

// ---------------------------------------------------------------- saves

struct LoadedSave {
    std::string module;
    engine_store::SavedData saved;
};

std::expected<LoadedSave, CommandError> load_required_save(World& world, const CommandArgs& args) {
    const auto module = args.parse<std::string>(0, "module");
    if (!module) {
        return std::unexpected(module.error());
    }
    const auto loaded = world.resource<SaveStore>().load(*module);
    if (!loaded) {
        return fail(args, loaded.error().message);
    }
    if (!loaded->has_value()) {
        return fail(
            args, "module `" + *module + "` has no save; write one with `save.write " + *module + " <version> <json>`");
    }
    return LoadedSave{.module = *module, .saved = **loaded};
}

CommandResult save_write_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 3); !ok) {
        return std::unexpected(ok.error());
    }
    const auto module = args.parse<std::string>(0, "module");
    if (!module) {
        return std::unexpected(module.error());
    }
    const auto version = args.parse<std::uint32_t>(1, "version");
    if (!version) {
        return std::unexpected(version.error());
    }
    const auto data = parse_json_argument(args, 2);
    if (!data) {
        return std::unexpected(data.error());
    }
    if (const auto saved = world.resource<SaveStore>().save(*module, *version, *data); !saved) {
        return fail(args, saved.error().message);
    }
    return CommandOutcome::proceed();
}

CommandResult save_read_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 1); !ok) {
        return std::unexpected(ok.error());
    }
    const auto loaded = load_required_save(world, args);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    log_info(world, "save `" + loaded->module + "`: version " + std::to_string(loaded->saved.version) + ", data " +
                        engine_store::write_json_text(loaded->saved.data));
    return CommandOutcome::proceed();
}

CommandResult save_delete_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 1); !ok) {
        return std::unexpected(ok.error());
    }
    const auto module = args.parse<std::string>(0, "module");
    if (!module) {
        return std::unexpected(module.error());
    }
    if (const auto removed = world.resource<SaveStore>().remove(*module); !removed) {
        return fail(args, removed.error().message);
    }
    return CommandOutcome::proceed();
}

CommandResult save_list_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 0); !ok) {
        return std::unexpected(ok.error());
    }
    const auto modules = world.resource<SaveStore>().modules();
    if (!modules) {
        return fail(args, modules.error().message);
    }
    std::string joined;
    for (const std::string& module : *modules) {
        joined += (joined.empty() ? "" : ", ") + module;
    }
    log_info(world, modules->empty() ? "saves: none" : "saves: " + joined);
    return CommandOutcome::proceed();
}

CommandResult save_status_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 0); !ok) {
        return std::unexpected(ok.error());
    }
    const bool in_script = world.has_resource<CommandScript>();
    log_info(world, "saves: this platform stores them in " + std::string(engine_store::platform_save_location()) +
                        (in_script ? "; a running script keeps them in memory until `save.use_platform_backend`" : ""));
    return CommandOutcome::proceed();
}

CommandResult save_use_platform_backend_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 0); !ok) {
        return std::unexpected(ok.error());
    }
    world.resource<SaveStore>().replace_backend(engine_store::make_platform_save_backend());
    return CommandOutcome::proceed();
}

CommandResult assert_save_version_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 2); !ok) {
        return std::unexpected(ok.error());
    }
    const auto expected = args.parse<std::uint32_t>(1, "version");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto loaded = load_required_save(world, args);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    if (loaded->saved.version != *expected) {
        return fail(args, "the save of `" + loaded->module + "` is version " + std::to_string(loaded->saved.version) +
                              ", expected " + std::to_string(*expected));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_save_field_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 3); !ok) {
        return std::unexpected(ok.error());
    }
    const auto field = args.parse<std::string>(1, "field");
    if (!field) {
        return std::unexpected(field.error());
    }
    const auto expected = parse_json_argument(args, 2);
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto loaded = load_required_save(world, args);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    const Json& data = loaded->saved.data;
    const auto actual = data.is_object() ? data.find(*field) : data.end();
    if (data.is_object() && actual != data.end()) {
        if (engine_store::json_equal(*actual, *expected)) {
            return CommandOutcome::proceed();
        }
        return fail(args, "field `" + *field + "` of the save of `" + loaded->module + "` is " +
                              engine_store::write_json_text(*actual) + ", expected " +
                              engine_store::write_json_text(*expected));
    }
    return fail(args, "the save of `" + loaded->module + "` has no field `" + *field + "`; its data is " +
                          engine_store::write_json_text(data));
}

CommandResult assert_save_absent_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 1); !ok) {
        return std::unexpected(ok.error());
    }
    const auto module = args.parse<std::string>(0, "module");
    if (!module) {
        return std::unexpected(module.error());
    }
    const auto loaded = world.resource<SaveStore>().load(*module);
    if (!loaded) {
        return fail(args, loaded.error().message);
    }
    if (loaded->has_value()) {
        return fail(args, "module `" + *module + "` still has a save");
    }
    return CommandOutcome::proceed();
}

void install_saves(engine_api::App& app) {
    World& world = app.world();
    if (!world.has_resource<SaveStore>()) {
        if (world.has_resource<CommandScript>()) {
            world.insert_resource(SaveStore::in_memory());
        } else {
            world.insert_resource(SaveStore(engine_store::make_platform_save_backend()));
        }
    }
    engine_api::register_command(app, "save.write", "save.write <module> <version> <json>", &save_write_command);
    engine_api::register_command(app, "save.read", "save.read <module>", &save_read_command);
    engine_api::register_command(app, "save.delete", "save.delete <module>", &save_delete_command);
    engine_api::register_command(app, "save.list", "save.list", &save_list_command);
    engine_api::register_command(app, "save.status", "save.status", &save_status_command);
    engine_api::register_command(app, "save.use_platform_backend", "save.use_platform_backend",
                                 &save_use_platform_backend_command);
    engine_api::register_command(app, "assert.save_version", "assert.save_version <module> <version>",
                                 &assert_save_version_command);
    engine_api::register_command(app, "assert.save_field", "assert.save_field <module> <field> <json>",
                                 &assert_save_field_command);
    engine_api::register_command(app, "assert.save_absent", "assert.save_absent <module>", &assert_save_absent_command);
}

// -------------------------------------------------------------- records

std::expected<RecordStore*, CommandError> record_store(World& world, const CommandArgs& args) {
    auto* store = world.try_resource<RecordStore>();
    if (store == nullptr) {
        return fail(args,
                    "this app has no server records (a network client never has them; run it on the server or "
                    "without a network)");
    }
    return store;
}

std::expected<RecordKey, CommandError> key_from(const CommandArgs& args) {
    const auto owner = args.parse<std::string>(0, "owner");
    if (!owner) {
        return std::unexpected(owner.error());
    }
    const auto part = args.parse<std::string>(1, "part");
    if (!part) {
        return std::unexpected(part.error());
    }
    return RecordKey{.owner = *owner, .part = *part};
}

struct LoadedRecord {
    RecordKey key;
    engine_store::StoredRecord record;
};

std::expected<LoadedRecord, CommandError> load_required_record(World& world, const CommandArgs& args) {
    const auto key = key_from(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    const auto store = record_store(world, args);
    if (!store) {
        return std::unexpected(store.error());
    }
    const auto found = (*store)->read(*key);
    if (!found) {
        return fail(args, found.error().message);
    }
    if (!found->has_value()) {
        return fail(args, "there is no record `" + key->to_text() + "`");
    }
    return LoadedRecord{.key = *key, .record = **found};
}

CommandResult records_write_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 4); !ok) {
        return std::unexpected(ok.error());
    }
    const auto key = key_from(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    const auto version = args.parse<std::uint32_t>(2, "version");
    if (!version) {
        return std::unexpected(version.error());
    }
    auto data = parse_json_argument(args, 3);
    if (!data) {
        return std::unexpected(data.error());
    }
    const auto store = record_store(world, args);
    if (!store) {
        return std::unexpected(store.error());
    }
    if (const auto written = (*store)->put(*key, *version, *std::move(data)); !written) {
        return fail(args, written.error().message);
    }
    return CommandOutcome::proceed();
}

CommandResult records_read_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 2); !ok) {
        return std::unexpected(ok.error());
    }
    const auto loaded = load_required_record(world, args);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    log_info(world, "record `" + loaded->key.to_text() + "`: version " + std::to_string(loaded->record.version) +
                        ", data " + engine_store::write_json_text(loaded->record.data));
    return CommandOutcome::proceed();
}

CommandResult records_delete_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 2); !ok) {
        return std::unexpected(ok.error());
    }
    const auto key = key_from(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    const auto store = record_store(world, args);
    if (!store) {
        return std::unexpected(store.error());
    }
    RecordBatch batch;
    batch.remove(*key);
    if (const auto written = (*store)->write(batch); !written) {
        return fail(args, written.error().message);
    }
    return CommandOutcome::proceed();
}

CommandResult records_list_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 1); !ok) {
        return std::unexpected(ok.error());
    }
    const auto owner = args.parse<std::string>(0, "owner");
    if (!owner) {
        return std::unexpected(owner.error());
    }
    const auto store = record_store(world, args);
    if (!store) {
        return std::unexpected(store.error());
    }
    const auto parts = (*store)->parts(*owner);
    if (!parts) {
        return fail(args, parts.error().message);
    }
    std::string joined;
    for (const std::string& part : *parts) {
        joined += (joined.empty() ? "" : ", ") + part;
    }
    log_info(world, "records of `" + *owner + "`: " + (parts->empty() ? "none" : joined));
    return CommandOutcome::proceed();
}

CommandResult records_status_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 0); !ok) {
        return std::unexpected(ok.error());
    }
    const auto store = record_store(world, args);
    if (!store) {
        return std::unexpected(store.error());
    }
    log_info(world, "server records: in " + (*store)->location());
    return CommandOutcome::proceed();
}

CommandResult assert_record_field_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 4); !ok) {
        return std::unexpected(ok.error());
    }
    const auto field = args.parse<std::string>(2, "field");
    if (!field) {
        return std::unexpected(field.error());
    }
    const auto expected = parse_json_argument(args, 3);
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto loaded = load_required_record(world, args);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    const Json& data = loaded->record.data;
    const auto actual = data.is_object() ? data.find(*field) : data.end();
    if (data.is_object() && actual != data.end()) {
        if (engine_store::json_equal(*actual, *expected)) {
            return CommandOutcome::proceed();
        }
        return fail(args, "field `" + *field + "` of record `" + loaded->key.to_text() + "` is " +
                              engine_store::write_json_text(*actual) + ", expected " +
                              engine_store::write_json_text(*expected));
    }
    return fail(args, "record `" + loaded->key.to_text() + "` has no field `" + *field + "`; its data is " +
                          engine_store::write_json_text(data));
}

CommandResult assert_record_absent_command(World& world, const CommandArgs& args) {
    if (const auto ok = count(args, 2); !ok) {
        return std::unexpected(ok.error());
    }
    const auto key = key_from(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    const auto store = record_store(world, args);
    if (!store) {
        return std::unexpected(store.error());
    }
    const auto found = (*store)->read(*key);
    if (!found) {
        return fail(args, found.error().message);
    }
    if (found->has_value()) {
        return fail(args, "record `" + key->to_text() + "` still exists");
    }
    return CommandOutcome::proceed();
}

void install_records(engine_api::App& app, const RecordLocation& location) {
    World& world = app.world();
    // A test that inserted its own store keeps it.
    if (!world.has_resource<RecordStore>()) {
        if (!location.files) {
            world.insert_resource(RecordStore::in_memory());
        } else {
            auto backend = engine_store::FileRecordBackend::open(location.directory);
            if (!backend) {
                // A server that cannot keep its records must not start as if it could.
                throw engine_api::FatalError("cannot open the server records in `" +
                                             engine_store::path_text(location.directory) + "`: " + backend.error());
            }
            world.insert_resource(RecordStore(*std::move(backend)));
        }
    }
    engine_api::register_command(app, "records.write", "records.write <owner> <part> <version> <json>",
                                 &records_write_command);
    engine_api::register_command(app, "records.read", "records.read <owner> <part>", &records_read_command);
    engine_api::register_command(app, "records.delete", "records.delete <owner> <part>", &records_delete_command);
    engine_api::register_command(app, "records.list", "records.list <owner>", &records_list_command);
    engine_api::register_command(app, "records.status", "records.status", &records_status_command);
    engine_api::register_command(app, "assert.record_field", "assert.record_field <owner> <part> <field> <json>",
                                 &assert_record_field_command);
    engine_api::register_command(app, "assert.record_absent", "assert.record_absent <owner> <part>",
                                 &assert_record_absent_command);
}

}  // namespace

RecordLocation record_location(const LaunchOptions& options, bool has_file_system) {
    if (options.records_dir && has_file_system) {
        return RecordLocation{.files = true, .directory = std::filesystem::path(*options.records_dir)};
    }
    if (!has_file_system || options.commands_file) {
        return RecordLocation{};
    }
    return RecordLocation{.files = true, .directory = std::filesystem::path(default_records_directory)};
}

void install_engine_saves(engine_api::App& app) {
    app.install("engine.saves", &install_saves);
}

void install_engine_records(engine_api::App& app, const RecordLocation& location) {
    app.install("engine.records", &install_records, location);
}

void remove_record_store(engine_api::World& world) {
    static_cast<void>(world.remove_resource<RecordStore>());
}

}  // namespace retreat::engine_core
