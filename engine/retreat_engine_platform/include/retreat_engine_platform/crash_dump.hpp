// Minidumps for native apps: an unhandled crash writes one and prints its path, so a failed gate's log names it.
//
// The folder is `RETREAT_CRASH_DIR`, else `target/checks/crashes` under the working directory (next to the check logs,
// git-ignored; the check queue points it outside its clones). The newest `kept_crash_dumps` are kept. The process
// still ends with the exception code as its exit code. Not caught: `std::abort` and `__fastfail` (Windows skips the
// exception filter for them). Windows only; does nothing elsewhere.
#pragma once

#include <cstddef>

namespace retreat::engine_platform {

inline constexpr std::size_t kept_crash_dumps = 10;

// Call once, early in `main` (`launch` does). Removes old dumps; creates no folder until a crash.
void install_crash_dumps();

}  // namespace retreat::engine_platform
