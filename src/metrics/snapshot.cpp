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

    // Collect all explicitly tracked root PIDs so that parent targets with include_children=true
    // prune child subtrees owned by more-specific tracked targets (disjoint partition, zero double-counting).
    std::vector<pid_t> tracked_roots;
    tracked_roots.reserve(targets.size());
    for (const auto& t : targets) {
        if (t.pid > 0) {
            tracked_roots.push_back(t.pid);
        }
    }

    snap.processes.reserve(targets.size());
    for (const auto& t : targets) {
        const std::vector<pid_t> pids =
            t.include_children ? collect_process_tree(t.pid, tracked_roots)
                               : std::vector<pid_t>{t.pid};

        ProcessSnapshotRaw ps;
        ps.role = t.role;
        ps.pid = t.pid;
        ps.cpu = sample_cpu_process_pids(t.pid, pids, t.include_threads);
        ps.memory = sample_memory_process_pids(t.pid, pids, profile);
        ps.disk = sample_disk_process_pids(t.pid, pids);
        snap.processes.push_back(std::move(ps));
    }

    return snap;
}

}  // namespace mm::metrics
