#include <cstdlib>
#include <iomanip>
#include <iostream>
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
        << "             [--out <dir>] -- <command> [args...]\n"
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
    std::string out_dir;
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
        } else if (args[i] == "--out" && i + 1 < args.size()) {
            out_dir = args[++i];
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
    cfg.attach_self = false;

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

    std::cerr << "Unknown subcommand: " << cmd << "\n";
    print_usage();
    return 2;
}
