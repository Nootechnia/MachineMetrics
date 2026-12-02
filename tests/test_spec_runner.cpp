#include <cmath>
#include <filesystem>
#include <string>
#include <unistd.h>

#include "machinemetrics/machinemetrics.hpp"
#include "machinemetrics/util/json_reader.hpp"
#include "test_framework.hpp"

MM_TEST(json_reader_parses_nested_structures_and_escapes) {
    const std::string src = R"({
        "name": "lab \"v1\"\nline2",
        "count": 42,
        "ratio": -3.25e1,
        "enabled": true,
        "empty": null,
        "items": [1, "two", {"nested": false}]
    })";

    const auto parsed = mm::util::parse_json(src);
    MM_CHECK(parsed.has_value());
    MM_CHECK(parsed->is_object());
    MM_CHECK(parsed->get_string("name") == "lab \"v1\"\nline2");
    MM_CHECK(parsed->get_int("count") == 42);
    MM_CHECK(std::abs(parsed->get_number("ratio") - (-32.5)) < 1e-6);
    MM_CHECK(parsed->get_bool("enabled"));
    MM_CHECK(parsed->find("empty") != nullptr && parsed->find("empty")->is_null());

    const auto* items = parsed->find("items");
    MM_CHECK(items != nullptr && items->is_array() && items->as_array().size() == 3);
    MM_CHECK(items->as_array()[2].get_bool("nested", true) == false);
    MM_CHECK(!mm::util::parse_json("{invalid").has_value());
}

MM_TEST(multi_process_analyzer_sums_simultaneous_roles) {
    mm::SessionData data;
    data.experiment_id = "multi_role_sum";
    data.start_ns = 1'000'000'000ULL;
    data.end_ns = 2'000'000'000ULL;

    mm::TimeSeriesPoint p1;
    p1.timestamp_ns = 1'500'000'000ULL;
    p1.ts_rel_ms = 500.0;
    p1.active_phase = "serve";
    p1.scope = "process";
    p1.role = "chat";
    p1.pid = 1001;
    p1.cpu_norm_phys_pct = 40.0;
    p1.pss_kb = 1024 * 1024;  // 1024 MiB
    p1.pss_anon_kb = 300 * 1024;
    p1.pss_file_kb = 724 * 1024;
    p1.oversub_ratio = 0.75;

    mm::TimeSeriesPoint p2 = p1;
    p2.role = "embeddings";
    p2.pid = 1002;
    p2.cpu_norm_phys_pct = 25.0;
    p2.pss_kb = 512 * 1024;  // 512 MiB
    p2.pss_anon_kb = 100 * 1024;
    p2.pss_file_kb = 412 * 1024;
    p2.oversub_ratio = 0.50;

    data.timeseries.push_back(p1);
    data.timeseries.push_back(p2);

    const auto report = mm::analyze_session(std::move(data));
    MM_CHECK(report.roles.size() == 2);
    MM_CHECK(std::abs(report.roles.at("chat").pss_peak_mb - 1024.0) < 1e-3);
    MM_CHECK(std::abs(report.roles.at("embeddings").pss_peak_mb - 512.0) < 1e-3);
    // Simultaneous total across both processes at the same timestamp must be 1536 MiB!
    MM_CHECK(std::abs(report.phases.at("serve").pss_peak_mb - 1536.0) < 1e-3);
    MM_CHECK(std::abs(report.phases.at("serve").oversub_peak_ratio - 1.25) < 1e-3);
}

MM_TEST(net_energy_never_exceeds_gross_across_alternating_phases) {
    mm::SessionData data;
    data.experiment_id = "alt_phases_energy";
    data.start_ns = 0;
    data.end_ns = 5'000'000'000ULL;

    auto add_sys = [&](double ts_ms, const std::string& phase, double power_w, double energy_j) {
        mm::TimeSeriesPoint pt;
        pt.timestamp_ns = static_cast<uint64_t>(ts_ms * 1'000'000.0);
        pt.ts_rel_ms = ts_ms;
        pt.active_phase = phase;
        pt.scope = "system";
        pt.power_gpu_w = power_w;
        pt.energy_delta_j = energy_j;
        data.timeseries.push_back(pt);
    };

    add_sys(100.0, "baseline", 10.0, 1.0);
    add_sys(200.0, "baseline", 10.0, 1.0);
    add_sys(300.0, "prefill", 30.0, 3.0);
    add_sys(1300.0, "decode", 25.0, 25.0);
    add_sys(1400.0, "prefill", 30.0, 3.0);  // Non-contiguous second prefill after 1000ms decode

    const auto report = mm::analyze_session(std::move(data));
    MM_CHECK(report.isolation.total_energy_net_j <= report.isolation.total_energy_gross_j + 1e-6);
    MM_CHECK(report.phases.at("prefill").energy_net_j <= report.phases.at("prefill").energy_gross_j + 1e-6);
    // Cumulative active duration across non-contiguous intervals:
    // baseline: 100ms, prefill: 100ms + 100ms = 200ms (not 1100ms span), decode: 1000ms.
    MM_CHECK(std::fabs(report.phases.at("baseline").duration_ms - 100.0) < 1e-3);
    MM_CHECK(std::fabs(report.phases.at("prefill").duration_ms - 200.0) < 1e-3);
    MM_CHECK(std::fabs(report.phases.at("decode").duration_ms - 1000.0) < 1e-3);
}

MM_TEST(spec_runner_manages_services_steps_and_exports) {
    const std::string out_dir = "/tmp/mm_spec_unit_" + std::to_string(::getpid());
    const std::string json = R"({
        "id": "spec_lifecycle_unit",
        "sampling_interval_ms": 20,
        "baseline_ms": 80,
        "record_per_core": false,
        "services": [
            {
                "role": "bg_worker",
                "argv": ["/bin/sleep", "5"],
                "autostart": true
            }
        ],
        "steps": [
            {
                "type": "command",
                "id": "echo_step",
                "role": "driver",
                "argv": ["/bin/sh", "-c", "sleep 0.06; echo ok"]
            },
            {
                "type": "disk_checkpoint",
                "label": "tmp_check",
                "path": "/tmp"
            },
            {
                "type": "stop_service",
                "role": "bg_worker"
            },
            {
                "type": "sleep",
                "phase": "after_evict",
                "duration_ms": 60
            },
            {
                "type": "start_service",
                "role": "bg_worker"
            }
        ],
        "budgets": [
            { "name": "ram_cap", "max_pss_mb": 4096.0 }
        ]
    })";

    const auto res = mm::run_experiment_spec_json(json, out_dir);
    MM_CHECK(res.parsed_ok);
    MM_CHECK(res.all_steps_ok);
    MM_CHECK(res.report.all_assertions_passed);
    MM_CHECK(res.report.roles.contains("bg_worker"));
    MM_CHECK(res.report.phases.contains("after_evict"));
    MM_CHECK(std::filesystem::exists(out_dir + "/isolation_report.json"));
    MM_CHECK(std::filesystem::exists(out_dir + "/report.md"));

    std::filesystem::remove_all(out_dir);
}
