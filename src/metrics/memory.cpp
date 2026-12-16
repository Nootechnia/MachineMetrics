#include "machinemetrics/metrics/memory.hpp"

#include <fstream>
#include <sstream>
#include <string>

#include "machinemetrics/core/clock.hpp"

namespace mm::metrics {
namespace {

bool parse_smaps_rollup(pid_t pid, MemoryProcessSample& out) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/smaps_rollup");
    if (!in.is_open()) return false;

    std::string line;
    bool parsed_any = false;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        std::string key;
        uint64_t val_kb = 0;
        if (!(iss >> key >> val_kb)) continue;

        if (key == "Rss:") { out.rss_kb += val_kb; parsed_any = true; }
        else if (key == "Pss:") { out.pss_kb += val_kb; parsed_any = true; }
        else if (key == "Pss_Anon:") { out.pss_anon_kb += val_kb; }
        else if (key == "Pss_File:") { out.pss_file_kb += val_kb; }
        else if (key == "Pss_Shmem:") { out.pss_shmem_kb += val_kb; }
        else if (key == "Private_Clean:") { out.private_clean_kb += val_kb; }
        else if (key == "Private_Dirty:") { out.private_dirty_kb += val_kb; }
        else if (key == "Shared_Clean:") { out.shared_clean_kb += val_kb; }
        else if (key == "Shared_Dirty:") { out.shared_dirty_kb += val_kb; }
        else if (key == "Swap:") { out.swap_kb += val_kb; }
    }
    return parsed_any;
}

bool parse_status_mem(pid_t pid, MemoryProcessSample& out, bool fallback_rss) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/status");
    if (!in.is_open()) return false;

    std::string line;
    bool ok = false;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        std::string key;
        uint64_t val_kb = 0;
        if (!(iss >> key >> val_kb)) continue;
        if (key == "VmSize:") { out.vm_size_kb += val_kb; ok = true; }
        else if (key == "VmPeak:") { out.vm_peak_kb += val_kb; }
        else if (fallback_rss && key == "VmRSS:") {
            out.rss_kb += val_kb;
            out.pss_kb += val_kb;
            ok = true;
        } else if (fallback_rss && key == "RssAnon:") {
            out.pss_anon_kb += val_kb;
        } else if (fallback_rss && key == "RssFile:") {
            out.pss_file_kb += val_kb;
        } else if (fallback_rss && key == "VmSwap:") {
            out.swap_kb += val_kb;
        }
    }
    return ok;
}

void parse_page_faults(pid_t pid, uint64_t& minflt, uint64_t& majflt) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    if (!in.is_open()) return;
    std::string line;
    if (!std::getline(in, line)) return;
    const auto rparen = line.rfind(')');
    if (rparen == std::string::npos) return;
    std::istringstream iss(line.substr(rparen + 2));
    std::string tok;
    for (int field = 3; field <= 12; ++field) {
        if (!(iss >> tok)) break;
        try {
            if (field == 10) minflt += std::stoull(tok);
            else if (field == 12) majflt += std::stoull(tok);
        } catch (...) {
        }
    }
}

}  // namespace

MemorySystemSample sample_memory_system(const DeviceProfile& profile) {
    MemorySystemSample sample;
    sample.timestamp_ns = monotonic_now_ns();

    std::ifstream in("/proc/meminfo");
    std::string line;
    uint64_t swap_free_kb = 0;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        std::string key;
        uint64_t val_kb = 0;
        if (!(iss >> key >> val_kb)) continue;
        if (key == "MemTotal:") sample.total_kb = val_kb;
        else if (key == "MemAvailable:") sample.available_kb = val_kb;
        else if (key == "Cached:") sample.cached_kb = val_kb;
        else if (key == "Buffers:") sample.buffers_kb = val_kb;
        else if (key == "SwapTotal:") sample.swap_total_kb = val_kb;
        else if (key == "SwapFree:") swap_free_kb = val_kb;
        else if (key == "Shmem:") sample.shmem_kb = val_kb;
    }

    std::ifstream vmstat("/proc/vmstat");
    while (std::getline(vmstat, line)) {
        if (line.rfind("pgmajfault ", 0) == 0) {
            try {
                sample.major_faults = std::stoull(line.substr(11));
            } catch (...) {
            }
            break;
        }
    }

    sample.used_kb =
        sample.total_kb >= sample.available_kb ? (sample.total_kb - sample.available_kb) : 0ULL;
    sample.swap_used_kb =
        sample.swap_total_kb >= swap_free_kb ? (sample.swap_total_kb - swap_free_kb) : 0ULL;
    if (sample.total_kb > 0) {
        sample.used_pct =
            100.0 * static_cast<double>(sample.used_kb) / static_cast<double>(sample.total_kb);
    }

    if (profile.sensors.proc_psi == SensorAvailability::Available) {
        sample.psi = read_psi_resource("memory");
    }
    return sample;
}

MemoryProcessSample sample_memory_process_pids(pid_t root_pid,
                                               const std::vector<pid_t>& pids,
                                               const DeviceProfile& profile) {
    MemoryProcessSample sample;
    sample.timestamp_ns = monotonic_now_ns();
    sample.root_pid = root_pid;

    for (pid_t p : pids) {
        const bool smaps_ok = parse_smaps_rollup(p, sample);
        const bool status_ok = parse_status_mem(p, sample, !smaps_ok);
        if (smaps_ok || status_ok) {
            sample.valid = true;
            sample.used_smaps_rollup = sample.used_smaps_rollup || smaps_ok;
            ++sample.process_count;
            parse_page_faults(p, sample.minor_faults, sample.major_faults);
        }
    }

    const uint64_t total_kb = profile.memory.total_bytes / 1024ULL;
    if (sample.valid && total_kb > 0) {
        const uint64_t basis_kb = sample.pss_kb > 0 ? sample.pss_kb : sample.rss_kb;
        sample.ram_pct_of_device =
            100.0 * static_cast<double>(basis_kb) / static_cast<double>(total_kb);
    }

    return sample;
}

MemoryProcessDelta compute_memory_process_delta(const MemoryProcessSample& prev,
                                                const MemoryProcessSample& curr) {
    MemoryProcessDelta delta;
    if (!prev.valid || !curr.valid) return delta;
    // A process tree that loses members can report lower totals: clamp instead of wrapping.
    delta.minor_faults =
        curr.minor_faults >= prev.minor_faults ? curr.minor_faults - prev.minor_faults : 0ULL;
    delta.major_faults =
        curr.major_faults >= prev.major_faults ? curr.major_faults - prev.major_faults : 0ULL;
    return delta;
}

MemoryProcessSample sample_memory_process(pid_t pid,
                                          const DeviceProfile& profile,
                                          bool include_children) {
    const std::vector<pid_t> pids =
        include_children ? collect_process_tree(pid) : std::vector<pid_t>{pid};
    return sample_memory_process_pids(pid, pids, profile);
}

}  // namespace mm::metrics
