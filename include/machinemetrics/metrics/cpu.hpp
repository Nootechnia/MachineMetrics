#pragma once

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

#include "machinemetrics/device/device_profile.hpp"

namespace mm::metrics {

struct CpuTicks {
    uint64_t user = 0;
    uint64_t nice = 0;
    uint64_t system = 0;
    uint64_t idle = 0;
    uint64_t iowait = 0;
    uint64_t irq = 0;
    uint64_t softirq = 0;
    uint64_t steal = 0;

    [[nodiscard]] uint64_t total() const noexcept {
        return user + nice + system + idle + iowait + irq + softirq + steal;
    }
    [[nodiscard]] uint64_t idle_total() const noexcept {
        return idle + iowait;
    }
    [[nodiscard]] uint64_t active() const noexcept {
        return total() - idle_total();
    }
};

struct CpuThreadRawSample {
    uint32_t logical_cpu = 0;
    uint32_t physical_core = 0;
    CpuTicks ticks;
    double freq_mhz = 0.0;
};

struct PsiSample {
    bool available = false;
    double some_avg10 = 0.0;
    double some_avg60 = 0.0;
    uint64_t some_total_us = 0;
    double full_avg10 = 0.0;
    uint64_t full_total_us = 0;
};

struct CpuSystemSample {
    uint64_t timestamp_ns = 0;
    CpuTicks aggregate;
    std::vector<CpuThreadRawSample> logical_cpus;
    PsiSample psi;
};

struct CpuThreadUtilization {
    uint32_t logical_cpu = 0;
    uint32_t physical_core = 0;
    double total_pct = 0.0;
    double user_pct = 0.0;
    double system_pct = 0.0;
    double iowait_pct = 0.0;
    double freq_mhz = 0.0;
};

struct CpuCoreUtilization {
    uint32_t physical_core = 0;
    double avg_pct = 0.0;
    double max_thread_pct = 0.0;
    double avg_freq_mhz = 0.0;
};

struct CpuSystemDelta {
    double duration_s = 0.0;
    double total_pct = 0.0;
    double user_pct = 0.0;
    double system_pct = 0.0;
    double iowait_pct = 0.0;
    double avg_freq_mhz = 0.0;
    double psi_some_avg10 = 0.0;
    std::vector<CpuThreadUtilization> threads;
    std::vector<CpuCoreUtilization> cores;
};

struct ProcessThreadSample {
    pid_t tid = 0;
    std::string name;
    char state = '?';
    int32_t last_cpu = -1;
    uint64_t utime_ticks = 0;
    uint64_t stime_ticks = 0;
};

struct CpuProcessSample {
    uint64_t timestamp_ns = 0;
    pid_t root_pid = 0;
    bool valid = false;
    uint32_t process_count = 0;
    uint32_t thread_count = 0;
    /// Threads in state R (running or runnable) at sampling time.
    uint32_t running_threads = 0;
    uint64_t utime_ticks = 0;
    uint64_t stime_ticks = 0;
    uint64_t voluntary_ctxt_switches = 0;
    uint64_t nonvoluntary_ctxt_switches = 0;
    std::vector<ProcessThreadSample> threads;
};

struct CpuProcessDelta {
    double duration_s = 0.0;
    /// 100.0 equals one saturated logical thread (POSIX / top convention).
    double cpu_pct_single_thread = 0.0;
    /// Normalized against physical core count (100.0 = all physical cores saturated).
    double cpu_pct_physical_cores = 0.0;
    /// Normalized against logical thread count (100.0 = all logical threads saturated).
    double cpu_pct_logical_threads = 0.0;
    uint32_t process_count = 0;
    uint32_t thread_count = 0;
    uint32_t running_threads = 0;
    /// Runnable threads (state R) over host physical cores (>1.0 indicates oversubscription).
    /// Sleeping pool threads are excluded: they hold no core.
    double oversubscription_ratio = 0.0;
    uint64_t voluntary_ctxt_delta = 0;
    uint64_t nonvoluntary_ctxt_delta = 0;
};

/// Collects descendant PIDs (including root_pid) by traversing /proc/<pid>/task/*/children.
std::vector<pid_t> collect_process_tree(pid_t root_pid);

/// Collects descendant PIDs starting at root_pid while pruning any descendant subtree whose
/// root is listed in excluded_roots (root_pid itself is never excluded). Used to partition
/// multi-process hierarchies into disjoint ownership sets without double-counting.
std::vector<pid_t> collect_process_tree(pid_t root_pid, const std::vector<pid_t>& excluded_roots);

/// Reads Linux Pressure Stall Information from /proc/pressure/<resource>.
PsiSample read_psi_resource(const std::string& resource_name);

/// Samples global, per-logical-thread, and frequency CPU counters calibrated to DeviceProfile.
CpuSystemSample sample_cpu_system(const DeviceProfile& profile);

/// Computes utilization percentages per logical thread and per physical core between two samples.
CpuSystemDelta compute_cpu_system_delta(const CpuSystemSample& prev,
                                        const CpuSystemSample& curr,
                                        const DeviceProfile& profile);

/// Samples CPU time, thread counts, context switches, and optional per-TID details for a process tree.
CpuProcessSample sample_cpu_process(pid_t pid,
                                    bool include_children = true,
                                    bool include_threads = false);

/// Samples CPU counters across an explicit pre-collected PID set.
CpuProcessSample sample_cpu_process_pids(pid_t root_pid,
                                         const std::vector<pid_t>& pids,
                                         bool include_threads = false);

/// Computes normalized process CPU utilization relative to host physical cores and logical threads.
CpuProcessDelta compute_cpu_process_delta(const CpuProcessSample& prev,
                                          const CpuProcessSample& curr,
                                          const DeviceProfile& profile);

}  // namespace mm::metrics
