#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <sys/types.h>
#include <thread>
#include <vector>

#include "machinemetrics/core/ring_buffer.hpp"
#include "machinemetrics/device/device_profile.hpp"
#include "machinemetrics/events/event_bus.hpp"
#include "machinemetrics/events/event_types.hpp"
#include "machinemetrics/metrics/disk.hpp"
#include "machinemetrics/metrics/snapshot.hpp"

namespace mm {

struct SessionConfig {
    uint32_t sampling_interval_ms = 25;
    std::size_t ring_buffer_capacity = 16384;
    bool record_per_core = true;
    bool include_children = true;
    bool include_threads = false;
    /// Optional logical CPU index to pin the sampling thread (-1 = no pinning).
    int32_t sampler_cpu_core = -1;
    /// Automatically attach the current process (getpid()) as role "host".
    bool attach_self = true;
    /// Attach every descendant that runs a different program than its parent as its own role,
    /// named `<comm>:<port>` when its command line has `--port <n>`, else `<comm>:<pid>`.
    /// Splits launchers from the servers they spawn (e.g. a script and several inference engines).
    bool split_child_programs = false;
};

struct TimeSeriesPoint {
    uint64_t timestamp_ns = 0;
    double ts_rel_ms = 0.0;
    int32_t run_idx = -1;
    std::string input_id;
    std::string active_phase;
    std::string scope;  // "system" or "process"
    std::string role;
    pid_t pid = 0;

    // Processor metrics (cores & threads)
    double cpu_total_pct = 0.0;       // system % or process single-thread %
    double cpu_norm_phys_pct = 0.0;   // normalized to physical cores
    double cpu_norm_logic_pct = 0.0;  // normalized to logical threads
    uint32_t process_count = 0;
    uint32_t active_threads = 0;
    double oversub_ratio = 0.0;
    double cpu_avg_mhz = 0.0;
    double psi_cpu_some = 0.0;

    // Memory metrics (RAM)
    uint64_t rss_kb = 0;
    uint64_t pss_kb = 0;
    uint64_t pss_anon_kb = 0;
    uint64_t pss_file_kb = 0;
    uint64_t private_dirty_kb = 0;
    uint64_t swap_kb = 0;
    double ram_pct_device = 0.0;
    double psi_mem_some = 0.0;
    /// Page faults since the previous sample (process scope: the tree; system scope: host-wide
    /// major faults only).
    uint64_t major_faults_delta = 0;
    uint64_t minor_faults_delta = 0;
    /// System scope only: MemAvailable and Shmem (tmpfs and shared memory).
    uint64_t mem_available_kb = 0;
    uint64_t shmem_kb = 0;

    // Disk & I/O metrics
    double io_rchar_kbps = 0.0;
    double io_wchar_kbps = 0.0;
    double io_read_kbps = 0.0;
    double io_write_kbps = 0.0;
    uint64_t io_rchar_delta_bytes = 0;
    uint64_t io_wchar_delta_bytes = 0;
    uint64_t io_read_delta_bytes = 0;
    uint64_t io_write_delta_bytes = 0;
    double disk_util_pct = 0.0;
    double psi_io_some = 0.0;

    // GPU & Power / Thermal metrics
    double gpu_busy_pct = 0.0;
    uint64_t vram_used_kb = 0;
    uint64_t gtt_used_kb = 0;
    double power_gpu_w = 0.0;
    double power_rapl_w = 0.0;
    double energy_delta_j = 0.0;
    double temp_c = 0.0;
};

struct CoreTimeSeriesPoint {
    double ts_rel_ms = 0.0;
    int32_t run_idx = -1;
    std::string input_id;
    std::string active_phase;
    uint32_t logical_cpu = 0;
    uint32_t physical_core = 0;
    double util_pct = 0.0;
    double user_pct = 0.0;
    double system_pct = 0.0;
    double iowait_pct = 0.0;
    double freq_mhz = 0.0;
};

struct StorageCheckpointRecord {
    double ts_rel_ms = 0.0;
    std::string label;
    metrics::StorageFootprint footprint;
};

struct SessionData {
    std::string experiment_id;
    std::string started_at_utc;
    uint64_t start_ns = 0;
    uint64_t end_ns = 0;
    DeviceProfile device;
    SessionConfig config;
    std::vector<EventRecord> events;
    std::vector<TimeSeriesPoint> timeseries;
    std::vector<CoreTimeSeriesPoint> core_timeseries;
    std::vector<ToolExecutionRecord> io_records;
    std::vector<StorageCheckpointRecord> storage_checkpoints;
    std::size_t dropped_samples = 0;
};

/// Coordinates background lock-free resource sampling, event points, and process-tree attachment.
class LabSession {
public:
    LabSession(std::string experiment_id,
               DeviceProfile device,
               SessionConfig config = {});
    explicit LabSession(std::string experiment_id, SessionConfig config = {});
    ~LabSession();

    LabSession(const LabSession&) = delete;
    LabSession& operator=(const LabSession&) = delete;

    void start();
    void stop();

    /// Runs a quiet baseline calibration window (L0 system idle) of duration_ms.
    void calibrate_baseline(uint32_t duration_ms);

    /// Dynamically attaches a PID (and optionally its children) under a semantic role.
    void attach_process(pid_t pid,
                        const std::string& role,
                        bool include_children = true,
                        bool include_threads = false);
    void detach_process(pid_t pid);

    void record_event(EventRecord record);
    void record_io(ToolExecutionRecord record);
    void record_storage_checkpoint(const std::string& path, const std::string& label);

    /// Stops sampling (if still active), converts buffered raw snapshots to time series, and returns SessionData.
    SessionData finalize();

    /// Optional live telemetry callbacks invoked from the sampling thread / event path.
    /// Unused in headless or Clean Lab mode (zero overhead when unset).
    using LiveTickCallback = std::function<void(const TimeSeriesPoint& system_point,
                                                const std::vector<TimeSeriesPoint>& process_points,
                                                const std::vector<CoreTimeSeriesPoint>& core_points)>;
    using LiveEventCallback = std::function<void(const EventRecord& event)>;

    void set_live_tick_callback(LiveTickCallback cb);
    void set_live_event_callback(LiveEventCallback cb);

    [[nodiscard]] EventEmitter& emitter() noexcept { return emitter_; }
    [[nodiscard]] const DeviceProfile& device() const noexcept { return device_; }
    [[nodiscard]] uint64_t start_ns() const noexcept { return start_ns_; }

private:
    struct TaggedRawSnapshot {
        metrics::RawSnapshot raw;
        int32_t run_idx = -1;
        std::string input_id;
        std::string active_phase;
    };

    void sampling_loop();
    void push_snapshot_now();
    void attach_new_child_programs();

    std::string experiment_id_;
    std::string started_at_utc_;
    DeviceProfile device_;
    SessionConfig config_;

    EventEmitter emitter_;
    SpscRingBuffer<TaggedRawSnapshot> ring_;

    std::atomic<bool> running_{false};
    bool finalized_ = false;
    uint64_t start_ns_ = 0;
    uint64_t end_ns_ = 0;
    std::thread sampler_thread_;

    mutable std::mutex state_mutex_;
    int32_t current_run_idx_ = -1;
    std::string current_input_id_;
    std::vector<std::string> phase_stack_;
    std::vector<metrics::TargetProcess> targets_;
    std::vector<pid_t> ever_attached_pids_;
    std::map<pid_t, pid_t> child_to_parent_;
    std::set<pid_t> inspected_child_pids_;
    std::vector<EventRecord> events_;
    std::vector<ToolExecutionRecord> io_records_;
    std::vector<StorageCheckpointRecord> storage_checkpoints_;
    std::vector<TaggedRawSnapshot> drained_snapshots_;

    // Optional live streaming state (only touched when callbacks are registered).
    LiveTickCallback live_tick_cb_;
    LiveEventCallback live_event_cb_;
    bool has_prev_live_raw_ = false;
    TaggedRawSnapshot prev_live_raw_;
    std::map<pid_t, metrics::ProcessSnapshotRaw> prev_live_proc_by_pid_;
};

}  // namespace mm
