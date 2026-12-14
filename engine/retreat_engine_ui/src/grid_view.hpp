#pragma once

#include "retreat_engine_ui/view.hpp"

namespace retreat::engine_ui {

// The grid windows and their overlay, above everything already in `root`.
void add_grids(const ViewInput& input, ViewNode& root);

}  // namespace retreat::engine_ui
