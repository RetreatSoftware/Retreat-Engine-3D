// The pure rule that orders the systems of one schedule. Public so it is tested without an App.
//
// Rule: a stable topological sort. Edges come from `after`/`before` of systems and sets (a set means all its
// members); among systems with no order between them, registration order decides, so plugin install order is
// part of the contract and every run (native, wasm) gets the same order.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <vector>

#include "retreat_engine_api/schedule.hpp"

namespace retreat::engine_api {

// Indices into `systems`, in run order. Errors: UnknownReference (names the system or set and what to declare),
// OrderCycle (names the systems of the cycle).
[[nodiscard]] std::expected<std::vector<std::size_t>, AppError> compute_system_order(
    Schedule schedule, std::span<const SystemDesc> systems, std::span<const SetDesc> sets);

}  // namespace retreat::engine_api
