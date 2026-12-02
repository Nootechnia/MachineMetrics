#pragma once

#include <string>

#include "studio_state.hpp"

namespace mm::studio {

/// Returns a ready-to-run starter template for the selected language that reads MM_INPUTS_FILE
/// and emits synchronized MachineMetrics event points via MM_EVENT_FD.
std::string default_template_for(CodeLanguage lang);

/// Loads inputs from a plain-text file (1 input per line) or JSON array of strings / {id, payload}.
bool import_inputs_from_file(const std::string& path, std::vector<InputRow>& out, std::string& err);

/// Executes the current Code Lab script against the Inputs Deck inside a LabSession.
/// Intended to be invoked on a dedicated worker thread; updates SharedStudioState safely.
void run_studio_experiment(SharedStudioState& state);

/// Runs a standalone baseline + self-calibration session and populates state.last_report.
void run_studio_calibration(SharedStudioState& state);

}  // namespace mm::studio
