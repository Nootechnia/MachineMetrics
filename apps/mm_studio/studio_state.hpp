#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

#include "machinemetrics/machinemetrics.hpp"

namespace mm::studio {

enum class CodeLanguage {
    Python = 0,
    NodeJs = 1,
    Cpp20 = 2,
    Shell = 3
};

inline const char* language_label(CodeLanguage lang) noexcept {
    switch (lang) {
        case CodeLanguage::Python: return "Python 3";
        case CodeLanguage::NodeJs: return "Node.js (ESM)";
        case CodeLanguage::Cpp20: return "C++20 (Native)";
        case CodeLanguage::Shell: return "Bash / Shell";
    }
    return "Python 3";
}

enum class RunMode {
    LiveMonitor = 0,
    CleanLab = 1
};

struct InputRow {
    std::string id;
    std::string payload;
};

struct LivePlotSeries {
    std::vector<double> ts_s;
    std::vector<double> sys_cpu_pct;
    std::vector<double> proc_cpu_phys_pct;
    std::vector<double> proc_pss_mb;
    std::vector<double> proc_anon_mb;
    std::vector<double> proc_file_mb;
    std::vector<double> disk_read_kbps;
    std::vector<double> disk_write_kbps;
    std::vector<double> power_w;
    std::vector<double> temp_c;
    std::vector<double> latest_core_util_pct;
    std::vector<double> latest_core_freq_mhz;
    std::vector<EventRecord> events;

    void clear() {
        ts_s.clear();
        sys_cpu_pct.clear();
        proc_cpu_phys_pct.clear();
        proc_pss_mb.clear();
        proc_anon_mb.clear();
        proc_file_mb.clear();
        disk_read_kbps.clear();
        disk_write_kbps.clear();
        power_w.clear();
        temp_c.clear();
        latest_core_util_pct.clear();
        latest_core_freq_mhz.clear();
        events.clear();
    }
};

struct StudioConfig {
    std::string experiment_id = "studio_lab_run";
    std::string output_dir = "/tmp/machinemetrics_studio_out";
    bool auto_export = true;
    RunMode mode = RunMode::LiveMonitor;
    CodeLanguage language = CodeLanguage::Python;
    int sampling_interval_ms = 25;
    int baseline_ms = 400;
    int attached_pid = 0;
    std::string attached_role = "inference_server";
    double budget_max_pss_mb = 4096.0;
    double budget_max_e2e_ms = 10000.0;
    bool enable_budgets = true;
};

struct SharedStudioState {
    DeviceProfile device;
    StudioConfig config;
    std::vector<InputRow> inputs;
    std::string code_buffer;

    std::atomic<bool> running{false};
    std::atomic<bool> clean_mode_active{false};
    std::atomic<bool> cancel_requested{false};

    std::mutex data_mutex;
    LivePlotSeries live_series;
    std::string status_banner = "Ready";
    std::string console_log;
    std::optional<AnalysisReport> last_report;
    std::string last_export_dir;

    // Storage footprint inspector
    std::string footprint_path = ".";
    std::optional<metrics::StorageFootprint> last_footprint;

    // A/B Visual Comparator state
    std::string compare_dir_a;
    std::string compare_dir_b;
    std::string compare_label_a = "Run A";
    std::string compare_label_b = "Run B";
    std::string compare_out_dir = "/tmp/machinemetrics_compare";
    std::optional<ComparisonReport> last_comparison;
    std::string compare_status;
};

}  // namespace mm::studio
