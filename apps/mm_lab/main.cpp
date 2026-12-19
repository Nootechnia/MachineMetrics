#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "machinemetrics/machinemetrics.hpp"

namespace {

void print_usage() {
    std::cout
        << "MachineMetrics Laboratory CLI (mm-lab v0.1.0)\n\n"
        << "Usage:\n"
        << "  mm-lab device [--json] [--mount <path>]\n"
        << "  mm-lab calibrate [--duration-ms <ms>] [--interval-ms <ms>] [--out <dir>]\n"
        << "  mm-lab run --id <name> [--interval-ms <ms>] [--baseline-ms <ms>] [--runs <n>]\n"
        << "             [--ring-capacity <n>] [--out <dir>] [--split-children] -- <command> [args...]\n"
        << "  mm-lab probe --port <p> [--host 127.0.0.1] [--pid <pid>] [--prompt <text>]\n"
        << "               [--system <text>] [--max-tokens <n>] [--temperature <t>]\n"
        << "               [--grammar-file <path>] [--batch] [--embeddings]\n"
        << "               [--warmup <n>] [--runs <n>] [--baseline-ms <ms>] [--interval-ms <ms>]\n"
        << "               [--id <name>] [--out <dir>]\n"
        << "  mm-lab compare --a <dirA> --b <dirB> [--label-a <name>] [--label-b <name>] [--out <dir>]\n"
        << "  mm-lab spec <experiment.json> [--out <dir>]\n"
        << "  mm-lab --version | --help\n";
}

int cmd_device(const std::vector<std::string>& args) {
    bool as_json = false;
    std::string mount = "/";
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--json") {
            as_json = true;
        } else if (args[i] == "--mount" && i + 1 < args.size()) {
            mount = args[++i];
        }
    }
    const auto profile = mm::analyze_device(mount);
    if (as_json) {
        std::cout << mm::to_json(profile) << "\n";
    } else {
        std::cout << mm::format_device_profile(profile);
    }
    return 0;
}

int cmd_calibrate(const std::vector<std::string>& args) {
    uint32_t duration_ms = 1500;
    uint32_t interval_ms = 25;
    std::string out_dir;

    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--duration-ms" && i + 1 < args.size()) {
            duration_ms = static_cast<uint32_t>(std::stoul(args[++i]));
        } else if (args[i] == "--interval-ms" && i + 1 < args.size()) {
            interval_ms = static_cast<uint32_t>(std::stoul(args[++i]));
        } else if (args[i] == "--out" && i + 1 < args.size()) {
            out_dir = args[++i];
        }
    }

    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = interval_ms;
    cfg.attach_self = true;

    const auto device = mm::analyze_device();
    mm::LabSession session("self_calibration", device, cfg);
    session.start();
    session.calibrate_baseline(duration_ms);
    auto data = session.finalize();
    auto report = mm::analyze_session(std::move(data));

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "=== MachineMetrics Self-Calibration ===\n";
    std::cout << "Duration:            " << report.total_duration_ms << " ms\n";
    std::cout << "Sampling interval:   " << interval_ms << " ms\n";
    std::cout << "Dropped samples:     " << report.session.dropped_samples << "\n";
    std::cout << "L0 System CPU (%):   " << report.isolation.l0_baseline_cpu_pct << "\n";
    std::cout << "L0 System Power (W): " << report.isolation.l0_baseline_power_w << "\n";
    if (auto it = report.phases.find("baseline"); it != report.phases.end()) {
        std::cout << "L1 Profiler CPU (%): " << it->second.cpu_proc_mean_phys_pct
                  << " (% of physical cores)\n";
        std::cout << "L1 Profiler PSS:     " << it->second.pss_peak_mb << " MiB\n";
    }

    if (!out_dir.empty()) {
        if (!mm::exporters::export_all(report, out_dir)) {
            std::cerr << "Failed to export calibration artifacts to " << out_dir << "\n";
            return 1;
        }
        std::cout << "Exported artifacts:  " << out_dir << "\n";
    }
    return 0;
}

int cmd_run(const std::vector<std::string>& args) {
    std::string exp_id = "experiment";
    uint32_t interval_ms = 25;
    uint32_t baseline_ms = 300;
    uint32_t runs = 1;
    std::size_t ring_capacity = 16384;
    std::string out_dir;
    bool split_children = false;
    std::vector<std::string> cmd_argv;

    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--") {
            cmd_argv.assign(args.begin() + static_cast<std::ptrdiff_t>(i + 1), args.end());
            break;
        } else if (args[i] == "--id" && i + 1 < args.size()) {
            exp_id = args[++i];
        } else if (args[i] == "--interval-ms" && i + 1 < args.size()) {
            interval_ms = static_cast<uint32_t>(std::stoul(args[++i]));
        } else if (args[i] == "--baseline-ms" && i + 1 < args.size()) {
            baseline_ms = static_cast<uint32_t>(std::stoul(args[++i]));
        } else if (args[i] == "--runs" && i + 1 < args.size()) {
            runs = static_cast<uint32_t>(std::stoul(args[++i]));
        } else if (args[i] == "--ring-capacity" && i + 1 < args.size()) {
            ring_capacity = static_cast<std::size_t>(std::stoull(args[++i]));
        } else if (args[i] == "--out" && i + 1 < args.size()) {
            out_dir = args[++i];
        } else if (args[i] == "--split-children") {
            split_children = true;
        }
    }

    if (cmd_argv.empty()) {
        std::cerr << "Error: missing command after '--'.\n";
        print_usage();
        return 2;
    }

    const auto device = mm::analyze_device();
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = interval_ms;
    cfg.ring_buffer_capacity = ring_capacity;
    cfg.attach_self = false;
    cfg.split_child_programs = split_children;

    mm::LabSession session(exp_id, device, cfg);
    session.start();
    if (baseline_ms > 0) {
        session.calibrate_baseline(baseline_ms);
    }

    int last_exit = 0;
    for (uint32_t r = 0; r < runs; ++r) {
        mm::ExternalCommandSpec spec;
        spec.argv = cmd_argv;
        spec.role = exp_id;
        spec.run_idx = static_cast<int32_t>(r);
        spec.input_id = "run_" + std::to_string(r);
        const auto res = mm::run_external_command(session, spec);
        last_exit = res.exit_code;
        std::cout << "[run " << r << "] exit=" << res.exit_code
                  << " duration=" << std::fixed << std::setprecision(2) << res.duration_ms
                  << " ms events=" << res.received_events << "\n";
    }

    auto data = session.finalize();
    auto report = mm::analyze_session(std::move(data));

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "=== Summary (" << exp_id << ") ===\n";
    std::cout << "E2E latency (ms): mean=" << report.e2e_latency_ms.mean
              << ", p50=" << report.e2e_latency_ms.p50
              << ", p95=" << report.e2e_latency_ms.p95 << "\n";
    for (const auto& [phase, ps] : report.phases) {
        std::cout << "  [" << phase << "] dur=" << ps.duration_ms
                  << " ms, proc_cpu=" << ps.cpu_proc_mean_phys_pct
                  << "% phys, pss_peak=" << ps.pss_peak_mb
                  << " MiB (anon=" << ps.pss_anon_peak_mb
                  << ", file=" << ps.pss_file_peak_mb << ")"
                  << ", disk_w=" << (static_cast<double>(ps.disk_write_bytes) / 1024.0)
                  << " KiB\n";
    }

    if (!out_dir.empty()) {
        if (!mm::exporters::export_all(report, out_dir)) {
            std::cerr << "Failed to export experiment artifacts to " << out_dir << "\n";
            return 1;
        }
        std::cout << "Exported artifacts: " << out_dir << "\n";
    }

    return last_exit == 0 ? 0 : 1;
}

int cmd_probe(const std::vector<std::string>& args) {
    std::string exp_id = "http_probe";
    std::string host = "127.0.0.1";
    uint16_t port = 0;
    pid_t target_pid = 0;
    std::string system_prompt;
    std::string prompt = "Explain what resource profiling measures in one short sentence.";
    std::string grammar;
    uint32_t max_tokens = 64;
    double temperature = 0.1;
    bool stream = true;
    bool embeddings_mode = false;
    uint32_t warmup = 1;
    uint32_t runs = 3;
    uint32_t baseline_ms = 500;
    uint32_t interval_ms = 25;
    std::size_t ring_capacity = 16384;
    std::string out_dir;

    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--host" && i + 1 < args.size()) host = args[++i];
        else if (args[i] == "--port" && i + 1 < args.size()) port = static_cast<uint16_t>(std::stoul(args[++i]));
        else if (args[i] == "--pid" && i + 1 < args.size()) target_pid = static_cast<pid_t>(std::stol(args[++i]));
        else if (args[i] == "--prompt" && i + 1 < args.size()) prompt = args[++i];
        else if (args[i] == "--system" && i + 1 < args.size()) system_prompt = args[++i];
        else if (args[i] == "--max-tokens" && i + 1 < args.size()) max_tokens = static_cast<uint32_t>(std::stoul(args[++i]));
        else if (args[i] == "--temperature" && i + 1 < args.size()) temperature = std::stod(args[++i]);
        else if (args[i] == "--batch") stream = false;
        else if (args[i] == "--embeddings") embeddings_mode = true;
        else if (args[i] == "--warmup" && i + 1 < args.size()) warmup = static_cast<uint32_t>(std::stoul(args[++i]));
        else if (args[i] == "--runs" && i + 1 < args.size()) runs = static_cast<uint32_t>(std::stoul(args[++i]));
        else if (args[i] == "--baseline-ms" && i + 1 < args.size()) baseline_ms = static_cast<uint32_t>(std::stoul(args[++i]));
        else if (args[i] == "--interval-ms" && i + 1 < args.size()) interval_ms = static_cast<uint32_t>(std::stoul(args[++i]));
        else if (args[i] == "--ring-capacity" && i + 1 < args.size()) ring_capacity = static_cast<std::size_t>(std::stoull(args[++i]));
        else if (args[i] == "--id" && i + 1 < args.size()) exp_id = args[++i];
        else if (args[i] == "--out" && i + 1 < args.size()) out_dir = args[++i];
        else if (args[i] == "--grammar-file" && i + 1 < args.size()) {
            std::ifstream gin(args[++i]);
            if (gin.is_open()) {
                std::ostringstream ss;
                ss << gin.rdbuf();
                grammar = ss.str();
            }
        }
    }

    if (port == 0) {
        std::cerr << "Error: --port is required for probe.\n";
        return 2;
    }

    const auto device = mm::analyze_device();
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = interval_ms;
    cfg.ring_buffer_capacity = ring_capacity;
    cfg.attach_self = false;

    mm::LabSession session(exp_id, device, cfg);
    if (target_pid > 0) {
        session.attach_process(target_pid, "inference_server", true, false);
    }
    session.start();
    if (baseline_ms > 0) {
        session.calibrate_baseline(baseline_ms);
    }

    bool all_ok = true;
    for (uint32_t i = 0; i < warmup + runs; ++i) {
        const bool is_warmup = i < warmup;
        const int32_t logical_run = is_warmup ? -static_cast<int32_t>(warmup - i)
                                              : static_cast<int32_t>(i - warmup);
        mm::HttpProbeResult res;
        if (embeddings_mode) {
            mm::EmbeddingProbeRequest ereq;
            ereq.host = host;
            ereq.port = port;
            ereq.input_text = prompt;
            ereq.run_idx = logical_run;
            ereq.is_warmup = is_warmup;
            ereq.input_id = "embed_" + std::to_string(i);
            res = mm::probe_embeddings(session, ereq);
        } else {
            mm::ChatProbeRequest creq;
            creq.host = host;
            creq.port = port;
            creq.system_prompt = system_prompt;
            creq.user_prompt = prompt;
            creq.max_tokens = max_tokens;
            creq.temperature = temperature;
            creq.stream = stream;
            creq.grammar = grammar;
            creq.run_idx = logical_run;
            creq.is_warmup = is_warmup;
            creq.input_id = "prompt_" + std::to_string(i);
            res = mm::probe_chat_completion(session, creq);
        }

        if (!res.ok) all_ok = false;
        std::cout << "[" << (is_warmup ? "warmup" : "run") << " " << logical_run
                  << "] ok=" << (res.ok ? "true" : "false")
                  << " e2e=" << std::fixed << std::setprecision(2) << res.e2e_ms << " ms"
                  << " ttft=" << res.ttft_ms << " ms"
                  << " tpot=" << res.tpot_ms << " ms/tok"
                  << " overhead=" << res.engine_overhead_ms << " ms"
                  << " tokens_out=" << res.timings.output_tokens << "\n";
    }

    auto data = session.finalize();
    auto report = mm::analyze_session(std::move(data));

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "=== Probe Summary (" << exp_id << ") ===\n";
    std::cout << "E2E (ms):       mean=" << report.e2e_latency_ms.mean
              << ", p50=" << report.e2e_latency_ms.p50
              << ", p95=" << report.e2e_latency_ms.p95 << "\n";
    std::cout << "TTFT (ms):      mean=" << report.ttft_latency_ms.mean << "\n";
    std::cout << "TPOT (ms/tok):  mean=" << report.tpot_latency_ms.mean << "\n";
    std::cout << "L4 Overhead:    mean=" << report.isolation.l4_engine_overhead_mean_ms << " ms\n";
    std::cout << "Throughput:     " << report.isolation.tokens_per_sec << " tok/s\n";
    std::cout << "Net Energy:     " << report.isolation.total_energy_net_j << " J ("
              << report.isolation.j_per_output_token << " J/tok)\n";

    if (!out_dir.empty()) {
        if (!mm::exporters::export_all(report, out_dir)) {
            std::cerr << "Failed to export probe artifacts to " << out_dir << "\n";
            return 1;
        }
        std::cout << "Exported artifacts: " << out_dir << "\n";
    }
    return all_ok ? 0 : 1;
}

int cmd_compare(const std::vector<std::string>& args) {
    std::string dir_a;
    std::string dir_b;
    std::string label_a;
    std::string label_b;
    std::string out_dir;

    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--a" && i + 1 < args.size()) dir_a = args[++i];
        else if (args[i] == "--b" && i + 1 < args.size()) dir_b = args[++i];
        else if (args[i] == "--label-a" && i + 1 < args.size()) label_a = args[++i];
        else if (args[i] == "--label-b" && i + 1 < args.size()) label_b = args[++i];
        else if (args[i] == "--out" && i + 1 < args.size()) out_dir = args[++i];
    }

    if (dir_a.empty() || dir_b.empty()) {
        std::cerr << "Error: --a and --b run directories are required for compare.\n";
        return 2;
    }

    mm::RunSummaryMetrics ma, mb;
    if (!mm::load_run_summary(dir_a, label_a, ma)) {
        std::cerr << "Error: failed to read isolation_report.json from " << dir_a << "\n";
        return 1;
    }
    if (!mm::load_run_summary(dir_b, label_b, mb)) {
        std::cerr << "Error: failed to read isolation_report.json from " << dir_b << "\n";
        return 1;
    }

    const auto report = mm::compare_runs(ma, mb);
    std::cout << mm::format_comparison_text(report);

    if (!out_dir.empty()) {
        if (!mm::export_comparison(report, out_dir)) {
            std::cerr << "Error: failed to export comparison to " << out_dir << "\n";
            return 1;
        }
        std::cout << "Exported comparison: " << out_dir << "\n";
    }
    return 0;
}

int cmd_spec(const std::vector<std::string>& args) {
    if (args.empty()) {
        std::cerr << "Error: spec JSON file path is required.\n";
        return 2;
    }
    const std::string spec_path = args[0];
    std::string out_override;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--out" && i + 1 < args.size()) out_override = args[++i];
    }

    const auto res = mm::run_experiment_spec_file(spec_path, out_override);
    if (!res.parsed_ok) {
        std::cerr << "Spec error: " << res.error_message << "\n";
        return 2;
    }

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "=== Spec Summary (" << res.report.session.experiment_id << ") ===\n";
    std::cout << "Duration:       " << res.report.total_duration_ms << " ms\n";
    std::cout << "Steps OK:       " << (res.all_steps_ok ? "true" : "false") << "\n";
    std::cout << "Assertions:     " << (res.report.all_assertions_passed ? "PASS" : "FAIL") << "\n";
    if (!res.error_message.empty()) {
        std::cout << "Message:        " << res.error_message << "\n";
    }
    if (res.report.e2e_latency_ms.count > 0) {
        std::cout << "E2E (ms):       mean=" << res.report.e2e_latency_ms.mean
                  << ", p50=" << res.report.e2e_latency_ms.p50
                  << ", p95=" << res.report.e2e_latency_ms.p95 << "\n";
    }
    if (!res.report.roles.empty()) {
        std::cout << "Roles:\n";
        for (const auto& [rname, rs] : res.report.roles) {
            std::cout << "  - " << rname << ": cpu=" << rs.cpu_mean_phys_pct
                      << "% phys, threads=" << rs.max_threads
                      << ", pss=" << rs.pss_peak_mb << " MiB (anon=" << rs.pss_anon_peak_mb
                      << ", file=" << rs.pss_file_peak_mb << ")"
                      << ", disk_r=" << (static_cast<double>(rs.disk_read_bytes) / 1024.0)
                      << " KiB, disk_w=" << (static_cast<double>(rs.disk_write_bytes) / 1024.0)
                      << " KiB\n";
        }
    }
    if (!res.output_dir.empty()) {
        std::cout << "Exported artifacts: " << res.output_dir << "\n";
    }

    return (res.all_steps_ok && res.report.all_assertions_passed) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    const std::string cmd = argv[1];
    std::vector<std::string> rest;
    for (int i = 2; i < argc; ++i) {
        rest.emplace_back(argv[i]);
    }

    if (cmd == "--version" || cmd == "-v") {
        std::cout << "mm-lab 0.1.0\n";
        return 0;
    }
    if (cmd == "--help" || cmd == "-h") {
        print_usage();
        return 0;
    }
    if (cmd == "device") return cmd_device(rest);
    if (cmd == "calibrate") return cmd_calibrate(rest);
    if (cmd == "run") return cmd_run(rest);
    if (cmd == "probe") return cmd_probe(rest);
    if (cmd == "compare") return cmd_compare(rest);
    if (cmd == "spec") return cmd_spec(rest);

    std::cerr << "Unknown subcommand: " << cmd << "\n";
    print_usage();
    return 2;
}
