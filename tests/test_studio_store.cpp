#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "session_store.hpp"
#include "test_framework.hpp"

namespace {

namespace fs = std::filesystem;

fs::path make_temp_store_dir(const std::string& tag) {
    fs::path dir = fs::temp_directory_path() /
                   ("mm_studio_store_test_" + tag + "_" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace

MM_TEST(studio_session_create_save_load_duplicate_delete_roundtrip) {
    const fs::path root = make_temp_store_dir("roundtrip");
    mm::studio::SharedStudioState st;
    std::string err;

    const std::string id = mm::studio::create_session(root, "Lab Benchmark Alpha", st, err);
    MM_CHECK(!id.empty());
    MM_CHECK(st.active_session_name == "Lab Benchmark Alpha");

    // Mutate workspace state (code, inputs, language, chart visibility, plot series)
    st.config.language = mm::studio::CodeLanguage::NodeJs;
    st.config.mode = mm::studio::RunMode::CleanLab;
    st.config.sampling_interval_ms = 50;
    st.config.baseline_ms = 600;
    st.code_buffer = "import fs from 'fs';\nconsole.log('utf8 ok: cafe - test');\n";
    st.inputs = {
        {"p1", "First prompt"},
        {"p2", "Second prompt with \"quotes\" and newline\nline2"},
    };
    st.chart_vis.sys_cpu = false;
    st.chart_vis.disk_write_kbps = true;
    st.chart_vis.thread_freq = true;
    st.live_series.ts_s = {0.0, 0.5, 1.0};
    st.live_series.sys_cpu_pct = {10.0, 45.0, 30.0};
    st.live_series.proc_cpu_phys_pct = {0.0, 80.5, 42.0};
    st.live_series.proc_pss_mb = {120.0, 512.5, 510.0};
    st.live_series.proc_anon_mb = {40.0, 200.0, 198.0};
    st.live_series.proc_file_mb = {80.0, 312.5, 312.0};
    st.live_series.disk_read_kbps = {0.0, 1024.0, 0.0};
    st.live_series.disk_write_kbps = {0.0, 64.0, 12.0};
    st.live_series.power_w = {12.5, 38.2, 22.0};
    st.live_series.temp_c = {41.0, 55.5, 48.0};
    st.live_series.latest_core_util_pct = {12.0, 88.0, 50.0, 20.0};
    st.live_series.latest_core_freq_mhz = {3800.0, 4400.0, 4100.0, 3900.0};

    mm::EventRecord ev;
    ev.ts_rel_ms = 500.0;
    ev.kind = mm::EventKind::TokenFirst;
    ev.phase = "decode";
    ev.role = "engine";
    ev.detail = "first_tok";
    st.live_series.events.push_back(ev);

    MM_CHECK(mm::studio::save_session(root, st, err));

    // Reload into a brand-new state object (simulating app restart)
    mm::studio::SharedStudioState reloaded;
    MM_CHECK(mm::studio::load_session(root, id, reloaded, err));
    MM_CHECK(reloaded.active_session_id == id);
    MM_CHECK(reloaded.active_session_name == "Lab Benchmark Alpha");
    MM_CHECK(reloaded.config.language == mm::studio::CodeLanguage::NodeJs);
    MM_CHECK(reloaded.config.mode == mm::studio::RunMode::CleanLab);
    MM_CHECK(reloaded.config.sampling_interval_ms == 50);
    MM_CHECK(reloaded.config.baseline_ms == 600);
    MM_CHECK(reloaded.code_buffer == st.code_buffer);
    MM_CHECK(reloaded.inputs.size() == 2u);
    MM_CHECK(reloaded.inputs[1].payload == st.inputs[1].payload);
    MM_CHECK(!reloaded.chart_vis.sys_cpu);
    MM_CHECK(reloaded.chart_vis.disk_write_kbps);
    MM_CHECK(reloaded.chart_vis.thread_freq);
    MM_CHECK(reloaded.live_series.ts_s.size() == 3u);
    MM_CHECK(std::fabs(reloaded.live_series.proc_pss_mb[1] - 512.5) < 0.01);
    MM_CHECK(reloaded.live_series.latest_core_freq_mhz.size() == 4u);
    MM_CHECK(reloaded.live_series.events.size() == 1u);
    MM_CHECK(reloaded.live_series.events[0].kind == mm::EventKind::TokenFirst);
    MM_CHECK(reloaded.live_series.events[0].phase == "decode");

    // Duplicate & list
    const std::string dup_id = mm::studio::duplicate_session(root, id, err);
    MM_CHECK(!dup_id.empty());
    MM_CHECK(dup_id != id);

    const auto listed = mm::studio::list_sessions(root);
    MM_CHECK(listed.size() == 2u);

    // Delete both
    MM_CHECK(mm::studio::delete_session(root, id, err));
    MM_CHECK(mm::studio::delete_session(root, dup_id, err));
    MM_CHECK(mm::studio::list_sessions(root).empty());

    std::error_code ec;
    fs::remove_all(root, ec);
}

MM_TEST(studio_load_script_autodetects_language) {
    const fs::path root = make_temp_store_dir("script");
    const fs::path mjs_path = root / "sample.mjs";
    {
        std::ofstream out(mjs_path);
        out << "console.log('hello');\n";
    }

    std::string code;
    mm::studio::CodeLanguage lang = mm::studio::CodeLanguage::Python;
    bool detected = false;
    std::string err;
    MM_CHECK(mm::studio::load_script_from_file(mjs_path.string(), code, lang, detected, err));
    MM_CHECK(detected);
    MM_CHECK(lang == mm::studio::CodeLanguage::NodeJs);
    MM_CHECK(code == "console.log('hello');\n");

    std::error_code ec;
    fs::remove_all(root, ec);
}
