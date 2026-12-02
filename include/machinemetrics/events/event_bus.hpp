#pragma once

#include <cstdint>
#include <string>
#include <sys/types.h>

#include "machinemetrics/events/event_types.hpp"

namespace mm {

class LabSession;

/// Lightweight event emitter bound to a LabSession.
/// Tool code invokes methods here as event points to trigger synchronized phase tagging and sampling.
class EventEmitter {
public:
    explicit EventEmitter(LabSession& session) noexcept : session_(session) {}

    void emit(EventKind kind,
              const std::string& phase = {},
              IsolationLayer layer = IsolationLayer::Combined,
              const std::string& detail = {},
              const std::string& role = {},
              pid_t pid = 0);

    void mark_engine_spawn(pid_t pid, const std::string& role, const std::string& detail = {});
    void mark_engine_ready(const std::string& role, const std::string& detail = {});
    void mark_engine_exit(pid_t pid, const std::string& role);

    void mark_model_load_start(const std::string& model_name, const std::string& role = {});
    void mark_model_load_end(const std::string& model_name, const std::string& role = {});

    void mark_input_begin(int32_t run_idx, const std::string& input_id);
    void mark_input_end(int32_t run_idx, const std::string& input_id, bool ok = true);

    void mark_first_token();
    void mark_disk_checkpoint(const std::string& path, const std::string& label = {});

    void attach_engine_timings(const EngineTimings& timings);

    [[nodiscard]] uint64_t last_first_token_ns() const noexcept { return last_first_token_ns_; }
    [[nodiscard]] const EngineTimings& last_engine_timings() const noexcept {
        return last_engine_timings_;
    }
    void reset_input_ephemerals() noexcept {
        last_first_token_ns_ = 0;
        last_engine_timings_ = {};
    }

private:
    LabSession& session_;
    uint64_t last_first_token_ns_ = 0;
    EngineTimings last_engine_timings_;
};

/// RAII scope guard that emits PhaseStart on construction and PhaseEnd on destruction (or explicit end()).
class EventScope {
public:
    EventScope(EventEmitter& emitter,
               std::string phase,
               IsolationLayer layer = IsolationLayer::Combined,
               std::string role = {});
    ~EventScope();

    EventScope(const EventScope&) = delete;
    EventScope& operator=(const EventScope&) = delete;

    void end();

private:
    EventEmitter& emitter_;
    std::string phase_;
    IsolationLayer layer_;
    std::string role_;
    bool active_ = true;
};

}  // namespace mm
