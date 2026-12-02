#include "machinemetrics/metrics/gpu.hpp"

#include <filesystem>
#include <fstream>

#include "machinemetrics/core/clock.hpp"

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

GpuSample sample_gpu(const DeviceProfile& profile) {
    GpuSample sample;
    sample.timestamp_ns = monotonic_now_ns();

    for (const auto& g : profile.gpus) {
        GpuCardSample card;
        card.card_name = g.card_name;
        card.vendor_name = g.vendor_name;
        card.vram_total_bytes = g.vram_total_bytes;
        card.gtt_total_bytes = g.gtt_total_bytes;

        const fs::path dev(g.drm_device_path);
        uint64_t val = 0;
        if (g.has_busy_percent && read_u64(dev / "gpu_busy_percent", val)) {
            card.busy_available = true;
            card.busy_pct = static_cast<double>(val);
        }
        if (read_u64(dev / "mem_info_vram_used", val)) {
            card.vram_used_bytes = val;
        }
        if (read_u64(dev / "mem_info_gtt_used", val)) {
            card.gtt_used_bytes = val;
        }

        if (!g.hwmon_path.empty()) {
            const fs::path hw(g.hwmon_path);
            if (g.has_hwmon_power &&
                (read_u64(hw / "power1_input", val) || read_u64(hw / "power1_average", val))) {
                card.power_available = true;
                card.power_watts = static_cast<double>(val) / 1'000'000.0;
            }
            if (g.has_hwmon_temp && read_u64(hw / "temp1_input", val)) {
                card.temp_available = true;
                card.temp_celsius = static_cast<double>(val) / 1000.0;
            }
            if (g.has_hwmon_freq && read_u64(hw / "freq1_input", val)) {
                card.freq_available = true;
                card.freq_mhz = static_cast<double>(val) / 1'000'000.0;
            }
        }

        sample.cards.push_back(std::move(card));
    }

    return sample;
}

}  // namespace mm::metrics
