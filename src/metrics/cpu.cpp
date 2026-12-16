#include "machinemetrics/metrics/cpu.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <unistd.h>

#include "machinemetrics/core/clock.hpp"

namespace mm::metrics {
namespace {

namespace fs = std::filesystem;

bool read_u64_single(const std::string& path, uint64_t& out) {
    std::ifstream in(path);
    if (!in.is_open()) return false;
    uint64_t val = 0;
    if (!(in >> val)) return false;
    out = val;
    return true;
}

struct ParsedStatLine {
    bool ok = false;
    std::string comm;
    char state = '?';
    uint64_t minflt = 0;
    uint64_t majflt = 0;
    uint64_t utime = 0;
    uint64_t stime = 0;
    uint32_t num_threads = 1;
    int32_t processor = -1;
};

ParsedStatLine parse_proc_stat_file(const std::string& path) {
    ParsedStatLine res;
    std::ifstream in(path);
    if (!in.is_open()) return res;
    std::string content;
    std::getline(in, content);
    const auto lparen = content.find('(');
    const auto rparen = content.rfind(')');
    if (lparen == std::string::npos || rparen == std::string::npos || rparen <= lparen) {
        return res;
    }
    res.comm = content.substr(lparen + 1, rparen - lparen - 1);
    std::istringstream iss(content.substr(rparen + 2));

    // Fields after ')': 3=state, 4=ppid, 5=pgrp, 6=session, 7=tty_nr, 8=tpgid,
    // 9=flags, 10=minflt, 11=cminflt, 12=majflt, 13=cmajflt, 14=utime, 15=stime,
    // 16=cutime, 17=cstime, 18=priority, 19=nice, 20=num_threads, ... 39=processor
    char state = '?';
    if (!(iss >> state)) return res;
    res.state = state;

    std::string tok;
    // Field index in proc(5) starting at 4.
    for (int field = 4; field <= 39; ++field) {
        if (!(iss >> tok)) break;
        try {
            if (field == 10) res.minflt = std::stoull(tok);
            else if (field == 12) res.majflt = std::stoull(tok);
            else if (field == 14) res.utime = std::stoull(tok);
            else if (field == 15) res.stime = std::stoull(tok);
            else if (field == 20) res.num_threads = static_cast<uint32_t>(std::stoul(tok));
            else if (field == 39) res.processor = std::stoi(tok);
        } catch (...) {
            // Keep default value on malformed field.
        }
    }
    res.ok = true;
    return res;
}

/// Counts tasks of `pid` in state R reading only the state field of each task stat file.
uint32_t count_running_tasks(pid_t pid) {
    uint32_t running = 0;
    std::error_code ec;
    const fs::path task_dir = fs::path("/proc") / std::to_string(pid) / "task";
    for (const auto& entry : fs::directory_iterator(task_dir, ec)) {
        std::ifstream in(entry.path() / "stat");
        std::string content;
        if (!std::getline(in, content)) continue;
        const auto rparen = content.rfind(')');
        if (rparen != std::string::npos && rparen + 2 < content.size() &&
            content[rparen + 2] == 'R') {
            ++running;
        }
    }
    return running;
}

void read_ctxt_switches(pid_t pid, uint64_t& vol, uint64_t& nonvol) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/status");
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("voluntary_ctxt_switches:", 0) == 0) {
            std::istringstream iss(line.substr(24));
            uint64_t v = 0;
            if (iss >> v) vol += v;
        } else if (line.rfind("nonvoluntary_ctxt_switches:", 0) == 0) {
            std::istringstream iss(line.substr(27));
            uint64_t v = 0;
            if (iss >> v) nonvol += v;
        }
    }
}

double clk_tck() noexcept {
    static const double tck = []() {
        const long v = ::sysconf(_SC_CLK_TCK);
        return v > 0 ? static_cast<double>(v) : 100.0;
    }();
    return tck;
}

}  // namespace

std::vector<pid_t> collect_process_tree(pid_t root_pid) {
    return collect_process_tree(root_pid, {});
}

std::vector<pid_t> collect_process_tree(pid_t root_pid, const std::vector<pid_t>& excluded_roots) {
    std::vector<pid_t> result;
    if (root_pid <= 0) return result;

    std::set<pid_t> excluded(excluded_roots.begin(), excluded_roots.end());
    excluded.erase(root_pid);  // Never exclude the target's own root PID.

    std::set<pid_t> visited;
    std::queue<pid_t> pending;
    visited.insert(root_pid);
    pending.push(root_pid);

    std::error_code ec;
    while (!pending.empty()) {
        const pid_t pid = pending.front();
        pending.pop();

        const fs::path proc_dir = fs::path("/proc") / std::to_string(pid);
        if (!fs::exists(proc_dir, ec)) continue;
        result.push_back(pid);

        const fs::path task_dir = proc_dir / "task";
        if (!fs::exists(task_dir, ec)) continue;

        for (const auto& task_entry : fs::directory_iterator(task_dir, ec)) {
            std::ifstream children_in(task_entry.path() / "children");
            if (!children_in.is_open()) continue;
            pid_t child = 0;
            while (children_in >> child) {
                if (child > 0 && !excluded.contains(child) && visited.insert(child).second) {
                    pending.push(child);
                }
            }
        }
    }
    return result;
}

PsiSample read_psi_resource(const std::string& resource_name) {
    PsiSample psi;
    std::ifstream in("/proc/pressure/" + resource_name);
    if (!in.is_open()) return psi;

    std::string line;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        std::string kind;
        if (!(iss >> kind)) continue;
        std::string kv;
        while (iss >> kv) {
            const auto eq = kv.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = kv.substr(0, eq);
            const std::string v = kv.substr(eq + 1);
            try {
                if (kind == "some") {
                    psi.available = true;
                    if (k == "avg10") psi.some_avg10 = std::stod(v);
                    else if (k == "avg60") psi.some_avg60 = std::stod(v);
                    else if (k == "total") psi.some_total_us = std::stoull(v);
                } else if (kind == "full") {
                    psi.available = true;
                    if (k == "avg10") psi.full_avg10 = std::stod(v);
                    else if (k == "total") psi.full_total_us = std::stoull(v);
                }
            } catch (...) {
            }
        }
    }
    return psi;
}

CpuSystemSample sample_cpu_system(const DeviceProfile& profile) {
    CpuSystemSample sample;
    sample.timestamp_ns = monotonic_now_ns();

    std::ifstream stat_in("/proc/stat");
    std::string line;
    while (std::getline(stat_in, line)) {
        if (line.rfind("cpu", 0) != 0) break;
        std::istringstream iss(line);
        std::string label;
        CpuTicks ticks;
        if (!(iss >> label >> ticks.user >> ticks.nice >> ticks.system >> ticks.idle)) {
            continue;
        }
        iss >> ticks.iowait >> ticks.irq >> ticks.softirq >> ticks.steal;

        if (label == "cpu") {
            sample.aggregate = ticks;
        } else if (label.size() > 3 && std::isdigit(static_cast<unsigned char>(label[3]))) {
            CpuThreadRawSample thread_sample;
            thread_sample.logical_cpu = static_cast<uint32_t>(std::stoul(label.substr(3)));
            auto it = profile.cpu.thread_to_core.find(thread_sample.logical_cpu);
            thread_sample.physical_core =
                it != profile.cpu.thread_to_core.end() ? it->second : thread_sample.logical_cpu;
            thread_sample.ticks = ticks;

            if (profile.sensors.cpufreq == SensorAvailability::Available) {
                uint64_t freq_khz = 0;
                const std::string freq_path =
                    "/sys/devices/system/cpu/cpu" + std::to_string(thread_sample.logical_cpu) +
                    "/cpufreq/scaling_cur_freq";
                if (read_u64_single(freq_path, freq_khz)) {
                    thread_sample.freq_mhz = static_cast<double>(freq_khz) / 1000.0;
                }
            }
            sample.logical_cpus.push_back(thread_sample);
        }
    }

    if (profile.sensors.proc_psi == SensorAvailability::Available) {
        sample.psi = read_psi_resource("cpu");
    }
    return sample;
}

CpuSystemDelta compute_cpu_system_delta(const CpuSystemSample& prev,
                                        const CpuSystemSample& curr,
                                        const DeviceProfile& profile) {
    CpuSystemDelta delta;
    if (curr.timestamp_ns > prev.timestamp_ns) {
        delta.duration_s = ns_to_s(curr.timestamp_ns - prev.timestamp_ns);
    }
    delta.psi_some_avg10 = curr.psi.some_avg10;

    const auto pct = [](uint64_t part, uint64_t total) -> double {
        return total > 0 ? (100.0 * static_cast<double>(part) / static_cast<double>(total)) : 0.0;
    };

    const uint64_t agg_total =
        curr.aggregate.total() >= prev.aggregate.total()
            ? (curr.aggregate.total() - prev.aggregate.total())
            : 0ULL;
    const uint64_t agg_active =
        curr.aggregate.active() >= prev.aggregate.active()
            ? (curr.aggregate.active() - prev.aggregate.active())
            : 0ULL;
    const uint64_t agg_user =
        (curr.aggregate.user + curr.aggregate.nice) >= (prev.aggregate.user + prev.aggregate.nice)
            ? ((curr.aggregate.user + curr.aggregate.nice) -
               (prev.aggregate.user + prev.aggregate.nice))
            : 0ULL;
    const uint64_t agg_sys =
        (curr.aggregate.system + curr.aggregate.irq + curr.aggregate.softirq) >=
                (prev.aggregate.system + prev.aggregate.irq + prev.aggregate.softirq)
            ? ((curr.aggregate.system + curr.aggregate.irq + curr.aggregate.softirq) -
               (prev.aggregate.system + prev.aggregate.irq + prev.aggregate.softirq))
            : 0ULL;
    const uint64_t agg_iow =
        curr.aggregate.iowait >= prev.aggregate.iowait
            ? (curr.aggregate.iowait - prev.aggregate.iowait)
            : 0ULL;

    delta.total_pct = pct(agg_active, agg_total);
    delta.user_pct = pct(agg_user, agg_total);
    delta.system_pct = pct(agg_sys, agg_total);
    delta.iowait_pct = pct(agg_iow, agg_total);

    std::map<uint32_t, CpuThreadRawSample> prev_by_cpu;
    for (const auto& t : prev.logical_cpus) {
        prev_by_cpu.emplace(t.logical_cpu, t);
    }

    double freq_sum = 0.0;
    uint32_t freq_cnt = 0;

    struct CoreAccum {
        double sum_pct = 0.0;
        double max_pct = 0.0;
        double sum_freq = 0.0;
        uint32_t count = 0;
        uint32_t freq_count = 0;
    };
    std::map<uint32_t, CoreAccum> core_map;

    for (const auto& c : curr.logical_cpus) {
        auto it = prev_by_cpu.find(c.logical_cpu);
        if (it == prev_by_cpu.end()) continue;
        const auto& p = it->second;

        const uint64_t dtot = c.ticks.total() >= p.ticks.total()
                                  ? (c.ticks.total() - p.ticks.total())
                                  : 0ULL;
        const uint64_t dact = c.ticks.active() >= p.ticks.active()
                                  ? (c.ticks.active() - p.ticks.active())
                                  : 0ULL;
        const uint64_t dusr = (c.ticks.user + c.ticks.nice) >= (p.ticks.user + p.ticks.nice)
                                  ? ((c.ticks.user + c.ticks.nice) - (p.ticks.user + p.ticks.nice))
                                  : 0ULL;
        const uint64_t dsys = (c.ticks.system + c.ticks.irq + c.ticks.softirq) >=
                                      (p.ticks.system + p.ticks.irq + p.ticks.softirq)
                                  ? ((c.ticks.system + c.ticks.irq + c.ticks.softirq) -
                                     (p.ticks.system + p.ticks.irq + p.ticks.softirq))
                                  : 0ULL;
        const uint64_t diow = c.ticks.iowait >= p.ticks.iowait
                                  ? (c.ticks.iowait - p.ticks.iowait)
                                  : 0ULL;

        CpuThreadUtilization tu;
        tu.logical_cpu = c.logical_cpu;
        tu.physical_core = c.physical_core;
        tu.total_pct = pct(dact, dtot);
        tu.user_pct = pct(dusr, dtot);
        tu.system_pct = pct(dsys, dtot);
        tu.iowait_pct = pct(diow, dtot);
        tu.freq_mhz = c.freq_mhz;
        delta.threads.push_back(tu);

        if (c.freq_mhz > 0.0) {
            freq_sum += c.freq_mhz;
            ++freq_cnt;
        }

        auto& acc = core_map[c.physical_core];
        acc.sum_pct += tu.total_pct;
        acc.max_pct = std::max(acc.max_pct, tu.total_pct);
        ++acc.count;
        if (c.freq_mhz > 0.0) {
            acc.sum_freq += c.freq_mhz;
            ++acc.freq_count;
        }
    }

    if (freq_cnt > 0) {
        delta.avg_freq_mhz = freq_sum / static_cast<double>(freq_cnt);
    }

    for (const auto& [core_id, acc] : core_map) {
        CpuCoreUtilization cu;
        cu.physical_core = core_id;
        cu.avg_pct = acc.count > 0 ? (acc.sum_pct / static_cast<double>(acc.count)) : 0.0;
        cu.max_thread_pct = acc.max_pct;
        cu.avg_freq_mhz =
            acc.freq_count > 0 ? (acc.sum_freq / static_cast<double>(acc.freq_count)) : 0.0;
        delta.cores.push_back(cu);
    }

    (void)profile;
    return delta;
}

CpuProcessSample sample_cpu_process_pids(pid_t root_pid,
                                         const std::vector<pid_t>& pids,
                                         bool include_threads) {
    CpuProcessSample sample;
    sample.timestamp_ns = monotonic_now_ns();
    sample.root_pid = root_pid;

    std::error_code ec;
    for (pid_t p : pids) {
        const ParsedStatLine st = parse_proc_stat_file("/proc/" + std::to_string(p) + "/stat");
        if (!st.ok) continue;

        sample.valid = true;
        ++sample.process_count;
        sample.thread_count += st.num_threads;
        if (!include_threads) {
            sample.running_threads += count_running_tasks(p);
        }
        sample.utime_ticks += st.utime;
        sample.stime_ticks += st.stime;
        read_ctxt_switches(p, sample.voluntary_ctxt_switches, sample.nonvoluntary_ctxt_switches);

        if (include_threads) {
            const fs::path task_dir = fs::path("/proc") / std::to_string(p) / "task";
            if (!fs::exists(task_dir, ec)) continue;
            for (const auto& entry : fs::directory_iterator(task_dir, ec)) {
                const ParsedStatLine tst =
                    parse_proc_stat_file((entry.path() / "stat").string());
                if (!tst.ok) continue;
                ProcessThreadSample ts;
                try {
                    ts.tid = static_cast<pid_t>(std::stol(entry.path().filename().string()));
                } catch (...) {
                    continue;
                }
                ts.name = tst.comm;
                ts.state = tst.state;
                if (tst.state == 'R') ++sample.running_threads;
                ts.last_cpu = tst.processor;
                ts.utime_ticks = tst.utime;
                ts.stime_ticks = tst.stime;
                sample.threads.push_back(std::move(ts));
            }
        }
    }

    return sample;
}

CpuProcessSample sample_cpu_process(pid_t pid, bool include_children, bool include_threads) {
    const std::vector<pid_t> pids =
        include_children ? collect_process_tree(pid) : std::vector<pid_t>{pid};
    return sample_cpu_process_pids(pid, pids, include_threads);
}

CpuProcessDelta compute_cpu_process_delta(const CpuProcessSample& prev,
                                          const CpuProcessSample& curr,
                                          const DeviceProfile& profile) {
    CpuProcessDelta delta;
    delta.process_count = curr.process_count;
    delta.thread_count = curr.thread_count;
    delta.running_threads = curr.running_threads;
    if (profile.cpu.physical_cores > 0) {
        delta.oversubscription_ratio =
            static_cast<double>(curr.running_threads) /
            static_cast<double>(profile.cpu.physical_cores);
    }

    if (!prev.valid || !curr.valid || curr.timestamp_ns <= prev.timestamp_ns) {
        return delta;
    }

    delta.duration_s = ns_to_s(curr.timestamp_ns - prev.timestamp_ns);
    if (delta.duration_s <= 0.0) return delta;

    const uint64_t prev_ticks = prev.utime_ticks + prev.stime_ticks;
    const uint64_t curr_ticks = curr.utime_ticks + curr.stime_ticks;
    const uint64_t dticks = curr_ticks >= prev_ticks ? (curr_ticks - prev_ticks) : 0ULL;

    const double cpu_seconds = static_cast<double>(dticks) / clk_tck();
    delta.cpu_pct_single_thread = 100.0 * (cpu_seconds / delta.duration_s);

    const double phys = static_cast<double>(std::max(1U, profile.cpu.physical_cores));
    const double logi = static_cast<double>(std::max(1U, profile.cpu.logical_threads));
    delta.cpu_pct_physical_cores = delta.cpu_pct_single_thread / phys;
    delta.cpu_pct_logical_threads = delta.cpu_pct_single_thread / logi;

    if (curr.voluntary_ctxt_switches >= prev.voluntary_ctxt_switches) {
        delta.voluntary_ctxt_delta = curr.voluntary_ctxt_switches - prev.voluntary_ctxt_switches;
    }
    if (curr.nonvoluntary_ctxt_switches >= prev.nonvoluntary_ctxt_switches) {
        delta.nonvoluntary_ctxt_delta =
            curr.nonvoluntary_ctxt_switches - prev.nonvoluntary_ctxt_switches;
    }

    return delta;
}

}  // namespace mm::metrics
