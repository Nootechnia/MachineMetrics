#include "code_runner.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>

#include "machinemetrics/util/json_reader.hpp"
#include "machinemetrics/util/json_writer.hpp"

namespace mm::studio {
namespace {

namespace fs = std::filesystem;

void push_live_tick(SharedStudioState& state,
                    const TimeSeriesPoint& sys,
                    const std::vector<TimeSeriesPoint>& procs,
                    const std::vector<CoreTimeSeriesPoint>& cores) {
    std::lock_guard<std::mutex> lock(state.data_mutex);
    auto& s = state.live_series;
    const double t_s = sys.ts_rel_ms / 1000.0;
    s.ts_s.push_back(t_s);
    s.sys_cpu_pct.push_back(sys.cpu_total_pct);

    double proc_cpu = 0.0;
    double pss_mb = 0.0;
    double anon_mb = 0.0;
    double file_mb = 0.0;
    double disk_r = 0.0;
    double disk_w = 0.0;
    for (const auto& p : procs) {
        proc_cpu += p.cpu_norm_phys_pct;
        pss_mb += static_cast<double>(p.pss_kb) / 1024.0;
        anon_mb += static_cast<double>(p.pss_anon_kb) / 1024.0;
        file_mb += static_cast<double>(p.pss_file_kb) / 1024.0;
        disk_r += p.io_read_kbps;
        disk_w += p.io_write_kbps;
    }

    s.proc_cpu_phys_pct.push_back(proc_cpu);
    s.proc_pss_mb.push_back(pss_mb);
    s.proc_anon_mb.push_back(anon_mb);
    s.proc_file_mb.push_back(file_mb);
    s.disk_read_kbps.push_back(disk_r > 0.0 ? disk_r : sys.io_read_kbps);
    s.disk_write_kbps.push_back(disk_w > 0.0 ? disk_w : sys.io_write_kbps);
    s.power_w.push_back(sys.power_rapl_w > 0.0 ? sys.power_rapl_w : sys.power_gpu_w);
    s.temp_c.push_back(sys.temp_c);

    if (!cores.empty()) {
        s.latest_core_util_pct.resize(cores.size());
        s.latest_core_freq_mhz.resize(cores.size());
        for (std::size_t i = 0; i < cores.size(); ++i) {
            s.latest_core_util_pct[i] = cores[i].util_pct;
            s.latest_core_freq_mhz[i] = cores[i].freq_mhz;
        }
    }
}

void populate_series_from_session(SharedStudioState& state, const SessionData& data) {
    std::lock_guard<std::mutex> lock(state.data_mutex);
    auto& s = state.live_series;
    s.clear();
    s.events = data.events;

    std::map<uint64_t, std::vector<const TimeSeriesPoint*>> procs_by_ts;
    for (const auto& pt : data.timeseries) {
        if (pt.scope == "process") {
            procs_by_ts[pt.timestamp_ns].push_back(&pt);
        }
    }

    for (const auto& pt : data.timeseries) {
        if (pt.scope != "system") continue;
        s.ts_s.push_back(pt.ts_rel_ms / 1000.0);
        s.sys_cpu_pct.push_back(pt.cpu_total_pct);

        double proc_cpu = 0.0, pss_mb = 0.0, anon_mb = 0.0, file_mb = 0.0, dr = 0.0, dw = 0.0;
        if (auto it = procs_by_ts.find(pt.timestamp_ns); it != procs_by_ts.end()) {
            for (const auto* p : it->second) {
                proc_cpu += p->cpu_norm_phys_pct;
                pss_mb += static_cast<double>(p->pss_kb) / 1024.0;
                anon_mb += static_cast<double>(p->pss_anon_kb) / 1024.0;
                file_mb += static_cast<double>(p->pss_file_kb) / 1024.0;
                dr += p->io_read_kbps;
                dw += p->io_write_kbps;
            }
        }
        s.proc_cpu_phys_pct.push_back(proc_cpu);
        s.proc_pss_mb.push_back(pss_mb);
        s.proc_anon_mb.push_back(anon_mb);
        s.proc_file_mb.push_back(file_mb);
        s.disk_read_kbps.push_back(dr > 0.0 ? dr : pt.io_read_kbps);
        s.disk_write_kbps.push_back(dw > 0.0 ? dw : pt.io_write_kbps);
        s.power_w.push_back(pt.power_rapl_w > 0.0 ? pt.power_rapl_w : pt.power_gpu_w);
        s.temp_c.push_back(pt.temp_c);
    }

    if (!data.core_timeseries.empty()) {
        // The session's closing snapshot is taken a fraction of a millisecond after the
        // previous sample, so its per-core deltas read as 0%. Use the most recent sample
        // that covers a real sampling interval instead.
        std::vector<double> sample_ts;
        for (const auto& cp : data.core_timeseries) {
            if (sample_ts.empty() || cp.ts_rel_ms != sample_ts.back()) sample_ts.push_back(cp.ts_rel_ms);
        }
        double last_ts = sample_ts.back();
        constexpr double kMinIntervalMs = 1.0;
        for (std::size_t k = sample_ts.size(); k-- > 1;) {
            if (sample_ts[k] - sample_ts[k - 1] >= kMinIntervalMs) {
                last_ts = sample_ts[k];
                break;
            }
        }
        for (const auto& cp : data.core_timeseries) {
            if (cp.ts_rel_ms == last_ts) {
                s.latest_core_util_pct.push_back(cp.util_pct);
                s.latest_core_freq_mhz.push_back(cp.freq_mhz);
            }
        }
    }
}

std::string write_inputs_jsonl(const std::vector<InputRow>& inputs, const fs::path& dir) {
    const fs::path p = dir / "inputs.jsonl";
    std::ofstream out(p);
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const std::string id = inputs[i].id.empty() ? ("input_" + std::to_string(i)) : inputs[i].id;
        out << "{\"id\":" << util::json_string(id)
            << ",\"payload\":" << util::json_string(inputs[i].payload) << "}\n";
    }
    return p.string();
}

}  // namespace

std::string default_template_for(CodeLanguage lang) {
    switch (lang) {
        case CodeLanguage::Python:
            return R"(import json, math, os, time

ev_fd = int(os.environ.get("MM_EVENT_FD", "-1"))
def emit(obj):
    if ev_fd >= 0:
        os.write(ev_fd, (json.dumps(obj) + "\n").encode("utf-8"))

inputs_path = os.environ["MM_INPUTS_FILE"]
with open(inputs_path, "r", encoding="utf-8") as f:
    inputs = [json.loads(line) for line in f if line.strip()]

for idx, item in enumerate(inputs):
    inp_id = item["id"]
    payload = item["payload"]
    emit({"ev": "input.begin", "run": idx, "input_id": inp_id, "input_summary": payload[:80]})

    emit({"ev": "phase.start", "phase": "prefill"})
    t0 = time.perf_counter()
    # Replace with your model/engine prefill or HTTP call
    buf = bytearray(8 * 1024 * 1024)
    acc = sum(math.sin(i) for i in range(150000))
    t1 = time.perf_counter()
    emit({"ev": "phase.end", "phase": "prefill"})

    emit({"ev": "token.first"})
    emit({"ev": "phase.start", "phase": "decode"})
    time.sleep(0.08)
    t2 = time.perf_counter()
    emit({"ev": "phase.end", "phase": "decode"})

    output = f"processed({payload}) score={acc:.2f} mem={len(buf)//1048576}MB"
    print(f"[{inp_id}] {output}", flush=True)
    emit({
        "ev": "input.end",
        "run": idx,
        "input_id": inp_id,
        "status": "ok",
        "output": output,
        "tokens_in": max(1, len(payload.split())),
        "tokens_out": 16,
        "engine_prompt_ms": (t1 - t0) * 1000.0,
        "engine_decode_ms": (t2 - t1) * 1000.0,
    })
)";
        case CodeLanguage::NodeJs:
            return R"(import fs from "fs";

const evFd = process.env.MM_EVENT_FD ? Number(process.env.MM_EVENT_FD) : -1;
const emit = (obj) => {
  if (evFd >= 0) fs.writeSync(evFd, JSON.stringify(obj) + "\n");
};

const lines = fs.readFileSync(process.env.MM_INPUTS_FILE, "utf-8")
  .split("\n").filter(Boolean).map((l) => JSON.parse(l));

for (let i = 0; i < lines.length; i++) {
  const { id, payload } = lines[i];
  emit({ ev: "input.begin", run: i, input_id: id, input_summary: payload.slice(0, 80) });

  emit({ ev: "phase.start", phase: "prefill" });
  const t0 = performance.now();
  const arr = new Float64Array(500_000);
  for (let k = 0; k < arr.length; k++) arr[k] = Math.sqrt(k);
  const t1 = performance.now();
  emit({ ev: "phase.end", phase: "prefill" });

  emit({ ev: "token.first" });
  emit({ ev: "phase.start", phase: "decode" });
  await new Promise((r) => setTimeout(r, 60));
  const t2 = performance.now();
  emit({ ev: "phase.end", phase: "decode" });

  const out = `node_out(${payload}) last=${arr[arr.length - 1].toFixed(2)}`;
  console.log(`[${id}] ${out}`);
  emit({
    ev: "input.end",
    run: i,
    input_id: id,
    status: "ok",
    output: out,
    tokens_in: payload.split(/\s+/).length,
    tokens_out: 16,
    engine_prompt_ms: t1 - t0,
    engine_decode_ms: t2 - t1,
  });
}
)";
        case CodeLanguage::Cpp20:
            return R"(#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "machinemetrics/util/json_reader.hpp"
#include "machinemetrics/util/json_writer.hpp"

int main() {
    const char* fd_env = std::getenv("MM_EVENT_FD");
    const int ev_fd = fd_env ? std::atoi(fd_env) : -1;
    auto emit = [&](const std::string& json_line) {
        if (ev_fd >= 0) {
            const std::string msg = json_line + "\n";
            (void)::write(ev_fd, msg.data(), msg.size());
        }
    };

    const char* inp_path = std::getenv("MM_INPUTS_FILE");
    std::ifstream in(inp_path ? inp_path : "");
    std::string line;
    int idx = 0;
    while (std::getline(in, line)) {
        auto parsed = mm::util::parse_json(line);
        if (!parsed) continue;
        const std::string id = parsed->get_string("id", "in_" + std::to_string(idx));
        const std::string payload = parsed->get_string("payload", "");

        emit("{\"ev\":\"input.begin\",\"run\":" + std::to_string(idx) +
             ",\"input_id\":" + mm::util::json_string(id) + "}");
        emit("{\"ev\":\"phase.start\",\"phase\":\"prefill\"}");
        std::vector<double> buf(1'000'000, 1.0);
        volatile double acc = 0.0;
        for (std::size_t i = 0; i < buf.size(); ++i) acc += std::sin(static_cast<double>(i));
        emit("{\"ev\":\"phase.end\",\"phase\":\"prefill\"}");

        emit("{\"ev\":\"token.first\"}");
        emit("{\"ev\":\"phase.start\",\"phase\":\"decode\"}");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        emit("{\"ev\":\"phase.end\",\"phase\":\"decode\"}");

        const std::string out = "cpp_out(" + payload + ") sum=" + std::to_string(acc);
        std::cout << "[" << id << "] " << out << "\n";
        emit("{\"ev\":\"input.end\",\"run\":" + std::to_string(idx) +
             ",\"input_id\":" + mm::util::json_string(id) +
             ",\"status\":\"ok\",\"output\":" + mm::util::json_string(out) +
             ",\"tokens_in\":8,\"tokens_out\":16,\"engine_prompt_ms\":12.0,\"engine_decode_ms\":50.0}");
        ++idx;
    }
    return 0;
}
)";
        case CodeLanguage::Shell:
            return R"(#!/usr/bin/env bash
set -euo pipefail
idx=0
while IFS= read -r line; do
  printf '{"ev":"input.begin","run":%d,"input_id":"in_%d"}\n' "$idx" "$idx" > /proc/self/fd/"$MM_EVENT_FD"
  printf '{"ev":"phase.start","phase":"compute"}\n' > /proc/self/fd/"$MM_EVENT_FD"
  sleep 0.08
  printf '{"ev":"phase.end","phase":"compute"}\n' > /proc/self/fd/"$MM_EVENT_FD"
  echo "processed line $idx: $line"
  printf '{"ev":"input.end","run":%d,"input_id":"in_%d","status":"ok","output":"ok"}\n' "$idx" "$idx" > /proc/self/fd/"$MM_EVENT_FD"
  idx=$((idx + 1))
done < "$MM_INPUTS_FILE"
)";
    }
    return {};
}

bool import_inputs_from_file(const std::string& path,
                             std::vector<InputRow>& out,
                             std::string& err) {
    std::ifstream in(path);
    if (!in.is_open()) {
        err = "Could not open file: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();

    if (const auto parsed = util::parse_json(content); parsed && parsed->is_array()) {
        std::vector<InputRow> loaded;
        std::size_t idx = 0;
        for (const auto& item : parsed->as_array()) {
            if (item.is_string()) {
                loaded.push_back({"input_" + std::to_string(idx++), item.as_string()});
            } else if (item.is_object()) {
                const std::string id = item.get_string("id", "input_" + std::to_string(idx++));
                std::string payload = item.get_string("payload", "");
                if (payload.empty()) payload = item.get_string("prompt", "");
                if (payload.empty()) payload = item.get_string("text", "");
                loaded.push_back({id, payload});
            }
        }
        if (!loaded.empty()) {
            out = std::move(loaded);
            return true;
        }
    }

    // Fallback: line-by-line plain text
    std::vector<InputRow> loaded;
    std::istringstream lines(content);
    std::string line;
    std::size_t idx = 0;
    while (std::getline(lines, line)) {
        if (line.empty()) continue;
        loaded.push_back({"line_" + std::to_string(idx++), line});
    }
    if (loaded.empty()) {
        err = "No inputs found in " + path;
        return false;
    }
    out = std::move(loaded);
    return true;
}

void run_studio_experiment(SharedStudioState& state) {
    StudioConfig cfg;
    std::vector<InputRow> inputs;
    std::string code;
    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        cfg = state.config;
        inputs = state.inputs;
        code = state.code_buffer;
        state.live_series.clear();
        state.console_log.clear();
        state.status_banner = "Preparing workspace...";
    }

    state.running.store(true);
    state.clean_mode_active.store(cfg.mode == RunMode::CleanLab);

    const fs::path work_dir = fs::path("/tmp") / ("mm_studio_work_" + std::to_string(::getpid()));
    std::error_code ec;
    fs::create_directories(work_dir, ec);
    const std::string inputs_file = write_inputs_jsonl(inputs, work_dir);

    std::vector<std::string> argv;
    bool build_ok = true;
    std::string build_log;

    if (cfg.language == CodeLanguage::Python) {
        const fs::path script = work_dir / "tool.py";
        std::ofstream(script) << code;
        argv = {"python3", "-u", script.string()};
    } else if (cfg.language == CodeLanguage::NodeJs) {
        const fs::path script = work_dir / "tool.mjs";
        std::ofstream(script) << code;
        argv = {"node", script.string()};
    } else if (cfg.language == CodeLanguage::Shell) {
        const fs::path script = work_dir / "tool.sh";
        std::ofstream(script) << code;
        argv = {"/bin/bash", script.string()};
    } else if (cfg.language == CodeLanguage::Cpp20) {
        {
            std::lock_guard<std::mutex> lock(state.data_mutex);
            state.status_banner = "Compiling C++20 tool...";
        }
        const fs::path src_file = work_dir / "tool.cpp";
        const fs::path bin_file = work_dir / "tool_bin";
        std::ofstream(src_file) << code;

        std::string inc_dir = MM_INCLUDE_DIR;
        std::string lib_path = std::string(MM_BUILD_DIR) + "/libmachinemetrics.a";
        const std::string compile_cmd =
            "g++ -std=c++20 -O2 -I\"" + inc_dir + "\" \"" + src_file.string() + "\" \"" +
            lib_path + "\" -pthread -o \"" + bin_file.string() + "\" 2>&1";

        FILE* pipe = ::popen(compile_cmd.c_str(), "r");
        if (pipe) {
            char buf[512];
            while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
                build_log += buf;
            }
            const int rc = ::pclose(pipe);
            build_ok = (rc == 0);
        } else {
            build_ok = false;
            build_log = "Failed to launch g++ compiler.\n";
        }
        argv = {bin_file.string()};
    }

    if (!build_ok) {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        state.console_log = "=== Build Error ===\n" + build_log;
        state.status_banner = "Compilation failed";
        state.clean_mode_active.store(false);
        state.running.store(false);
        return;
    }

    SessionConfig scfg;
    scfg.sampling_interval_ms = static_cast<uint32_t>(std::max(5, cfg.sampling_interval_ms));
    scfg.record_per_core = true;
    scfg.attach_self = false;

    LabSession session(cfg.experiment_id, state.device, scfg);
    if (cfg.attached_pid > 0) {
        session.attach_process(static_cast<pid_t>(cfg.attached_pid),
                               cfg.attached_role.empty() ? "attached" : cfg.attached_role,
                               true, false);
    }

    if (cfg.mode == RunMode::LiveMonitor) {
        session.set_live_tick_callback(
            [&](const TimeSeriesPoint& sys,
                const std::vector<TimeSeriesPoint>& procs,
                const std::vector<CoreTimeSeriesPoint>& cores) {
                push_live_tick(state, sys, procs, cores);
            });
        session.set_live_event_callback([&](const EventRecord& ev) {
            std::lock_guard<std::mutex> lock(state.data_mutex);
            state.live_series.events.push_back(ev);
        });
    }

    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        state.status_banner =
            cfg.mode == RunMode::CleanLab
                ? "Running in CLEAN LAB mode (GUI redraws paused)..."
                : "Running in LIVE MONITOR mode...";
    }

    session.start();
    if (cfg.baseline_ms > 0) {
        session.calibrate_baseline(static_cast<uint32_t>(cfg.baseline_ms));
    }

    ExternalCommandSpec spec;
    spec.argv = std::move(argv);
    spec.role = "code_lab_tool";
    spec.input_id = "code_lab";
    spec.env["MM_INPUTS_FILE"] = inputs_file;
    spec.enable_event_pipe = true;

    const auto cmd_res = run_external_command(session, spec);

    std::vector<ResourceBudget> budgets;
    if (cfg.enable_budgets) {
        ResourceBudget rb;
        rb.name = "studio_budget";
        if (cfg.budget_max_pss_mb > 0.0) rb.max_pss_mb = cfg.budget_max_pss_mb;
        if (cfg.budget_max_e2e_ms > 0.0) rb.max_e2e_ms = cfg.budget_max_e2e_ms;
        budgets.push_back(std::move(rb));
    }

    auto data = session.finalize();
    auto report = analyze_session(std::move(data), budgets);

    if (cfg.mode == RunMode::CleanLab) {
        populate_series_from_session(state, report.session);
    }

    std::string export_msg;
    if (cfg.auto_export && !cfg.output_dir.empty()) {
        if (exporters::export_all(report, cfg.output_dir)) {
            export_msg = " | Exported -> " + cfg.output_dir;
        } else {
            export_msg = " | Export failed";
        }
    }

    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        state.console_log = build_log;
        if (!cmd_res.stdout_text.empty()) {
            state.console_log += "=== STDOUT ===\n" + cmd_res.stdout_text + "\n";
        }
        if (!cmd_res.stderr_text.empty()) {
            state.console_log += "=== STDERR ===\n" + cmd_res.stderr_text + "\n";
        }
        state.last_export_dir = cfg.output_dir;
        state.status_banner =
            "Done (exit=" + std::to_string(cmd_res.exit_code) +
            ", events=" + std::to_string(cmd_res.received_events) +
            ", assertions=" + (report.all_assertions_passed ? "PASS" : "FAIL") + ")" + export_msg;
        state.last_report = std::move(report);
    }

    fs::remove_all(work_dir, ec);
    state.needs_session_save.store(true);
    state.clean_mode_active.store(false);
    state.running.store(false);
}

void run_studio_calibration(SharedStudioState& state) {
    StudioConfig cfg;
    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        cfg = state.config;
        state.live_series.clear();
        state.status_banner = "Calibrating baseline (L0/L1)...";
    }
    state.running.store(true);

    SessionConfig scfg;
    scfg.sampling_interval_ms = static_cast<uint32_t>(std::max(5, cfg.sampling_interval_ms));
    scfg.record_per_core = true;
    scfg.attach_self = true;

    LabSession session("studio_calibration", state.device, scfg);
    session.set_live_tick_callback(
        [&](const TimeSeriesPoint& sys,
            const std::vector<TimeSeriesPoint>& procs,
            const std::vector<CoreTimeSeriesPoint>& cores) {
            push_live_tick(state, sys, procs, cores);
        });

    session.start();
    session.calibrate_baseline(static_cast<uint32_t>(std::max(300, cfg.baseline_ms)));
    auto data = session.finalize();
    auto report = analyze_session(std::move(data));

    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        state.status_banner =
            "Calibration complete (L0 CPU=" + util::json_double(report.isolation.l0_baseline_cpu_pct, 1) +
            "%, Power=" + util::json_double(report.isolation.l0_baseline_power_w, 2) + "W)";
        state.last_report = std::move(report);
    }
    state.needs_session_save.store(true);
    state.running.store(false);
}

}  // namespace mm::studio
