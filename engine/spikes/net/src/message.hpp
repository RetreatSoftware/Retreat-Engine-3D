// The spike's test message: a header followed by zero padding up to the wanted size. The server echoes
// the bytes unchanged, so the client alone measures round trip and loss.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace spike {

struct Header {
    std::uint32_t sequence;
    std::uint32_t padding;
    double sent_ms;
};

inline std::vector<std::byte> make_message(std::uint32_t sequence, double sent_ms, std::size_t size) {
    std::vector<std::byte> bytes(std::max(size, sizeof(Header)));
    const Header header{sequence, 0, sent_ms};
    std::memcpy(bytes.data(), &header, sizeof(header));
    return bytes;
}

/** What one channel received back. */
struct ChannelStats {
    std::uint32_t sent = 0;
    std::uint32_t received = 0;
    std::uint32_t out_of_order = 0;
    std::uint32_t last_sequence = 0;
    std::vector<double> round_trip_ms;

    void receive(const std::byte* data, std::size_t size, double now_ms) {
        if (size < sizeof(Header)) {
            return;
        }
        Header header{};
        std::memcpy(&header, data, sizeof(header));
        if (received > 0 && header.sequence < last_sequence) {
            ++out_of_order;
        }
        last_sequence = header.sequence;
        ++received;
        round_trip_ms.push_back(now_ms - header.sent_ms);
    }

    void merge(const ChannelStats& other) {
        sent += other.sent;
        received += other.received;
        out_of_order += other.out_of_order;
        round_trip_ms.insert(round_trip_ms.end(), other.round_trip_ms.begin(), other.round_trip_ms.end());
    }

    [[nodiscard]] double percentile(double fraction) {
        if (round_trip_ms.empty()) {
            return -1;
        }
        std::sort(round_trip_ms.begin(), round_trip_ms.end());
        const auto index = static_cast<std::size_t>(fraction * static_cast<double>(round_trip_ms.size() - 1));
        return round_trip_ms[index];
    }
};

}  // namespace spike
