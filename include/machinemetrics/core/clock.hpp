#pragma once

#include <cstdint>
#include <ctime>
#include <string>

namespace mm {

/// High-resolution monotonic timestamp in nanoseconds (CLOCK_MONOTONIC_RAW).
inline uint64_t monotonic_now_ns() noexcept {
    struct timespec ts {};
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) != 0) {
        clock_gettime(CLOCK_MONOTONIC, &ts);
    }
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
           static_cast<uint64_t>(ts.tv_nsec);
}

/// Wall-clock timestamp in nanoseconds since Unix epoch (CLOCK_REALTIME).
inline uint64_t realtime_now_ns() noexcept {
    struct timespec ts {};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
           static_cast<uint64_t>(ts.tv_nsec);
}

/// Formats the current UTC wall clock as an ISO-8601 string.
inline std::string utc_now_iso8601() {
    const std::time_t now = std::time(nullptr);
    struct tm utc_tm {};
    gmtime_r(&now, &utc_tm);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc_tm);
    return std::string(buf);
}

/// Converts a nanosecond delta into milliseconds.
constexpr double ns_to_ms(uint64_t ns) noexcept {
    return static_cast<double>(ns) / 1'000'000.0;
}

/// Converts a nanosecond delta into seconds.
constexpr double ns_to_s(uint64_t ns) noexcept {
    return static_cast<double>(ns) / 1'000'000'000.0;
}

/// Sleeps until an absolute monotonic deadline (CLOCK_MONOTONIC) to prevent sampling drift.
inline void sleep_until_monotonic_ns(uint64_t target_ns) noexcept {
    struct timespec ts {};
    ts.tv_sec = static_cast<time_t>(target_ns / 1'000'000'000ULL);
    ts.tv_nsec = static_cast<long>(target_ns % 1'000'000'000ULL);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {
        // Retry if interrupted by a signal.
    }
}

/// Monotonic timestamp using CLOCK_MONOTONIC (matches sleep_until_monotonic_ns).
inline uint64_t schedule_clock_now_ns() noexcept {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
           static_cast<uint64_t>(ts.tv_nsec);
}

}  // namespace mm
