#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_core {

void PendingCommandWork::start() {
    ++in_flight_;
}

void PendingCommandWork::finish() {
    if (in_flight_ > 0) {
        --in_flight_;
    }
    ++progress_;
}

void PendingCommandWork::note_progress() {
    ++progress_;
}

void PendingCommandWork::fail(std::string_view message) {
    finish();
    failures_.emplace_back(message);
}

void PendingCommandWork::abandon() {
    in_flight_ = 0;
    ++epoch_;
}

void PendingCommandWork::report_failure(std::string_view message) {
    failures_.emplace_back(message);
}

std::optional<std::string> PendingCommandWork::take_failure() {
    if (failures_.empty()) {
        return std::nullopt;
    }
    std::string oldest = std::move(failures_.front());
    failures_.erase(failures_.begin());
    return oldest;
}

}  // namespace retreat::engine_core
