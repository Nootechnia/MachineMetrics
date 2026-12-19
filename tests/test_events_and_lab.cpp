#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "machinemetrics/machinemetrics.hpp"
#include "test_framework.hpp"

MM_TEST(tool_lab_event_driven_workflow_and_exports) {
    mm::ToolLabConfig cfg;
    cfg.baseline_calibration_ms = 120;
    cfg.warmup_runs = 1;
    cfg.measured_runs = 2;
    cfg.session_config.sampling_interval_ms = 20;
    cfg.session_config.record_per_core = true;

    mm::ToolLab<std::string, std::string> lab("unit_event_tool", cfg);

    std::vector<std::string> inputs = {"alpha", "beta"};
    mm::ResourceBudget budget;
    budget.name = "memory_and_latency_budget";
    budget.max_pss_mb = 2048.0;
    budget.max_e2e_ms = 5000.0;
    std::vector<mm::ResourceBudget> budgets = {budget};

    auto res = lab.run(
        inputs,
        [](const std::string& in, mm::EventEmitter& ev) -> std::string {
            {
                mm::EventScope prefill(ev, "prefill", mm::IsolationLayer::ModelDynamic);
                volatile double sum = 0.0;
                for (int i = 1; i < 600'000; ++i) sum += std::sqrt(static_cast<double>(i));
                (void)sum;
            }
            ev.mark_first_token();
            {
                mm::EventScope decode(ev, "decode", mm::IsolationLayer::ModelDynamic);
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
            ev.attach_engine_timings({
                .provided = true,
                .prompt_tokens = 32,
                .output_tokens = 16,
                .prompt_ms = 5.0,
                .decode_ms = 28.0,
            });
            return "out:" + in;
        },
        budgets,
        [](const std::string& in, std::size_t) { return "id_" + in; },
        [](const std::string& in) { return in; },
        [](const std::string& out) { return out; });

    MM_CHECK(res.outputs.size() == 4);  // 2 inputs * 2 measured runs
    MM_CHECK(res.outputs[0] == "out:alpha");
    MM_CHECK(res.report.all_assertions_passed);
    MM_CHECK(res.report.e2e_latency_ms.count == 4);
    MM_CHECK(res.report.ttft_latency_ms.count == 4);
    MM_CHECK(res.report.tpot_latency_ms.count == 4);
    MM_CHECK(res.report.phases.contains("baseline"));
    MM_CHECK(!res.report.session.timeseries.empty());
    MM_CHECK(!res.report.session.core_timeseries.empty());
    MM_CHECK(res.report.session.dropped_samples == 0);

    const std::string out_dir =
        "/tmp/mm_unit_export_" + std::to_string(::getpid());
    MM_CHECK(mm::exporters::export_all(res.report, out_dir));
    MM_CHECK(std::filesystem::exists(out_dir + "/device_profile.json"));
    MM_CHECK(std::filesystem::exists(out_dir + "/events.jsonl"));
    MM_CHECK(std::filesystem::exists(out_dir + "/timeseries.csv"));
    MM_CHECK(std::filesystem::exists(out_dir + "/cpu_cores_timeseries.csv"));
    MM_CHECK(std::filesystem::exists(out_dir + "/io_records.jsonl"));
    MM_CHECK(std::filesystem::exists(out_dir + "/isolation_report.json"));
    MM_CHECK(std::filesystem::exists(out_dir + "/tables.tex"));
    MM_CHECK(std::filesystem::exists(out_dir + "/report.md"));

    std::filesystem::remove_all(out_dir);
}

MM_TEST(external_command_runner_receives_ndjson_event_points) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    cfg.attach_self = false;

    mm::LabSession session("external_event_pipe_test", cfg);
    session.start();

    mm::ExternalCommandSpec spec;
    spec.role = "script_tool";
    spec.input_id = "ev_0";
    spec.argv = {
        "/bin/sh",
        "-c",
        "printf '{\"ev\":\"phase.start\",\"phase\":\"work\"}\\n' > /proc/self/fd/$MM_EVENT_FD; "
        "sleep 0.08; "
        "printf '{\"ev\":\"phase.end\",\"phase\":\"work\"}\\n' > /proc/self/fd/$MM_EVENT_FD; "
        "echo done",
    };

    const auto cmd_res = mm::run_external_command(session, spec);
    const auto data = session.finalize();

    MM_CHECK(cmd_res.exit_code == 0);
    MM_CHECK(cmd_res.received_events == 2);
    MM_CHECK(cmd_res.stdout_text.find("done") != std::string::npos);

    bool saw_work_phase = false;
    for (const auto& ev : data.events) {
        if (ev.phase == "work") saw_work_phase = true;
    }
    MM_CHECK(saw_work_phase);
}

MM_TEST(lab_session_invokes_live_telemetry_callbacks) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    cfg.record_per_core = true;
    mm::LabSession session("live_cb_test", cfg);

    std::atomic<int> tick_count{0};
    std::atomic<int> event_count{0};
    session.set_live_tick_callback(
        [&](const mm::TimeSeriesPoint& sys,
            const std::vector<mm::TimeSeriesPoint>& procs,
            const std::vector<mm::CoreTimeSeriesPoint>& cores) {
            if (sys.scope == "system" && !procs.empty() && !cores.empty()) {
                tick_count.fetch_add(1);
            }
        });
    session.set_live_event_callback([&](const mm::EventRecord&) {
        event_count.fetch_add(1);
    });

    session.start();
    {
        mm::EventScope scope(session.emitter(), "live_phase");
        std::this_thread::sleep_for(std::chrono::milliseconds(90));
    }
    auto data = session.finalize();
    MM_CHECK(tick_count.load() >= 2);
    MM_CHECK(event_count.load() >= 2);
    MM_CHECK(!data.timeseries.empty());
}

MM_TEST(split_child_programs_attaches_descendants_running_other_programs_as_roles) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    cfg.attach_self = false;
    cfg.split_child_programs = true;

    mm::LabSession session("split_children_test", cfg);
    session.start();

    mm::ExternalCommandSpec spec;
    spec.role = "launcher";
    spec.input_id = "split_0";
    spec.argv = {"/bin/sh", "-c", "sleep 0.4; true"};
    const auto res = mm::run_external_command(session, spec);
    const auto data = session.finalize();
    MM_CHECK(res.exit_code == 0);

    bool saw_launcher = false;
    bool saw_child_role = false;
    for (const auto& pt : data.timeseries) {
        if (pt.scope != "process") continue;
        if (pt.role == "launcher") saw_launcher = true;
        if (pt.role.rfind("sleep:", 0) == 0) saw_child_role = true;
    }
    MM_CHECK(saw_launcher);
    MM_CHECK(saw_child_role);
}

MM_TEST(timeseries_csv_exports_fault_and_shmem_columns) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    mm::LabSession session("fault_columns_test", cfg);
    session.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    auto report = mm::analyze_session(session.finalize());

    const std::string out_dir = "/tmp/mm_unit_fault_cols_" + std::to_string(::getpid());
    MM_CHECK(mm::exporters::export_all(report, out_dir));
    std::ifstream csv(out_dir + "/timeseries.csv");
    std::string header;
    std::getline(csv, header);
    MM_CHECK(header.find("major_faults_delta") != std::string::npos);
    MM_CHECK(header.find("minor_faults_delta") != std::string::npos);
    MM_CHECK(header.find("mem_available_kb") != std::string::npos);
    MM_CHECK(header.find("shmem_kb") != std::string::npos);
    std::ifstream json(out_dir + "/isolation_report.json");
    const std::string text((std::istreambuf_iterator<char>(json)), std::istreambuf_iterator<char>());
    MM_CHECK(text.find("\"major_faults\"") != std::string::npos);
    std::filesystem::remove_all(out_dir);
}

MM_TEST(ring_buffer_spills_automatically_without_dropping_samples) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 10;
    cfg.ring_buffer_capacity = 4;
    mm::LabSession session("spill_test", cfg);
    session.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(160));
    auto data = session.finalize();
    MM_CHECK(data.dropped_samples == 0);
    MM_CHECK(data.timeseries.size() >= 10);
}

MM_TEST(engine_spawn_and_ready_populate_l2_static_pss) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 15;
    cfg.attach_self = true;
    mm::LabSession session("l2_test", cfg);
    session.start();
    session.emitter().emit(mm::EventKind::EngineSpawn, "engine_init", mm::IsolationLayer::EngineStatic);
    std::this_thread::sleep_for(std::chrono::milliseconds(70));
    session.emitter().emit(mm::EventKind::EngineReady, "engine_ready", mm::IsolationLayer::EngineStatic);
    auto report = mm::analyze_session(session.finalize());
    MM_CHECK(report.phases.contains("engine_init"));
    MM_CHECK(report.isolation.l2_engine_static_pss_mb > 0.0);
}

MM_TEST(missing_budget_phase_fails_explicitly_instead_of_global_fallback) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    mm::LabSession session("missing_phase_budget", cfg);
    session.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    mm::ResourceBudget b;
    b.name = "decode_budget";
    b.phase = "nonexistent_phase";
    b.max_pss_mb = 999999.0;
    auto report = mm::analyze_session(session.finalize(), {b});
    MM_CHECK(!report.all_assertions_passed);
    MM_CHECK(!report.assertions.empty());
    MM_CHECK(report.assertions[0].metric_name == "phase_missing:nonexistent_phase");
}

MM_TEST(ndjson_unescapes_newlines_and_tabs_properly) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    cfg.attach_self = false;
    mm::LabSession session("ndjson_escape_test", cfg);
    session.start();
    mm::ExternalCommandSpec spec;
    spec.role = "esc_tool";
    spec.argv = {
        "/bin/sh",
        "-c",
        "printf '%s\\n' '{\"ev\":\"input.end\",\"input_id\":\"k1\",\"output\":\"line1\\nline2\\tok\",\"e2e_ms\":12.5}' > /proc/self/fd/$MM_EVENT_FD",
    };
    const auto res = mm::run_external_command(session, spec);
    const auto data = session.finalize();
    MM_CHECK(res.exit_code == 0);
    MM_CHECK(data.io_records.size() == 1);
    MM_CHECK(data.io_records[0].output_text == "line1\nline2\tok");
}
