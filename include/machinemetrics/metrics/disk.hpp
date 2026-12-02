#pragma once

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

#include "machinemetrics/device/device_profile.hpp"
#include "machinemetrics/metrics/cpu.hpp"

namespace mm::metrics {

struct BlockDeviceCounters {
    std::string device_name;
    uint64_t reads_completed = 0;
    uint64_t sectors_read = 0;
    uint64_t writes_completed = 0;
    uint64_t sectors_written = 0;
    uint64_t io_time_ms = 0;
};

struct DiskSystemSample {
    uint64_t timestamp_ns = 0;
    std::vector<BlockDeviceCounters> devices;
    PsiSample psi;
};

struct DiskSystemDelta {
    double duration_s = 0.0;
    double read_kbps = 0.0;
    double write_kbps = 0.0;
    double read_iops = 0.0;
    double write_iops = 0.0;
    double max_device_util_pct = 0.0;
    double psi_some_avg10 = 0.0;
};

struct DiskProcessSample {
    uint64_t timestamp_ns = 0;
    pid_t root_pid = 0;
    bool valid = false;
    uint32_t process_count = 0;
    /// Logical bytes read/written via syscalls (includes OS page cache hits).
    uint64_t rchar_bytes = 0;
    uint64_t wchar_bytes = 0;
    /// Physical bytes actually fetched from / flushed to storage block layer.
    uint64_t read_bytes = 0;
    uint64_t write_bytes = 0;
    uint64_t cancelled_write_bytes = 0;
    uint64_t read_syscalls = 0;
    uint64_t write_syscalls = 0;
};

struct DiskProcessDelta {
    double duration_s = 0.0;
    uint64_t rchar_delta_bytes = 0;
    uint64_t wchar_delta_bytes = 0;
    uint64_t read_delta_bytes = 0;
    uint64_t write_delta_bytes = 0;
    double rchar_kbps = 0.0;
    double wchar_kbps = 0.0;
    double read_kbps = 0.0;
    double write_kbps = 0.0;
    /// Fraction of logical reads served from OS page cache instead of physical storage [0..1].
    double page_cache_hit_ratio = 0.0;
};

struct StorageFootprint {
    std::string path;
    bool exists = false;
    uint64_t used_bytes = 0;
    uint64_t file_count = 0;
    uint64_t volume_total_bytes = 0;
    uint64_t volume_available_bytes = 0;
};

/// Samples host block device I/O counters from /proc/diskstats and I/O PSI.
DiskSystemSample sample_disk_system(const DeviceProfile& profile);

/// Computes host block I/O throughput, IOPS, and device busy percentage between two samples.
DiskSystemDelta compute_disk_system_delta(const DiskSystemSample& prev,
                                          const DiskSystemSample& curr);

/// Samples logical and physical disk I/O counters from /proc/<pid>/io for a process tree.
DiskProcessSample sample_disk_process(pid_t pid, bool include_children = true);

/// Samples disk I/O counters across an explicit pre-collected PID set.
DiskProcessSample sample_disk_process_pids(pid_t root_pid, const std::vector<pid_t>& pids);

/// Computes process I/O rates and OS page-cache hit ratio between two samples.
DiskProcessDelta compute_disk_process_delta(const DiskProcessSample& prev,
                                            const DiskProcessSample& curr);

/// Measures storage space occupied by a file or directory (models, caches, artifacts) and volume free space.
StorageFootprint measure_storage_footprint(const std::string& target_path);

}  // namespace mm::metrics
