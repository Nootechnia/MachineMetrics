#include "machinemetrics/core/session.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <pthread.h>
#include <sched.h>
#include <sstream>
#include <unistd.h>

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/device/device_analyzer.hpp"

namespace mm {
namespace {

void maybe_pin_current_thread(int32_t cpu_index) {
    if (cpu_index < 0) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(static_cast<std::size_t>(cpu_index), &set);
    ::pthread_setaffinity_np(::pthread_self(), sizeof(cpu_set_t), &set);
}


/// comm and parent pid from /proc/<pid>/stat.
bool read_comm_and_ppid(pid_t pid, std::string& comm, pid_t& ppid) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(in, line)) return false;
    const auto lparen = line.find('(');
    const auto rparen = line.rfind(')');
    if (lparen == std::string::npos || rparen == std::string::npos || rparen <= lparen) return false;
    comm = line.substr(lparen + 1, rparen - lparen - 1);
    std::istringstream iss(line.substr(rparen + 2));
    char state = '?';
    long parent = 0;
    if (!(iss >> state >> parent)) return false;
    ppid = static_cast<pid_t>(parent);
    return true;
}

/// Value following `--port` in the process command line, or empty.
std::string port_from_cmdline(pid_t pid) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
    std::vector<std::string> args;
    std::string arg;
    while (std::getline(in, arg, '\0')) args.push_back(arg);
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == "--port") return args[i + 1];
    }
    return {};
}

/// Copies fault, shared-memory and availability fields shared by live and finalized points.
void fill_system_memory_fields(TimeSeriesPoint& pt,
                               const metrics::MemorySystemSample& prev,
                               const metrics::MemorySystemSample& curr) {
    pt.mem_available_kb = curr.available_kb;
    pt.shmem_kb = curr.shmem_kb;
    pt.major_faults_delta =
        curr.major_faults >= prev.major_faults ? curr.major_faults - prev.major_faults : 0ULL;
}

void fill_process_fault_fields(TimeSeriesPoint& pt,
                               const metrics::MemoryProcessSample& prev,
                               const metrics::MemoryProcessSample& curr) {
    const auto d = metrics::compute_memory_process_delta(prev, curr);
    pt.major_faults_delta = d.major_faults;
    pt.minor_faults_delta = d.minor_faults;
}
}  // namespace

LabSession::LabSession(std::string experiment_id,
                       DeviceProfile device,
                       SessionConfig config)
    : experiment_id_(std::move(experiment_id)),
      started_at_utc_(utc_now_iso8601()),
      device_(std::move(device)),
      config_(config),
      emitter_(*this),
      ring_(config.ring_buffer_capacity) {
    if (config_.attach_self) {
        attach_process(::getpid(), "host", config_.include_children, config_.include_threads);
    }
}

LabSession::LabSession(std::string experiment_id, SessionConfig config)
    : LabSession(std::move(experiment_id), analyze_device(), config) {}

LabSession::~LabSession() {
    stop();
}

void LabSession::start() {
    if (running_.exchange(true)) return;

    start_ns_ = monotonic_now_ns();
    started_at_utc_ = utc_now_iso8601();

    EventRecord ev;
    ev.timestamp_ns = start_ns_;
    ev.ts_rel_ms = 0.0;
    ev.kind = EventKind::SessionStart;
    ev.phase = "session";
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        events_.push_back(std::move(ev));
    }

    // Capture initial boundary snapshot synchronously so deltas exist immediately.
    push_snapshot_now();

    sampler_thread_ = std::thread([this]() { sampling_loop(); });
}

void LabSession::stop() {
    if (!running_.exchange(false)) return;
    if (sampler_thread_.joinable()) {
        sampler_thread_.join();
    }
    end_ns_ = monotonic_now_ns();

    EventRecord ev;
    ev.timestamp_ns = end_ns_;
    ev.ts_rel_ms = start_ns_ > 0 ? ns_to_ms(end_ns_ - start_ns_) : 0.0;
    ev.kind = EventKind::SessionEnd;
    ev.phase = "session";
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        events_.push_back(std::move(ev));
    }
}

void LabSession::calibrate_baseline(uint32_t duration_ms) {
    if (!running_.load()) {
        start();
    }
    emitter_.emit(EventKind::BaselineStart, "baseline", IsolationLayer::SystemIdle);
    std::this_thread::sleep_for(std::chrono::milliseconds(duration_ms));
    emitter_.emit(EventKind::BaselineEnd, "baseline", IsolationLayer::SystemIdle);
}

void LabSession::attach_process(pid_t pid,
                                const std::string& role,
                                bool include_children,
                                bool include_threads) {
    if (pid <= 0) return;
    std::string comm;
    pid_t ppid = 0;
    const bool has_ppid = read_comm_and_ppid(pid, comm, ppid);
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (has_ppid && ppid > 0) {
        child_to_parent_[pid] = ppid;
    }
    if (std::find(ever_attached_pids_.begin(), ever_attached_pids_.end(), pid) ==
        ever_attached_pids_.end()) {
        ever_attached_pids_.push_back(pid);
    }
    for (auto& t : targets_) {
        if (t.pid == pid) {
            t.role = role;
            t.include_children = include_children;
            t.include_threads = include_threads;
            return;
        }
    }
    targets_.push_back(metrics::TargetProcess{pid, role, include_children, include_threads});
}

void LabSession::detach_process(pid_t pid) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    targets_.erase(std::remove_if(targets_.begin(), targets_.end(),
                                  [pid](const metrics::TargetProcess& t) { return t.pid == pid; }),
                   targets_.end());
}

void LabSession::record_event(EventRecord record) {
    if (record.timestamp_ns == 0) {
        record.timestamp_ns = monotonic_now_ns();
    }
    if (start_ns_ > 0 && record.timestamp_ns >= start_ns_) {
        record.ts_rel_ms = ns_to_ms(record.timestamp_ns - start_ns_);
    }

    std::lock_guard<std::mutex> lock(state_mutex_);
    switch (record.kind) {
        case EventKind::BaselineStart:
            phase_stack_.push_back("baseline");
            break;
        case EventKind::BaselineEnd:
            if (!phase_stack_.empty() && phase_stack_.back() == "baseline") {
                phase_stack_.pop_back();
            }
            break;
        case EventKind::EngineSpawn:
            // Tag engine initialization as L2 when not already loading model weights.
            if (phase_stack_.empty() ||
                (phase_stack_.back() != "model_load" && phase_stack_.back() != "engine_init")) {
                phase_stack_.push_back("engine_init");
            }
            break;
        case EventKind::EngineReady:
            if (!phase_stack_.empty()) {
                auto it = std::find(phase_stack_.rbegin(), phase_stack_.rend(), std::string("engine_init"));
                if (it != phase_stack_.rend()) {
                    phase_stack_.erase(std::next(it).base());
                }
            }
            break;
        case EventKind::ModelLoadStart:
            if (!phase_stack_.empty() && phase_stack_.back() == "engine_init") {
                phase_stack_.pop_back();
            }
            phase_stack_.push_back("model_load");
            break;
        case EventKind::ModelLoadEnd:
            if (!phase_stack_.empty() && phase_stack_.back() == "model_load") {
                phase_stack_.pop_back();
            }
            break;
        case EventKind::InputBegin:
            current_run_idx_ = record.run_idx;
            current_input_id_ = record.input_id;
            break;
        case EventKind::InputEnd:
            current_input_id_.clear();
            break;
        case EventKind::PhaseStart:
            if (!record.phase.empty()) {
                phase_stack_.push_back(record.phase);
            }
            break;
        case EventKind::PhaseEnd:
            if (!phase_stack_.empty()) {
                if (record.phase.empty() || phase_stack_.back() == record.phase) {
                    phase_stack_.pop_back();
                } else {
                    auto it = std::find(phase_stack_.rbegin(), phase_stack_.rend(), record.phase);
                    if (it != phase_stack_.rend()) {
                        phase_stack_.erase(std::next(it).base());
                    }
                }
            }
            break;
        default:
            break;
    }

    if (record.run_idx < 0) record.run_idx = current_run_idx_;
    if (record.input_id.empty()) record.input_id = current_input_id_;
    if (record.phase.empty() && !phase_stack_.empty()) record.phase = phase_stack_.back();

    LiveEventCallback ev_cb = live_event_cb_;
    events_.push_back(record);
    if (ev_cb) {
        ev_cb(record);
    }
}

void LabSession::set_live_tick_callback(LiveTickCallback cb) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    live_tick_cb_ = std::move(cb);
}

void LabSession::set_live_event_callback(LiveEventCallback cb) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    live_event_cb_ = std::move(cb);
}

void LabSession::record_io(ToolExecutionRecord record) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    io_records_.push_back(std::move(record));
}

void LabSession::record_storage_checkpoint(const std::string& path, const std::string& label) {
    StorageCheckpointRecord cp;
    const uint64_t now = monotonic_now_ns();
    cp.ts_rel_ms = (start_ns_ > 0 && now >= start_ns_) ? ns_to_ms(now - start_ns_) : 0.0;
    cp.label = label;
    cp.footprint = metrics::measure_storage_footprint(path);
    std::lock_guard<std::mutex> lock(state_mutex_);
    storage_checkpoints_.push_back(std::move(cp));
}

void LabSession::attach_new_child_programs() {
    std::vector<metrics::TargetProcess> targets_copy;
    std::vector<pid_t> tracked;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        targets_copy = targets_;
        tracked = ever_attached_pids_;
    }
    for (const auto& t : targets_copy) {
        if (!t.include_children) continue;
        for (pid_t p : metrics::collect_process_tree(t.pid, tracked)) {
            if (p == t.pid || !inspected_child_pids_.insert(p).second) continue;
            std::string comm;
            pid_t ppid = 0;
            std::string parent_comm;
            pid_t grandparent = 0;
            if (!read_comm_and_ppid(p, comm, ppid)) continue;
            if (!read_comm_and_ppid(ppid, parent_comm, grandparent)) continue;
            // A fork that has not exec'd yet still carries the parent's comm: look again later.
            if (comm == parent_comm) {
                inspected_child_pids_.erase(p);
                continue;
            }
            const std::string port = port_from_cmdline(p);
            attach_process(p, comm + ":" + (port.empty() ? std::to_string(p) : port), true,
                           t.include_threads);
        }
    }
}

void LabSession::push_snapshot_now() {
    if (config_.split_child_programs) {
        attach_new_child_programs();
    }
    std::vector<metrics::TargetProcess> targets_copy;
    std::vector<pid_t> excluded_copy;
    int32_t run_idx = -1;
    std::string input_id;
    std::string active_phase = "idle";
    LiveTickCallback tick_cb;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        targets_copy = targets_;
        excluded_copy = ever_attached_pids_;
        run_idx = current_run_idx_;
        input_id = current_input_id_;
        tick_cb = live_tick_cb_;
        if (!phase_stack_.empty()) {
            active_phase = phase_stack_.back();
        } else if (!input_id.empty()) {
            active_phase = "input";
        }
    }

    TaggedRawSnapshot tagged;
    tagged.raw = metrics::capture_snapshot(device_, targets_copy, excluded_copy);
    tagged.run_idx = run_idx;
    tagged.input_id = std::move(input_id);
    tagged.active_phase = std::move(active_phase);

    if (tick_cb) {
        if (has_prev_live_raw_) {
            const auto& prev = prev_live_raw_;
            const auto& curr = tagged;
            const double ts_rel_ms = curr.raw.timestamp_ns >= start_ns_
                                         ? ns_to_ms(curr.raw.timestamp_ns - start_ns_)
                                         : 0.0;
            const auto cpu_sys_delta =
                metrics::compute_cpu_system_delta(prev.raw.cpu_system, curr.raw.cpu_system, device_);
            const auto disk_sys_delta =
                metrics::compute_disk_system_delta(prev.raw.disk_system, curr.raw.disk_system);
            const auto power_delta =
                metrics::compute_power_delta(prev.raw.power, curr.raw.power);

            TimeSeriesPoint sys_pt;
            sys_pt.timestamp_ns = curr.raw.timestamp_ns;
            sys_pt.ts_rel_ms = ts_rel_ms;
            sys_pt.run_idx = curr.run_idx;
            sys_pt.input_id = curr.input_id;
            sys_pt.active_phase = curr.active_phase;
            sys_pt.scope = "system";
            sys_pt.role = "system";
            sys_pt.cpu_total_pct = cpu_sys_delta.total_pct;
            sys_pt.cpu_norm_phys_pct = cpu_sys_delta.total_pct;
            sys_pt.cpu_norm_logic_pct = cpu_sys_delta.total_pct;
            sys_pt.active_threads = device_.cpu.logical_threads;
            sys_pt.cpu_avg_mhz = cpu_sys_delta.avg_freq_mhz;
            sys_pt.psi_cpu_some = cpu_sys_delta.psi_some_avg10;
            sys_pt.rss_kb = curr.raw.memory_system.used_kb;
            sys_pt.pss_kb = curr.raw.memory_system.used_kb;
            sys_pt.swap_kb = curr.raw.memory_system.swap_used_kb;
            sys_pt.ram_pct_device = curr.raw.memory_system.used_pct;
            sys_pt.psi_mem_some = curr.raw.memory_system.psi.some_avg10;
            fill_system_memory_fields(sys_pt, prev.raw.memory_system, curr.raw.memory_system);
            sys_pt.io_read_kbps = disk_sys_delta.read_kbps;
            sys_pt.io_write_kbps = disk_sys_delta.write_kbps;
            sys_pt.disk_util_pct = disk_sys_delta.max_device_util_pct;
            sys_pt.psi_io_some = disk_sys_delta.psi_some_avg10;
            if (!curr.raw.gpu.cards.empty()) {
                const auto& g0 = curr.raw.gpu.cards.front();
                sys_pt.gpu_busy_pct = g0.busy_pct;
                sys_pt.vram_used_kb = g0.vram_used_bytes / 1024ULL;
                sys_pt.gtt_used_kb = g0.gtt_used_bytes / 1024ULL;
                sys_pt.power_gpu_w = g0.power_watts;
            }
            sys_pt.power_rapl_w = power_delta.rapl_available ? power_delta.rapl_power_w : 0.0;
            sys_pt.energy_delta_j =
                power_delta.rapl_available ? power_delta.rapl_energy_j : power_delta.hwmon_energy_j;
            sys_pt.temp_c = power_delta.max_temp_celsius;

            std::vector<CoreTimeSeriesPoint> core_pts;
            if (config_.record_per_core) {
                core_pts.reserve(cpu_sys_delta.threads.size());
                for (const auto& tu : cpu_sys_delta.threads) {
                    CoreTimeSeriesPoint cp;
                    cp.ts_rel_ms = ts_rel_ms;
                    cp.run_idx = curr.run_idx;
                    cp.input_id = curr.input_id;
                    cp.active_phase = curr.active_phase;
                    cp.logical_cpu = tu.logical_cpu;
                    cp.physical_core = tu.physical_core;
                    cp.util_pct = tu.total_pct;
                    cp.user_pct = tu.user_pct;
                    cp.system_pct = tu.system_pct;
                    cp.iowait_pct = tu.iowait_pct;
                    cp.freq_mhz = tu.freq_mhz;
                    core_pts.push_back(std::move(cp));
                }
            }

            std::vector<TimeSeriesPoint> proc_pts;
            for (const auto& ps : curr.raw.processes) {
                if (!ps.cpu.valid && !ps.memory.valid) continue;
                TimeSeriesPoint pt;
                pt.timestamp_ns = curr.raw.timestamp_ns;
                pt.ts_rel_ms = ts_rel_ms;
                pt.run_idx = curr.run_idx;
                pt.input_id = curr.input_id;
                pt.active_phase = curr.active_phase;
                pt.scope = "process";
                pt.role = ps.role;
                pt.pid = ps.pid;
                auto pit = prev_live_proc_by_pid_.find(ps.pid);
                if (pit != prev_live_proc_by_pid_.end()) {
                    const auto cd =
                        metrics::compute_cpu_process_delta(pit->second.cpu, ps.cpu, device_);
                    pt.cpu_total_pct = cd.cpu_pct_single_thread;
                    pt.cpu_norm_phys_pct = cd.cpu_pct_physical_cores;
                    pt.cpu_norm_logic_pct = cd.cpu_pct_logical_threads;
                    pt.process_count = cd.process_count;
                    pt.active_threads = cd.thread_count;
                    pt.oversub_ratio = cd.oversubscription_ratio;

                    const auto dd = metrics::compute_disk_process_delta(pit->second.disk, ps.disk);
                    pt.io_rchar_kbps = dd.rchar_kbps;
                    pt.io_wchar_kbps = dd.wchar_kbps;
                    pt.io_read_kbps = dd.read_kbps;
                    pt.io_write_kbps = dd.write_kbps;
                    pt.io_rchar_delta_bytes = dd.rchar_delta_bytes;
                    pt.io_wchar_delta_bytes = dd.wchar_delta_bytes;
                    pt.io_read_delta_bytes = dd.read_delta_bytes;
                    pt.io_write_delta_bytes = dd.write_delta_bytes;
                    fill_process_fault_fields(pt, pit->second.memory, ps.memory);
                }
                pt.rss_kb = ps.memory.rss_kb;
                pt.pss_kb = ps.memory.pss_kb;
                pt.pss_anon_kb = ps.memory.pss_anon_kb;
                pt.pss_file_kb = ps.memory.pss_file_kb;
                pt.private_dirty_kb = ps.memory.private_dirty_kb;
                pt.swap_kb = ps.memory.swap_kb;
                pt.ram_pct_device = ps.memory.ram_pct_of_device;
                pt.temp_c = power_delta.max_temp_celsius;
                proc_pts.push_back(std::move(pt));
                prev_live_proc_by_pid_[ps.pid] = ps;
            }

            tick_cb(sys_pt, proc_pts, core_pts);
        } else {
            for (const auto& ps : tagged.raw.processes) {
                prev_live_proc_by_pid_[ps.pid] = ps;
            }
        }
        prev_live_raw_ = tagged;
        has_prev_live_raw_ = true;
    }

    if (ring_.full()) {
        ring_.drain_into(drained_snapshots_);
    }
    ring_.try_push(std::move(tagged));
}

void LabSession::sampling_loop() {
    maybe_pin_current_thread(config_.sampler_cpu_core);

    const uint64_t interval_ns =
        static_cast<uint64_t>(std::max<uint32_t>(5U, config_.sampling_interval_ms)) * 1'000'000ULL;
    uint64_t next_tick = schedule_clock_now_ns() + interval_ns;

    while (running_.load(std::memory_order_relaxed)) {
        sleep_until_monotonic_ns(next_tick);
        if (!running_.load(std::memory_order_relaxed)) break;
        push_snapshot_now();
        next_tick += interval_ns;
        const uint64_t now = schedule_clock_now_ns();
        if (next_tick + interval_ns < now) {
            next_tick = now + interval_ns;
        }
    }

    // Final boundary sample before exiting thread.
    push_snapshot_now();
}

SessionData LabSession::finalize() {
    stop();

    if (!finalized_) {
        ring_.drain_into(drained_snapshots_);
        finalized_ = true;
    }

    SessionData out;
    out.experiment_id = experiment_id_;
    out.started_at_utc = started_at_utc_;
    out.start_ns = start_ns_;
    out.end_ns = end_ns_;
    out.device = device_;
    out.config = config_;
    out.dropped_samples = ring_.dropped_count();

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        out.events = events_;
        out.io_records = io_records_;
        out.storage_checkpoints = storage_checkpoints_;
    }

    if (drained_snapshots_.size() < 2) {
        return out;
    }

    out.timeseries.reserve(drained_snapshots_.size() * 2);

    std::map<pid_t, metrics::ProcessSnapshotRaw> prev_proc_by_pid;
    std::map<pid_t, metrics::DiskProcessSample> max_disk_by_pid;
    std::set<pid_t> alive_prev_pids;
    std::set<pid_t> credited_exited_pids;
    for (const auto& ps : drained_snapshots_.front().raw.processes) {
        prev_proc_by_pid[ps.pid] = ps;
        alive_prev_pids.insert(ps.pid);
        if (ps.disk.valid) {
            max_disk_by_pid[ps.pid] = ps.disk;
        }
    }

    // Track cumulative I/O of independently monitored children that have exited.
    // On Linux, reaping an exited child via waitpid() adds the child's /proc/<pid>/io
    // counters onto the parent's /proc/<ppid>/io, which would otherwise double-count
    // I/O already attributed to the child role while it was alive.
    struct ReapedIoCredit {
        uint64_t rchar = 0;
        uint64_t wchar = 0;
        uint64_t read = 0;
        uint64_t write = 0;
    };
    std::map<pid_t, ReapedIoCredit> pending_reap_credit;
    std::map<pid_t, pid_t> child_to_parent_copy;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        child_to_parent_copy = child_to_parent_;
    }

    const auto credit_child_exit = [&](pid_t child_pid) {
        if (!credited_exited_pids.insert(child_pid).second) return;
        auto pp_it = child_to_parent_copy.find(child_pid);
        auto disk_it = max_disk_by_pid.find(child_pid);
        if (pp_it != child_to_parent_copy.end() && disk_it != max_disk_by_pid.end()) {
            auto& credit = pending_reap_credit[pp_it->second];
            credit.rchar += disk_it->second.rchar_bytes;
            credit.wchar += disk_it->second.wchar_bytes;
            credit.read += disk_it->second.read_bytes;
            credit.write += disk_it->second.write_bytes;
        }
    };

    for (std::size_t i = 1; i < drained_snapshots_.size(); ++i) {
        const auto& prev = drained_snapshots_[i - 1];
        const auto& curr = drained_snapshots_[i];

        std::set<pid_t> alive_curr_pids;
        for (const auto& ps : curr.raw.processes) {
            if (ps.cpu.valid || ps.memory.valid) {
                alive_curr_pids.insert(ps.pid);
                if (ps.disk.valid) {
                    auto& md = max_disk_by_pid[ps.pid];
                    md.valid = true;
                    md.rchar_bytes = std::max(md.rchar_bytes, ps.disk.rchar_bytes);
                    md.wchar_bytes = std::max(md.wchar_bytes, ps.disk.wchar_bytes);
                    md.read_bytes = std::max(md.read_bytes, ps.disk.read_bytes);
                    md.write_bytes = std::max(md.write_bytes, ps.disk.write_bytes);
                } else if (max_disk_by_pid.contains(ps.pid)) {
                    // Zombie/exiting child whose /proc/<pid>/io is already gone.
                    credit_child_exit(ps.pid);
                }
            }
        }
        for (pid_t old_pid : alive_prev_pids) {
            if (!alive_curr_pids.contains(old_pid)) {
                credit_child_exit(old_pid);
            }
        }
        alive_prev_pids = std::move(alive_curr_pids);

        const double ts_rel_ms =
            curr.raw.timestamp_ns >= start_ns_ ? ns_to_ms(curr.raw.timestamp_ns - start_ns_) : 0.0;

        const auto cpu_sys_delta =
            metrics::compute_cpu_system_delta(prev.raw.cpu_system, curr.raw.cpu_system, device_);
        const auto disk_sys_delta =
            metrics::compute_disk_system_delta(prev.raw.disk_system, curr.raw.disk_system);
        const auto power_delta =
            metrics::compute_power_delta(prev.raw.power, curr.raw.power);

        // System-scope point
        TimeSeriesPoint sys_pt;
        sys_pt.timestamp_ns = curr.raw.timestamp_ns;
        sys_pt.ts_rel_ms = ts_rel_ms;
        sys_pt.run_idx = curr.run_idx;
        sys_pt.input_id = curr.input_id;
        sys_pt.active_phase = curr.active_phase;
        sys_pt.scope = "system";
        sys_pt.role = "system";
        sys_pt.pid = 0;

        sys_pt.cpu_total_pct = cpu_sys_delta.total_pct;
        sys_pt.cpu_norm_phys_pct = cpu_sys_delta.total_pct;
        sys_pt.cpu_norm_logic_pct = cpu_sys_delta.total_pct;
        sys_pt.active_threads = device_.cpu.logical_threads;
        sys_pt.cpu_avg_mhz = cpu_sys_delta.avg_freq_mhz;
        sys_pt.psi_cpu_some = cpu_sys_delta.psi_some_avg10;

        sys_pt.rss_kb = curr.raw.memory_system.used_kb;
        sys_pt.pss_kb = curr.raw.memory_system.used_kb;
        sys_pt.swap_kb = curr.raw.memory_system.swap_used_kb;
        sys_pt.ram_pct_device = curr.raw.memory_system.used_pct;
        sys_pt.psi_mem_some = curr.raw.memory_system.psi.some_avg10;
        fill_system_memory_fields(sys_pt, prev.raw.memory_system, curr.raw.memory_system);

        sys_pt.io_read_kbps = disk_sys_delta.read_kbps;
        sys_pt.io_write_kbps = disk_sys_delta.write_kbps;
        sys_pt.disk_util_pct = disk_sys_delta.max_device_util_pct;
        sys_pt.psi_io_some = disk_sys_delta.psi_some_avg10;

        if (!curr.raw.gpu.cards.empty()) {
            const auto& g0 = curr.raw.gpu.cards.front();
            sys_pt.gpu_busy_pct = g0.busy_pct;
            sys_pt.vram_used_kb = g0.vram_used_bytes / 1024ULL;
            sys_pt.gtt_used_kb = g0.gtt_used_bytes / 1024ULL;
            sys_pt.power_gpu_w = g0.power_watts;
        }
        sys_pt.power_rapl_w = power_delta.rapl_available ? power_delta.rapl_power_w : 0.0;
        if (power_delta.rapl_available) {
            sys_pt.energy_delta_j = power_delta.rapl_energy_j;
        } else if (power_delta.hwmon_available) {
            sys_pt.energy_delta_j = power_delta.hwmon_energy_j;
        }
        sys_pt.temp_c = power_delta.max_temp_celsius;

        out.timeseries.push_back(std::move(sys_pt));

        // Per-core / per-logical-thread timeline
        if (config_.record_per_core) {
            for (const auto& tu : cpu_sys_delta.threads) {
                CoreTimeSeriesPoint cp;
                cp.ts_rel_ms = ts_rel_ms;
                cp.run_idx = curr.run_idx;
                cp.input_id = curr.input_id;
                cp.active_phase = curr.active_phase;
                cp.logical_cpu = tu.logical_cpu;
                cp.physical_core = tu.physical_core;
                cp.util_pct = tu.total_pct;
                cp.user_pct = tu.user_pct;
                cp.system_pct = tu.system_pct;
                cp.iowait_pct = tu.iowait_pct;
                cp.freq_mhz = tu.freq_mhz;
                out.core_timeseries.push_back(std::move(cp));
            }
        }

        // Process-scope points
        for (const auto& ps : curr.raw.processes) {
            if (!ps.cpu.valid && !ps.memory.valid) continue;

            TimeSeriesPoint pt;
            pt.timestamp_ns = curr.raw.timestamp_ns;
            pt.ts_rel_ms = ts_rel_ms;
            pt.run_idx = curr.run_idx;
            pt.input_id = curr.input_id;
            pt.active_phase = curr.active_phase;
            pt.scope = "process";
            pt.role = ps.role;
            pt.pid = ps.pid;

            auto prev_it = prev_proc_by_pid.find(ps.pid);
            if (prev_it != prev_proc_by_pid.end()) {
                const auto cpu_d =
                    metrics::compute_cpu_process_delta(prev_it->second.cpu, ps.cpu, device_);
                pt.cpu_total_pct = cpu_d.cpu_pct_single_thread;
                pt.cpu_norm_phys_pct = cpu_d.cpu_pct_physical_cores;
                pt.cpu_norm_logic_pct = cpu_d.cpu_pct_logical_threads;
                pt.process_count = cpu_d.process_count;
                pt.active_threads = cpu_d.thread_count;
                pt.oversub_ratio = cpu_d.oversubscription_ratio;

                auto disk_d =
                    metrics::compute_disk_process_delta(prev_it->second.disk, ps.disk);
                // Deduct I/O inherited from independently tracked children reaped by this parent.
                if (auto cr_it = pending_reap_credit.find(ps.pid); cr_it != pending_reap_credit.end()) {
                    auto& cr = cr_it->second;
                    const auto deduct = [](uint64_t& delta, uint64_t& credit) {
                        const uint64_t sub = std::min(delta, credit);
                        delta -= sub;
                        credit -= sub;
                    };
                    deduct(disk_d.rchar_delta_bytes, cr.rchar);
                    deduct(disk_d.wchar_delta_bytes, cr.wchar);
                    deduct(disk_d.read_delta_bytes, cr.read);
                    deduct(disk_d.write_delta_bytes, cr.write);
                    if (disk_d.duration_s > 0.0) {
                        disk_d.rchar_kbps = (static_cast<double>(disk_d.rchar_delta_bytes) / 1024.0) / disk_d.duration_s;
                        disk_d.wchar_kbps = (static_cast<double>(disk_d.wchar_delta_bytes) / 1024.0) / disk_d.duration_s;
                        disk_d.read_kbps = (static_cast<double>(disk_d.read_delta_bytes) / 1024.0) / disk_d.duration_s;
                        disk_d.write_kbps = (static_cast<double>(disk_d.write_delta_bytes) / 1024.0) / disk_d.duration_s;
                    }
                    if (cr.rchar == 0 && cr.wchar == 0 && cr.read == 0 && cr.write == 0) {
                        pending_reap_credit.erase(cr_it);
                    }
                }
                pt.io_rchar_kbps = disk_d.rchar_kbps;
                pt.io_wchar_kbps = disk_d.wchar_kbps;
                pt.io_read_kbps = disk_d.read_kbps;
                pt.io_write_kbps = disk_d.write_kbps;
                pt.io_rchar_delta_bytes = disk_d.rchar_delta_bytes;
                pt.io_wchar_delta_bytes = disk_d.wchar_delta_bytes;
                pt.io_read_delta_bytes = disk_d.read_delta_bytes;
                pt.io_write_delta_bytes = disk_d.write_delta_bytes;
                fill_process_fault_fields(pt, prev_it->second.memory, ps.memory);
            } else {
                pt.process_count = ps.cpu.process_count;
                pt.active_threads = ps.cpu.thread_count;
                if (device_.cpu.physical_cores > 0) {
                    pt.oversub_ratio = static_cast<double>(ps.cpu.running_threads) /
                                       static_cast<double>(device_.cpu.physical_cores);
                }
            }

            pt.cpu_avg_mhz = cpu_sys_delta.avg_freq_mhz;
            pt.rss_kb = ps.memory.rss_kb;
            pt.pss_kb = ps.memory.pss_kb;
            pt.pss_anon_kb = ps.memory.pss_anon_kb;
            pt.pss_file_kb = ps.memory.pss_file_kb;
            pt.private_dirty_kb = ps.memory.private_dirty_kb;
            pt.swap_kb = ps.memory.swap_kb;
            pt.ram_pct_device = ps.memory.ram_pct_of_device;
            pt.temp_c = power_delta.max_temp_celsius;

            out.timeseries.push_back(std::move(pt));
            prev_proc_by_pid[ps.pid] = ps;
        }
    }

    return out;
}

}  // namespace mm
