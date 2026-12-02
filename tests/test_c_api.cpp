#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "machinemetrics/c_api.h"
#include "test_framework.hpp"

MM_TEST(c_api_device_and_session_lifecycle) {
    mm_device_summary_c summary{};
    MM_CHECK(mm_analyze_device_summary("/", &summary) == 0);
    MM_CHECK(summary.physical_cores >= 1);
    MM_CHECK(summary.logical_threads >= summary.physical_cores);
    MM_CHECK(summary.ram_total_bytes > 0);

    std::vector<char> json_buf(32768);
    const int64_t written = mm_analyze_device_json("/", json_buf.data(), json_buf.size());
    MM_CHECK(written > 0);
    MM_CHECK(std::string(json_buf.data()).find("\"physical_cores\"") != std::string::npos);

    mm_session_t* s = mm_session_create("c_api_unit_test", 20, 1);
    MM_CHECK(s != nullptr);
    MM_CHECK(mm_session_start(s) == 0);
    MM_CHECK(mm_session_calibrate_baseline(s, 60) == 0);
    MM_CHECK(mm_session_emit_event(s, "phase.start", "infer", "engine", "", 0, "q0") == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    MM_CHECK(mm_session_emit_event(s, "phase.end", "infer", "engine", "", 0, "q0") == 0);

    mm_io_record_c io{};
    io.tool_name = "c_tool";
    io.run_idx = 0;
    io.is_warmup = 0;
    io.input_id = "q0";
    io.input_summary = "hello";
    io.output_text = "world";
    io.status_ok = 1;
    io.e2e_ms = 55.0;
    io.ttft_ms = 12.0;
    io.has_engine_timings = 1;
    io.engine_timings.prompt_tokens = 10;
    io.engine_timings.output_tokens = 20;
    io.engine_timings.prompt_ms = 10.0;
    io.engine_timings.decode_ms = 40.0;
    MM_CHECK(mm_session_record_io(s, &io) == 0);

    const std::string out_dir = "/tmp/mm_c_api_test_" + std::to_string(::getpid());
    MM_CHECK(mm_session_finalize_and_export(s, out_dir.c_str()) == 0);
    mm_session_destroy(s);

    MM_CHECK(std::filesystem::exists(out_dir + "/device_profile.json"));
    MM_CHECK(std::filesystem::exists(out_dir + "/isolation_report.json"));
    MM_CHECK(std::filesystem::exists(out_dir + "/tables.tex"));

    std::filesystem::remove_all(out_dir);
}
