#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "code_runner.hpp"
#include "studio_state.hpp"

namespace {

int input_text_std_string_cb(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* str = static_cast<std::string*>(data->UserData);
        str->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = str->data();
    }
    return 0;
}

bool input_text_string(const char* label,
                       std::string& str,
                       ImGuiInputTextFlags flags = 0) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputText(label, str.data(), str.capacity() + 1, flags,
                            input_text_std_string_cb, &str);
}

bool input_text_multiline_string(const char* label,
                                 std::string& str,
                                 const ImVec2& size,
                                 ImGuiInputTextFlags flags = 0) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputTextMultiline(label, str.data(), str.capacity() + 1, size, flags,
                                     input_text_std_string_cb, &str);
}

void apply_dark_lab_theme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 5.0f;
    st.FrameRounding = 4.0f;
    st.TabRounding = 4.0f;
    st.GrabRounding = 4.0f;
    st.WindowPadding = ImVec2(10.0f, 8.0f);
    st.FramePadding = ImVec2(6.0f, 4.0f);
    st.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.09f, 0.11f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.10f, 0.11f, 0.14f, 1.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.16f, 0.20f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.18f, 0.36f, 0.58f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.46f, 0.72f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.30f, 0.50f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.34f, 0.52f, 0.85f);
    c[ImGuiCol_Tab] = ImVec4(0.13f, 0.15f, 0.19f, 1.00f);
    c[ImGuiCol_TabActive] = ImVec4(0.20f, 0.40f, 0.64f, 1.00f);
}

void draw_event_markers(const std::vector<mm::EventRecord>& events) {
    for (const auto& ev : events) {
        if (ev.kind == mm::EventKind::InputBegin ||
            ev.kind == mm::EventKind::TokenFirst ||
            ev.kind == mm::EventKind::ModelLoadStart ||
            ev.kind == mm::EventKind::IdleEvict ||
            ev.kind == mm::EventKind::IdleWake) {
            const double x = ev.ts_rel_ms / 1000.0;
            ImVec4 col = ImVec4(0.95f, 0.75f, 0.20f, 0.65f);
            if (ev.kind == mm::EventKind::TokenFirst) col = ImVec4(0.20f, 0.90f, 0.50f, 0.75f);
            else if (ev.kind == mm::EventKind::IdleEvict) col = ImVec4(0.95f, 0.30f, 0.30f, 0.75f);
            ImPlot::TagX(x, col, "%s", ev.phase.empty() ? mm::to_string(ev.kind) : ev.phase.c_str());
        }
    }
}

void render_left_workspace(mm::studio::SharedStudioState& state,
                           std::string& import_path_buf,
                           std::string& import_status_msg) {
    const bool is_running = state.running.load();

    if (ImGui::BeginTabBar("WorkspaceTabs")) {
        // --- TAB 1: CODE LAB ---
        if (ImGui::BeginTabItem("Code Lab")) {
            ImGui::BeginDisabled(is_running);
            const char* langs[] = {"Python 3", "Node.js (ESM)", "C++20 (Native)", "Bash / Shell"};
            int lang_idx = static_cast<int>(state.config.language);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo("Language", &lang_idx, langs, 4)) {
                state.config.language = static_cast<mm::studio::CodeLanguage>(lang_idx);
            }
            ImGui::SameLine();
            if (ImGui::Button("Load Template")) {
                state.code_buffer = mm::studio::default_template_for(state.config.language);
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85.0f);
            ImGui::InputInt("Interval ms", &state.config.sampling_interval_ms, 5, 25);
            state.config.sampling_interval_ms = std::clamp(state.config.sampling_interval_ms, 5, 1000);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85.0f);
            ImGui::InputInt("Base ms", &state.config.baseline_ms, 100, 500);
            state.config.baseline_ms = std::clamp(state.config.baseline_ms, 0, 10000);

            ImGui::SetNextItemWidth(110.0f);
            ImGui::InputInt("Attach PID", &state.config.attached_pid, 0, 0);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150.0f);
            input_text_string("Role", state.config.attached_role);
            ImGui::SameLine();
            ImGui::Checkbox("Budgets", &state.config.enable_budgets);
            if (state.config.enable_budgets) {
                ImGui::SetNextItemWidth(110.0f);
                ImGui::InputDouble("Max PSS MiB", &state.config.budget_max_pss_mb, 0.0, 0.0, "%.0f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                ImGui::InputDouble("Max E2E ms", &state.config.budget_max_e2e_ms, 0.0, 0.0, "%.0f");
            }

            const float avail_h = ImGui::GetContentRegionAvail().y;
            const float editor_h = std::max(180.0f, avail_h * 0.68f);
            input_text_multiline_string("##CodeEditor", state.code_buffer,
                                        ImVec2(-1.0f, editor_h),
                                        ImGuiInputTextFlags_AllowTabInput);
            ImGui::EndDisabled();

            ImGui::TextDisabled("Console Output (stdout / stderr / compiler):");
            std::string log_copy;
            {
                std::lock_guard<std::mutex> lock(state.data_mutex);
                log_copy = state.console_log;
            }
            ImGui::BeginChild("ConsoleRegion", ImVec2(-1.0f, -1.0f), true);
            ImGui::TextUnformatted(log_copy.empty() ? "(no output yet)" : log_copy.c_str());
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // --- TAB 2: INPUTS DECK ---
        if (ImGui::BeginTabItem("Inputs Deck")) {
            ImGui::BeginDisabled(is_running);
            if (ImGui::Button("+ Add Input")) {
                const std::size_t n = state.inputs.size();
                state.inputs.push_back({"input_" + std::to_string(n), "Sample test input"});
            }
            ImGui::SameLine();
            if (ImGui::Button("Generate 5 Synthetic")) {
                state.inputs.clear();
                state.inputs.push_back({"short_0", "Hello world"});
                state.inputs.push_back({"short_1", "Summarize resource telemetry"});
                state.inputs.push_back({"med_2", "Explain how memory isolation separates mapped weights from dynamic KV buffers."});
                state.inputs.push_back({"med_3", "Compare single-core latency against multi-thread CPU oversubscription."});
                state.inputs.push_back({"long_4", "Provide a structured comparison of CPU, RAM PSS, disk physical I/O, and energy per token over time."});
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear") && !state.inputs.empty()) {
                state.inputs.clear();
            }

            ImGui::SetNextItemWidth(-120.0f);
            input_text_string("##ImportPath", import_path_buf);
            ImGui::SameLine();
            if (ImGui::Button("Import File")) {
                std::string err;
                if (mm::studio::import_inputs_from_file(import_path_buf, state.inputs, err)) {
                    import_status_msg = "Imported " + std::to_string(state.inputs.size()) + " inputs.";
                } else {
                    import_status_msg = err;
                }
            }
            if (!import_status_msg.empty()) {
                ImGui::TextWrapped("%s", import_status_msg.c_str());
            }

            const float table_h = std::max(160.0f, ImGui::GetContentRegionAvail().y - 115.0f);
            if (ImGui::BeginTable("InputsTable", 3,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                                  ImVec2(-1.0f, table_h))) {
                ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                ImGui::TableSetupColumn("Input Payload", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Act", ImGuiTableColumnFlags_WidthFixed, 42.0f);
                ImGui::TableHeadersRow();

                int remove_idx = -1;
                for (std::size_t i = 0; i < state.inputs.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::SetNextItemWidth(-1.0f);
                    input_text_string("##id", state.inputs[i].id);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::SetNextItemWidth(-1.0f);
                    input_text_string("##payload", state.inputs[i].payload);
                    ImGui::TableSetColumnIndex(2);
                    if (ImGui::SmallButton("X")) remove_idx = static_cast<int>(i);
                    ImGui::PopID();
                }
                if (remove_idx >= 0) {
                    state.inputs.erase(state.inputs.begin() + remove_idx);
                }
                ImGui::EndTable();
            }

            ImGui::SeparatorText("Disk / Artifact Footprint Inspector");
            ImGui::SetNextItemWidth(-130.0f);
            input_text_string("##FootprintPath", state.footprint_path);
            ImGui::SameLine();
            if (ImGui::Button("Measure Disk")) {
                state.last_footprint = mm::metrics::measure_storage_footprint(state.footprint_path);
            }
            if (state.last_footprint.has_value()) {
                const auto& fp = *state.last_footprint;
                if (fp.exists) {
                    ImGui::Text("Used: %.2f MiB (%llu files) | Volume Free: %.2f / %.2f GiB",
                                static_cast<double>(fp.used_bytes) / (1024.0 * 1024.0),
                                static_cast<unsigned long long>(fp.file_count),
                                static_cast<double>(fp.volume_available_bytes) / (1024.0 * 1024.0 * 1024.0),
                                static_cast<double>(fp.volume_total_bytes) / (1024.0 * 1024.0 * 1024.0));
                } else {
                    ImGui::TextColored(ImVec4(0.95f, 0.4f, 0.4f, 1.0f), "Path does not exist.");
                }
            }
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }

        // --- TAB 3: A/B COMPARE ---
        if (ImGui::BeginTabItem("A/B Compare")) {
            input_text_string("Run A Dir", state.compare_dir_a);
            input_text_string("Label A", state.compare_label_a);
            input_text_string("Run B Dir", state.compare_dir_b);
            input_text_string("Label B", state.compare_label_b);
            input_text_string("Export Dir", state.compare_out_dir);

            if (ImGui::Button("Compare Runs")) {
                mm::RunSummaryMetrics ma, mb;
                if (!mm::load_run_summary(state.compare_dir_a, state.compare_label_a, ma)) {
                    state.compare_status = "Failed to load Run A isolation_report.json";
                } else if (!mm::load_run_summary(state.compare_dir_b, state.compare_label_b, mb)) {
                    state.compare_status = "Failed to load Run B isolation_report.json";
                } else {
                    state.last_comparison = mm::compare_runs(ma, mb);
                    state.compare_status = "Comparison ready.";
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Export MD + LaTeX + JSON") && state.last_comparison.has_value()) {
                if (mm::export_comparison(*state.last_comparison, state.compare_out_dir)) {
                    state.compare_status = "Exported comparison to " + state.compare_out_dir;
                } else {
                    state.compare_status = "Export failed.";
                }
            }
            if (!state.compare_status.empty()) {
                ImGui::TextWrapped("%s", state.compare_status.c_str());
            }

            if (state.last_comparison.has_value()) {
                const auto& cmp = *state.last_comparison;
                if (ImGui::BeginTable("CompareTable", 5,
                                      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                          ImGuiTableFlags_ScrollY,
                                      ImVec2(-1.0f, -1.0f))) {
                    ImGui::TableSetupColumn("Metric");
                    ImGui::TableSetupColumn(cmp.run_a.label.c_str());
                    ImGui::TableSetupColumn(cmp.run_b.label.c_str());
                    ImGui::TableSetupColumn("Delta");
                    ImGui::TableSetupColumn("Delta %");
                    ImGui::TableHeadersRow();
                    for (const auto& r : cmp.rows) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::Text("%s (%s)", r.metric.c_str(), r.unit.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::Text("%.2f", r.value_a);
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%.2f", r.value_b);
                        ImGui::TableSetColumnIndex(3);
                        ImGui::Text("%+.2f", r.delta_abs);
                        ImGui::TableSetColumnIndex(4);
                        ImGui::Text("%+.1f%%", r.delta_pct);
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndTabItem();
        }

        // --- TAB 4: DEVICE PROFILE ---
        if (ImGui::BeginTabItem("Device")) {
            if (ImGui::Button("Refresh Device Analysis")) {
                state.device = mm::analyze_device();
            }
            const std::string formatted = mm::format_device_profile(state.device);
            ImGui::BeginChild("DeviceInfoScroll", ImVec2(-1.0f, -1.0f), true);
            ImGui::TextUnformatted(formatted.c_str());
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
}

void render_right_telemetry(mm::studio::SharedStudioState& state) {
    if (state.clean_mode_active.load()) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.30f, 0.85f, 0.55f, 1.0f),
                           "CLEAN LAB MODE ACTIVE — Oscilloscope redraw paused");
        ImGui::TextWrapped(
            "MachineMetrics is executing your tool in isolated C++ sampling mode without GPU/UI "
            "rendering overhead. Full high-resolution charts and isolation summaries will load "
            "automatically upon completion.");
        return;
    }

    mm::studio::LivePlotSeries series;
    std::optional<mm::AnalysisReport> report_copy;
    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        series = state.live_series;
        report_copy = state.last_report;
    }

    const float avail_h = ImGui::GetContentRegionAvail().y;
    const float charts_h = std::max(280.0f, avail_h * 0.65f);
    const float half_plot_h = std::max(125.0f, (charts_h - 12.0f) * 0.5f);

    if (ImGui::BeginChild("ChartsPanel", ImVec2(-1.0f, charts_h), false)) {
        const float half_w = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;

        // Top-Left: CPU Timeline
        if (ImPlot::BeginPlot("CPU Utilization (%)", ImVec2(half_w, half_plot_h))) {
            ImPlot::SetupAxes("Time (s)", "%", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_None);
            ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 105.0, ImGuiCond_Once);
            if (!series.ts_s.empty()) {
                const int n = static_cast<int>(series.ts_s.size());
                ImPlot::PlotLine("System CPU %", series.ts_s.data(), series.sys_cpu_pct.data(), n);
                ImPlot::PlotLine("Process CPU (% phys)", series.ts_s.data(),
                                 series.proc_cpu_phys_pct.data(), n);
                draw_event_markers(series.events);
            }
            ImPlot::EndPlot();
        }
        ImGui::SameLine();

        // Top-Right: RAM Isolation Timeline (PSS / Anon / File)
        if (ImPlot::BeginPlot("RAM Isolation (MiB)", ImVec2(half_w, half_plot_h))) {
            ImPlot::SetupAxes("Time (s)", "MiB", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
            if (!series.ts_s.empty()) {
                const int n = static_cast<int>(series.ts_s.size());
                ImPlot::PlotLine("PSS Total", series.ts_s.data(), series.proc_pss_mb.data(), n);
                ImPlot::PlotLine("Anon (KV/Heap)", series.ts_s.data(), series.proc_anon_mb.data(), n);
                ImPlot::PlotLine("File (mmap)", series.ts_s.data(), series.proc_file_mb.data(), n);
                draw_event_markers(series.events);
            }
            ImPlot::EndPlot();
        }

        // Bottom-Left: Per-Logical-Thread Bar Chart
        if (ImPlot::BeginPlot("Per-Thread CPU Load (%)", ImVec2(half_w, half_plot_h))) {
            ImPlot::SetupAxes("Logical Thread", "%", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_None);
            ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 105.0, ImGuiCond_Always);
            if (!series.latest_core_util_pct.empty()) {
                ImPlot::PlotBars("Thread %", series.latest_core_util_pct.data(),
                                 static_cast<int>(series.latest_core_util_pct.size()), 0.65);
            }
            ImPlot::EndPlot();
        }
        ImGui::SameLine();

        // Bottom-Right: Power (W) & Disk I/O (KiB/s)
        if (ImPlot::BeginPlot("Power (W) & Temp (C)", ImVec2(half_w, half_plot_h))) {
            ImPlot::SetupAxes("Time (s)", "W / C", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
            if (!series.ts_s.empty()) {
                const int n = static_cast<int>(series.ts_s.size());
                ImPlot::PlotLine("Power (W)", series.ts_s.data(), series.power_w.data(), n);
                ImPlot::PlotLine("Temp (C)", series.ts_s.data(), series.temp_c.data(), n);
                draw_event_markers(series.events);
            }
            ImPlot::EndPlot();
        }
    }
    ImGui::EndChild();

    // Bottom Inspector Tabs
    if (ImGui::BeginTabBar("InspectorTabs")) {
        if (ImGui::BeginTabItem("Inputs -> Outputs")) {
            if (report_copy.has_value() && !report_copy->session.io_records.empty()) {
                if (ImGui::BeginTable("IoTable", 6,
                                      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                                      ImVec2(-1.0f, -1.0f))) {
                    ImGui::TableSetupColumn("Input ID", ImGuiTableColumnFlags_WidthFixed, 95.0f);
                    ImGui::TableSetupColumn("E2E (ms)", ImGuiTableColumnFlags_WidthFixed, 75.0f);
                    ImGui::TableSetupColumn("TTFT (ms)", ImGuiTableColumnFlags_WidthFixed, 75.0f);
                    ImGui::TableSetupColumn("TPOT", ImGuiTableColumnFlags_WidthFixed, 65.0f);
                    ImGui::TableSetupColumn("L4 Ov.", ImGuiTableColumnFlags_WidthFixed, 65.0f);
                    ImGui::TableSetupColumn("Output", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableHeadersRow();
                    for (const auto& r : report_copy->session.io_records) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(r.input_id.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::Text("%.2f", r.e2e_ms);
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%.2f", r.ttft_ms);
                        ImGui::TableSetColumnIndex(3);
                        ImGui::Text("%.2f", r.tpot_ms);
                        ImGui::TableSetColumnIndex(4);
                        ImGui::Text("%.2f", r.engine_overhead_ms);
                        ImGui::TableSetColumnIndex(5);
                        ImGui::TextUnformatted(r.output_text.c_str());
                    }
                    ImGui::EndTable();
                }
            } else {
                ImGui::TextDisabled("Run an experiment to inspect per-input outputs and latencies.");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Isolation & Roles")) {
            if (report_copy.has_value()) {
                const auto& rep = *report_copy;
                const auto& iso = rep.isolation;
                ImGui::Text("L0 Base: CPU=%.1f%% Power=%.2fW | Gross=%.2fJ Net=%.2fJ | Tok/s=%.2f | J/tok=%.3f | Assertions: %s",
                            iso.l0_baseline_cpu_pct, iso.l0_baseline_power_w,
                            iso.total_energy_gross_j, iso.total_energy_net_j,
                            iso.tokens_per_sec, iso.j_per_output_token,
                            rep.all_assertions_passed ? "PASS" : "FAIL");

                if (ImGui::BeginTable("RolesTable", 7,
                                      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                          ImGuiTableFlags_ScrollY,
                                      ImVec2(-1.0f, -1.0f))) {
                    ImGui::TableSetupColumn("Role");
                    ImGui::TableSetupColumn("CPU (% phys)");
                    ImGui::TableSetupColumn("Max Threads");
                    ImGui::TableSetupColumn("PSS (MiB)");
                    ImGui::TableSetupColumn("Anon (MiB)");
                    ImGui::TableSetupColumn("File (MiB)");
                    ImGui::TableSetupColumn("Disk R/W (KiB)");
                    ImGui::TableHeadersRow();
                    for (const auto& [rname, rs] : rep.roles) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(rname.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::Text("%.2f%%", rs.cpu_mean_phys_pct);
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%u (%.2fx)", rs.max_threads, rs.oversub_peak_ratio);
                        ImGui::TableSetColumnIndex(3);
                        ImGui::Text("%.2f", rs.pss_peak_mb);
                        ImGui::TableSetColumnIndex(4);
                        ImGui::Text("%.2f", rs.pss_anon_peak_mb);
                        ImGui::TableSetColumnIndex(5);
                        ImGui::Text("%.2f", rs.pss_file_peak_mb);
                        ImGui::TableSetColumnIndex(6);
                        ImGui::Text("%.1f / %.1f",
                                    static_cast<double>(rs.disk_read_bytes) / 1024.0,
                                    static_cast<double>(rs.disk_write_bytes) / 1024.0);
                    }
                    ImGui::EndTable();
                }
            } else {
                ImGui::TextDisabled("No report available yet.");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Event Log")) {
            if (ImGui::BeginTable("EventTable", 5,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY,
                                  ImVec2(-1.0f, -1.0f))) {
                ImGui::TableSetupColumn("Time (ms)", ImGuiTableColumnFlags_WidthFixed, 85.0f);
                ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthFixed, 120.0f);
                ImGui::TableSetupColumn("Phase", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                ImGui::TableSetupColumn("Role", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();
                for (const auto& ev : series.events) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%.2f", ev.ts_rel_ms);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(mm::to_string(ev.kind));
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextUnformatted(ev.phase.c_str());
                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextUnformatted(ev.role.c_str());
                    ImGui::TableSetColumnIndex(4);
                    ImGui::TextUnformatted(ev.detail.c_str());
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0 || std::strcmp(argv[i], "-v") == 0) {
            std::cout << "mm-studio 0.1.0\n";
            return 0;
        }
    }

    if (!glfwInit()) {
        std::cerr << "Error: Failed to initialize GLFW.\n";
        return 1;
    }

    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

    GLFWwindow* window =
        glfwCreateWindow(1440, 880, "MachineMetrics Studio (C++20 / ImGui + ImPlot)", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        std::cerr << "Error: Failed to create GLFW window (check DISPLAY / WAYLAND_DISPLAY).\n";
        return 1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    apply_dark_lab_theme();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);

    mm::studio::SharedStudioState state;
    state.device = mm::analyze_device();
    state.code_buffer = mm::studio::default_template_for(state.config.language);
    state.inputs = {
        {"case_0", "Warmup input prompt"},
        {"case_1", "Measure CPU cores, RAM PSS, and disk I/O"},
        {"case_2", "Export reproducible metrics for reports"},
    };

    std::string import_path_buf;
    std::string import_status_msg;
    std::thread worker;

    while (!glfwWindowShouldClose(window)) {
        if (state.clean_mode_active.load()) {
            // Minimize observer effect during Clean Lab measurements.
            glfwWaitEventsTimeout(0.25);
        } else {
            glfwPollEvents();
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::Begin("MachineMetricsStudioRoot", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);

        // --- TOP CONTROL BAR ---
        const bool is_running = state.running.load();
        const auto& dev = state.device;
        ImGui::Text("Device: %s (%uC / %uT) | RAM: %.1f GiB | GPUs: %zu",
                    dev.cpu.model_name.c_str(), dev.cpu.physical_cores, dev.cpu.logical_threads,
                    static_cast<double>(dev.memory.total_bytes) / (1024.0 * 1024.0 * 1024.0),
                    dev.gpus.size());

        ImGui::BeginDisabled(is_running);
        ImGui::SetNextItemWidth(160.0f);
        input_text_string("Exp ID", state.config.experiment_id);
        ImGui::SameLine();
        const char* modes[] = {"Live Monitor", "Clean Lab (Paused Render)"};
        int mode_idx = static_cast<int>(state.config.mode);
        ImGui::SetNextItemWidth(200.0f);
        if (ImGui::Combo("Mode", &mode_idx, modes, 2)) {
            state.config.mode = static_cast<mm::studio::RunMode>(mode_idx);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(260.0f);
        input_text_string("Output Dir", state.config.output_dir);
        ImGui::SameLine();
        ImGui::Checkbox("Auto-Export", &state.config.auto_export);
        ImGui::SameLine();
        if (ImGui::Button("Run Experiment")) {
            if (worker.joinable()) worker.join();
            worker = std::thread([&state]() { mm::studio::run_studio_experiment(state); });
        }
        ImGui::SameLine();
        if (ImGui::Button("Calibrate")) {
            if (worker.joinable()) worker.join();
            worker = std::thread([&state]() { mm::studio::run_studio_calibration(state); });
        }
        ImGui::SameLine();
        if (ImGui::Button("Export All")) {
            std::lock_guard<std::mutex> lock(state.data_mutex);
            if (state.last_report.has_value() && !state.config.output_dir.empty()) {
                if (mm::exporters::export_all(*state.last_report, state.config.output_dir)) {
                    state.status_banner = "Exported all artifacts to " + state.config.output_dir;
                } else {
                    state.status_banner = "Failed to export to " + state.config.output_dir;
                }
            }
        }
        ImGui::EndDisabled();

        std::string status_copy;
        {
            std::lock_guard<std::mutex> lock(state.data_mutex);
            status_copy = state.status_banner;
        }
        ImGui::TextColored(is_running ? ImVec4(0.95f, 0.78f, 0.25f, 1.0f)
                                      : ImVec4(0.35f, 0.85f, 0.55f, 1.0f),
                           "Status: %s", status_copy.c_str());
        ImGui::Separator();

        // --- SPLIT MAIN WORKSPACE ---
        const float total_w = ImGui::GetContentRegionAvail().x;
        const float left_w = std::max(420.0f, total_w * 0.41f);

        ImGui::BeginChild("LeftWorkspace", ImVec2(left_w, -1.0f), true);
        render_left_workspace(state, import_path_buf, import_status_msg);
        ImGui::EndChild();

        ImGui::SameLine();

        ImGui::BeginChild("RightTelemetry", ImVec2(-1.0f, -1.0f), true);
        render_right_telemetry(state);
        ImGui::EndChild();

        ImGui::End();

        ImGui::Render();
        int display_w = 0, display_h = 0;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    if (worker.joinable()) {
        worker.join();
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
