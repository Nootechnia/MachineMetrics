#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/core/session.hpp"
#include "machinemetrics/device/device_analyzer.hpp"
#include "machinemetrics/isolation/analyzer.hpp"

namespace mm {

struct ToolLabConfig {
    uint32_t baseline_calibration_ms = 500;
    uint32_t warmup_runs = 1;
    uint32_t measured_runs = 3;
    uint32_t cooldown_ms = 0;
    SessionConfig session_config{};
};

template <typename Input, typename Output>
struct ToolLabResult {
    std::vector<Output> outputs;
    AnalysisReport report;
};

/// Event-driven C++ laboratory harness.
/// Executes user-supplied tool code over a series of inputs so each invocation triggers
/// synchronized resource sampling, input/output correlation, isolation, and budget checks.
template <typename Input, typename Output>
class ToolLab {
public:
    using ToolFn = std::function<Output(const Input&, EventEmitter&)>;
    using InputIdFn = std::function<std::string(const Input&, std::size_t)>;
    using InputSummaryFn = std::function<std::string(const Input&)>;
    using OutputTextFn = std::function<std::string(const Output&)>;

    ToolLab(std::string tool_name,
            DeviceProfile device,
            ToolLabConfig config = {})
        : tool_name_(std::move(tool_name)),
          device_(std::move(device)),
          config_(std::move(config)) {}

    explicit ToolLab(std::string tool_name, ToolLabConfig config = {})
        : ToolLab(std::move(tool_name), analyze_device(), std::move(config)) {}

    ToolLabResult<Input, Output> run(
        const std::vector<Input>& inputs,
        const ToolFn& tool_fn,
        const std::vector<ResourceBudget>& budgets = {},
        InputIdFn id_fn = nullptr,
        InputSummaryFn input_summary_fn = nullptr,
        OutputTextFn output_text_fn = nullptr) {
        LabSession session(tool_name_, device_, config_.session_config);
        session.start();

        if (config_.baseline_calibration_ms > 0) {
            session.calibrate_baseline(config_.baseline_calibration_ms);
        }

        std::vector<Output> collected_outputs;
        const uint32_t total_runs = config_.warmup_runs + config_.measured_runs;

        for (uint32_t r = 0; r < total_runs; ++r) {
            const bool is_warmup = r < config_.warmup_runs;
            const int32_t logical_run =
                is_warmup ? -static_cast<int32_t>(config_.warmup_runs - r)
                          : static_cast<int32_t>(r - config_.warmup_runs);

            for (std::size_t idx = 0; idx < inputs.size(); ++idx) {
                const auto& input = inputs[idx];
                const std::string input_id =
                    id_fn ? id_fn(input, idx) : ("input_" + std::to_string(idx));

                auto& em = session.emitter();
                em.reset_input_ephemerals();
                em.mark_input_begin(logical_run, input_id);

                ToolExecutionRecord rec;
                rec.tool_name = tool_name_;
                rec.run_idx = logical_run;
                rec.is_warmup = is_warmup;
                rec.input_id = input_id;
                if (input_summary_fn) rec.input_summary = input_summary_fn(input);
                rec.start_ns = monotonic_now_ns();

                try {
                    Output out = tool_fn(input, em);
                    rec.end_ns = monotonic_now_ns();
                    rec.status_ok = true;
                    if (output_text_fn) rec.output_text = output_text_fn(out);
                    if (!is_warmup) {
                        collected_outputs.push_back(std::move(out));
                    }
                } catch (const std::exception& ex) {
                    rec.end_ns = monotonic_now_ns();
                    rec.status_ok = false;
                    rec.error_message = ex.what();
                } catch (...) {
                    rec.end_ns = monotonic_now_ns();
                    rec.status_ok = false;
                    rec.error_message = "unknown exception";
                }

                rec.first_token_ns = em.last_first_token_ns();
                rec.engine_timings = em.last_engine_timings();
                rec.e2e_ms = ns_to_ms(rec.end_ns - rec.start_ns);
                if (rec.first_token_ns > rec.start_ns && rec.first_token_ns <= rec.end_ns) {
                    rec.ttft_ms = ns_to_ms(rec.first_token_ns - rec.start_ns);
                }
                if (rec.engine_timings.provided) {
                    const double internal =
                        rec.engine_timings.prompt_ms + rec.engine_timings.decode_ms;
                    rec.engine_overhead_ms = std::max(0.0, rec.e2e_ms - internal);
                    if (rec.engine_timings.output_tokens > 0 && rec.engine_timings.decode_ms > 0.0) {
                        rec.tpot_ms = rec.engine_timings.decode_ms /
                                      static_cast<double>(rec.engine_timings.output_tokens);
                    }
                }

                em.mark_input_end(logical_run, input_id, rec.status_ok);
                session.record_io(std::move(rec));
            }

            if (config_.cooldown_ms > 0 && r + 1 < total_runs) {
                std::this_thread::sleep_for(std::chrono::milliseconds(config_.cooldown_ms));
            }
        }

        SessionData data = session.finalize();
        AnalysisReport report = analyze_session(std::move(data), budgets);
        return ToolLabResult<Input, Output>{std::move(collected_outputs), std::move(report)};
    }

private:
    std::string tool_name_;
    DeviceProfile device_;
    ToolLabConfig config_;
};

}  // namespace mm
