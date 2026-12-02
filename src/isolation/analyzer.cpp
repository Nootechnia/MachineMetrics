#include "machinemetrics/isolation/analyzer.hpp"

#include <algorithm>
#include <cmath>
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

    // 1. Compute L0 baseline from points tagged "baseline".
    double base_cpu_sum = 0.0;
    double base_pow_sum = 0.0;
    double base_ram_sum = 0.0;
    std::size_t base_count = 0;

    for (const auto& pt : session.timeseries) {
        if (pt.scope == "system" && pt.active_phase == "baseline") {
            base_cpu_sum += pt.cpu_total_pct;
            base_pow_sum += effective_power_w(pt);
            base_ram_sum += static_cast<double>(pt.rss_kb) / 1024.0;
            ++base_count;
        }
    }

    if (base_count > 0) {
        report.isolation.l0_baseline_cpu_pct = base_cpu_sum / static_cast<double>(base_count);
        report.isolation.l0_baseline_power_w = base_pow_sum / static_cast<double>(base_count);
        report.isolation.l0_baseline_ram_used_mb = base_ram_sum / static_cast<double>(base_count);
    }

    // 2. Aggregate per-phase metrics across system & process scopes.
    struct PhaseAccum {
        double first_ts_ms = -1.0;
        double last_ts_ms = -1.0;
        std::size_t sys_n = 0;
        std::size_t proc_n = 0;
        double sys_cpu_sum = 0.0;
        double sys_cpu_peak = 0.0;
        double proc_cpu_single_sum = 0.0;
        double proc_cpu_single_peak = 0.0;
        double proc_cpu_phys_sum = 0.0;
        double oversub_peak = 0.0;
        double pss_peak_mb = 0.0;
        double rss_peak_mb = 0.0;
        double pss_anon_peak_mb = 0.0;
        double pss_file_peak_mb = 0.0;
        uint64_t disk_rchar = 0;
        uint64_t disk_wchar = 0;
        uint64_t disk_read = 0;
        uint64_t disk_write = 0;
        double power_sum = 0.0;
        double power_peak = 0.0;
        double energy_gross_j = 0.0;
        double energy_net_j = 0.0;
        double temp_peak = 0.0;
        double prev_sys_ts_ms = -1.0;
    };

    std::map<std::string, PhaseAccum> accums;
    double global_pss_peak_mb = 0.0;
    double global_cpu_phys_peak = 0.0;
    double global_oversub_peak = 0.0;
    uint64_t global_disk_write_bytes = 0;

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

            if (a.prev_sys_ts_ms >= 0.0 && pt.ts_rel_ms > a.prev_sys_ts_ms) {
                const double dt_s = (pt.ts_rel_ms - a.prev_sys_ts_ms) / 1000.0;
                const double net_w = std::max(0.0, pw - report.isolation.l0_baseline_power_w);
                a.energy_net_j += net_w * dt_s;
            }
            a.prev_sys_ts_ms = pt.ts_rel_ms;
        } else if (pt.scope == "process") {
            ++a.proc_n;
            a.proc_cpu_single_sum += pt.cpu_total_pct;
            a.proc_cpu_single_peak = std::max(a.proc_cpu_single_peak, pt.cpu_total_pct);
            a.proc_cpu_phys_sum += pt.cpu_norm_phys_pct;
            a.oversub_peak = std::max(a.oversub_peak, pt.oversub_ratio);

            const double pss_mb = static_cast<double>(pt.pss_kb) / 1024.0;
            const double rss_mb = static_cast<double>(pt.rss_kb) / 1024.0;
            const double anon_mb = static_cast<double>(pt.pss_anon_kb) / 1024.0;
            const double file_mb = static_cast<double>(pt.pss_file_kb) / 1024.0;

            a.pss_peak_mb = std::max(a.pss_peak_mb, pss_mb);
            a.rss_peak_mb = std::max(a.rss_peak_mb, rss_mb);
            a.pss_anon_peak_mb = std::max(a.pss_anon_peak_mb, anon_mb);
            a.pss_file_peak_mb = std::max(a.pss_file_peak_mb, file_mb);

            a.disk_rchar += pt.io_rchar_delta_bytes;
            a.disk_wchar += pt.io_wchar_delta_bytes;
            a.disk_read += pt.io_read_delta_bytes;
            a.disk_write += pt.io_write_delta_bytes;

            global_pss_peak_mb = std::max(global_pss_peak_mb, pss_mb);
            global_cpu_phys_peak = std::max(global_cpu_phys_peak, pt.cpu_norm_phys_pct);
            global_oversub_peak = std::max(global_oversub_peak, pt.oversub_ratio);
            global_disk_write_bytes += pt.io_write_delta_bytes;
        }
    }

    for (const auto& [phase, a] : accums) {
        PhaseMetricsSummary s;
        s.phase = phase;
        s.sample_count = std::max(a.sys_n, a.proc_n);
        s.duration_ms = a.first_ts_ms >= 0.0 ? std::max(0.0, a.last_ts_ms - a.first_ts_ms) : 0.0;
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
        s.energy_gross_j = a.energy_gross_j;
        s.energy_net_j = a.energy_net_j;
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
        if (report.isolation.total_energy_net_j > 0.0) {
            report.isolation.j_per_output_token =
                report.isolation.total_energy_net_j / static_cast<double>(total_output_tokens);
        }
        if (total_decode_s > 0.0) {
            report.isolation.tokens_per_sec =
                static_cast<double>(total_output_tokens) / total_decode_s;
            const double avg_net_power_w =
                report.isolation.total_energy_net_j / total_decode_s;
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
            if (it != report.phases.end()) phase_ptr = &it->second;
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
                phase_ptr ? phase_ptr->cpu_proc_mean_phys_pct : global_cpu_phys_peak;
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
