#include "machinemetrics/metrics/snapshot.hpp"

#include "machinemetrics/core/clock.hpp"

namespace mm::metrics {

RawSnapshot capture_snapshot(const DeviceProfile& profile,
                             const std::vector<TargetProcess>& targets) {
    RawSnapshot snap;
    snap.timestamp_ns = monotonic_now_ns();
    snap.cpu_system = sample_cpu_system(profile);
    snap.memory_system = sample_memory_system(profile);
    snap.disk_system = sample_disk_system(profile);
    snap.gpu = sample_gpu(profile);
    snap.power = sample_power_thermal(profile);

    snap.processes.reserve(targets.size());
    for (const auto& t : targets) {
        ProcessSnapshotRaw ps;
        ps.role = t.role;
        ps.pid = t.pid;
        ps.cpu = sample_cpu_process(t.pid, t.include_children, t.include_threads);
        ps.memory = sample_memory_process(t.pid, profile, t.include_children);
        ps.disk = sample_disk_process(t.pid, t.include_children);
        snap.processes.push_back(std::move(ps));
    }

    return snap;
}

}  // namespace mm::metrics
