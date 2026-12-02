#include "machinemetrics/device/device_analyzer.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/util/json_writer.hpp"

namespace mm {
namespace {

namespace fs = std::filesystem;

std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

bool read_first_line(const fs::path& path, std::string& out) {
    std::ifstream in(path);
    if (!in.is_open()) return false;
    if (!std::getline(in, out)) return false;
    out = trim(out);
    return true;
}

bool read_u64_file(const fs::path& path, uint64_t& out) {
    std::string line;
    if (!read_first_line(path, line) || line.empty()) return false;
    try {
        out = std::stoull(line);
        return true;
    } catch (...) {
        return false;
    }
}

SensorAvailability probe_readable(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return SensorAvailability::Unavailable;
    }
    if (::access(path.c_str(), R_OK) == 0) {
        return SensorAvailability::Available;
    }
    if (errno == EACCES || errno == EPERM) {
        return SensorAvailability::PermissionDenied;
    }
    return SensorAvailability::Unavailable;
}

uint64_t parse_cache_size_kb(const std::string& raw) {
    if (raw.empty()) return 0;
    try {
        char suffix = raw.back();
        if (suffix == 'K' || suffix == 'k') {
            return std::stoull(raw.substr(0, raw.size() - 1));
        }
        if (suffix == 'M' || suffix == 'm') {
            return std::stoull(raw.substr(0, raw.size() - 1)) * 1024ULL;
        }
        return std::stoull(raw) / 1024ULL;
    } catch (...) {
        return 0;
    }
}

std::string gpu_vendor_name_from_id(const std::string& vendor_id) {
    if (vendor_id == "0x1002") return "AMD";
    if (vendor_id == "0x10de") return "NVIDIA";
    if (vendor_id == "0x8086") return "Intel";
    return "Unknown";
}

void inspect_cpu(DeviceProfile& profile) {
    auto& cpu = profile.cpu;

    // Parse /proc/cpuinfo for vendor, model, and key ISA flags.
    static const std::set<std::string> kInterestingFlags = {
        "sse4_1", "sse4_2", "avx", "avx2", "fma", "f16c",
        "avx512f", "avx512_vnni", "avx_vnni", "bf16", "neon", "asimd", "rapl"
    };

    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    uint32_t processor_count = 0;
    bool flags_parsed = false;

    while (std::getline(cpuinfo, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = trim(line.substr(0, colon));
        const std::string val = trim(line.substr(colon + 1));

        if (key == "processor") {
            ++processor_count;
        } else if (key == "vendor_id" && cpu.vendor.empty()) {
            cpu.vendor = val;
        } else if ((key == "model name" || key == "Hardware") && cpu.model_name.empty()) {
            cpu.model_name = val;
        } else if ((key == "flags" || key == "Features") && !flags_parsed) {
            flags_parsed = true;
            std::istringstream iss(val);
            std::string flag;
            while (iss >> flag) {
                if (kInterestingFlags.contains(flag)) {
                    cpu.isa_flags.push_back(flag);
                }
            }
            std::sort(cpu.isa_flags.begin(), cpu.isa_flags.end());
        }
    }

    const long online = ::sysconf(_SC_NPROCESSORS_ONLN);
    cpu.logical_threads = processor_count > 0
                              ? processor_count
                              : static_cast<uint32_t>(online > 0 ? online : 1);

    // Inspect sysfs topology for physical cores, sockets, and core<->thread mapping.
    std::set<uint32_t> socket_ids;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> raw_to_dense_core;

    for (uint32_t cpu_idx = 0; cpu_idx < cpu.logical_threads; ++cpu_idx) {
        const fs::path topo = fs::path("/sys/devices/system/cpu") /
                              ("cpu" + std::to_string(cpu_idx)) / "topology";
        uint64_t pkg_id = 0;
        uint64_t core_id = cpu_idx;
        read_u64_file(topo / "physical_package_id", pkg_id);
        read_u64_file(topo / "core_id", core_id);

        socket_ids.insert(static_cast<uint32_t>(pkg_id));
        const auto pair_key = std::make_pair(static_cast<uint32_t>(pkg_id),
                                             static_cast<uint32_t>(core_id));
        auto it = raw_to_dense_core.find(pair_key);
        uint32_t dense_core = 0;
        if (it == raw_to_dense_core.end()) {
            dense_core = static_cast<uint32_t>(raw_to_dense_core.size());
            raw_to_dense_core.emplace(pair_key, dense_core);
        } else {
            dense_core = it->second;
        }
        cpu.core_to_threads[dense_core].push_back(cpu_idx);
        cpu.thread_to_core[cpu_idx] = dense_core;
    }

    cpu.sockets = socket_ids.empty() ? 1U : static_cast<uint32_t>(socket_ids.size());
    cpu.physical_cores = raw_to_dense_core.empty()
                             ? cpu.logical_threads
                             : static_cast<uint32_t>(raw_to_dense_core.size());
    cpu.smt_factor = cpu.physical_cores > 0
                         ? std::max(1U, cpu.logical_threads / cpu.physical_cores)
                         : 1U;

    // Inspect CPU caches from cpu0.
    const fs::path cache_root("/sys/devices/system/cpu/cpu0/cache");
    std::error_code ec;
    if (fs::exists(cache_root, ec)) {
        for (const auto& entry : fs::directory_iterator(cache_root, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("index", 0) != 0) continue;
            uint64_t level = 0;
            std::string type;
            std::string size_str;
            if (!read_u64_file(entry.path() / "level", level)) continue;
            read_first_line(entry.path() / "type", type);
            read_first_line(entry.path() / "size", size_str);
            const uint64_t kb = parse_cache_size_kb(size_str);
            if (level == 1 && type == "Data") cpu.l1d_kb_per_core = kb;
            else if (level == 1 && type == "Instruction") cpu.l1i_kb_per_core = kb;
            else if (level == 2) cpu.l2_kb_per_core = kb;
            else if (level == 3) cpu.l3_kb_total = kb;
        }
    }

    // Inspect cpufreq scaling info.
    const fs::path cpufreq("/sys/devices/system/cpu/cpu0/cpufreq");
    profile.sensors.cpufreq = probe_readable(cpufreq / "scaling_cur_freq");
    if (profile.sensors.cpufreq == SensorAvailability::Available) {
        read_first_line(cpufreq / "scaling_driver", cpu.scaling_driver);
        read_first_line(cpufreq / "scaling_governor", cpu.scaling_governor);
        uint64_t min_khz = 0;
        uint64_t max_khz = 0;
        if (read_u64_file(cpufreq / "cpuinfo_min_freq", min_khz) ||
            read_u64_file(cpufreq / "scaling_min_freq", min_khz)) {
            cpu.min_freq_mhz = static_cast<double>(min_khz) / 1000.0;
        }
        if (read_u64_file(cpufreq / "cpuinfo_max_freq", max_khz) ||
            read_u64_file(cpufreq / "scaling_max_freq", max_khz)) {
            cpu.max_freq_mhz = static_cast<double>(max_khz) / 1000.0;
        }
    }
}

void inspect_memory(DeviceProfile& profile) {
    const long page_sz = ::sysconf(_SC_PAGESIZE);
    profile.memory.page_size_bytes = page_sz > 0 ? static_cast<uint64_t>(page_sz) : 4096ULL;

    std::ifstream meminfo("/proc/meminfo");
    std::string line;
    while (std::getline(meminfo, line)) {
        std::istringstream iss(line);
        std::string key;
        uint64_t val_kb = 0;
        if (!(iss >> key >> val_kb)) continue;
        if (key == "MemTotal:") {
            profile.memory.total_bytes = val_kb * 1024ULL;
        } else if (key == "MemAvailable:") {
            profile.memory.available_initial_bytes = val_kb * 1024ULL;
        } else if (key == "SwapTotal:") {
            profile.memory.swap_total_bytes = val_kb * 1024ULL;
        }
    }
}

void inspect_storage(DeviceProfile& profile, const std::string& target_mount_path) {
    std::error_code ec;
    const fs::path block_root("/sys/block");
    if (fs::exists(block_root, ec)) {
        for (const auto& entry : fs::directory_iterator(block_root, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("loop", 0) == 0 || name.rfind("ram", 0) == 0 ||
                name.rfind("zram", 0) == 0 || name.rfind("dm-", 0) == 0) {
                continue;
            }
            StorageDeviceInfo dev;
            dev.name = name;
            uint64_t sectors = 0;
            if (read_u64_file(entry.path() / "size", sectors)) {
                dev.size_bytes = sectors * 512ULL;
            }
            uint64_t rotational = 0;
            if (read_u64_file(entry.path() / "queue/rotational", rotational)) {
                dev.rotational = (rotational != 0);
            }
            if (dev.size_bytes > 0) {
                profile.block_devices.push_back(std::move(dev));
            }
        }
        std::sort(profile.block_devices.begin(), profile.block_devices.end(),
                  [](const StorageDeviceInfo& a, const StorageDeviceInfo& b) {
                      return a.name < b.name;
                  });
    }

    profile.root_filesystem.mount_path = target_mount_path;
    struct statvfs st {};
    if (::statvfs(target_mount_path.c_str(), &st) == 0) {
        const uint64_t frsize = st.f_frsize > 0 ? static_cast<uint64_t>(st.f_frsize)
                                                : static_cast<uint64_t>(st.f_bsize);
        profile.root_filesystem.total_bytes = static_cast<uint64_t>(st.f_blocks) * frsize;
        profile.root_filesystem.free_bytes = static_cast<uint64_t>(st.f_bfree) * frsize;
        profile.root_filesystem.available_bytes = static_cast<uint64_t>(st.f_bavail) * frsize;
    }
}

void inspect_gpus(DeviceProfile& profile) {
    std::error_code ec;
    const fs::path drm_root("/sys/class/drm");
    if (!fs::exists(drm_root, ec)) return;

    for (const auto& entry : fs::directory_iterator(drm_root, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) {
            continue;
        }
        const fs::path dev_path = entry.path() / "device";
        if (!fs::exists(dev_path, ec)) continue;

        GpuDeviceInfo gpu;
        gpu.card_name = name;
        gpu.drm_device_path = dev_path.string();
        read_first_line(dev_path / "vendor", gpu.vendor_id);
        gpu.vendor_name = gpu_vendor_name_from_id(gpu.vendor_id);

        read_u64_file(dev_path / "mem_info_vram_total", gpu.vram_total_bytes);
        read_u64_file(dev_path / "mem_info_vis_vram_total", gpu.vis_vram_total_bytes);
        read_u64_file(dev_path / "mem_info_gtt_total", gpu.gtt_total_bytes);
        gpu.has_busy_percent =
            probe_readable(dev_path / "gpu_busy_percent") == SensorAvailability::Available;

        const fs::path hwmon_dir = dev_path / "hwmon";
        if (fs::exists(hwmon_dir, ec)) {
            for (const auto& hw : fs::directory_iterator(hwmon_dir, ec)) {
                gpu.hwmon_path = hw.path().string();
                gpu.has_hwmon_power =
                    probe_readable(hw.path() / "power1_input") == SensorAvailability::Available ||
                    probe_readable(hw.path() / "power1_average") == SensorAvailability::Available;
                gpu.has_hwmon_temp =
                    probe_readable(hw.path() / "temp1_input") == SensorAvailability::Available;
                gpu.has_hwmon_freq =
                    probe_readable(hw.path() / "freq1_input") == SensorAvailability::Available;
                break;
            }
        }

        profile.gpus.push_back(std::move(gpu));
    }

    std::sort(profile.gpus.begin(), profile.gpus.end(),
              [](const GpuDeviceInfo& a, const GpuDeviceInfo& b) {
                  return a.card_name < b.card_name;
              });

    if (!profile.gpus.empty()) {
        profile.sensors.drm_gpu = SensorAvailability::Available;
    }
}

void inspect_rapl_and_sensors(DeviceProfile& profile) {
    profile.sensors.proc_smaps_rollup = probe_readable("/proc/self/smaps_rollup");
    profile.sensors.proc_io = probe_readable("/proc/self/io");
    profile.sensors.proc_psi = probe_readable("/proc/pressure/cpu");
    profile.sensors.cgroups_v2 = probe_readable("/sys/fs/cgroup/cgroup.controllers");

    uint64_t paranoid = 3;
    std::string paranoid_str;
    if (read_first_line("/proc/sys/kernel/perf_event_paranoid", paranoid_str)) {
        try {
            profile.sensors.perf_event_paranoid = std::stoi(paranoid_str);
            paranoid = static_cast<uint64_t>(std::max(0, profile.sensors.perf_event_paranoid));
        } catch (...) {
            profile.sensors.perf_event_paranoid = 3;
        }
    }
    if (::geteuid() == 0 || profile.sensors.perf_event_paranoid <= 1) {
        profile.sensors.perf_events = SensorAvailability::Available;
    } else if (paranoid >= 2) {
        profile.sensors.perf_events = SensorAvailability::PermissionDenied;
    }

    std::error_code ec;
    const fs::path powercap_root("/sys/class/powercap");
    bool any_available = false;
    bool any_denied = false;

    if (fs::exists(powercap_root, ec)) {
        for (const auto& entry : fs::directory_iterator(powercap_root, ec)) {
            const std::string fname = entry.path().filename().string();
            if (fname.rfind("intel-rapl:", 0) != 0) continue;
            const fs::path energy_file = entry.path() / "energy_uj";
            if (!fs::exists(energy_file, ec)) continue;

            RaplDomainInfo dom;
            read_first_line(entry.path() / "name", dom.name);
            if (dom.name.empty()) dom.name = fname;
            dom.energy_path = energy_file.string();
            read_u64_file(entry.path() / "max_energy_range_uj", dom.max_energy_range_uj);
            dom.status = probe_readable(energy_file);

            if (dom.status == SensorAvailability::Available) any_available = true;
            else if (dom.status == SensorAvailability::PermissionDenied) any_denied = true;

            profile.rapl_domains.push_back(std::move(dom));
        }
        std::sort(profile.rapl_domains.begin(), profile.rapl_domains.end(),
                  [](const RaplDomainInfo& a, const RaplDomainInfo& b) {
                      return a.energy_path < b.energy_path;
                  });
    }

    if (any_available) {
        profile.sensors.powercap_rapl = SensorAvailability::Available;
    } else if (any_denied) {
        profile.sensors.powercap_rapl = SensorAvailability::PermissionDenied;
    } else {
        profile.sensors.powercap_rapl = SensorAvailability::Unavailable;
    }
}

}  // namespace

DeviceProfile analyze_device(const std::string& target_mount_path) {
    DeviceProfile profile;
    profile.captured_at_utc = utc_now_iso8601();

    struct utsname uts {};
    if (::uname(&uts) == 0) {
        profile.os_name = uts.sysname;
        profile.kernel_release = uts.release;
        profile.architecture = uts.machine;
    }

    inspect_cpu(profile);
    inspect_memory(profile);
    inspect_storage(profile, target_mount_path);
    inspect_gpus(profile);
    inspect_rapl_and_sensors(profile);

    return profile;
}

std::string to_json(const DeviceProfile& p) {
    using util::json_double;
    using util::json_string;

    std::ostringstream out;
    out << "{\n";
    out << "  \"schema_version\": " << p.schema_version << ",\n";
    out << "  \"captured_at_utc\": " << json_string(p.captured_at_utc) << ",\n";
    out << "  \"host\": {\n";
    out << "    \"os\": " << json_string(p.os_name) << ",\n";
    out << "    \"kernel\": " << json_string(p.kernel_release) << ",\n";
    out << "    \"arch\": " << json_string(p.architecture) << "\n";
    out << "  },\n";
    out << "  \"cpu\": {\n";
    out << "    \"vendor\": " << json_string(p.cpu.vendor) << ",\n";
    out << "    \"model\": " << json_string(p.cpu.model_name) << ",\n";
    out << "    \"sockets\": " << p.cpu.sockets << ",\n";
    out << "    \"physical_cores\": " << p.cpu.physical_cores << ",\n";
    out << "    \"logical_threads\": " << p.cpu.logical_threads << ",\n";
    out << "    \"smt_factor\": " << p.cpu.smt_factor << ",\n";
    out << "    \"caches_kb\": { \"l1d_per_core\": " << p.cpu.l1d_kb_per_core
        << ", \"l1i_per_core\": " << p.cpu.l1i_kb_per_core
        << ", \"l2_per_core\": " << p.cpu.l2_kb_per_core
        << ", \"l3_total\": " << p.cpu.l3_kb_total << " },\n";
    out << "    \"scaling_driver\": " << json_string(p.cpu.scaling_driver) << ",\n";
    out << "    \"scaling_governor\": " << json_string(p.cpu.scaling_governor) << ",\n";
    out << "    \"freq_mhz\": { \"min\": " << json_double(p.cpu.min_freq_mhz, 2)
        << ", \"max\": " << json_double(p.cpu.max_freq_mhz, 2) << " },\n";
    out << "    \"isa_flags\": [";
    for (std::size_t i = 0; i < p.cpu.isa_flags.size(); ++i) {
        if (i > 0) out << ", ";
        out << json_string(p.cpu.isa_flags[i]);
    }
    out << "],\n";
    out << "    \"core_to_threads\": {";
    bool first_core = true;
    for (const auto& [core_id, threads] : p.cpu.core_to_threads) {
        if (!first_core) out << ", ";
        first_core = false;
        out << "\"" << core_id << "\": [";
        for (std::size_t i = 0; i < threads.size(); ++i) {
            if (i > 0) out << ", ";
            out << threads[i];
        }
        out << "]";
    }
    out << "}\n";
    out << "  },\n";
    out << "  \"memory\": {\n";
    out << "    \"total_bytes\": " << p.memory.total_bytes << ",\n";
    out << "    \"available_initial_bytes\": " << p.memory.available_initial_bytes << ",\n";
    out << "    \"swap_total_bytes\": " << p.memory.swap_total_bytes << ",\n";
    out << "    \"page_size_bytes\": " << p.memory.page_size_bytes << "\n";
    out << "  },\n";
    out << "  \"storage\": {\n";
    out << "    \"mount\": { \"path\": " << json_string(p.root_filesystem.mount_path)
        << ", \"total_bytes\": " << p.root_filesystem.total_bytes
        << ", \"free_bytes\": " << p.root_filesystem.free_bytes
        << ", \"available_bytes\": " << p.root_filesystem.available_bytes << " },\n";
    out << "    \"block_devices\": [";
    for (std::size_t i = 0; i < p.block_devices.size(); ++i) {
        if (i > 0) out << ", ";
        const auto& d = p.block_devices[i];
        out << "{ \"name\": " << json_string(d.name)
            << ", \"rotational\": " << (d.rotational ? "true" : "false")
            << ", \"size_bytes\": " << d.size_bytes << " }";
    }
    out << "]\n";
    out << "  },\n";
    out << "  \"gpus\": [";
    for (std::size_t i = 0; i < p.gpus.size(); ++i) {
        if (i > 0) out << ", ";
        const auto& g = p.gpus[i];
        out << "{ \"card\": " << json_string(g.card_name)
            << ", \"vendor\": " << json_string(g.vendor_name)
            << ", \"vram_total_bytes\": " << g.vram_total_bytes
            << ", \"gtt_total_bytes\": " << g.gtt_total_bytes
            << ", \"has_busy_percent\": " << (g.has_busy_percent ? "true" : "false")
            << ", \"has_hwmon_power\": " << (g.has_hwmon_power ? "true" : "false")
            << ", \"has_hwmon_temp\": " << (g.has_hwmon_temp ? "true" : "false")
            << " }";
    }
    out << "],\n";
    out << "  \"sensors\": {\n";
    out << "    \"proc_smaps_rollup\": " << json_string(to_string(p.sensors.proc_smaps_rollup)) << ",\n";
    out << "    \"proc_io\": " << json_string(to_string(p.sensors.proc_io)) << ",\n";
    out << "    \"proc_psi\": " << json_string(to_string(p.sensors.proc_psi)) << ",\n";
    out << "    \"cpufreq\": " << json_string(to_string(p.sensors.cpufreq)) << ",\n";
    out << "    \"drm_gpu\": " << json_string(to_string(p.sensors.drm_gpu)) << ",\n";
    out << "    \"powercap_rapl\": " << json_string(to_string(p.sensors.powercap_rapl)) << ",\n";
    out << "    \"perf_events\": " << json_string(to_string(p.sensors.perf_events)) << ",\n";
    out << "    \"perf_event_paranoid\": " << p.sensors.perf_event_paranoid << ",\n";
    out << "    \"cgroups_v2\": " << json_string(to_string(p.sensors.cgroups_v2)) << "\n";
    out << "  }\n";
    out << "}";
    return out.str();
}

std::string format_device_profile(const DeviceProfile& p) {
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;

    std::ostringstream out;
    out << std::fixed << std::setprecision(2);
    out << "=== MachineMetrics Device Profile ===\n";
    out << "Host:       " << p.os_name << " " << p.kernel_release
        << " (" << p.architecture << ")\n";
    out << "CPU:        " << p.cpu.model_name << " [" << p.cpu.vendor << "]\n";
    out << "Topology:   " << p.cpu.sockets << " socket(s), "
        << p.cpu.physical_cores << " physical cores, "
        << p.cpu.logical_threads << " logical threads (SMT " << p.cpu.smt_factor << "x)\n";
    out << "Caches:     L1d=" << p.cpu.l1d_kb_per_core << " KiB, "
        << "L1i=" << p.cpu.l1i_kb_per_core << " KiB, "
        << "L2=" << p.cpu.l2_kb_per_core << " KiB, "
        << "L3=" << (p.cpu.l3_kb_total / 1024ULL) << " MiB\n";
    if (p.cpu.max_freq_mhz > 0.0) {
        out << "CPU Freq:   " << p.cpu.min_freq_mhz << " - " << p.cpu.max_freq_mhz
            << " MHz (driver=" << p.cpu.scaling_driver
            << ", governor=" << p.cpu.scaling_governor << ")\n";
    }
    out << "RAM:        " << (static_cast<double>(p.memory.total_bytes) / kGiB)
        << " GiB total (" << (static_cast<double>(p.memory.available_initial_bytes) / kGiB)
        << " GiB available), Swap="
        << (static_cast<double>(p.memory.swap_total_bytes) / kMiB) << " MiB\n";
    out << "Storage:    mount=" << p.root_filesystem.mount_path << " ("
        << (static_cast<double>(p.root_filesystem.available_bytes) / kGiB) << " / "
        << (static_cast<double>(p.root_filesystem.total_bytes) / kGiB) << " GiB free), "
        << p.block_devices.size() << " block device(s)\n";
    for (const auto& d : p.block_devices) {
        out << "  - " << d.name << ": "
            << (static_cast<double>(d.size_bytes) / kGiB) << " GiB ("
            << (d.rotational ? "HDD" : "SSD/NVMe") << ")\n";
    }
    if (!p.gpus.empty()) {
        out << "GPUs:\n";
        for (const auto& g : p.gpus) {
            out << "  - " << g.card_name << " (" << g.vendor_name << "): VRAM="
                << (static_cast<double>(g.vram_total_bytes) / kMiB) << " MiB, GTT="
                << (static_cast<double>(g.gtt_total_bytes) / kGiB) << " GiB"
                << " [busy=" << (g.has_busy_percent ? "yes" : "no")
                << ", power=" << (g.has_hwmon_power ? "yes" : "no")
                << ", temp=" << (g.has_hwmon_temp ? "yes" : "no") << "]\n";
        }
    }
    out << "Sensors:    smaps_rollup=" << to_string(p.sensors.proc_smaps_rollup)
        << ", proc_io=" << to_string(p.sensors.proc_io)
        << ", psi=" << to_string(p.sensors.proc_psi)
        << ", cpufreq=" << to_string(p.sensors.cpufreq)
        << ", drm_gpu=" << to_string(p.sensors.drm_gpu)
        << ", rapl=" << to_string(p.sensors.powercap_rapl)
        << ", perf=" << to_string(p.sensors.perf_events)
        << " (paranoid=" << p.sensors.perf_event_paranoid << ")\n";
    return out.str();
}

}  // namespace mm
