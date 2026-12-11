// The status text the browser bridge returns from `__retreat.status()`: a small JSON object that says whether the
// launch script is running, passed or failed. Pure, so it is tested natively; the browser side (E3) only stores and
// returns the string.
//
// Shapes:
//   {"script":"none"}                      launched without `?commands=`
//   {"script":"running","line":7}          line 7 ran last
//   {"script":"passed"}                    every line ran and all started work finished
//   {"script":"failed","failure":"scripts/verify/x.cmds:4: ..."}
#pragma once

#include <optional>
#include <string>

#include "retreat_engine_core/command_script.hpp"

namespace retreat::engine_core {

[[nodiscard]] std::string script_status_json(const std::optional<ScriptProgress>& progress);

}  // namespace retreat::engine_core
