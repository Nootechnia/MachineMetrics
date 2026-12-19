#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "machinemetrics/core/session.hpp"

namespace mm {

struct DistributionStats {
    std::size_t count = 0;
    double mean = 0.0;
    double stddev = 0.0;
    double min = 0.0;
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double max = 0.0;
    double ci95_low = 0.0;
    double ci95_high = 0.0;
};

struct PhaseMetricsSummary {
    std::string phase;
    std::size_t sample_count = 0;
    double duration_ms = 0.0;
    double cpu_sys_mean_pct = 0.0;
    double cpu_sys_peak_pct = 0.0;
    double cpu_proc_mean_single_pct = 0.0;
    double cpu_proc_peak_single_pct = 0.0;
    double cpu_proc_mean_phys_pct = 0.0;
    double cpu_proc_peak_phys_pct = 0.0;
    double oversub_peak_ratio = 0.0;
    double pss_peak_mb = 0.0;
    double rss_peak_mb = 0.0;
    double pss_anon_peak_mb = 0.0;
    double pss_file_peak_mb = 0.0;
    uint64_t disk_rchar_bytes = 0;
    uint64_t disk_wchar_bytes = 0;
    uint64_t disk_read_bytes = 0;
    uint64_t disk_write_bytes = 0;
    /// Major page faults of the tracked processes during the phase.
    uint64_t major_faults = 0;
    double power_avg_w = 0.0;
    double power_peak_w = 0.0;
    double energy_gross_j = 0.0;
    double energy_net_j = 0.0;
    double temp_peak_c = 0.0;
};

struct RoleMetricsSummary {
    std::string role;
    std::size_t sample_count = 0;
    double cpu_mean_single_pct = 0.0;
    double cpu_peak_single_pct = 0.0;
    double cpu_mean_phys_pct = 0.0;
    uint32_t max_threads = 0;
    double oversub_peak_ratio = 0.0;
    double pss_peak_mb = 0.0;
    double rss_peak_mb = 0.0;
    double pss_anon_peak_mb = 0.0;
    double pss_file_peak_mb = 0.0;
    uint64_t disk_rchar_bytes = 0;
    uint64_t disk_wchar_bytes = 0;
    uint64_t disk_read_bytes = 0;
    uint64_t disk_write_bytes = 0;
    uint64_t major_faults = 0;
};

struct IsolationBreakdown {
    double l0_baseline_cpu_pct = 0.0;
    double l0_baseline_power_w = 0.0;
    double l0_baseline_power_std_w = 0.0;
    double l0_baseline_ram_used_mb = 0.0;

    double l2_engine_static_pss_mb = 0.0;
    double l3_model_weights_file_mb = 0.0;
    double l3_model_kv_anon_mb = 0.0;
    double l4_engine_overhead_mean_ms = 0.0;
    double l5_model_dynamic_energy_net_j = 0.0;
    double total_energy_gross_j = 0.0;
    double total_energy_net_j = 0.0;
    double j_per_output_token = 0.0;
    double tokens_per_sec = 0.0;
    double tokens_per_sec_per_watt = 0.0;
    double edp_j_s = 0.0;
};

struct ResourceBudget {
    std::string name;
    /// Target phase (empty = across entire session).
    std::string phase;
    std::optional<double> max_pss_mb;
    std::optional<double> max_e2e_ms;
    std::optional<double> max_ttft_ms;
    std::optional<double> max_cpu_norm_phys_pct;
    std::optional<double> max_oversub_ratio;
    std::optional<uint64_t> max_disk_write_bytes;
    std::optional<double> max_energy_net_j;
};

struct AssertionResult {
    std::string budget_name;
    std::string metric_name;
    double threshold = 0.0;
    double observed = 0.0;
    bool passed = true;
};

struct AnalysisReport {
    SessionData session;
    double total_duration_ms = 0.0;
    IsolationBreakdown isolation;
    std::map<std::string, PhaseMetricsSummary> phases;
    std::map<std::string, RoleMetricsSummary> roles;
    DistributionStats e2e_latency_ms;
    DistributionStats ttft_latency_ms;
    DistributionStats tpot_latency_ms;
    DistributionStats engine_overhead_ms;
    std::vector<AssertionResult> assertions;
    bool all_assertions_passed = true;
};

/// Computes statistical summaries for a vector of numeric observations.
DistributionStats compute_distribution(std::vector<double> values);

/// Computes isolation layers (L0..L5), per-phase consumption, latency stats, and evaluates budgets.
AnalysisReport analyze_session(SessionData session,
                               const std::vector<ResourceBudget>& budgets = {});

}  // namespace mm
