#include <cmath>
#include <filesystem>
#include <fstream>
#include <unistd.h>

#include "machinemetrics/machinemetrics.hpp"
#include "test_framework.hpp"

MM_TEST(comparator_loads_reports_computes_deltas_and_exports_tables) {
    const std::string base = "/tmp/mm_cmp_test_" + std::to_string(::getpid());
    const std::string dir_a = base + "/run_a";
    const std::string dir_b = base + "/run_b";
    const std::string dir_out = base + "/cmp";

    std::filesystem::create_directories(dir_a);
    std::filesystem::create_directories(dir_b);

    {
        std::ofstream out(dir_a + "/isolation_report.json");
        out << R"({
  "experiment_id": "engine_a",
  "total_duration_ms": 1000.0,
  "isolation": {
    "l4_engine_overhead_mean_ms": 20.0,
    "total_energy_gross_j": 30.0,
    "total_energy_net_j": 15.0,
    "j_per_output_token": 0.50,
    "tokens_per_sec": 25.0,
    "edp_j_s": 15.0
  },
  "latency_ms": {
    "e2e": { "mean": 200.0, "p50": 195.0, "p95": 240.0 },
    "ttft": { "mean": 40.0 },
    "tpot": { "mean": 10.0 }
  },
  "phases": {
    "baseline": { "pss_peak_mb": 10.0, "pss_anon_peak_mb": 5.0, "pss_file_peak_mb": 5.0, "cpu_proc_mean_phys_pct": 0.5, "disk_read_bytes": 0, "disk_write_bytes": 0 },
    "decode": { "pss_peak_mb": 1000.0, "pss_anon_peak_mb": 400.0, "pss_file_peak_mb": 600.0, "cpu_proc_mean_phys_pct": 80.0, "disk_read_bytes": 102400, "disk_write_bytes": 4096 }
  }
})";
    }

    {
        std::ofstream out(dir_b + "/isolation_report.json");
        out << R"({
  "experiment_id": "engine_b",
  "total_duration_ms": 800.0,
  "isolation": {
    "l4_engine_overhead_mean_ms": 10.0,
    "total_energy_gross_j": 25.0,
    "total_energy_net_j": 12.0,
    "j_per_output_token": 0.40,
    "tokens_per_sec": 30.0,
    "edp_j_s": 9.6
  },
  "latency_ms": {
    "e2e": { "mean": 150.0, "p50": 148.0, "p95": 180.0 },
    "ttft": { "mean": 30.0 },
    "tpot": { "mean": 8.0 }
  },
  "phases": {
    "decode": { "pss_peak_mb": 800.0, "pss_anon_peak_mb": 200.0, "pss_file_peak_mb": 600.0, "cpu_proc_mean_phys_pct": 70.0, "disk_read_bytes": 0, "disk_write_bytes": 2048 }
  }
})";
    }

    mm::RunSummaryMetrics ma, mb;
    MM_CHECK(mm::load_run_summary(dir_a, "EngineA", ma));
    MM_CHECK(mm::load_run_summary(dir_b, "EngineB", mb));
    MM_CHECK(std::abs(ma.e2e_mean_ms - 200.0) < 1e-6);
    MM_CHECK(std::abs(mb.pss_anon_peak_mb - 200.0) < 1e-6);

    const auto cmp = mm::compare_runs(ma, mb);
    MM_CHECK(!cmp.rows.empty());
    MM_CHECK(std::abs(cmp.rows[0].delta_abs - (-50.0)) < 1e-6);
    MM_CHECK(std::abs(cmp.rows[0].delta_pct - (-25.0)) < 1e-6);

    MM_CHECK(mm::export_comparison(cmp, dir_out));
    MM_CHECK(std::filesystem::exists(dir_out + "/comparison.json"));
    MM_CHECK(std::filesystem::exists(dir_out + "/comparison.md"));
    MM_CHECK(std::filesystem::exists(dir_out + "/comparison_table.tex"));

    std::filesystem::remove_all(base);
}

MM_TEST(comparator_weights_phase_cpu_by_duration) {
    const std::string base = "/tmp/mm_cmp_w_" + std::to_string(::getpid());
    const std::string dir_a = base + "/run_a";
    std::filesystem::create_directories(dir_a);
    {
        std::ofstream out(dir_a + "/isolation_report.json");
        out << R"({
  "experiment_id": "weighted",
  "total_duration_ms": 10000.0,
  "isolation": {},
  "latency_ms": {},
  "phases": {
    "short_idle": { "duration_ms": 100.0, "cpu_proc_mean_phys_pct": 1.0, "pss_peak_mb": 100.0 },
    "long_decode": { "duration_ms": 9900.0, "cpu_proc_mean_phys_pct": 100.0, "pss_peak_mb": 200.0 }
  }
})";
    }
    mm::RunSummaryMetrics ma;
    MM_CHECK(mm::load_run_summary(dir_a, "Weighted", ma));
    // Weighted average: (1*100 + 100*9900) / 10000 = 99.01 (NOT unweighted 50.5!)
    MM_CHECK(std::abs(ma.cpu_proc_mean_phys_pct - 99.01) < 1e-3);
    std::filesystem::remove_all(base);
}
