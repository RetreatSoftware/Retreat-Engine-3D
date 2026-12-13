// Messages between systems, readable for exactly one tick (the Rust build's Message, for what needs it). A writer
// calls write() at any time; the owner of the resource calls publish() once per tick (in FixedFirst), after which
// read() holds what was written since the previous publish(). So nothing written late in a tick, or by a command,
// is wiped before anyone read it, and nothing is read twice.
#pragma once

#include <utility>
#include <vector>

namespace retreat::engine_api {

template <class T>
class TickMessages {
public:
    void write(T message) {
        pending_.push_back(std::move(message));
    }
    [[nodiscard]] const std::vector<T>& read() const {
        return current_;
    }
    void publish() {
        current_ = std::move(pending_);
        pending_.clear();
    }

private:
    std::vector<T> pending_;
    std::vector<T> current_;
};

}  // namespace retreat::engine_api
