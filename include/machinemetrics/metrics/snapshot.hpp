#pragma once

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

#include "machinemetrics/device/device_profile.hpp"
#include "machinemetrics/metrics/cpu.hpp"
#include "machinemetrics/metrics/disk.hpp"
#include "machinemetrics/metrics/gpu.hpp"
#include "machinemetrics/metrics/memory.hpp"
#include "machinemetrics/metrics/power.hpp"

namespace mm::metrics {

struct TargetProcess {
    pid_t pid = 0;
    std::string role;
    bool include_children = true;
    bool include_threads = false;
};

struct ProcessSnapshotRaw {
    std::string role;
    pid_t pid = 0;
    CpuProcessSample cpu;
    MemoryProcessSample memory;
    DiskProcessSample disk;
};

struct RawSnapshot {
    uint64_t timestamp_ns = 0;
    CpuSystemSample cpu_system;
    MemorySystemSample memory_system;
    DiskSystemSample disk_system;
    GpuSample gpu;
    PowerThermalSample power;
    std::vector<ProcessSnapshotRaw> processes;
};

/// Captures a synchronized snapshot across all metrics enabled by the DeviceProfile.
RawSnapshot capture_snapshot(const DeviceProfile& profile,
                             const std::vector<TargetProcess>& targets = {});

}  // namespace mm::metrics
