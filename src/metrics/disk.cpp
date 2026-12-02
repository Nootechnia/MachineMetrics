#include "machinemetrics/metrics/disk.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <sys/statvfs.h>

#include "machinemetrics/core/clock.hpp"

namespace mm::metrics {
namespace {

namespace fs = std::filesystem;

bool parse_proc_io(pid_t pid, DiskProcessSample& out) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/io");
    if (!in.is_open()) return false;

    std::string line;
    bool ok = false;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        std::string key;
        uint64_t val = 0;
        if (!(iss >> key >> val)) continue;
        if (key == "rchar:") { out.rchar_bytes += val; ok = true; }
        else if (key == "wchar:") { out.wchar_bytes += val; ok = true; }
        else if (key == "syscr:") { out.read_syscalls += val; }
        else if (key == "syscw:") { out.write_syscalls += val; }
        else if (key == "read_bytes:") { out.read_bytes += val; }
        else if (key == "write_bytes:") { out.write_bytes += val; }
        else if (key == "cancelled_write_bytes:") { out.cancelled_write_bytes += val; }
    }
    return ok;
}

}  // namespace

DiskSystemSample sample_disk_system(const DeviceProfile& profile) {
    DiskSystemSample sample;
    sample.timestamp_ns = monotonic_now_ns();

    std::set<std::string> known_devices;
    for (const auto& d : profile.block_devices) {
        known_devices.insert(d.name);
    }

    std::ifstream in("/proc/diskstats");
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        uint32_t major = 0;
        uint32_t minor = 0;
        std::string dev;
        if (!(iss >> major >> minor >> dev)) continue;
        if (!known_devices.empty() && !known_devices.contains(dev)) continue;

        uint64_t reads_completed = 0, reads_merged = 0, sectors_read = 0, read_ms = 0;
        uint64_t writes_completed = 0, writes_merged = 0, sectors_written = 0, write_ms = 0;
        uint64_t io_in_progress = 0, io_time_ms = 0;
        if (!(iss >> reads_completed >> reads_merged >> sectors_read >> read_ms >>
              writes_completed >> writes_merged >> sectors_written >> write_ms >>
              io_in_progress >> io_time_ms)) {
            continue;
        }

        BlockDeviceCounters cnt;
        cnt.device_name = std::move(dev);
        cnt.reads_completed = reads_completed;
        cnt.sectors_read = sectors_read;
        cnt.writes_completed = writes_completed;
        cnt.sectors_written = sectors_written;
        cnt.io_time_ms = io_time_ms;
        sample.devices.push_back(std::move(cnt));
    }

    if (profile.sensors.proc_psi == SensorAvailability::Available) {
        sample.psi = read_psi_resource("io");
    }
    return sample;
}

DiskSystemDelta compute_disk_system_delta(const DiskSystemSample& prev,
                                          const DiskSystemSample& curr) {
    DiskSystemDelta delta;
    delta.psi_some_avg10 = curr.psi.some_avg10;
    if (curr.timestamp_ns <= prev.timestamp_ns) return delta;

    delta.duration_s = ns_to_s(curr.timestamp_ns - prev.timestamp_ns);
    if (delta.duration_s <= 0.0) return delta;

    std::map<std::string, BlockDeviceCounters> prev_map;
    for (const auto& d : prev.devices) {
        prev_map.emplace(d.device_name, d);
    }

    uint64_t total_read_bytes = 0;
    uint64_t total_write_bytes = 0;
    uint64_t total_reads = 0;
    uint64_t total_writes = 0;

    for (const auto& c : curr.devices) {
        auto it = prev_map.find(c.device_name);
        if (it == prev_map.end()) continue;
        const auto& p = it->second;

        if (c.sectors_read >= p.sectors_read) {
            total_read_bytes += (c.sectors_read - p.sectors_read) * 512ULL;
        }
        if (c.sectors_written >= p.sectors_written) {
            total_write_bytes += (c.sectors_written - p.sectors_written) * 512ULL;
        }
        if (c.reads_completed >= p.reads_completed) {
            total_reads += (c.reads_completed - p.reads_completed);
        }
        if (c.writes_completed >= p.writes_completed) {
            total_writes += (c.writes_completed - p.writes_completed);
        }
        if (c.io_time_ms >= p.io_time_ms) {
            const double util =
                100.0 * (static_cast<double>(c.io_time_ms - p.io_time_ms) / 1000.0) /
                delta.duration_s;
            delta.max_device_util_pct = std::max(delta.max_device_util_pct, std::min(100.0, util));
        }
    }

    delta.read_kbps = (static_cast<double>(total_read_bytes) / 1024.0) / delta.duration_s;
    delta.write_kbps = (static_cast<double>(total_write_bytes) / 1024.0) / delta.duration_s;
    delta.read_iops = static_cast<double>(total_reads) / delta.duration_s;
    delta.write_iops = static_cast<double>(total_writes) / delta.duration_s;
    return delta;
}

DiskProcessSample sample_disk_process_pids(pid_t root_pid, const std::vector<pid_t>& pids) {
    DiskProcessSample sample;
    sample.timestamp_ns = monotonic_now_ns();
    sample.root_pid = root_pid;

    for (pid_t p : pids) {
        if (parse_proc_io(p, sample)) {
            sample.valid = true;
            ++sample.process_count;
        }
    }
    return sample;
}

DiskProcessSample sample_disk_process(pid_t pid, bool include_children) {
    const std::vector<pid_t> pids =
        include_children ? collect_process_tree(pid) : std::vector<pid_t>{pid};
    return sample_disk_process_pids(pid, pids);
}

DiskProcessDelta compute_disk_process_delta(const DiskProcessSample& prev,
                                            const DiskProcessSample& curr) {
    DiskProcessDelta delta;
    if (!prev.valid || !curr.valid || curr.timestamp_ns <= prev.timestamp_ns) {
        return delta;
    }

    delta.duration_s = ns_to_s(curr.timestamp_ns - prev.timestamp_ns);
    if (delta.duration_s <= 0.0) return delta;

    delta.rchar_delta_bytes =
        curr.rchar_bytes >= prev.rchar_bytes ? (curr.rchar_bytes - prev.rchar_bytes) : 0ULL;
    delta.wchar_delta_bytes =
        curr.wchar_bytes >= prev.wchar_bytes ? (curr.wchar_bytes - prev.wchar_bytes) : 0ULL;
    delta.read_delta_bytes =
        curr.read_bytes >= prev.read_bytes ? (curr.read_bytes - prev.read_bytes) : 0ULL;
    delta.write_delta_bytes =
        curr.write_bytes >= prev.write_bytes ? (curr.write_bytes - prev.write_bytes) : 0ULL;

    delta.rchar_kbps = (static_cast<double>(delta.rchar_delta_bytes) / 1024.0) / delta.duration_s;
    delta.wchar_kbps = (static_cast<double>(delta.wchar_delta_bytes) / 1024.0) / delta.duration_s;
    delta.read_kbps = (static_cast<double>(delta.read_delta_bytes) / 1024.0) / delta.duration_s;
    delta.write_kbps = (static_cast<double>(delta.write_delta_bytes) / 1024.0) / delta.duration_s;

    if (delta.rchar_delta_bytes > 0) {
        const double phys_ratio =
            static_cast<double>(delta.read_delta_bytes) /
            static_cast<double>(delta.rchar_delta_bytes);
        delta.page_cache_hit_ratio = std::clamp(1.0 - phys_ratio, 0.0, 1.0);
    }

    return delta;
}

StorageFootprint measure_storage_footprint(const std::string& target_path) {
    StorageFootprint fp;
    fp.path = target_path;

    std::error_code ec;
    const fs::path p(target_path);
    if (!fs::exists(p, ec)) {
        return fp;
    }
    fp.exists = true;

    if (fs::is_regular_file(p, ec)) {
        fp.used_bytes = fs::file_size(p, ec);
        fp.file_count = 1;
    } else if (fs::is_directory(p, ec)) {
        for (const auto& entry :
             fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec)) {
                const auto sz = entry.file_size(ec);
                if (!ec) {
                    fp.used_bytes += sz;
                    ++fp.file_count;
                }
            }
        }
    }

    struct statvfs st {};
    if (::statvfs(target_path.c_str(), &st) == 0) {
        const uint64_t frsize = st.f_frsize > 0 ? static_cast<uint64_t>(st.f_frsize)
                                                : static_cast<uint64_t>(st.f_bsize);
        fp.volume_total_bytes = static_cast<uint64_t>(st.f_blocks) * frsize;
        fp.volume_available_bytes = static_cast<uint64_t>(st.f_bavail) * frsize;
    }

    return fp;
}

}  // namespace mm::metrics
