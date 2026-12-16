#include "machinemetrics/exporters/exporters.hpp"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "machinemetrics/device/device_analyzer.hpp"
#include "machinemetrics/util/json_writer.hpp"

namespace mm::exporters {
namespace {

namespace fs = std::filesystem;

std::string latex_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input) {
        switch (c) {
            case '_': out += "\\_"; break;
            case '%': out += "\\%"; break;
            case '&': out += "\\&"; break;
            case '#': out += "\\#"; break;
            case '$': out += "\\$"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string dist_to_json(const DistributionStats& d) {
    using util::json_double;
    std::ostringstream oss;
    oss << "{ \"count\": " << d.count
        << ", \"mean\": " << json_double(d.mean, 4)
        << ", \"stddev\": " << json_double(d.stddev, 4)
        << ", \"min\": " << json_double(d.min, 4)
        << ", \"p50\": " << json_double(d.p50, 4)
        << ", \"p95\": " << json_double(d.p95, 4)
        << ", \"p99\": " << json_double(d.p99, 4)
        << ", \"max\": " << json_double(d.max, 4)
        << ", \"ci95_low\": " << json_double(d.ci95_low, 4)
        << ", \"ci95_high\": " << json_double(d.ci95_high, 4)
        << " }";
    return oss.str();
}

}  // namespace

bool export_device_profile_json(const DeviceProfile& profile, const std::string& file_path) {
    std::ofstream out(file_path);
    if (!out.is_open()) return false;
    out << to_json(profile) << "\n";
    return out.good();
}

bool export_events_jsonl(const SessionData& session, const std::string& file_path) {
    using util::json_double;
    using util::json_string;

    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    for (const auto& ev : session.events) {
        out << "{"
            << "\"ts_rel_ms\":" << json_double(ev.ts_rel_ms, 3) << ","
            << "\"kind\":" << json_string(to_string(ev.kind)) << ","
            << "\"layer\":" << json_string(to_string(ev.layer)) << ","
            << "\"run_idx\":" << ev.run_idx << ","
            << "\"input_id\":" << json_string(ev.input_id) << ","
            << "\"phase\":" << json_string(ev.phase) << ","
            << "\"role\":" << json_string(ev.role) << ","
            << "\"pid\":" << ev.pid << ","
            << "\"detail\":" << json_string(ev.detail)
            << "}\n";
    }
    return out.good();
}

bool export_timeseries_csv(const SessionData& session, const std::string& file_path) {
    using util::csv_escape;

    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    out << "ts_rel_ms,run_idx,input_id,active_phase,scope,role,pid,"
        << "cpu_total_pct,cpu_norm_phys_pct,cpu_norm_logic_pct,process_count,active_threads,"
        << "oversub_ratio,cpu_avg_mhz,psi_cpu_some,"
        << "rss_kb,pss_kb,pss_anon_kb,pss_file_kb,private_dirty_kb,swap_kb,ram_pct_device,psi_mem_some,"
        << "io_rchar_kbps,io_wchar_kbps,io_read_kbps,io_write_kbps,disk_util_pct,psi_io_some,"
        << "gpu_busy_pct,vram_used_kb,gtt_used_kb,power_gpu_w,power_rapl_w,energy_delta_j,temp_c,"
        << "major_faults_delta,minor_faults_delta,mem_available_kb,shmem_kb\n";

    out << std::fixed << std::setprecision(4);
    for (const auto& pt : session.timeseries) {
        out << pt.ts_rel_ms << ','
            << pt.run_idx << ','
            << csv_escape(pt.input_id) << ','
            << csv_escape(pt.active_phase) << ','
            << csv_escape(pt.scope) << ','
            << csv_escape(pt.role) << ','
            << pt.pid << ','
            << pt.cpu_total_pct << ','
            << pt.cpu_norm_phys_pct << ','
            << pt.cpu_norm_logic_pct << ','
            << pt.process_count << ','
            << pt.active_threads << ','
            << pt.oversub_ratio << ','
            << pt.cpu_avg_mhz << ','
            << pt.psi_cpu_some << ','
            << pt.rss_kb << ','
            << pt.pss_kb << ','
            << pt.pss_anon_kb << ','
            << pt.pss_file_kb << ','
            << pt.private_dirty_kb << ','
            << pt.swap_kb << ','
            << pt.ram_pct_device << ','
            << pt.psi_mem_some << ','
            << pt.io_rchar_kbps << ','
            << pt.io_wchar_kbps << ','
            << pt.io_read_kbps << ','
            << pt.io_write_kbps << ','
            << pt.disk_util_pct << ','
            << pt.psi_io_some << ','
            << pt.gpu_busy_pct << ','
            << pt.vram_used_kb << ','
            << pt.gtt_used_kb << ','
            << pt.power_gpu_w << ','
            << pt.power_rapl_w << ','
            << pt.energy_delta_j << ','
            << pt.temp_c << ','
            << pt.major_faults_delta << ','
            << pt.minor_faults_delta << ','
            << pt.mem_available_kb << ','
            << pt.shmem_kb << '\n';
    }
    return out.good();
}

bool export_core_timeseries_csv(const SessionData& session, const std::string& file_path) {
    using util::csv_escape;

    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    out << "ts_rel_ms,run_idx,input_id,active_phase,logical_cpu,physical_core,"
        << "util_pct,user_pct,system_pct,iowait_pct,freq_mhz\n";

    out << std::fixed << std::setprecision(4);
    for (const auto& cp : session.core_timeseries) {
        out << cp.ts_rel_ms << ','
            << cp.run_idx << ','
            << csv_escape(cp.input_id) << ','
            << csv_escape(cp.active_phase) << ','
            << cp.logical_cpu << ','
            << cp.physical_core << ','
            << cp.util_pct << ','
            << cp.user_pct << ','
            << cp.system_pct << ','
            << cp.iowait_pct << ','
            << cp.freq_mhz << '\n';
    }
    return out.good();
}

bool export_io_records_jsonl(const SessionData& session, const std::string& file_path) {
    using util::json_double;
    using util::json_string;

    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    for (const auto& r : session.io_records) {
        out << "{"
            << "\"tool\":" << json_string(r.tool_name) << ","
            << "\"run_idx\":" << r.run_idx << ","
            << "\"is_warmup\":" << (r.is_warmup ? "true" : "false") << ","
            << "\"input_id\":" << json_string(r.input_id) << ","
            << "\"input_summary\":" << json_string(r.input_summary) << ","
            << "\"output_text\":" << json_string(r.output_text) << ","
            << "\"status_ok\":" << (r.status_ok ? "true" : "false") << ","
            << "\"error\":" << json_string(r.error_message) << ","
            << "\"e2e_ms\":" << json_double(r.e2e_ms, 3) << ","
            << "\"ttft_ms\":" << json_double(r.ttft_ms, 3) << ","
            << "\"tpot_ms\":" << json_double(r.tpot_ms, 3) << ","
            << "\"engine_overhead_ms\":" << json_double(r.engine_overhead_ms, 3) << ","
            << "\"prompt_tokens\":" << r.engine_timings.prompt_tokens << ","
            << "\"output_tokens\":" << r.engine_timings.output_tokens
            << "}\n";
    }
    return out.good();
}

bool export_isolation_report_json(const AnalysisReport& report, const std::string& file_path) {
    using util::json_double;
    using util::json_string;

    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    const auto& iso = report.isolation;
    out << "{\n";
    out << "  \"experiment_id\": " << json_string(report.session.experiment_id) << ",\n";
    out << "  \"started_at_utc\": " << json_string(report.session.started_at_utc) << ",\n";
    out << "  \"total_duration_ms\": " << json_double(report.total_duration_ms, 3) << ",\n";
    out << "  \"dropped_samples\": " << report.session.dropped_samples << ",\n";
    out << "  \"all_assertions_passed\": " << (report.all_assertions_passed ? "true" : "false") << ",\n";
    out << "  \"isolation\": {\n";
    out << "    \"l0_baseline_cpu_pct\": " << json_double(iso.l0_baseline_cpu_pct, 3) << ",\n";
    out << "    \"l0_baseline_power_w\": " << json_double(iso.l0_baseline_power_w, 3) << ",\n";
    out << "    \"l0_baseline_power_std_w\": " << json_double(iso.l0_baseline_power_std_w, 3) << ",\n";
    out << "    \"l0_baseline_ram_used_mb\": " << json_double(iso.l0_baseline_ram_used_mb, 2) << ",\n";
    out << "    \"l2_engine_static_pss_mb\": " << json_double(iso.l2_engine_static_pss_mb, 2) << ",\n";
    out << "    \"l3_model_weights_file_mb\": " << json_double(iso.l3_model_weights_file_mb, 2) << ",\n";
    out << "    \"l3_model_kv_anon_mb\": " << json_double(iso.l3_model_kv_anon_mb, 2) << ",\n";
    out << "    \"l4_engine_overhead_mean_ms\": " << json_double(iso.l4_engine_overhead_mean_ms, 3) << ",\n";
    out << "    \"l5_model_dynamic_energy_net_j\": " << json_double(iso.l5_model_dynamic_energy_net_j, 4) << ",\n";
    out << "    \"total_energy_gross_j\": " << json_double(iso.total_energy_gross_j, 4) << ",\n";
    out << "    \"total_energy_net_j\": " << json_double(iso.total_energy_net_j, 4) << ",\n";
    out << "    \"j_per_output_token\": " << json_double(iso.j_per_output_token, 5) << ",\n";
    out << "    \"tokens_per_sec\": " << json_double(iso.tokens_per_sec, 3) << ",\n";
    out << "    \"tokens_per_sec_per_watt\": " << json_double(iso.tokens_per_sec_per_watt, 4) << ",\n";
    out << "    \"edp_j_s\": " << json_double(iso.edp_j_s, 4) << "\n";
    out << "  },\n";
    out << "  \"latency_ms\": {\n";
    out << "    \"e2e\": " << dist_to_json(report.e2e_latency_ms) << ",\n";
    out << "    \"ttft\": " << dist_to_json(report.ttft_latency_ms) << ",\n";
    out << "    \"tpot\": " << dist_to_json(report.tpot_latency_ms) << ",\n";
    out << "    \"engine_overhead\": " << dist_to_json(report.engine_overhead_ms) << "\n";
    out << "  },\n";
    out << "  \"phases\": {\n";
    bool first_phase = true;
    for (const auto& [name, ps] : report.phases) {
        if (!first_phase) out << ",\n";
        first_phase = false;
        out << "    " << json_string(name) << ": {"
            << "\"samples\":" << ps.sample_count << ","
            << "\"duration_ms\":" << json_double(ps.duration_ms, 3) << ","
            << "\"cpu_sys_mean_pct\":" << json_double(ps.cpu_sys_mean_pct, 3) << ","
            << "\"cpu_proc_mean_single_pct\":" << json_double(ps.cpu_proc_mean_single_pct, 3) << ","
            << "\"cpu_proc_mean_phys_pct\":" << json_double(ps.cpu_proc_mean_phys_pct, 3) << ","
            << "\"oversub_peak_ratio\":" << json_double(ps.oversub_peak_ratio, 3) << ","
            << "\"pss_peak_mb\":" << json_double(ps.pss_peak_mb, 2) << ","
            << "\"rss_peak_mb\":" << json_double(ps.rss_peak_mb, 2) << ","
            << "\"pss_anon_peak_mb\":" << json_double(ps.pss_anon_peak_mb, 2) << ","
            << "\"pss_file_peak_mb\":" << json_double(ps.pss_file_peak_mb, 2) << ","
            << "\"disk_rchar_bytes\":" << ps.disk_rchar_bytes << ","
            << "\"disk_wchar_bytes\":" << ps.disk_wchar_bytes << ","
            << "\"disk_read_bytes\":" << ps.disk_read_bytes << ","
            << "\"disk_write_bytes\":" << ps.disk_write_bytes << ","
            << "\"major_faults\":" << ps.major_faults << ","
            << "\"power_avg_w\":" << json_double(ps.power_avg_w, 3) << ","
            << "\"energy_gross_j\":" << json_double(ps.energy_gross_j, 4) << ","
            << "\"energy_net_j\":" << json_double(ps.energy_net_j, 4) << ","
            << "\"temp_peak_c\":" << json_double(ps.temp_peak_c, 2)
            << "}";
    }
    out << "\n  },\n";
    out << "  \"roles\": {\n";
    bool first_role = true;
    for (const auto& [rname, rs] : report.roles) {
        if (!first_role) out << ",\n";
        first_role = false;
        out << "    " << json_string(rname) << ": {"
            << "\"samples\":" << rs.sample_count << ","
            << "\"cpu_mean_single_pct\":" << json_double(rs.cpu_mean_single_pct, 3) << ","
            << "\"cpu_mean_phys_pct\":" << json_double(rs.cpu_mean_phys_pct, 3) << ","
            << "\"max_threads\":" << rs.max_threads << ","
            << "\"oversub_peak_ratio\":" << json_double(rs.oversub_peak_ratio, 3) << ","
            << "\"pss_peak_mb\":" << json_double(rs.pss_peak_mb, 2) << ","
            << "\"rss_peak_mb\":" << json_double(rs.rss_peak_mb, 2) << ","
            << "\"pss_anon_peak_mb\":" << json_double(rs.pss_anon_peak_mb, 2) << ","
            << "\"pss_file_peak_mb\":" << json_double(rs.pss_file_peak_mb, 2) << ","
            << "\"disk_rchar_bytes\":" << rs.disk_rchar_bytes << ","
            << "\"disk_wchar_bytes\":" << rs.disk_wchar_bytes << ","
            << "\"disk_read_bytes\":" << rs.disk_read_bytes << ","
            << "\"disk_write_bytes\":" << rs.disk_write_bytes << ","
            << "\"major_faults\":" << rs.major_faults
            << "}";
    }
    out << "\n  },\n";
    out << "  \"assertions\": [";
    for (std::size_t i = 0; i < report.assertions.size(); ++i) {
        if (i > 0) out << ", ";
        const auto& a = report.assertions[i];
        out << "{\"budget\":" << json_string(a.budget_name)
            << ",\"metric\":" << json_string(a.metric_name)
            << ",\"threshold\":" << json_double(a.threshold, 4)
            << ",\"observed\":" << json_double(a.observed, 4)
            << ",\"passed\":" << (a.passed ? "true" : "false") << "}";
    }
    out << "]\n";
    out << "}\n";
    return out.good();
}

bool export_latex_tables(const AnalysisReport& report, const std::string& file_path) {
    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    out << std::fixed << std::setprecision(2);
    out << "% Generated by MachineMetrics — requires \\usepackage{booktabs}\n\n";
    out << "\\begin{table}[htbp]\n";
    out << "\\centering\n";
    out << "\\caption{Per-phase resource consumption for "
        << latex_escape(report.session.experiment_id) << "}\n";
    out << "\\label{tab:mm_" << latex_escape(report.session.experiment_id) << "}\n";
    out << "\\begin{tabular}{lrrrrrrr}\n";
    out << "\\toprule\n";
    out << "Phase & Dur. (ms) & CPU (\\% core) & PSS (MiB) & Anon (MiB) & File (MiB) & Disk W (KiB) & Net E (J) \\\\\n";
    out << "\\midrule\n";

    for (const auto& [name, ps] : report.phases) {
        out << latex_escape(name) << " & "
            << ps.duration_ms << " & "
            << ps.cpu_proc_mean_phys_pct << " & "
            << ps.pss_peak_mb << " & "
            << ps.pss_anon_peak_mb << " & "
            << ps.pss_file_peak_mb << " & "
            << (static_cast<double>(ps.disk_write_bytes) / 1024.0) << " & "
            << ps.energy_net_j << " \\\\\n";
    }

    out << "\\bottomrule\n";
    out << "\\end{tabular}\n";
    out << "\\end{table}\n";
    return out.good();
}

bool export_markdown_report(const AnalysisReport& report, const std::string& file_path) {
    std::ofstream out(file_path);
    if (!out.is_open()) return false;

    const auto& dev = report.session.device;
    const auto& iso = report.isolation;

    out << std::fixed << std::setprecision(2);
    out << "# MachineMetrics Report: `" << report.session.experiment_id << "`\n\n";
    out << "- **Started (UTC):** " << report.session.started_at_utc << "\n";
    out << "- **Total duration:** " << report.total_duration_ms << " ms\n";
    out << "- **Sampling interval:** " << report.session.config.sampling_interval_ms << " ms\n";
    out << "- **Dropped samples:** " << report.session.dropped_samples << "\n";
    out << "- **Assertions:** " << (report.all_assertions_passed ? "PASSED" : "FAILED") << "\n\n";

    out << "## Host Device\n\n";
    out << "- **CPU:** " << dev.cpu.model_name << " (" << dev.cpu.physical_cores
        << " physical cores / " << dev.cpu.logical_threads << " logical threads, SMT "
        << dev.cpu.smt_factor << "x)\n";
    out << "- **RAM:** " << (static_cast<double>(dev.memory.total_bytes) / (1024.0 * 1024.0 * 1024.0))
        << " GiB total\n";
    out << "- **Kernel:** " << dev.os_name << " " << dev.kernel_release
        << " (" << dev.architecture << ")\n\n";

    out << "## Isolation Summary\n\n";
    out << "| Layer / Metric | Value |\n";
    out << "| :--- | ---: |\n";
    out << "| L0 Baseline CPU (%) | " << iso.l0_baseline_cpu_pct << " |\n";
    out << "| L0 Baseline Power (W) | " << iso.l0_baseline_power_w << " |\n";
    out << "| L2 Engine Static PSS (MiB) | " << iso.l2_engine_static_pss_mb << " |\n";
    out << "| L3 Model Weights File-backed (MiB) | " << iso.l3_model_weights_file_mb << " |\n";
    out << "| L3 Model KV/Heap Anon (MiB) | " << iso.l3_model_kv_anon_mb << " |\n";
    out << "| L4 Engine Overhead Mean (ms) | " << iso.l4_engine_overhead_mean_ms << " |\n";
    out << "| Total Gross Energy (J) | " << iso.total_energy_gross_j << " |\n";
    out << "| Total Net Energy (J) | " << iso.total_energy_net_j << " |\n\n";

    out << "## Per-Phase Resource Breakdown\n\n";
    out << "| Phase | Duration (ms) | Proc CPU (% phys) | Oversub | PSS Peak (MiB) | Anon (MiB) | File (MiB) | Major Faults | Disk R/W (KiB) | Net Energy (J) |\n";
    out << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (const auto& [name, ps] : report.phases) {
        out << "| `" << name << "` | "
            << ps.duration_ms << " | "
            << ps.cpu_proc_mean_phys_pct << " | "
            << ps.oversub_peak_ratio << "x | "
            << ps.pss_peak_mb << " | "
            << ps.pss_anon_peak_mb << " | "
            << ps.pss_file_peak_mb << " | "
            << ps.major_faults << " | "
            << (static_cast<double>(ps.disk_read_bytes) / 1024.0) << " / "
            << (static_cast<double>(ps.disk_write_bytes) / 1024.0) << " | "
            << ps.energy_net_j << " |\n";
    }
    out << "\n";

    if (!report.roles.empty()) {
        out << "## Per-Role Resource Breakdown\n\n";
        out << "| Role | CPU (% phys) | Max Threads | Oversub | PSS Peak (MiB) | Anon (MiB) | File (MiB) | Major Faults | Disk R/W (KiB) | Logical R/W (KiB) |\n";
        out << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
        for (const auto& [rname, rs] : report.roles) {
            out << "| `" << rname << "` | "
                << rs.cpu_mean_phys_pct << " | "
                << rs.max_threads << " | "
                << rs.oversub_peak_ratio << "x | "
                << rs.pss_peak_mb << " | "
                << rs.pss_anon_peak_mb << " | "
                << rs.pss_file_peak_mb << " | "
                << rs.major_faults << " | "
                << (static_cast<double>(rs.disk_read_bytes) / 1024.0) << " / "
                << (static_cast<double>(rs.disk_write_bytes) / 1024.0) << " | "
                << (static_cast<double>(rs.disk_rchar_bytes) / 1024.0) << " / "
                << (static_cast<double>(rs.disk_wchar_bytes) / 1024.0) << " |\n";
        }
        out << "\n";
    }

    if (report.e2e_latency_ms.count > 0) {
        out << "## Latency Distribution (ms)\n\n";
        out << "| Metric | N | Mean | Std | p50 | p95 | p99 | Max |\n";
        out << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
        const auto row = [&](const char* label, const DistributionStats& d) {
            if (d.count == 0) return;
            out << "| " << label << " | " << d.count << " | " << d.mean << " | "
                << d.stddev << " | " << d.p50 << " | " << d.p95 << " | "
                << d.p99 << " | " << d.max << " |\n";
        };
        row("E2E", report.e2e_latency_ms);
        row("TTFT", report.ttft_latency_ms);
        row("TPOT", report.tpot_latency_ms);
        row("Engine Overhead", report.engine_overhead_ms);
        out << "\n";
    }

    if (!report.assertions.empty()) {
        out << "## Resource Budget Assertions\n\n";
        out << "| Budget | Metric | Threshold | Observed | Status |\n";
        out << "| :--- | :--- | ---: | ---: | :---: |\n";
        for (const auto& a : report.assertions) {
            out << "| " << a.budget_name << " | `" << a.metric_name << "` | "
                << a.threshold << " | " << a.observed << " | "
                << (a.passed ? "PASS" : "FAIL") << " |\n";
        }
        out << "\n";
    }

    return out.good();
}

bool export_all(const AnalysisReport& report, const std::string& output_dir) {
    std::error_code ec;
    fs::create_directories(output_dir, ec);
    if (ec) return false;

    const fs::path root(output_dir);
    bool ok = true;
    ok &= export_device_profile_json(report.session.device, (root / "device_profile.json").string());
    ok &= export_events_jsonl(report.session, (root / "events.jsonl").string());
    ok &= export_timeseries_csv(report.session, (root / "timeseries.csv").string());
    if (!report.session.core_timeseries.empty()) {
        ok &= export_core_timeseries_csv(report.session, (root / "cpu_cores_timeseries.csv").string());
    }
    ok &= export_io_records_jsonl(report.session, (root / "io_records.jsonl").string());
    ok &= export_isolation_report_json(report, (root / "isolation_report.json").string());
    ok &= export_latex_tables(report, (root / "tables.tex").string());
    ok &= export_markdown_report(report, (root / "report.md").string());
    return ok;
}

}  // namespace mm::exporters
