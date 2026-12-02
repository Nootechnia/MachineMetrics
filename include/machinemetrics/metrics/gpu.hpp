#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "machinemetrics/device/device_profile.hpp"

namespace mm::metrics {

struct GpuCardSample {
    std::string card_name;
    std::string vendor_name;
    bool busy_available = false;
    double busy_pct = 0.0;
    uint64_t vram_used_bytes = 0;
    uint64_t vram_total_bytes = 0;
    uint64_t gtt_used_bytes = 0;
    uint64_t gtt_total_bytes = 0;
    bool power_available = false;
    double power_watts = 0.0;
    bool temp_available = false;
    double temp_celsius = 0.0;
    bool freq_available = false;
    double freq_mhz = 0.0;
};

struct GpuSample {
    uint64_t timestamp_ns = 0;
    std::vector<GpuCardSample> cards;
};

/// Samples GPU/APU utilization, VRAM/GTT usage, clock, temperature, and hwmon power draw.
GpuSample sample_gpu(const DeviceProfile& profile);

}  // namespace mm::metrics
