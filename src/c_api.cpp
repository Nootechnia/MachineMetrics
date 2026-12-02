#include "machinemetrics/c_api.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

#include "machinemetrics/core/session.hpp"
#include "machinemetrics/device/device_analyzer.hpp"
#include "machinemetrics/exporters/exporters.hpp"
#include "machinemetrics/isolation/analyzer.hpp"

struct mm_session {
    std::unique_ptr<mm::LabSession> impl;
};

namespace {

mm::EventKind parse_event_kind(const char* kind) {
    if (!kind) return mm::EventKind::Custom;
    const std::string s(kind);
    if (s == "baseline.start") return mm::EventKind::BaselineStart;
    if (s == "baseline.end") return mm::EventKind::BaselineEnd;
    if (s == "engine.spawn") return mm::EventKind::EngineSpawn;
    if (s == "engine.ready") return mm::EventKind::EngineReady;
    if (s == "engine.exit") return mm::EventKind::EngineExit;
    if (s == "model.load_start") return mm::EventKind::ModelLoadStart;
    if (s == "model.load_end") return mm::EventKind::ModelLoadEnd;
    if (s == "input.begin") return mm::EventKind::InputBegin;
    if (s == "input.end") return mm::EventKind::InputEnd;
    if (s == "phase.start") return mm::EventKind::PhaseStart;
    if (s == "phase.end") return mm::EventKind::PhaseEnd;
    if (s == "token.first") return mm::EventKind::TokenFirst;
    if (s == "token.tick") return mm::EventKind::TokenTick;
    if (s == "disk.checkpoint") return mm::EventKind::DiskCheckpoint;
    if (s == "idle.start") return mm::EventKind::IdleStart;
    if (s == "idle.evict") return mm::EventKind::IdleEvict;
    if (s == "idle.wake") return mm::EventKind::IdleWake;
    return mm::EventKind::Custom;
}

}  // namespace

extern "C" {

int mm_analyze_device_summary(const char* mount_path, mm_device_summary_c* out_summary) {
    if (!out_summary) return -1;
    try {
        const std::string mount = (mount_path && mount_path[0] != '\0') ? mount_path : "/";
        const auto dev = mm::analyze_device(mount);
        out_summary->sockets = dev.cpu.sockets;
        out_summary->physical_cores = dev.cpu.physical_cores;
        out_summary->logical_threads = dev.cpu.logical_threads;
        out_summary->smt_factor = dev.cpu.smt_factor;
        out_summary->ram_total_bytes = dev.memory.total_bytes;
        out_summary->ram_available_bytes = dev.memory.available_initial_bytes;
        out_summary->block_device_count = static_cast<uint32_t>(dev.block_devices.size());
        out_summary->gpu_count = static_cast<uint32_t>(dev.gpus.size());
        return 0;
    } catch (...) {
        return -2;
    }
}

int64_t mm_analyze_device_json(const char* mount_path, char* out_buf, size_t out_buf_size) {
    if (!out_buf || out_buf_size == 0) return -1;
    try {
        const std::string mount = (mount_path && mount_path[0] != '\0') ? mount_path : "/";
        const std::string json = mm::to_json(mm::analyze_device(mount));
        if (json.size() + 1 > out_buf_size) {
            return -static_cast<int64_t>(json.size() + 1);
        }
        std::memcpy(out_buf, json.data(), json.size());
        out_buf[json.size()] = '\0';
        return static_cast<int64_t>(json.size());
    } catch (...) {
        return -1;
    }
}

mm_session_t* mm_session_create(const char* experiment_id,
                                uint32_t sampling_interval_ms,
                                int attach_self) {
    try {
        mm::SessionConfig cfg;
        cfg.sampling_interval_ms = sampling_interval_ms > 0 ? sampling_interval_ms : 25U;
        cfg.attach_self = (attach_self != 0);

        auto* handle = new mm_session();
        handle->impl = std::make_unique<mm::LabSession>(
            experiment_id ? std::string(experiment_id) : std::string("c_api_session"),
            cfg);
        return handle;
    } catch (...) {
        return nullptr;
    }
}

void mm_session_destroy(mm_session_t* session) {
    delete session;
}

int mm_session_start(mm_session_t* session) {
    if (!session || !session->impl) return -1;
    try {
        session->impl->start();
        return 0;
    } catch (...) {
        return -2;
    }
}

int mm_session_calibrate_baseline(mm_session_t* session, uint32_t duration_ms) {
    if (!session || !session->impl) return -1;
    try {
        session->impl->calibrate_baseline(duration_ms);
        return 0;
    } catch (...) {
        return -2;
    }
}

int mm_session_attach_pid(mm_session_t* session,
                          int32_t pid,
                          const char* role,
                          int include_children) {
    if (!session || !session->impl || pid <= 0) return -1;
    try {
        session->impl->attach_process(
            static_cast<pid_t>(pid),
            role ? std::string(role) : std::string("target"),
            include_children != 0,
            false);
        return 0;
    } catch (...) {
        return -2;
    }
}

int mm_session_detach_pid(mm_session_t* session, int32_t pid) {
    if (!session || !session->impl || pid <= 0) return -1;
    try {
        session->impl->detach_process(static_cast<pid_t>(pid));
        return 0;
    } catch (...) {
        return -2;
    }
}

int mm_session_emit_event(mm_session_t* session,
                          const char* kind,
                          const char* phase,
                          const char* role,
                          const char* detail,
                          int32_t run_idx,
                          const char* input_id) {
    if (!session || !session->impl) return -1;
    try {
        const mm::EventKind ev_kind = parse_event_kind(kind);
        if (ev_kind == mm::EventKind::DiskCheckpoint && detail && detail[0] != '\0') {
            session->impl->record_storage_checkpoint(
                detail, (phase && phase[0] != '\0') ? phase : detail);
        }
        mm::EventRecord rec;
        rec.kind = ev_kind;
        rec.phase = phase ? phase : "";
        rec.role = role ? role : "";
        rec.detail = detail ? detail : "";
        rec.run_idx = run_idx;
        rec.input_id = input_id ? input_id : "";
        session->impl->record_event(std::move(rec));
        return 0;
    } catch (...) {
        return -2;
    }
}

int mm_session_record_io(mm_session_t* session, const mm_io_record_c* record) {
    if (!session || !session->impl || !record) return -1;
    try {
        mm::ToolExecutionRecord io;
        io.tool_name = record->tool_name ? record->tool_name : "tool";
        io.run_idx = record->run_idx;
        io.is_warmup = (record->is_warmup != 0);
        io.input_id = record->input_id ? record->input_id : "";
        io.input_summary = record->input_summary ? record->input_summary : "";
        io.output_text = record->output_text ? record->output_text : "";
        io.status_ok = (record->status_ok != 0);
        io.e2e_ms = record->e2e_ms;
        io.ttft_ms = record->ttft_ms;
        io.tpot_ms = record->tpot_ms;
        if (record->has_engine_timings != 0) {
            io.engine_timings.provided = true;
            io.engine_timings.prompt_tokens = record->engine_timings.prompt_tokens;
            io.engine_timings.output_tokens = record->engine_timings.output_tokens;
            io.engine_timings.prompt_ms = record->engine_timings.prompt_ms;
            io.engine_timings.decode_ms = record->engine_timings.decode_ms;
            const double internal = io.engine_timings.prompt_ms + io.engine_timings.decode_ms;
            io.engine_overhead_ms = std::max(0.0, io.e2e_ms - internal);
            if (io.tpot_ms <= 0.0 && io.engine_timings.output_tokens > 0 &&
                io.engine_timings.decode_ms > 0.0) {
                io.tpot_ms = io.engine_timings.decode_ms /
                             static_cast<double>(io.engine_timings.output_tokens);
            }
        }
        session->impl->record_io(std::move(io));
        return 0;
    } catch (...) {
        return -2;
    }
}

int mm_session_finalize_and_export(mm_session_t* session, const char* output_dir) {
    if (!session || !session->impl || !output_dir) return -1;
    try {
        auto data = session->impl->finalize();
        auto report = mm::analyze_session(std::move(data));
        return mm::exporters::export_all(report, output_dir) ? 0 : -3;
    } catch (...) {
        return -2;
    }
}

}  // extern "C"
