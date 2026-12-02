#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mm {

enum class SensorAvailability {
    Available,
    PermissionDenied,
    Unavailable
};

inline const char* to_string(SensorAvailability status) noexcept {
    switch (status) {
        case SensorAvailability::Available: return "available";
        case SensorAvailability::PermissionDenied: return "permission_denied";
        case SensorAvailability::Unavailable: return "unavailable";
    }
    return "unavailable";
}

struct CpuTopologyInfo {
    std::string vendor;
    std::string model_name;
    uint32_t sockets = 1;
    uint32_t physical_cores = 1;
    uint32_t logical_threads = 1;
    uint32_t smt_factor = 1;
    uint64_t l1d_kb_per_core = 0;
    uint64_t l1i_kb_per_core = 0;
    uint64_t l2_kb_per_core = 0;
    uint64_t l3_kb_total = 0;
    std::string scaling_driver;
    std::string scaling_governor;
    double min_freq_mhz = 0.0;
    double max_freq_mhz = 0.0;
    std::vector<std::string> isa_flags;
    /// Maps physical core key ("socket:core_id") -> logical CPU indices.
    std::map<uint32_t, std::vector<uint32_t>> core_to_threads;
    /// Maps logical CPU index -> dense physical core index [0..physical_cores-1].
    std::map<uint32_t, uint32_t> thread_to_core;
};

struct MemoryHardwareInfo {
    uint64_t total_bytes = 0;
    uint64_t available_initial_bytes = 0;
    uint64_t swap_total_bytes = 0;
    uint64_t page_size_bytes = 4096;
};

struct StorageDeviceInfo {
    std::string name;
    bool rotational = false;
    uint64_t size_bytes = 0;
};

struct FilesystemInfo {
    std::string mount_path;
    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    uint64_t available_bytes = 0;
};

struct GpuDeviceInfo {
    std::string card_name;
    std::string vendor_id;
    std::string vendor_name;
    std::string drm_device_path;
    std::string hwmon_path;
    uint64_t vram_total_bytes = 0;
    uint64_t vis_vram_total_bytes = 0;
    uint64_t gtt_total_bytes = 0;
    bool has_busy_percent = false;
    bool has_hwmon_power = false;
    bool has_hwmon_temp = false;
    bool has_hwmon_freq = false;
};

struct RaplDomainInfo {
    std::string name;
    std::string energy_path;
    uint64_t max_energy_range_uj = 0;
    SensorAvailability status = SensorAvailability::Unavailable;
};

struct SensorCapabilities {
    SensorAvailability proc_smaps_rollup = SensorAvailability::Unavailable;
    SensorAvailability proc_io = SensorAvailability::Unavailable;
    SensorAvailability proc_psi = SensorAvailability::Unavailable;
    SensorAvailability cpufreq = SensorAvailability::Unavailable;
    SensorAvailability drm_gpu = SensorAvailability::Unavailable;
    SensorAvailability powercap_rapl = SensorAvailability::Unavailable;
    SensorAvailability perf_events = SensorAvailability::Unavailable;
    SensorAvailability cgroups_v2 = SensorAvailability::Unavailable;
    int perf_event_paranoid = 3;
};

struct DeviceProfile {
    uint32_t schema_version = 1;
    std::string captured_at_utc;
    std::string os_name;
    std::string kernel_release;
    std::string architecture;
    CpuTopologyInfo cpu;
    MemoryHardwareInfo memory;
    std::vector<StorageDeviceInfo> block_devices;
    FilesystemInfo root_filesystem;
    std::vector<GpuDeviceInfo> gpus;
    std::vector<RaplDomainInfo> rapl_domains;
    SensorCapabilities sensors;
};

}  // namespace mm
