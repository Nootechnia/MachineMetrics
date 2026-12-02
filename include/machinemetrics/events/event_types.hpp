#pragma once

#include <cstdint>
#include <string>
#include <sys/types.h>

namespace mm {

enum class IsolationLayer {
    SystemIdle,        // L0: OS and hardware baseline
    ProfilerOverhead,  // L1: Measurement harness self-calibration
    EngineStatic,      // L2: Inference engine runtime / server base footprint
    ModelStatic,       // L3: Loaded model weights (file-backed) and KV cache (anon)
    EngineDynamic,     // L4: Transport, tokenization, grammar, scheduling overhead
    ModelDynamic,      // L5: Active model prefill and decode execution
    Combined           // Unattributed / composite workload window
};

inline const char* to_string(IsolationLayer layer) noexcept {
    switch (layer) {
        case IsolationLayer::SystemIdle: return "L0_system_idle";
        case IsolationLayer::ProfilerOverhead: return "L1_profiler_overhead";
        case IsolationLayer::EngineStatic: return "L2_engine_static";
        case IsolationLayer::ModelStatic: return "L3_model_static";
        case IsolationLayer::EngineDynamic: return "L4_engine_dynamic";
        case IsolationLayer::ModelDynamic: return "L5_model_dynamic";
        case IsolationLayer::Combined: return "combined";
    }
    return "combined";
}

enum class EventKind {
    SessionStart,
    SessionEnd,
    BaselineStart,
    BaselineEnd,
    EngineSpawn,
    EngineReady,
    EngineExit,
    ModelLoadStart,
    ModelLoadEnd,
    InputBegin,
    InputEnd,
    PhaseStart,
    PhaseEnd,
    TokenFirst,
    TokenTick,
    DiskCheckpoint,
    IdleStart,
    IdleEvict,
    IdleWake,
    Custom
};

inline const char* to_string(EventKind kind) noexcept {
    switch (kind) {
        case EventKind::SessionStart: return "session.start";
        case EventKind::SessionEnd: return "session.end";
        case EventKind::BaselineStart: return "baseline.start";
        case EventKind::BaselineEnd: return "baseline.end";
        case EventKind::EngineSpawn: return "engine.spawn";
        case EventKind::EngineReady: return "engine.ready";
        case EventKind::EngineExit: return "engine.exit";
        case EventKind::ModelLoadStart: return "model.load_start";
        case EventKind::ModelLoadEnd: return "model.load_end";
        case EventKind::InputBegin: return "input.begin";
        case EventKind::InputEnd: return "input.end";
        case EventKind::PhaseStart: return "phase.start";
        case EventKind::PhaseEnd: return "phase.end";
        case EventKind::TokenFirst: return "token.first";
        case EventKind::TokenTick: return "token.tick";
        case EventKind::DiskCheckpoint: return "disk.checkpoint";
        case EventKind::IdleStart: return "idle.start";
        case EventKind::IdleEvict: return "idle.evict";
        case EventKind::IdleWake: return "idle.wake";
        case EventKind::Custom: return "custom";
    }
    return "custom";
}

struct EngineTimings {
    bool provided = false;
    uint32_t prompt_tokens = 0;
    uint32_t output_tokens = 0;
    double prompt_ms = 0.0;
    double decode_ms = 0.0;
};

struct EventRecord {
    uint64_t timestamp_ns = 0;
    double ts_rel_ms = 0.0;
    EventKind kind = EventKind::Custom;
    IsolationLayer layer = IsolationLayer::Combined;
    int32_t run_idx = -1;
    std::string input_id;
    std::string phase;
    std::string role;
    pid_t pid = 0;
    std::string detail;
};

struct ToolExecutionRecord {
    std::string tool_name;
    int32_t run_idx = 0;
    bool is_warmup = false;
    std::string input_id;
    std::string input_summary;
    std::string output_text;
    bool status_ok = true;
    std::string error_message;

    uint64_t start_ns = 0;
    uint64_t first_token_ns = 0;
    uint64_t end_ns = 0;

    double e2e_ms = 0.0;
    double ttft_ms = 0.0;
    double tpot_ms = 0.0;
    EngineTimings engine_timings;
    double engine_overhead_ms = 0.0;
};

}  // namespace mm
