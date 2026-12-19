#include "machinemetrics/isolation/analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

#include "machinemetrics/core/clock.hpp"

namespace mm {
namespace {

double percentile_sorted(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    if (sorted.size() == 1) return sorted.front();
    const double idx = p * static_cast<double>(sorted.size() - 1);
    const auto lo = static_cast<std::size_t>(std::floor(idx));
    const auto hi = static_cast<std::size_t>(std::ceil(idx));
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

double effective_power_w(const TimeSeriesPoint& pt) noexcept {
    if (pt.power_rapl_w > 0.0) return pt.power_rapl_w;
    if (pt.power_gpu_w > 0.0) return pt.power_gpu_w;
    return 0.0;
}

}  // namespace

DistributionStats compute_distribution(std::vector<double> values) {
    DistributionStats stats;
    if (values.empty()) return stats;

    std::sort(values.begin(), values.end());
    stats.count = values.size();
    stats.min = values.front();
    stats.max = values.back();
    stats.p50 = percentile_sorted(values, 0.50);
    stats.p95 = percentile_sorted(values, 0.95);
    stats.p99 = percentile_sorted(values, 0.99);

    const double sum = std::accumulate(values.begin(), values.end(), 0.0);
    stats.mean = sum / static_cast<double>(values.size());

    if (values.size() > 1) {
        double sq_diff = 0.0;
        for (double v : values) {
            const double d = v - stats.mean;
            sq_diff += d * d;
        }
        stats.stddev = std::sqrt(sq_diff / static_cast<double>(values.size() - 1));
        const double se = stats.stddev / std::sqrt(static_cast<double>(values.size()));
        const double margin = 1.96 * se;
        stats.ci95_low = stats.mean - margin;
        stats.ci95_high = stats.mean + margin;
    } else {
        stats.ci95_low = stats.mean;
        stats.ci95_high = stats.mean;
    }

    return stats;
}

AnalysisReport analyze_session(SessionData session,
                               const std::vector<ResourceBudget>& budgets) {
    AnalysisReport report;
    if (session.end_ns > session.start_ns) {
        report.total_duration_ms = ns_to_ms(session.end_ns - session.start_ns);
    }

    // 1. Compute L0 baseline from system points tagged "baseline".
    double base_cpu_sum = 0.0;
    double base_ram_sum = 0.0;
    std::vector<double> base_power_samples;

    for (const auto& pt : session.timeseries) {
        if (pt.scope == "system" && pt.active_phase == "baseline") {
            base_cpu_sum += pt.cpu_total_pct;
            base_power_samples.push_back(effective_power_w(pt));
            base_ram_sum += static_cast<double>(pt.rss_kb) / 1024.0;
        }
    }

    if (!base_power_samples.empty()) {
        const auto n = static_cast<double>(base_power_samples.size());
        const auto p_stats = compute_distribution(base_power_samples);
        report.isolation.l0_baseline_cpu_pct = base_cpu_sum / n;
        report.isolation.l0_baseline_power_w = p_stats.mean;
        report.isolation.l0_baseline_power_std_w = p_stats.stddev;
        report.isolation.l0_baseline_ram_used_mb = base_ram_sum / n;
    }

    // 2. Group simultaneous process points by (timestamp_ns, phase) so multi-process workloads
    //    accurately sum concurrent RAM (PSS/RSS/Anon/File), CPU, and active threads at each tick.
    struct TickProcessSum {
        std::string phase;
        double ts_rel_ms = 0.0;
        double cpu_single_pct = 0.0;
        double cpu_phys_pct = 0.0;
        double oversub_ratio = 0.0;
        double pss_mb = 0.0;
        double rss_mb = 0.0;
        double pss_anon_mb = 0.0;
        double pss_file_mb = 0.0;
        uint64_t disk_rchar = 0;
        uint64_t disk_wchar = 0;
        uint64_t disk_read = 0;
        uint64_t disk_write = 0;
        uint64_t major_faults = 0;
        double temp_c = 0.0;
    };
    std::map<uint64_t, TickProcessSum> tick_proc_sums;

    struct RoleAccum {
        std::size_t n = 0;
        double cpu_single_sum = 0.0;
        double cpu_single_peak = 0.0;
        double cpu_phys_sum = 0.0;
        uint32_t max_threads = 0;
        double oversub_peak = 0.0;
        double pss_peak_mb = 0.0;
        double rss_peak_mb = 0.0;
        double pss_anon_peak_mb = 0.0;
        double pss_file_peak_mb = 0.0;
        uint64_t disk_rchar = 0;
        uint64_t disk_wchar = 0;
        uint64_t disk_read = 0;
        uint64_t disk_write = 0;
        uint64_t major_faults = 0;
    };
    std::map<std::string, RoleAccum> role_accums;

    struct PhaseAccum {
        double first_ts_ms = -1.0;
        double last_ts_ms = -1.0;
        double active_duration_ms = 0.0;
        std::size_t sys_n = 0;
        std::size_t proc_n = 0;
        double sys_cpu_sum = 0.0;
        double sys_cpu_peak = 0.0;
        double proc_cpu_single_sum = 0.0;
        double proc_cpu_single_peak = 0.0;
        double proc_cpu_phys_sum = 0.0;
        double proc_cpu_phys_peak = 0.0;
        double oversub_peak = 0.0;
        double pss_peak_mb = 0.0;
        double rss_peak_mb = 0.0;
        double pss_anon_peak_mb = 0.0;
        double pss_file_peak_mb = 0.0;
        uint64_t disk_rchar = 0;
        uint64_t disk_wchar = 0;
        uint64_t disk_read = 0;
        uint64_t disk_write = 0;
        uint64_t major_faults = 0;
        double power_sum = 0.0;
        double power_peak = 0.0;
        double energy_gross_j = 0.0;
        double energy_net_j = 0.0;
        double temp_peak = 0.0;
    };
    std::map<std::string, PhaseAccum> accums;
    double global_prev_sys_ts_ms = -1.0;

    for (const auto& pt : session.timeseries) {
        const std::string phase = pt.active_phase.empty() ? "untagged" : pt.active_phase;
        auto& a = accums[phase];
        if (a.first_ts_ms < 0.0) a.first_ts_ms = pt.ts_rel_ms;
        a.last_ts_ms = std::max(a.last_ts_ms, pt.ts_rel_ms);
        a.temp_peak = std::max(a.temp_peak, pt.temp_c);

        if (pt.scope == "system") {
            ++a.sys_n;
            a.sys_cpu_sum += pt.cpu_total_pct;
            a.sys_cpu_peak = std::max(a.sys_cpu_peak, pt.cpu_total_pct);
            const double pw = effective_power_w(pt);
            a.power_sum += pw;
            a.power_peak = std::max(a.power_peak, pw);
            a.energy_gross_j += pt.energy_delta_j;

            if (global_prev_sys_ts_ms >= 0.0 && pt.ts_rel_ms > global_prev_sys_ts_ms) {
                const double dt_ms = pt.ts_rel_ms - global_prev_sys_ts_ms;
                a.active_duration_ms += dt_ms;
            }
            global_prev_sys_ts_ms = pt.ts_rel_ms;
        } else if (pt.scope == "process") {
            const double pss_mb = static_cast<double>(pt.pss_kb) / 1024.0;
            const double rss_mb = static_cast<double>(pt.rss_kb) / 1024.0;
            const double anon_mb = static_cast<double>(pt.pss_anon_kb) / 1024.0;
            const double file_mb = static_cast<double>(pt.pss_file_kb) / 1024.0;

            auto& t = tick_proc_sums[pt.timestamp_ns];
            t.phase = phase;
            t.ts_rel_ms = pt.ts_rel_ms;
            t.cpu_single_pct += pt.cpu_total_pct;
            t.cpu_phys_pct += pt.cpu_norm_phys_pct;
            t.oversub_ratio += pt.oversub_ratio;
            t.pss_mb += pss_mb;
            t.rss_mb += rss_mb;
            t.pss_anon_mb += anon_mb;
            t.pss_file_mb += file_mb;
            t.disk_rchar += pt.io_rchar_delta_bytes;
            t.disk_wchar += pt.io_wchar_delta_bytes;
            t.disk_read += pt.io_read_delta_bytes;
            t.disk_write += pt.io_write_delta_bytes;
            t.major_faults += pt.major_faults_delta;
            t.temp_c = std::max(t.temp_c, pt.temp_c);

            const std::string role_key = pt.role.empty() ? ("pid_" + std::to_string(pt.pid)) : pt.role;
            auto& ra = role_accums[role_key];
            ++ra.n;
            ra.cpu_single_sum += pt.cpu_total_pct;
            ra.cpu_single_peak = std::max(ra.cpu_single_peak, pt.cpu_total_pct);
            ra.cpu_phys_sum += pt.cpu_norm_phys_pct;
            ra.max_threads = std::max(ra.max_threads, pt.active_threads);
            ra.oversub_peak = std::max(ra.oversub_peak, pt.oversub_ratio);
            ra.pss_peak_mb = std::max(ra.pss_peak_mb, pss_mb);
            ra.rss_peak_mb = std::max(ra.rss_peak_mb, rss_mb);
            ra.pss_anon_peak_mb = std::max(ra.pss_anon_peak_mb, anon_mb);
            ra.pss_file_peak_mb = std::max(ra.pss_file_peak_mb, file_mb);
            ra.disk_rchar += pt.io_rchar_delta_bytes;
            ra.disk_wchar += pt.io_wchar_delta_bytes;
            ra.disk_read += pt.io_read_delta_bytes;
            ra.disk_write += pt.io_write_delta_bytes;
            ra.major_faults += pt.major_faults_delta;
        }
    }

    double global_pss_peak_mb = 0.0;
    double global_cpu_phys_peak = 0.0;
    double global_oversub_peak = 0.0;
    uint64_t global_disk_write_bytes = 0;

    for (const auto& [ts_ns, t] : tick_proc_sums) {
        (void)ts_ns;
        auto& a = accums[t.phase];
        ++a.proc_n;
        a.proc_cpu_single_sum += t.cpu_single_pct;
        a.proc_cpu_single_peak = std::max(a.proc_cpu_single_peak, t.cpu_single_pct);
        a.proc_cpu_phys_sum += t.cpu_phys_pct;
        a.proc_cpu_phys_peak = std::max(a.proc_cpu_phys_peak, t.cpu_phys_pct);
        a.oversub_peak = std::max(a.oversub_peak, t.oversub_ratio);
        a.pss_peak_mb = std::max(a.pss_peak_mb, t.pss_mb);
        a.rss_peak_mb = std::max(a.rss_peak_mb, t.rss_mb);
        a.pss_anon_peak_mb = std::max(a.pss_anon_peak_mb, t.pss_anon_mb);
        a.pss_file_peak_mb = std::max(a.pss_file_peak_mb, t.pss_file_mb);
        a.disk_rchar += t.disk_rchar;
        a.disk_wchar += t.disk_wchar;
        a.disk_read += t.disk_read;
        a.disk_write += t.disk_write;
        a.major_faults += t.major_faults;

        global_pss_peak_mb = std::max(global_pss_peak_mb, t.pss_mb);
        global_cpu_phys_peak = std::max(global_cpu_phys_peak, t.cpu_phys_pct);
        global_oversub_peak = std::max(global_oversub_peak, t.oversub_ratio);
        global_disk_write_bytes += t.disk_write;
    }

    for (const auto& [role_name, ra] : role_accums) {
        RoleMetricsSummary rs;
        rs.role = role_name;
        rs.sample_count = ra.n;
        if (ra.n > 0) {
            rs.cpu_mean_single_pct = ra.cpu_single_sum / static_cast<double>(ra.n);
            rs.cpu_mean_phys_pct = ra.cpu_phys_sum / static_cast<double>(ra.n);
        }
        rs.cpu_peak_single_pct = ra.cpu_single_peak;
        rs.max_threads = ra.max_threads;
        rs.oversub_peak_ratio = ra.oversub_peak;
        rs.pss_peak_mb = ra.pss_peak_mb;
        rs.rss_peak_mb = ra.rss_peak_mb;
        rs.pss_anon_peak_mb = ra.pss_anon_peak_mb;
        rs.pss_file_peak_mb = ra.pss_file_peak_mb;
        rs.disk_rchar_bytes = ra.disk_rchar;
        rs.disk_wchar_bytes = ra.disk_wchar;
        rs.disk_read_bytes = ra.disk_read;
        rs.disk_write_bytes = ra.disk_write;
        rs.major_faults = ra.major_faults;
        report.roles.emplace(role_name, std::move(rs));
    }

    for (const auto& [phase, a] : accums) {
        PhaseMetricsSummary s;
        s.phase = phase;
        s.sample_count = std::max(a.sys_n, a.proc_n);
        if (a.sys_n > 0 && a.active_duration_ms > 0.0) {
            s.duration_ms = a.active_duration_ms;
        } else {
            s.duration_ms = a.first_ts_ms >= 0.0 ? std::max(0.0, a.last_ts_ms - a.first_ts_ms) : 0.0;
        }
        if (a.sys_n > 0) {
            s.cpu_sys_mean_pct = a.sys_cpu_sum / static_cast<double>(a.sys_n);
            s.cpu_sys_peak_pct = a.sys_cpu_peak;
            s.power_avg_w = a.power_sum / static_cast<double>(a.sys_n);
            s.power_peak_w = a.power_peak;
        }
        if (a.proc_n > 0) {
            s.cpu_proc_mean_single_pct = a.proc_cpu_single_sum / static_cast<double>(a.proc_n);
            s.cpu_proc_peak_single_pct = a.proc_cpu_single_peak;
            s.cpu_proc_mean_phys_pct = a.proc_cpu_phys_sum / static_cast<double>(a.proc_n);
            s.cpu_proc_peak_phys_pct = a.proc_cpu_phys_peak;
        }
        s.oversub_peak_ratio = a.oversub_peak;
        s.pss_peak_mb = a.pss_peak_mb;
        s.rss_peak_mb = a.rss_peak_mb;
        s.pss_anon_peak_mb = a.pss_anon_peak_mb;
        s.pss_file_peak_mb = a.pss_file_peak_mb;
        s.disk_rchar_bytes = a.disk_rchar;
        s.disk_wchar_bytes = a.disk_wchar;
        s.disk_read_bytes = a.disk_read;
        s.disk_write_bytes = a.disk_write;
        s.major_faults = a.major_faults;
        s.energy_gross_j = a.energy_gross_j;
        // Phase-level subtraction avoids per-tick rectification bias on noisy hwmon sensors.
        if (phase == "baseline") {
            s.energy_net_j = 0.0;
        } else {
            const double baseline_j = report.isolation.l0_baseline_power_w * (s.duration_ms / 1000.0);
            s.energy_net_j = std::max(0.0, s.energy_gross_j - baseline_j);
        }
        s.temp_peak_c = a.temp_peak;

        if (phase != "baseline") {
            report.isolation.total_energy_gross_j += s.energy_gross_j;
            report.isolation.total_energy_net_j += s.energy_net_j;
        }
        if (phase == "engine_init" || phase == "engine_ready") {
            report.isolation.l2_engine_static_pss_mb =
                std::max(report.isolation.l2_engine_static_pss_mb, s.pss_peak_mb);
        }
        if (phase == "model_load") {
            report.isolation.l3_model_weights_file_mb =
                std::max(report.isolation.l3_model_weights_file_mb, s.pss_file_peak_mb);
            report.isolation.l3_model_kv_anon_mb =
                std::max(report.isolation.l3_model_kv_anon_mb, s.pss_anon_peak_mb);
        }
        if (phase == "prefill" || phase == "decode" || phase == "inference" || phase == "input") {
            report.isolation.l5_model_dynamic_energy_net_j += s.energy_net_j;
        }

        report.phases.emplace(phase, std::move(s));
    }

    // 3. Aggregate measured I/O execution records (excluding warmup runs).
    std::vector<double> e2e_vals;
    std::vector<double> ttft_vals;
    std::vector<double> tpot_vals;
    std::vector<double> overhead_vals;
    uint64_t total_output_tokens = 0;
    double total_decode_s = 0.0;

    for (const auto& io : session.io_records) {
        if (io.is_warmup) continue;
        e2e_vals.push_back(io.e2e_ms);
        if (io.ttft_ms > 0.0) ttft_vals.push_back(io.ttft_ms);
        if (io.tpot_ms > 0.0) tpot_vals.push_back(io.tpot_ms);
        if (io.engine_timings.provided) {
            overhead_vals.push_back(io.engine_overhead_ms);
            total_output_tokens += io.engine_timings.output_tokens;
            total_decode_s += io.engine_timings.decode_ms / 1000.0;
        }
    }

    report.e2e_latency_ms = compute_distribution(std::move(e2e_vals));
    report.ttft_latency_ms = compute_distribution(std::move(ttft_vals));
    report.tpot_latency_ms = compute_distribution(std::move(tpot_vals));
    report.engine_overhead_ms = compute_distribution(std::move(overhead_vals));
    report.isolation.l4_engine_overhead_mean_ms = report.engine_overhead_ms.mean;

    if (total_output_tokens > 0) {
        // Use dynamic inference energy (L5) so cold model_load does not distort per-token energy.
        const double token_energy_j =
            report.isolation.l5_model_dynamic_energy_net_j > 0.0
                ? report.isolation.l5_model_dynamic_energy_net_j
                : report.isolation.total_energy_net_j;
        if (token_energy_j > 0.0) {
            report.isolation.j_per_output_token =
                token_energy_j / static_cast<double>(total_output_tokens);
        }
        if (total_decode_s > 0.0) {
            report.isolation.tokens_per_sec =
                static_cast<double>(total_output_tokens) / total_decode_s;
            const double avg_net_power_w = token_energy_j / total_decode_s;
            if (avg_net_power_w > 0.0) {
                report.isolation.tokens_per_sec_per_watt =
                    report.isolation.tokens_per_sec / avg_net_power_w;
            }
        }
    }
    report.isolation.edp_j_s =
        report.isolation.total_energy_net_j * (report.total_duration_ms / 1000.0);

    // 4. Evaluate resource budget assertions.
    const auto check_le = [&](const std::string& bname, const std::string& metric,
                              double threshold, double observed) {
        AssertionResult ar;
        ar.budget_name = bname;
        ar.metric_name = metric;
        ar.threshold = threshold;
        ar.observed = observed;
        ar.passed = observed <= threshold;
        if (!ar.passed) report.all_assertions_passed = false;
        report.assertions.push_back(std::move(ar));
    };

    for (const auto& b : budgets) {
        const PhaseMetricsSummary* phase_ptr = nullptr;
        if (!b.phase.empty()) {
            auto it = report.phases.find(b.phase);
            if (it != report.phases.end()) {
                phase_ptr = &it->second;
            } else {
                AssertionResult ar;
                ar.budget_name = b.name;
                ar.metric_name = "phase_missing:" + b.phase;
                ar.threshold = 1.0;
                ar.observed = 0.0;
                ar.passed = false;
                report.all_assertions_passed = false;
                report.assertions.push_back(std::move(ar));
                continue;
            }
        }
        if (b.max_pss_mb.has_value()) {
            const double obs = phase_ptr ? phase_ptr->pss_peak_mb : global_pss_peak_mb;
            check_le(b.name, "max_pss_mb", *b.max_pss_mb, obs);
        }
        if (b.max_e2e_ms.has_value()) {
            check_le(b.name, "max_e2e_ms", *b.max_e2e_ms, report.e2e_latency_ms.max);
        }
        if (b.max_ttft_ms.has_value()) {
            check_le(b.name, "max_ttft_ms", *b.max_ttft_ms, report.ttft_latency_ms.max);
        }
        if (b.max_cpu_norm_phys_pct.has_value()) {
            const double obs =
                phase_ptr ? phase_ptr->cpu_proc_peak_phys_pct : global_cpu_phys_peak;
            check_le(b.name, "max_cpu_norm_phys_pct", *b.max_cpu_norm_phys_pct, obs);
        }
        if (b.max_oversub_ratio.has_value()) {
            const double obs = phase_ptr ? phase_ptr->oversub_peak_ratio : global_oversub_peak;
            check_le(b.name, "max_oversub_ratio", *b.max_oversub_ratio, obs);
        }
        if (b.max_disk_write_bytes.has_value()) {
            const uint64_t obs = phase_ptr ? phase_ptr->disk_write_bytes : global_disk_write_bytes;
            check_le(b.name, "max_disk_write_bytes",
                     static_cast<double>(*b.max_disk_write_bytes), static_cast<double>(obs));
        }
        if (b.max_energy_net_j.has_value()) {
            const double obs =
                phase_ptr ? phase_ptr->energy_net_j : report.isolation.total_energy_net_j;
            check_le(b.name, "max_energy_net_j", *b.max_energy_net_j, obs);
        }
    }

    report.session = std::move(session);
    return report;
}

}  // namespace mm
