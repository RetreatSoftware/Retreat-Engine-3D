// usrsctp settings: the recommended ones (an outage of 20 s survives), then overrides from the environment,
// e.g. SPIKE_SCTP="cc=2,min_rto=100,sack=0,cwnd=64,burst=0,sndbuf=8192,attempts=5".
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <rtc/rtc.hpp>
#include <sstream>
#include <string>

namespace spike {

inline void apply_sctp_settings() {
    rtc::SctpSettings settings;
    settings.maxRetransmitAttempts = 30;
    settings.maxRetransmitTimeout = std::chrono::milliseconds(2000);
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, "SPIKE_SCTP") != 0 || value == nullptr) {
        rtc::SetSctpSettings(settings);
        return;
    }
    std::stringstream list(value);
    std::free(value);
    std::string item;
    while (std::getline(list, item, ',')) {
        const auto equals = item.find('=');
        const std::string key = item.substr(0, equals);
        const int number = std::stoi(item.substr(equals + 1));
        if (key == "cc") {
            settings.congestionControlModule = number;
        } else if (key == "min_rto") {
            settings.minRetransmitTimeout = std::chrono::milliseconds(number);
        } else if (key == "sack") {
            settings.delayedSackTime = std::chrono::milliseconds(number);
        } else if (key == "cwnd") {
            settings.initialCongestionWindow = static_cast<std::size_t>(number);
        } else if (key == "max_rto") {
            settings.maxRetransmitTimeout = std::chrono::milliseconds(number);
        } else if (key == "attempts") {
            settings.maxRetransmitAttempts = static_cast<unsigned int>(number);
        } else if (key == "sndbuf") {
            settings.sendBufferSize = static_cast<std::size_t>(number);
        } else if (key == "burst") {
            settings.maxBurst = static_cast<std::size_t>(number);
        } else {
            std::printf("unknown SPIKE_SCTP key %s\n", key.c_str());
        }
    }
    rtc::SetSctpSettings(settings);
}

}  // namespace spike
