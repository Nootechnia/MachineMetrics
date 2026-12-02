#include "machinemetrics/events/event_bus.hpp"

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/core/session.hpp"

namespace mm {

void EventEmitter::emit(EventKind kind,
                        const std::string& phase,
                        IsolationLayer layer,
                        const std::string& detail,
                        const std::string& role,
                        pid_t pid) {
    EventRecord rec;
    rec.timestamp_ns = monotonic_now_ns();
    rec.kind = kind;
    rec.layer = layer;
    rec.phase = phase;
    rec.role = role;
    rec.pid = pid;
    rec.detail = detail;
    session_.record_event(std::move(rec));
}

void EventEmitter::mark_engine_spawn(pid_t pid,
                                     const std::string& role,
                                     const std::string& detail) {
    if (pid > 0) {
        session_.attach_process(pid, role);
    }
    emit(EventKind::EngineSpawn, "engine_init", IsolationLayer::EngineStatic, detail, role, pid);
}

void EventEmitter::mark_engine_ready(const std::string& role, const std::string& detail) {
    emit(EventKind::EngineReady, "engine_ready", IsolationLayer::EngineStatic, detail, role);
}

void EventEmitter::mark_engine_exit(pid_t pid, const std::string& role) {
    emit(EventKind::EngineExit, "engine_exit", IsolationLayer::EngineStatic, {}, role, pid);
    if (pid > 0) {
        session_.detach_process(pid);
    }
}

void EventEmitter::mark_model_load_start(const std::string& model_name, const std::string& role) {
    emit(EventKind::ModelLoadStart, "model_load", IsolationLayer::ModelStatic, model_name, role);
}

void EventEmitter::mark_model_load_end(const std::string& model_name, const std::string& role) {
    emit(EventKind::ModelLoadEnd, "model_load", IsolationLayer::ModelStatic, model_name, role);
}

void EventEmitter::mark_input_begin(int32_t run_idx, const std::string& input_id) {
    EventRecord rec;
    rec.timestamp_ns = monotonic_now_ns();
    rec.kind = EventKind::InputBegin;
    rec.layer = IsolationLayer::Combined;
    rec.run_idx = run_idx;
    rec.input_id = input_id;
    session_.record_event(std::move(rec));
}

void EventEmitter::mark_input_end(int32_t run_idx, const std::string& input_id, bool ok) {
    EventRecord rec;
    rec.timestamp_ns = monotonic_now_ns();
    rec.kind = EventKind::InputEnd;
    rec.layer = IsolationLayer::Combined;
    rec.run_idx = run_idx;
    rec.input_id = input_id;
    rec.detail = ok ? "ok" : "error";
    session_.record_event(std::move(rec));
}

void EventEmitter::mark_first_token() {
    last_first_token_ns_ = monotonic_now_ns();
    emit(EventKind::TokenFirst, "decode", IsolationLayer::ModelDynamic);
}

void EventEmitter::mark_disk_checkpoint(const std::string& path, const std::string& label) {
    session_.record_storage_checkpoint(path, label.empty() ? path : label);
    emit(EventKind::DiskCheckpoint, "disk_checkpoint", IsolationLayer::Combined, path);
}

void EventEmitter::attach_engine_timings(const EngineTimings& timings) {
    last_engine_timings_ = timings;
    last_engine_timings_.provided = true;
}

EventScope::EventScope(EventEmitter& emitter,
                       std::string phase,
                       IsolationLayer layer,
                       std::string role)
    : emitter_(emitter),
      phase_(std::move(phase)),
      layer_(layer),
      role_(std::move(role)) {
    emitter_.emit(EventKind::PhaseStart, phase_, layer_, {}, role_);
}

EventScope::~EventScope() {
    end();
}

void EventScope::end() {
    if (!active_) return;
    active_ = false;
    emitter_.emit(EventKind::PhaseEnd, phase_, layer_, {}, role_);
}

}  // namespace mm
