#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "machinemetrics/device/device_profile.hpp"
#include "machinemetrics/metrics/gpu.hpp"

namespace mm::metrics {

struct RaplReading {
    std::string domain_name;
    uint64_t energy_uj = 0;
    uint64_t max_energy_range_uj = 0;
    bool valid = false;
};

struct PowerThermalSample {
    uint64_t timestamp_ns = 0;
    bool rapl_available = false;
    std::vector<RaplReading> rapl_readings;
    bool hwmon_power_available = false;
    double hwmon_power_watts = 0.0;
    bool temp_available = false;
    double max_temp_celsius = 0.0;
};

struct PowerDelta {
    double duration_s = 0.0;
    bool rapl_available = false;
    double rapl_energy_j = 0.0;
    double rapl_power_w = 0.0;
    bool hwmon_available = false;
    double hwmon_energy_j = 0.0;
    double hwmon_power_w = 0.0;
    double max_temp_celsius = 0.0;
};

/// Samples available RAPL energy counters, hwmon instantaneous power, and thermal sensors.
PowerThermalSample sample_power_thermal(const DeviceProfile& profile);

/// Overload reusing an already-captured GPU sample to avoid duplicate sysfs DRM reads per tick.
PowerThermalSample sample_power_thermal(const DeviceProfile& profile, const GpuSample& gpu);

/// Computes energy (Joules) and average power (Watts) between two power samples, handling counter wraparound.
PowerDelta compute_power_delta(const PowerThermalSample& prev,
                               const PowerThermalSample& curr);

}  // namespace mm::metrics
