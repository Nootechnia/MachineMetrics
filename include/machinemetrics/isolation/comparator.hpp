#pragma once

#include <string>
#include <vector>

namespace mm {

struct RunSummaryMetrics {
    std::string label;
    std::string source_dir;
    std::string experiment_id;
    double total_duration_ms = 0.0;
    double e2e_mean_ms = 0.0;
    double e2e_p50_ms = 0.0;
    double e2e_p95_ms = 0.0;
    double ttft_mean_ms = 0.0;
    double tpot_mean_ms = 0.0;
    double engine_overhead_mean_ms = 0.0;
    double pss_peak_mb = 0.0;
    double pss_anon_peak_mb = 0.0;
    double pss_file_peak_mb = 0.0;
    double cpu_proc_mean_phys_pct = 0.0;
    double disk_read_kb = 0.0;
    double disk_write_kb = 0.0;
    double energy_gross_j = 0.0;
    double energy_net_j = 0.0;
    double j_per_output_token = 0.0;
    double tokens_per_sec = 0.0;
    double edp_j_s = 0.0;
};

struct MetricComparisonRow {
    std::string metric;
    std::string unit;
    double value_a = 0.0;
    double value_b = 0.0;
    double delta_abs = 0.0;
    double delta_pct = 0.0;
};

struct ComparisonReport {
    RunSummaryMetrics run_a;
    RunSummaryMetrics run_b;
    std::vector<MetricComparisonRow> rows;
};

/// Loads summary metrics from an exported experiment directory (reads isolation_report.json).
bool load_run_summary(const std::string& run_dir,
                      const std::string& label,
                      RunSummaryMetrics& out);

/// Computes differential A/B comparison deltas between two runs (e.g. engine A vs engine B,
/// or model A vs model B) to isolate engine vs model resource impact.
ComparisonReport compare_runs(const RunSummaryMetrics& run_a, const RunSummaryMetrics& run_b);

/// Exports comparison.json, comparison.md, and comparison_table.tex to output_dir.
bool export_comparison(const ComparisonReport& report, const std::string& output_dir);

/// Formats a concise plain-text comparison table for terminal display.
std::string format_comparison_text(const ComparisonReport& report);

}  // namespace mm
