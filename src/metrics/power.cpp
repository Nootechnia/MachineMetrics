#include "machinemetrics/metrics/power.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/metrics/gpu.hpp"

namespace mm::metrics {
namespace {

namespace fs = std::filesystem;

bool read_u64(const fs::path& p, uint64_t& out) {
    std::ifstream in(p);
    if (!in.is_open()) return false;
    uint64_t v = 0;
    if (!(in >> v)) return false;
    out = v;
    return true;
}

}  // namespace

PowerThermalSample sample_power_thermal(const DeviceProfile& profile, const GpuSample& gpu) {
    PowerThermalSample sample;
    sample.timestamp_ns = monotonic_now_ns();

    for (const auto& dom : profile.rapl_domains) {
        if (dom.status != SensorAvailability::Available) continue;
        RaplReading reading;
        reading.domain_name = dom.name;
        reading.max_energy_range_uj = dom.max_energy_range_uj;
        uint64_t energy = 0;
        if (read_u64(dom.energy_path, energy)) {
            reading.energy_uj = energy;
            reading.valid = true;
            sample.rapl_available = true;
        }
        sample.rapl_readings.push_back(std::move(reading));
    }

    // Reuse pre-sampled DRM hwmon power and temperature sensors (no duplicate sysfs scan).
    for (const auto& card : gpu.cards) {
        if (card.power_available) {
            sample.hwmon_power_available = true;
            sample.hwmon_power_watts += card.power_watts;
        }
        if (card.temp_available) {
            sample.temp_available = true;
            sample.max_temp_celsius = std::max(sample.max_temp_celsius, card.temp_celsius);
        }
    }

    // Check Linux thermal zones for CPU/board temperature if no GPU temp was found or to capture max.
    std::error_code ec;
    const fs::path thermal_root("/sys/class/thermal");
    if (fs::exists(thermal_root, ec)) {
        for (const auto& entry : fs::directory_iterator(thermal_root, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("thermal_zone", 0) != 0) continue;
            uint64_t temp_mc = 0;
            if (read_u64(entry.path() / "temp", temp_mc) && temp_mc < 200'000ULL) {
                sample.temp_available = true;
                sample.max_temp_celsius =
                    std::max(sample.max_temp_celsius, static_cast<double>(temp_mc) / 1000.0);
            }
        }
    }

    return sample;
}

PowerThermalSample sample_power_thermal(const DeviceProfile& profile) {
    return sample_power_thermal(profile, sample_gpu(profile));
}

PowerDelta compute_power_delta(const PowerThermalSample& prev,
                               const PowerThermalSample& curr) {
    PowerDelta delta;
    delta.max_temp_celsius = curr.max_temp_celsius;
    if (curr.timestamp_ns <= prev.timestamp_ns) return delta;

    delta.duration_s = ns_to_s(curr.timestamp_ns - prev.timestamp_ns);
    if (delta.duration_s <= 0.0) return delta;

    if (prev.rapl_available && curr.rapl_available) {
        std::map<std::string, RaplReading> prev_map;
        for (const auto& r : prev.rapl_readings) {
            if (r.valid) prev_map.emplace(r.domain_name, r);
        }

        double total_uj = 0.0;
        bool matched = false;
        for (const auto& c : curr.rapl_readings) {
            if (!c.valid) continue;
            auto it = prev_map.find(c.domain_name);
            if (it == prev_map.end()) continue;
            // Use top-level package domains to avoid double counting sub-domains (core/uncore).
            if (c.domain_name.rfind("package", 0) != 0 && prev_map.size() > 1) continue;
            uint64_t diff = 0;
            if (c.energy_uj >= it->second.energy_uj) {
                diff = c.energy_uj - it->second.energy_uj;
            } else if (c.max_energy_range_uj > it->second.energy_uj) {
                diff = (c.max_energy_range_uj - it->second.energy_uj) + c.energy_uj;
            }
            total_uj += static_cast<double>(diff);
            matched = true;
        }
        if (matched) {
            delta.rapl_available = true;
            delta.rapl_energy_j = total_uj / 1'000'000.0;
            delta.rapl_power_w = delta.rapl_energy_j / delta.duration_s;
        }
    }

    if (prev.hwmon_power_available && curr.hwmon_power_available) {
        delta.hwmon_available = true;
        // Trapezoidal integration of instantaneous power samples.
        delta.hwmon_power_w = 0.5 * (prev.hwmon_power_watts + curr.hwmon_power_watts);
        delta.hwmon_energy_j = delta.hwmon_power_w * delta.duration_s;
    }

    return delta;
}

}  // namespace mm::metrics
