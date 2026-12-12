// Work that a command started but that finishes on a later frame (a snapshot, which the GPU captures a frame or
// two after the command ran; a model or file load).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace retreat::engine_core {

// A command script does not run its next line while any work is in flight, and fails when a piece of work reports
// a failure. Commands call `start`; the code that completes the work calls `finish` or `fail`. While work is in
// flight the script pauses VirtualTime ("pending work costs no tick"). A resource.
class PendingCommandWork {
public:
    // One piece of work has started.
    void start();
    // One piece of work finished successfully.
    void finish();
    // Work the script waits for moved on without finishing (one of many background loads is done). The script's
    // wall-clock timeout counts from the last progress.
    void note_progress();
    // One piece of work finished with an error: the script fails with `message`.
    void fail(std::string_view message);
    // A failure of work that ends by other means (a load that ends when its marker goes). Nothing is counted as
    // finished here.
    void report_failure(std::string_view message);

    // Gives up on everything in flight (it timed out): the count goes back to zero and `epoch` changes, so a late
    // completion of the abandoned work can tell that nobody waits for it any more and must not call `finish` or
    // `fail` (that would end someone else's wait).
    void abandon();
    [[nodiscard]] std::uint64_t epoch() const {
        return epoch_;
    }

    // True while some work has started and not finished.
    [[nodiscard]] bool is_busy() const {
        return in_flight_ > 0;
    }
    // Changes whenever a piece finishes or progress is noted.
    [[nodiscard]] std::uint64_t progress() const {
        return progress_;
    }
    // Removes and returns the oldest reported failure.
    [[nodiscard]] std::optional<std::string> take_failure();

private:
    std::uint32_t in_flight_ = 0;
    std::vector<std::string> failures_;
    std::uint64_t progress_ = 0;
    std::uint64_t epoch_ = 0;
};

}  // namespace retreat::engine_core
