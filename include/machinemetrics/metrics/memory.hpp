#pragma once

#include <cstdint>
#include <sys/types.h>

#include "machinemetrics/device/device_profile.hpp"
#include "machinemetrics/metrics/cpu.hpp"

namespace mm::metrics {

struct MemorySystemSample {
    uint64_t timestamp_ns = 0;
    uint64_t total_kb = 0;
    uint64_t available_kb = 0;
    uint64_t used_kb = 0;
    uint64_t cached_kb = 0;
    uint64_t buffers_kb = 0;
    uint64_t swap_total_kb = 0;
    uint64_t swap_used_kb = 0;
    /// tmpfs and shared memory pages: they consume RAM without appearing in any process PSS.
    uint64_t shmem_kb = 0;
    /// Cumulative major page faults of the whole host (`pgmajfault` in /proc/vmstat).
    uint64_t major_faults = 0;
    double used_pct = 0.0;
    PsiSample psi;
};

struct MemoryProcessSample {
    uint64_t timestamp_ns = 0;
    pid_t root_pid = 0;
    bool valid = false;
    bool used_smaps_rollup = false;
    uint32_t process_count = 0;
    uint64_t rss_kb = 0;
    uint64_t pss_kb = 0;
    /// Anonymous memory (heap, KV cache, activations, runtime scratchpads).
    uint64_t pss_anon_kb = 0;
    /// File-backed mapped memory (e.g., mmap-loaded model weights and binaries).
    uint64_t pss_file_kb = 0;
    uint64_t pss_shmem_kb = 0;
    uint64_t private_clean_kb = 0;
    uint64_t private_dirty_kb = 0;
    uint64_t shared_clean_kb = 0;
    uint64_t shared_dirty_kb = 0;
    uint64_t swap_kb = 0;
    uint64_t vm_size_kb = 0;
    uint64_t vm_peak_kb = 0;
    uint64_t minor_faults = 0;
    uint64_t major_faults = 0;
    /// Process PSS as a percentage of host physical RAM.
    double ram_pct_of_device = 0.0;
};

/// Page faults between two samples of the same process (tree). Major faults read from storage:
/// with mmap-loaded weights they reveal pages evicted under memory pressure and read again.
struct MemoryProcessDelta {
    uint64_t minor_faults = 0;
    uint64_t major_faults = 0;
};

MemoryProcessDelta compute_memory_process_delta(const MemoryProcessSample& prev,
                                                const MemoryProcessSample& curr);

/// Samples host RAM, cache, shared memory, swap, major faults, and memory PSI pressure.
MemorySystemSample sample_memory_system(const DeviceProfile& profile);

/// Samples process (or process-tree) memory separating PSS, anonymous, and file-backed mmap pages.
MemoryProcessSample sample_memory_process(pid_t pid,
                                          const DeviceProfile& profile,
                                          bool include_children = true);

/// Samples memory across an explicit pre-collected PID set.
MemoryProcessSample sample_memory_process_pids(pid_t root_pid,
                                               const std::vector<pid_t>& pids,
                                               const DeviceProfile& profile);

}  // namespace mm::metrics
