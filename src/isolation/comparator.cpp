#include "machinemetrics/isolation/comparator.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "machinemetrics/util/json_writer.hpp"

namespace mm {
namespace {

namespace fs = std::filesystem;

bool find_json_number_in_scope(const std::string& text,
                               std::size_t start_pos,
                               std::size_t end_pos,
                               const std::string& key,
                               double& out) {
    const std::string pat = "\"" + key + "\"";
    auto pos = text.find(pat, start_pos);
    if (pos == std::string::npos || pos >= end_pos) return false;
    pos = text.find(':', pos + pat.size());
    if (pos == std::string::npos || pos >= end_pos) return false;
    ++pos;
    while (pos < end_pos && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n')) ++pos;
    if (pos >= end_pos) return false;
    char* endp = nullptr;
    const double v = std::strtod(text.c_str() + pos, &endp);
    if (endp == text.c_str() + pos) return false;
    out = v;
    return true;
}

bool find_json_string_in_scope(const std::string& text,
                               std::size_t start_pos,
                               std::size_t end_pos,
                               const std::string& key,
                               std::string& out) {
    const std::string pat = "\"" + key + "\"";
    auto pos = text.find(pat, start_pos);
    if (pos == std::string::npos || pos >= end_pos) return false;
    pos = text.find(':', pos + pat.size());
    if (pos == std::string::npos || pos >= end_pos) return false;
    pos = text.find('"', pos + 1);
    if (pos == std::string::npos || pos >= end_pos) return false;
    ++pos;
    auto close = text.find('"', pos);
    if (close == std::string::npos || close > end_pos) return false;
    out = text.substr(pos, close - pos);
    return true;
}

std::pair<std::size_t, std::size_t> find_object_block(const std::string& text,
                                                      std::size_t search_from,
                                                      const std::string& key) {
    const std::string pat = "\"" + key + "\"";
    auto pos = text.find(pat, search_from);
    if (pos == std::string::npos) return {std::string::npos, std::string::npos};
    auto lb = text.find('{', pos + pat.size());
    if (lb == std::string::npos) return {std::string::npos, std::string::npos};
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = lb; i < text.size(); ++i) {
        if (text[i] == '"' && (i == 0 || text[i - 1] != '\\')) {
            in_str = !in_str;
            continue;
        }
        if (in_str) continue;
        if (text[i] == '{') ++depth;
        else if (text[i] == '}') {
            --depth;
            if (depth == 0) return {lb, i + 1};
        }
    }
    return {std::string::npos, std::string::npos};
}

std::string latex_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '_': out += "\\_"; break;
            case '%': out += "\\%"; break;
            case '&': out += "\\&"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

}  // namespace

bool load_run_summary(const std::string& run_dir,
                      const std::string& label,
                      RunSummaryMetrics& out) {
    const fs::path json_path = fs::path(run_dir) / "isolation_report.json";
    std::ifstream in(json_path);
    if (!in.is_open()) return false;

    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();

    out = RunSummaryMetrics{};
    out.source_dir = run_dir;
    find_json_string_in_scope(text, 0, text.size(), "experiment_id", out.experiment_id);
    out.label = !label.empty() ? label : (!out.experiment_id.empty() ? out.experiment_id : run_dir);
    find_json_number_in_scope(text, 0, text.size(), "total_duration_ms", out.total_duration_ms);

    const auto [iso_s, iso_e] = find_object_block(text, 0, "isolation");
    if (iso_s != std::string::npos) {
        find_json_number_in_scope(text, iso_s, iso_e, "l4_engine_overhead_mean_ms",
                                  out.engine_overhead_mean_ms);
        find_json_number_in_scope(text, iso_s, iso_e, "total_energy_gross_j", out.energy_gross_j);
        find_json_number_in_scope(text, iso_s, iso_e, "total_energy_net_j", out.energy_net_j);
        find_json_number_in_scope(text, iso_s, iso_e, "j_per_output_token", out.j_per_output_token);
        find_json_number_in_scope(text, iso_s, iso_e, "tokens_per_sec", out.tokens_per_sec);
        find_json_number_in_scope(text, iso_s, iso_e, "edp_j_s", out.edp_j_s);
    }

    const auto [lat_s, lat_e] = find_object_block(text, 0, "latency_ms");
    if (lat_s != std::string::npos) {
        const auto [e2e_s, e2e_e] = find_object_block(text, lat_s, "e2e");
        if (e2e_s != std::string::npos && e2e_e <= lat_e) {
            find_json_number_in_scope(text, e2e_s, e2e_e, "mean", out.e2e_mean_ms);
            find_json_number_in_scope(text, e2e_s, e2e_e, "p50", out.e2e_p50_ms);
            find_json_number_in_scope(text, e2e_s, e2e_e, "p95", out.e2e_p95_ms);
        }
        const auto [ttft_s, ttft_e] = find_object_block(text, lat_s, "ttft");
        if (ttft_s != std::string::npos && ttft_e <= lat_e) {
            find_json_number_in_scope(text, ttft_s, ttft_e, "mean", out.ttft_mean_ms);
        }
        const auto [tpot_s, tpot_e] = find_object_block(text, lat_s, "tpot");
        if (tpot_s != std::string::npos && tpot_e <= lat_e) {
            find_json_number_in_scope(text, tpot_s, tpot_e, "mean", out.tpot_mean_ms);
        }
    }

    // Aggregate peak PSS/Anon/File, mean non-baseline process CPU, and total disk R/W across phases.
    const auto [ph_s, ph_e] = find_object_block(text, 0, "phases");
    if (ph_s != std::string::npos) {
        std::size_t cursor = ph_s + 1;
        double cpu_weighted_sum = 0.0;
        double cpu_dur_sum = 0.0;
        double cpu_sum = 0.0;
        int cpu_cnt = 0;
        double disk_r_bytes = 0.0;
        double disk_w_bytes = 0.0;

        while (cursor < ph_e) {
            const auto q1 = text.find('"', cursor);
            if (q1 == std::string::npos || q1 >= ph_e) break;
            const auto q2 = text.find('"', q1 + 1);
            if (q2 == std::string::npos || q2 >= ph_e) break;
            const std::string phase_name = text.substr(q1 + 1, q2 - q1 - 1);
            const auto [bs, be] = find_object_block(text, q1, phase_name);
            if (bs == std::string::npos || be > ph_e) break;

            if (phase_name != "baseline") {
                double dur = 0.0, pss = 0.0, anon = 0.0, file = 0.0, cpu = 0.0, dr = 0.0, dw = 0.0;
                find_json_number_in_scope(text, bs, be, "duration_ms", dur);
                find_json_number_in_scope(text, bs, be, "pss_peak_mb", pss);
                find_json_number_in_scope(text, bs, be, "pss_anon_peak_mb", anon);
                find_json_number_in_scope(text, bs, be, "pss_file_peak_mb", file);
                find_json_number_in_scope(text, bs, be, "cpu_proc_mean_phys_pct", cpu);
                find_json_number_in_scope(text, bs, be, "disk_read_bytes", dr);
                find_json_number_in_scope(text, bs, be, "disk_write_bytes", dw);

                out.pss_peak_mb = std::max(out.pss_peak_mb, pss);
                out.pss_anon_peak_mb = std::max(out.pss_anon_peak_mb, anon);
                out.pss_file_peak_mb = std::max(out.pss_file_peak_mb, file);
                if (dur > 0.0) {
                    cpu_weighted_sum += cpu * dur;
                    cpu_dur_sum += dur;
                }
                if (cpu > 0.0) {
                    cpu_sum += cpu;
                    ++cpu_cnt;
                }
                disk_r_bytes += dr;
                disk_w_bytes += dw;
            }
            cursor = be;
        }
        if (cpu_dur_sum > 0.0) {
            out.cpu_proc_mean_phys_pct = cpu_weighted_sum / cpu_dur_sum;
        } else if (cpu_cnt > 0) {
            out.cpu_proc_mean_phys_pct = cpu_sum / static_cast<double>(cpu_cnt);
        }
        out.disk_read_kb = disk_r_bytes / 1024.0;
        out.disk_write_kb = disk_w_bytes / 1024.0;
    }

    return true;
}

ComparisonReport compare_runs(const RunSummaryMetrics& run_a, const RunSummaryMetrics& run_b) {
    ComparisonReport rep;
    rep.run_a = run_a;
    rep.run_b = run_b;

    const auto add = [&](const std::string& name, const std::string& unit, double a, double b) {
        MetricComparisonRow r;
        r.metric = name;
        r.unit = unit;
        r.value_a = a;
        r.value_b = b;
        r.delta_abs = b - a;
        r.delta_pct = std::abs(a) > 1e-9 ? ((b - a) / a) * 100.0 : 0.0;
        rep.rows.push_back(std::move(r));
    };

    add("E2E Latency (mean)", "ms", run_a.e2e_mean_ms, run_b.e2e_mean_ms);
    add("E2E Latency (p95)", "ms", run_a.e2e_p95_ms, run_b.e2e_p95_ms);
    add("TTFT (mean)", "ms", run_a.ttft_mean_ms, run_b.ttft_mean_ms);
    add("TPOT (mean)", "ms/tok", run_a.tpot_mean_ms, run_b.tpot_mean_ms);
    add("Engine Overhead (L4)", "ms", run_a.engine_overhead_mean_ms, run_b.engine_overhead_mean_ms);
    add("Decode Throughput", "tok/s", run_a.tokens_per_sec, run_b.tokens_per_sec);
    add("Peak PSS RAM", "MiB", run_a.pss_peak_mb, run_b.pss_peak_mb);
    add("Peak Anon RAM (KV/Heap)", "MiB", run_a.pss_anon_peak_mb, run_b.pss_anon_peak_mb);
    add("Peak File RAM (mmap)", "MiB", run_a.pss_file_peak_mb, run_b.pss_file_peak_mb);
    add("Process CPU (mean)", "% phys", run_a.cpu_proc_mean_phys_pct, run_b.cpu_proc_mean_phys_pct);
    add("Disk Physical Read", "KiB", run_a.disk_read_kb, run_b.disk_read_kb);
    add("Disk Physical Write", "KiB", run_a.disk_write_kb, run_b.disk_write_kb);
    add("Gross Energy", "J", run_a.energy_gross_j, run_b.energy_gross_j);
    add("Net Energy", "J", run_a.energy_net_j, run_b.energy_net_j);
    add("Energy per Token", "J/tok", run_a.j_per_output_token, run_b.j_per_output_token);
    add("EDP", "J*s", run_a.edp_j_s, run_b.edp_j_s);

    return rep;
}

std::string format_comparison_text(const ComparisonReport& report) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(2);
    out << "=== MachineMetrics A/B Comparison: " << report.run_a.label
        << " vs " << report.run_b.label << " ===\n";
    out << std::left << std::setw(26) << "Metric"
        << std::right << std::setw(12) << report.run_a.label
        << std::setw(12) << report.run_b.label
        << std::setw(12) << "Delta"
        << std::setw(10) << "Delta %" << "  Unit\n";
    out << std::string(80, '-') << "\n";
    for (const auto& r : report.rows) {
        out << std::left << std::setw(26) << r.metric
            << std::right << std::setw(12) << r.value_a
            << std::setw(12) << r.value_b
            << std::setw(12) << std::showpos << r.delta_abs
            << std::setw(9) << r.delta_pct << "%" << std::noshowpos
            << "  " << r.unit << "\n";
    }
    return out.str();
}

bool export_comparison(const ComparisonReport& report, const std::string& output_dir) {
    using util::json_double;
    using util::json_string;

    std::error_code ec;
    fs::create_directories(output_dir, ec);
    if (ec) return false;

    const fs::path root(output_dir);

    // 1. comparison.json
    {
        std::ofstream out(root / "comparison.json");
        if (!out.is_open()) return false;
        out << "{\n"
            << "  \"run_a\": { \"label\": " << json_string(report.run_a.label)
            << ", \"dir\": " << json_string(report.run_a.source_dir) << " },\n"
            << "  \"run_b\": { \"label\": " << json_string(report.run_b.label)
            << ", \"dir\": " << json_string(report.run_b.source_dir) << " },\n"
            << "  \"metrics\": [\n";
        for (std::size_t i = 0; i < report.rows.size(); ++i) {
            const auto& r = report.rows[i];
            if (i > 0) out << ",\n";
            out << "    {\"metric\":" << json_string(r.metric)
                << ",\"unit\":" << json_string(r.unit)
                << ",\"a\":" << json_double(r.value_a, 4)
                << ",\"b\":" << json_double(r.value_b, 4)
                << ",\"delta_abs\":" << json_double(r.delta_abs, 4)
                << ",\"delta_pct\":" << json_double(r.delta_pct, 2) << "}";
        }
        out << "\n  ]\n}\n";
    }

    // 2. comparison.md
    {
        std::ofstream out(root / "comparison.md");
        if (!out.is_open()) return false;
        out << std::fixed << std::setprecision(2);
        out << "# Differential Comparison: `" << report.run_a.label
            << "` vs `" << report.run_b.label << "`\n\n";
        out << "| Metric | Unit | " << report.run_a.label << " | " << report.run_b.label
            << " | Delta | Delta (%) |\n";
        out << "| :--- | :--- | ---: | ---: | ---: | ---: |\n";
        for (const auto& r : report.rows) {
            out << "| " << r.metric << " | " << r.unit << " | "
                << r.value_a << " | " << r.value_b << " | "
                << std::showpos << r.delta_abs << " | " << r.delta_pct << "%" << std::noshowpos
                << " |\n";
        }
    }

    // 3. comparison_table.tex
    {
        std::ofstream out(root / "comparison_table.tex");
        if (!out.is_open()) return false;
        out << std::fixed << std::setprecision(2);
        out << "% Generated by MachineMetrics — requires \\usepackage{booktabs}\n\n";
        out << "\\begin{table}[htbp]\n\\centering\n"
            << "\\caption{Differential comparison: "
            << latex_escape(report.run_a.label) << " vs " << latex_escape(report.run_b.label)
            << "}\n"
            << "\\begin{tabular}{llrrrr}\n\\toprule\n"
            << "Metric & Unit & " << latex_escape(report.run_a.label)
            << " & " << latex_escape(report.run_b.label)
            << " & $\\Delta$ & $\\Delta$ (\\%) \\\\\n\\midrule\n";
        for (const auto& r : report.rows) {
            out << latex_escape(r.metric) << " & " << latex_escape(r.unit) << " & "
                << r.value_a << " & " << r.value_b << " & "
                << std::showpos << r.delta_abs << " & " << r.delta_pct << std::noshowpos
                << " \\\\\n";
        }
        out << "\\bottomrule\n\\end{tabular}\n\\end{table}\n";
    }

    return true;
}

}  // namespace mm
