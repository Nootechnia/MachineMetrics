#pragma once

#include <string>

#include "machinemetrics/isolation/analyzer.hpp"

namespace mm {

struct SpecExecutionResult {
    bool parsed_ok = false;
    bool all_steps_ok = false;
    std::string error_message;
    std::string output_dir;
    AnalysisReport report;
};

/// Parses a declarative JSON experiment specification, manages declared background services,
/// executes ordered steps (commands, HTTP chat/embeddings probes, checkpoints, sleep, service
/// start/stop), analyzes multi-process/per-role isolation, evaluates budgets, and exports artifacts.
SpecExecutionResult run_experiment_spec_file(const std::string& json_file_path,
                                             const std::string& out_dir_override = {});

/// Runs an experiment from an in-memory JSON specification string.
SpecExecutionResult run_experiment_spec_json(const std::string& json_text,
                                             const std::string& out_dir_override = {});

}  // namespace mm
