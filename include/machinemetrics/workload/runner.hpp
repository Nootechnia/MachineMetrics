#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "machinemetrics/core/session.hpp"

namespace mm {

struct ExternalCommandSpec {
    std::vector<std::string> argv;
    std::string working_dir;
    std::map<std::string, std::string> env;
    std::string role = "target";
    std::string input_id = "cmd_0";
    int32_t run_idx = 0;
    bool enable_event_pipe = true;
};

struct ExternalCommandResult {
    int exit_code = -1;
    std::string stdout_text;
    std::string stderr_text;
    double duration_ms = 0.0;
    uint32_t received_events = 0;
};

/// Executes an external command under LabSession supervision.
/// Automatically attaches the child process tree and listens for NDJSON event points on MM_EVENT_FD.
ExternalCommandResult run_external_command(LabSession& session,
                                           const ExternalCommandSpec& spec);

}  // namespace mm
