// `snapshot <name>`: the picture the script asks for. The command validates the name and queues a request; the
// render system (render_host.hpp) draws it and the platform stores the PNG; PendingCommandWork holds the script
// until the file is written, so the next line sees it.
#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_platform {

// The folder snapshots are written to natively, relative to the working directory (decided by task E3: the Rust
// build used `target/snapshots`, the browser runner `target/snapshots/web`, so the C++ build uses
// `target/snapshots/cpp`: a checks' working directory is the repository root and `target/` is already ignored).
// The browser build keeps them in the page instead.
inline constexpr std::string_view snapshot_directory = "target/snapshots/cpp";

// "<snapshot_directory>/<name>.png" for a valid name; otherwise the message the command fails with. A name is
// letters, digits, `_` and `-` only, so a script can never write outside the folder.
[[nodiscard]] std::expected<std::string, std::string> snapshot_file_name(std::string_view name);

// A resource: snapshots asked for and not yet drawn.
struct SnapshotRequests {
    std::vector<std::string> pending;
};

// Registers `snapshot` and inserts SnapshotRequests. Installed by install_render_host.
void install_snapshot_command(engine_api::App& app);

}  // namespace retreat::engine_platform
