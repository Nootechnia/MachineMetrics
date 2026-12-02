#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "code_runner.hpp"
#include "session_store.hpp"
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

bool input_text_string_hint(const char* label,
                            const char* hint,
                            std::string& str,
                            ImGuiInputTextFlags flags = 0) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputTextWithHint(label, hint, str.data(), str.capacity() + 1, flags,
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
    st.ChildRounding = 5.0f;
    st.TabRounding = 4.0f;
    st.GrabRounding = 4.0f;
    st.WindowPadding = ImVec2(10.0f, 8.0f);
    st.FramePadding = ImVec2(6.0f, 4.0f);
    st.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.09f, 0.11f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.10f, 0.11f, 0.14f, 1.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.16f, 0.20f, 1.00f);
    c[ImGuiCol_Border] = ImVec4(0.22f, 0.25f, 0.32f, 0.70f);
    c[ImGuiCol_Button] = ImVec4(0.18f, 0.36f, 0.58f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.46f, 0.72f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.30f, 0.50f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.34f, 0.52f, 0.85f);
    c[ImGuiCol_Tab] = ImVec4(0.13f, 0.15f, 0.19f, 1.00f);
    c[ImGuiCol_TabActive] = ImVec4(0.20f, 0.40f, 0.64f, 1.00f);
}

struct SeriesStats {
    double min = 0.0;
    double mean = 0.0;
    double max = 0.0;
    double last = 0.0;
    bool valid = false;
};

SeriesStats compute_series_stats(const std::vector<double>& data) {
    SeriesStats st;
    if (data.empty()) return st;
    st.valid = true;
    st.min = data.front();
    st.max = data.front();
    double sum = 0.0;
    for (double v : data) {
        if (v < st.min) st.min = v;
        if (v > st.max) st.max = v;
        sum += v;
    }
    st.mean = sum / static_cast<double>(data.size());
    st.last = data.back();
    return st;
}

const char* chart_panel_title(mm::studio::ChartPanelId id) {
    switch (id) {
        case mm::studio::ChartPanelId::Cpu: return "CPU Utilization (%)";
        case mm::studio::ChartPanelId::Ram: return "RAM Isolation (MiB)";
        case mm::studio::ChartPanelId::Threads: return "Per-Thread CPU Load & Freq";
        case mm::studio::ChartPanelId::PowerDisk: return "Power, Thermal & Disk I/O";
        case mm::studio::ChartPanelId::None: break;
    }
    return "Telemetry";
}

void draw_event_markers(const std::vector<mm::EventRecord>& events, bool enabled) {
    if (!enabled) return;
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

bool clicked_plot_without_drag() {
    if (!ImPlot::IsPlotHovered()) return false;
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left)) return false;
    const ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
    return (delta.x * delta.x + delta.y * delta.y) < 16.0f;
}

struct ExpandedOverlays {
    bool cpu_overlay_power = false;
    bool cpu_overlay_pss = false;
    bool ram_overlay_proc_cpu = false;
    bool ram_overlay_disk_w = false;
    bool power_overlay_proc_cpu = false;
};

void render_single_plot(mm::studio::ChartPanelId panel,
                        const mm::studio::LivePlotSeries& series,
                        const mm::studio::ChartVisibility& vis,
                        const ExpandedOverlays& ov,
                        const ImVec2& plot_size,
                        bool expanded,
                        bool force_fit_once,
                        bool* clicked_to_expand) {
    const ImPlotAxisFlags x_flags =
        (vis.auto_fit_x || force_fit_once) ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None;
    const ImPlotAxisFlags y_flags =
        (vis.auto_fit_y || force_fit_once) ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None;
    const ImPlotFlags plot_flags = expanded ? ImPlotFlags_Crosshairs : ImPlotFlags_None;
    const int n = static_cast<int>(series.ts_s.size());

    std::string plot_id = std::string("##Plot_") + std::to_string(static_cast<int>(panel)) +
                          (expanded ? "_exp" : "_grid");

    if (panel == mm::studio::ChartPanelId::Cpu) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            ImPlot::SetupAxes("Time (s)", "CPU (%)", x_flags, y_flags);
            if (!vis.auto_fit_y && !force_fit_once) {
                ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 105.0, ImGuiCond_Once);
            }
            const bool need_y2 = expanded && (ov.cpu_overlay_power || ov.cpu_overlay_pss);
            if (need_y2) {
                ImPlot::SetupAxis(ImAxis_Y2, "Overlay (W / MiB)",
                                  ImPlotAxisFlags_AuxDefault | y_flags);
            }
            if (n > 0) {
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (vis.sys_cpu) {
                    ImPlot::PlotLine("System CPU %", series.ts_s.data(), series.sys_cpu_pct.data(), n);
                }
                if (vis.proc_cpu) {
                    ImPlot::PlotLine("Process CPU (% phys)", series.ts_s.data(),
                                     series.proc_cpu_phys_pct.data(), n);
                }
                if (need_y2) {
                    ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                    if (ov.cpu_overlay_power) {
                        ImPlot::PlotLine("Power (W)", series.ts_s.data(), series.power_w.data(), n);
                    }
                    if (ov.cpu_overlay_pss) {
                        ImPlot::PlotLine("PSS Total (MiB)", series.ts_s.data(),
                                         series.proc_pss_mb.data(), n);
                    }
                }
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                draw_event_markers(series.events, vis.show_events);
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    } else if (panel == mm::studio::ChartPanelId::Ram) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            ImPlot::SetupAxes("Time (s)", "RAM (MiB)", x_flags, y_flags);
            const bool need_y2 = expanded && (ov.ram_overlay_proc_cpu || ov.ram_overlay_disk_w);
            if (need_y2) {
                ImPlot::SetupAxis(ImAxis_Y2, "Overlay (% / KiB/s)",
                                  ImPlotAxisFlags_AuxDefault | y_flags);
            }
            if (n > 0) {
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (vis.pss_total) {
                    ImPlot::PlotLine("PSS Total", series.ts_s.data(), series.proc_pss_mb.data(), n);
                }
                if (vis.anon_mem) {
                    ImPlot::PlotLine("Anon (KV/Heap)", series.ts_s.data(),
                                     series.proc_anon_mb.data(), n);
                }
                if (vis.file_mem) {
                    ImPlot::PlotLine("File (mmap)", series.ts_s.data(),
                                     series.proc_file_mb.data(), n);
                }
                if (need_y2) {
                    ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                    if (ov.ram_overlay_proc_cpu) {
                        ImPlot::PlotLine("Process CPU (%)", series.ts_s.data(),
                                         series.proc_cpu_phys_pct.data(), n);
                    }
                    if (ov.ram_overlay_disk_w) {
                        ImPlot::PlotLine("Disk Write (KiB/s)", series.ts_s.data(),
                                         series.disk_write_kbps.data(), n);
                    }
                }
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                draw_event_markers(series.events, vis.show_events);
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    } else if (panel == mm::studio::ChartPanelId::Threads) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            ImPlot::SetupAxes("Logical Thread", "Load (%)", x_flags,
                              force_fit_once ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None);
            ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 105.0,
                                    vis.auto_fit_y ? ImGuiCond_Always : ImGuiCond_Once);
            if (vis.thread_freq) {
                ImPlot::SetupAxis(ImAxis_Y2, "Freq (MHz)",
                                  ImPlotAxisFlags_AuxDefault | ImPlotAxisFlags_AutoFit);
            }
            if (!series.latest_core_util_pct.empty()) {
                const int nc = static_cast<int>(series.latest_core_util_pct.size());
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (vis.thread_util) {
                    ImPlot::PlotBars("Thread Load (%)", series.latest_core_util_pct.data(), nc, 0.65);
                }
                if (vis.thread_freq && series.latest_core_freq_mhz.size() == series.latest_core_util_pct.size()) {
                    ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                    ImPlot::PlotLine("Freq (MHz)", series.latest_core_freq_mhz.data(), nc);
                }
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    } else if (panel == mm::studio::ChartPanelId::PowerDisk) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            ImPlot::SetupAxes("Time (s)", "Power (W) / Temp (C)", x_flags, y_flags);
            const bool need_y2 =
                vis.disk_read_kbps || vis.disk_write_kbps || (expanded && ov.power_overlay_proc_cpu);
            if (need_y2) {
                ImPlot::SetupAxis(ImAxis_Y2, "Disk (KiB/s) / CPU (%)",
                                  ImPlotAxisFlags_AuxDefault | y_flags);
            }
            if (n > 0) {
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (vis.power_w) {
                    ImPlot::PlotLine("Power (W)", series.ts_s.data(), series.power_w.data(), n);
                }
                if (vis.temp_c) {
                    ImPlot::PlotLine("Temp (C)", series.ts_s.data(), series.temp_c.data(), n);
                }
                if (need_y2) {
                    ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                    if (vis.disk_read_kbps) {
                        ImPlot::PlotLine("Disk Read (KiB/s)", series.ts_s.data(),
                                         series.disk_read_kbps.data(), n);
                    }
                    if (vis.disk_write_kbps) {
                        ImPlot::PlotLine("Disk Write (KiB/s)", series.ts_s.data(),
                                         series.disk_write_kbps.data(), n);
                    }
                    if (expanded && ov.power_overlay_proc_cpu) {
                        ImPlot::PlotLine("Process CPU (%)", series.ts_s.data(),
                                         series.proc_cpu_phys_pct.data(), n);
                    }
                }
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                draw_event_markers(series.events, vis.show_events);
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    }
}

void draw_stat_row(const char* name, const std::vector<double>& data, const char* unit) {
    const auto st = compute_series_stats(data);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(name);
    if (!st.valid) {
        ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("-");
        ImGui::TableSetColumnIndex(2); ImGui::TextDisabled("-");
        ImGui::TableSetColumnIndex(3); ImGui::TextDisabled("-");
        return;
    }
    ImGui::TableSetColumnIndex(1);
    ImGui::Text("%.1f%s", st.mean, unit);
    ImGui::TableSetColumnIndex(2);
    ImGui::Text("%.1f%s", st.max, unit);
    ImGui::TableSetColumnIndex(3);
    ImGui::Text("%.1f%s", st.last, unit);
}

void render_chart_card(mm::studio::ChartPanelId panel,
                       const mm::studio::LivePlotSeries& series,
                       const mm::studio::ChartVisibility& vis,
                       const ExpandedOverlays& ov,
                       const ImVec2& card_size,
                       mm::studio::ChartPanelId& expanded_out) {
    std::string child_id = "ChartCard_" + std::to_string(static_cast<int>(panel));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));
    if (ImGui::BeginChild(child_id.c_str(), card_size, true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const float btn_w = 72.0f;
        const float header_w = std::max(80.0f, ImGui::GetContentRegionAvail().x - btn_w - 8.0f);
        if (ImGui::Selectable(chart_panel_title(panel), false, 0, ImVec2(header_w, 0.0f))) {
            expanded_out = panel;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Click to expand and toggle variables");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Expand")) {
            expanded_out = panel;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Open expanded interactive chart view");
        }

        const ImVec2 plot_sz(-1.0f, -1.0f);
        bool clicked_plot = false;
        render_single_plot(panel, series, vis, ov, plot_sz, false, false, &clicked_plot);
        if (clicked_plot) {
            expanded_out = panel;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void render_expanded_chart_panel(mm::studio::SharedStudioState& state,
                                 const mm::studio::LivePlotSeries& series,
                                 ExpandedOverlays& ov,
                                 const ImVec2& panel_size) {
    auto& vis = state.chart_vis;
    const auto active = state.expanded_chart;
    bool force_fit_once = false;

    // Pressing Escape when not typing returns to the 2x2 grid view.
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        state.expanded_chart = mm::studio::ChartPanelId::None;
        return;
    }

    if (ImGui::BeginChild("ExpandedChartContainer", panel_size, true)) {
        // --- EXPANDED TOP TOOLBAR ---
        if (ImGui::Button("<- Grid View (ESC)")) {
            state.expanded_chart = mm::studio::ChartPanelId::None;
            ImGui::EndChild();
            return;
        }
        ImGui::SameLine();

        auto switcher_btn = [&](const char* label, mm::studio::ChartPanelId target) {
            const bool is_sel = (active == target);
            if (is_sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.52f, 0.80f, 1.0f));
            }
            if (ImGui::Button(label)) {
                state.expanded_chart = target;
            }
            if (is_sel) {
                ImGui::PopStyleColor();
            }
            ImGui::SameLine();
        };
        switcher_btn("CPU", mm::studio::ChartPanelId::Cpu);
        switcher_btn("RAM", mm::studio::ChartPanelId::Ram);
        switcher_btn("Per-Thread", mm::studio::ChartPanelId::Threads);
        switcher_btn("Power / Disk", mm::studio::ChartPanelId::PowerDisk);

        if (ImGui::Button("Fit Axes")) {
            force_fit_once = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Show All")) {
            if (active == mm::studio::ChartPanelId::Cpu) {
                vis.sys_cpu = true;
                vis.proc_cpu = true;
            } else if (active == mm::studio::ChartPanelId::Ram) {
                vis.pss_total = true;
                vis.anon_mem = true;
                vis.file_mem = true;
            } else if (active == mm::studio::ChartPanelId::Threads) {
                vis.thread_util = true;
                vis.thread_freq = true;
            } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                vis.power_w = true;
                vis.temp_c = true;
                vis.disk_read_kbps = true;
                vis.disk_write_kbps = true;
            }
            vis.show_events = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Hide All")) {
            if (active == mm::studio::ChartPanelId::Cpu) {
                vis.sys_cpu = false;
                vis.proc_cpu = false;
                ov.cpu_overlay_power = false;
                ov.cpu_overlay_pss = false;
            } else if (active == mm::studio::ChartPanelId::Ram) {
                vis.pss_total = false;
                vis.anon_mem = false;
                vis.file_mem = false;
                ov.ram_overlay_proc_cpu = false;
                ov.ram_overlay_disk_w = false;
            } else if (active == mm::studio::ChartPanelId::Threads) {
                vis.thread_util = false;
                vis.thread_freq = false;
            } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                vis.power_w = false;
                vis.temp_c = false;
                vis.disk_read_kbps = false;
                vis.disk_write_kbps = false;
                ov.power_overlay_proc_cpu = false;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(state.show_chart_controls ? "Hide Controls >>" : "<< Variables")) {
            state.show_chart_controls = !state.show_chart_controls;
        }

        ImGui::Separator();

        // --- BODY: LARGE PLOT + COLLAPSIBLE VARIABLE INSPECTOR ---
        const float ctrl_w = state.show_chart_controls ? 255.0f : 0.0f;
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float plot_w =
            state.show_chart_controls ? std::max(260.0f, avail_w - ctrl_w - 8.0f) : -1.0f;

        render_single_plot(active, series, vis, ov, ImVec2(plot_w, -1.0f), true, force_fit_once,
                           nullptr);

        if (state.show_chart_controls) {
            ImGui::SameLine();
            if (ImGui::BeginChild("ChartVarInspector", ImVec2(-1.0f, -1.0f), true)) {
                ImGui::TextColored(ImVec4(0.45f, 0.78f, 1.0f, 1.0f), "%s",
                                   chart_panel_title(active));
                ImGui::TextDisabled("Drag: pan | Wheel: zoom | Right-drag: box");
                ImGui::Spacing();

                if (ImGui::CollapsingHeader("Chart Variables", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (active == mm::studio::ChartPanelId::Cpu) {
                        ImGui::Checkbox("System CPU %", &vis.sys_cpu);
                        ImGui::Checkbox("Process CPU (% phys)", &vis.proc_cpu);
                    } else if (active == mm::studio::ChartPanelId::Ram) {
                        ImGui::Checkbox("PSS Total (MiB)", &vis.pss_total);
                        ImGui::Checkbox("Anon KV/Heap (MiB)", &vis.anon_mem);
                        ImGui::Checkbox("File mmap (MiB)", &vis.file_mem);
                    } else if (active == mm::studio::ChartPanelId::Threads) {
                        ImGui::Checkbox("Thread Load (%)", &vis.thread_util);
                        ImGui::Checkbox("Thread Freq (MHz)", &vis.thread_freq);
                    } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                        ImGui::Checkbox("Power (W)", &vis.power_w);
                        ImGui::Checkbox("Temperature (C)", &vis.temp_c);
                        ImGui::Checkbox("Disk Read (KiB/s)", &vis.disk_read_kbps);
                        ImGui::Checkbox("Disk Write (KiB/s)", &vis.disk_write_kbps);
                    }
                }

                if (active != mm::studio::ChartPanelId::Threads &&
                    ImGui::CollapsingHeader("Overlay Metrics (Y2)")) {
                    if (active == mm::studio::ChartPanelId::Cpu) {
                        ImGui::Checkbox("Overlay Power (W)", &ov.cpu_overlay_power);
                        ImGui::Checkbox("Overlay PSS (MiB)", &ov.cpu_overlay_pss);
                    } else if (active == mm::studio::ChartPanelId::Ram) {
                        ImGui::Checkbox("Overlay Proc CPU (%)", &ov.ram_overlay_proc_cpu);
                        ImGui::Checkbox("Overlay Disk Write", &ov.ram_overlay_disk_w);
                    } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                        ImGui::Checkbox("Overlay Proc CPU (%)", &ov.power_overlay_proc_cpu);
                    }
                }

                if (ImGui::CollapsingHeader("Axes & Markers", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Checkbox("Event Markers", &vis.show_events);
                    ImGui::Checkbox("Auto-Fit X Axis", &vis.auto_fit_x);
                    ImGui::Checkbox("Auto-Fit Y Axis", &vis.auto_fit_y);
                }

                if (ImGui::CollapsingHeader("Visible Series Stats",
                                            ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (ImGui::BeginTable("SeriesStatsTbl", 4,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                        ImGui::TableSetupColumn("Var", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("Mean", ImGuiTableColumnFlags_WidthFixed, 46.0f);
                        ImGui::TableSetupColumn("Peak", ImGuiTableColumnFlags_WidthFixed, 46.0f);
                        ImGui::TableSetupColumn("Last", ImGuiTableColumnFlags_WidthFixed, 46.0f);
                        ImGui::TableHeadersRow();

                        if (active == mm::studio::ChartPanelId::Cpu) {
                            if (vis.sys_cpu) draw_stat_row("Sys", series.sys_cpu_pct, "%");
                            if (vis.proc_cpu) draw_stat_row("Proc", series.proc_cpu_phys_pct, "%");
                            if (ov.cpu_overlay_power) draw_stat_row("Pwr", series.power_w, "W");
                            if (ov.cpu_overlay_pss) draw_stat_row("PSS", series.proc_pss_mb, "");
                        } else if (active == mm::studio::ChartPanelId::Ram) {
                            if (vis.pss_total) draw_stat_row("PSS", series.proc_pss_mb, "");
                            if (vis.anon_mem) draw_stat_row("Anon", series.proc_anon_mb, "");
                            if (vis.file_mem) draw_stat_row("File", series.proc_file_mb, "");
                            if (ov.ram_overlay_proc_cpu) draw_stat_row("CPU", series.proc_cpu_phys_pct, "%");
                            if (ov.ram_overlay_disk_w) draw_stat_row("DiskW", series.disk_write_kbps, "");
                        } else if (active == mm::studio::ChartPanelId::Threads) {
                            if (vis.thread_util) draw_stat_row("Load", series.latest_core_util_pct, "%");
                            if (vis.thread_freq) draw_stat_row("MHz", series.latest_core_freq_mhz, "");
                        } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                            if (vis.power_w) draw_stat_row("Pwr", series.power_w, "W");
                            if (vis.temp_c) draw_stat_row("Temp", series.temp_c, "C");
                            if (vis.disk_read_kbps) draw_stat_row("DiskR", series.disk_read_kbps, "");
                            if (vis.disk_write_kbps) draw_stat_row("DiskW", series.disk_write_kbps, "");
                            if (ov.power_overlay_proc_cpu) draw_stat_row("CPU", series.proc_cpu_phys_pct, "%");
                        }
                        ImGui::EndTable();
                    }
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::EndChild();
}

void render_left_workspace(mm::studio::SharedStudioState& state,
                           std::string& script_status_msg,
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
                script_status_msg = "Loaded default template.";
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85.0f);
            ImGui::InputInt("Interval ms", &state.config.sampling_interval_ms, 5, 25);
            state.config.sampling_interval_ms = std::clamp(state.config.sampling_interval_ms, 5, 1000);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85.0f);
            ImGui::InputInt("Base ms", &state.config.baseline_ms, 100, 500);
            state.config.baseline_ms = std::clamp(state.config.baseline_ms, 0, 10000);

            // Load script from disk with automatic language detection
            ImGui::SetNextItemWidth(-115.0f);
            input_text_string_hint("##ScriptPath", "Path to script (.py, .mjs, .cpp, .sh)...",
                                   state.script_path_buf);
            ImGui::SameLine();
            if (ImGui::Button("Load Script")) {
                std::string loaded_code;
                mm::studio::CodeLanguage detected = state.config.language;
                bool lang_ok = false;
                std::string err;
                if (mm::studio::load_script_from_file(state.script_path_buf, loaded_code, detected,
                                                      lang_ok, err)) {
                    state.code_buffer = std::move(loaded_code);
                    if (lang_ok) {
                        state.config.language = detected;
                        script_status_msg = std::string("Loaded script (detected ") +
                                            mm::studio::language_label(detected) + ").";
                    } else {
                        script_status_msg = "Loaded script.";
                    }
                } else {
                    script_status_msg = err;
                }
            }
            if (!script_status_msg.empty()) {
                ImGui::TextDisabled("%s", script_status_msg.c_str());
            }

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
            const float editor_h = std::max(160.0f, avail_h * 0.68f);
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
            input_text_string_hint("##ImportPath", "Path to inputs (.json, .jsonl, .txt)...",
                                   state.import_path_buf);
            ImGui::SameLine();
            if (ImGui::Button("Import File")) {
                std::string err;
                if (mm::studio::import_inputs_from_file(state.import_path_buf, state.inputs, err)) {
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

void render_right_telemetry(mm::studio::SharedStudioState& state, ExpandedOverlays& ov) {
    if (state.clean_mode_active.load()) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.30f, 0.85f, 0.55f, 1.0f),
                           "CLEAN LAB MODE ACTIVE - Oscilloscope redraw paused");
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

    if (state.expanded_chart != mm::studio::ChartPanelId::None) {
        const float exp_h = std::max(360.0f, avail_h * 0.78f);
        render_expanded_chart_panel(state, series, ov, ImVec2(-1.0f, exp_h));
    } else {
        const float charts_h = std::max(300.0f, avail_h * 0.66f);
        const float half_plot_h = std::max(140.0f, (charts_h - 8.0f) * 0.5f);

        if (ImGui::BeginChild("ChartsPanel", ImVec2(-1.0f, charts_h), false)) {
            const float half_w = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;
            const ImVec2 card_sz(half_w, half_plot_h);

            render_chart_card(mm::studio::ChartPanelId::Cpu, series, state.chart_vis, ov, card_sz,
                              state.expanded_chart);
            ImGui::SameLine();
            render_chart_card(mm::studio::ChartPanelId::Ram, series, state.chart_vis, ov, card_sz,
                              state.expanded_chart);

            render_chart_card(mm::studio::ChartPanelId::Threads, series, state.chart_vis, ov,
                              card_sz, state.expanded_chart);
            ImGui::SameLine();
            render_chart_card(mm::studio::ChartPanelId::PowerDisk, series, state.chart_vis, ov,
                              card_sz, state.expanded_chart);
        }
        ImGui::EndChild();
    }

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

void render_main_menu(GLFWwindow* window,
                      const std::filesystem::path& sessions_dir,
                      mm::studio::SharedStudioState& state,
                      std::vector<mm::studio::SessionMeta>& sessions,
                      std::string& new_session_name,
                      std::string& menu_error,
                      std::string& pending_delete_id) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float card_w = std::min(920.0f, std::max(520.0f, avail.x - 48.0f));
    const float card_h = std::min(680.0f, std::max(400.0f, avail.y - 36.0f));
    const float offset_x = std::max(0.0f, (avail.x - card_w) * 0.5f);
    const float offset_y = std::max(0.0f, (avail.y - card_h) * 0.5f);

    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + offset_x,
                               ImGui::GetCursorPosY() + offset_y));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    if (ImGui::BeginChild("MainMenuCard", ImVec2(card_w, card_h), true)) {
        const auto& dev = state.device;
        ImGui::SetWindowFontScale(1.35f);
        ImGui::TextColored(ImVec4(0.42f, 0.76f, 1.0f, 1.0f), "MachineMetrics Studio");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::TextDisabled("Host: %s (%uC / %uT) | RAM: %.1f GiB | GPUs: %zu",
                            dev.cpu.model_name.c_str(), dev.cpu.physical_cores,
                            dev.cpu.logical_threads,
                            static_cast<double>(dev.memory.total_bytes) / (1024.0 * 1024.0 * 1024.0),
                            dev.gpus.size());
        ImGui::TextDisabled("Sessions directory: %s", sessions_dir.string().c_str());

        ImGui::Spacing();
        ImGui::SeparatorText("New Session");
        ImGui::SetNextItemWidth(card_w - 220.0f);
        const bool enter_pressed = input_text_string_hint(
            "##NewSessionName", "Enter session name (e.g. Lab Run 1)...", new_session_name,
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (ImGui::Button("+ Create & Open", ImVec2(160.0f, 0.0f)) || enter_pressed) {
            std::string err;
            const std::string created_id =
                mm::studio::create_session(sessions_dir, new_session_name, state, err);
            if (!created_id.empty()) {
                new_session_name.clear();
                menu_error.clear();
                pending_delete_id.clear();
                sessions = mm::studio::list_sessions(sessions_dir);
                state.screen = mm::studio::StudioScreen::Workspace;
            } else {
                menu_error = err;
            }
        }

        if (!menu_error.empty()) {
            ImGui::TextColored(ImVec4(0.95f, 0.42f, 0.42f, 1.0f), "%s", menu_error.c_str());
        }

        ImGui::Spacing();
        ImGui::SeparatorText("Saved Sessions");

        const float list_h = std::max(160.0f, ImGui::GetContentRegionAvail().y - 54.0f);
        if (sessions.empty()) {
            ImGui::BeginChild("EmptySessionsBox", ImVec2(-1.0f, list_h), true);
            ImGui::Spacing();
            ImGui::TextDisabled(
                "No saved sessions yet. Create a session above to start profiling and keep "
                "your code, inputs, settings, and charts saved across restarts.");
            ImGui::EndChild();
        } else if (ImGui::BeginTable("SessionsTable", 5,
                                     ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                         ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                                     ImVec2(-1.0f, list_h))) {
            ImGui::TableSetupColumn("Session Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Language", ImGuiTableColumnFlags_WidthFixed, 115.0f);
            ImGui::TableSetupColumn("Inputs", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableSetupColumn("Last Updated", ImGuiTableColumnFlags_WidthFixed, 160.0f);
            ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 200.0f);
            ImGui::TableHeadersRow();

            bool refresh_needed = false;
            for (const auto& meta : sessions) {
                ImGui::PushID(meta.id.c_str());
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(meta.name.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(mm::studio::language_label(meta.language));
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%zu", meta.input_count);
                ImGui::TableSetColumnIndex(3);
                ImGui::TextDisabled("%s", meta.updated_at.c_str());
                ImGui::TableSetColumnIndex(4);

                if (ImGui::SmallButton("Open")) {
                    std::string err;
                    if (mm::studio::load_session(sessions_dir, meta.id, state, err)) {
                        menu_error.clear();
                        pending_delete_id.clear();
                        state.screen = mm::studio::StudioScreen::Workspace;
                    } else {
                        menu_error = err;
                    }
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Copy")) {
                    std::string err;
                    if (!mm::studio::duplicate_session(sessions_dir, meta.id, err).empty()) {
                        menu_error.clear();
                        refresh_needed = true;
                    } else {
                        menu_error = err;
                    }
                }
                ImGui::SameLine();
                if (pending_delete_id == meta.id) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 1.0f));
                    if (ImGui::SmallButton("Confirm")) {
                        std::string err;
                        if (mm::studio::delete_session(sessions_dir, meta.id, err)) {
                            pending_delete_id.clear();
                            menu_error.clear();
                            refresh_needed = true;
                        } else {
                            menu_error = err;
                        }
                    }
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("No")) {
                        pending_delete_id.clear();
                    }
                } else {
                    if (ImGui::SmallButton("Delete")) {
                        pending_delete_id = meta.id;
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (refresh_needed) {
                sessions = mm::studio::list_sessions(sessions_dir);
            }
        }

        ImGui::Spacing();
        if (ImGui::Button("Refresh List", ImVec2(120.0f, 30.0f))) {
            sessions = mm::studio::list_sessions(sessions_dir);
            pending_delete_id.clear();
            menu_error.clear();
        }
        ImGui::SameLine();
        const float exit_btn_w = 120.0f;
        const float right_pos = ImGui::GetWindowContentRegionMax().x - exit_btn_w;
        if (right_pos > ImGui::GetCursorPosX()) {
            ImGui::SetCursorPosX(right_pos);
        }
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.18f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.24f, 0.26f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.50f, 0.14f, 0.16f, 1.0f));
        if (ImGui::Button("Exit", ImVec2(exit_btn_w, 30.0f))) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
        ImGui::PopStyleColor(3);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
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

    const std::filesystem::path sessions_dir = mm::studio::default_sessions_dir();

    mm::studio::SharedStudioState state;
    state.device = mm::analyze_device();
    state.screen = mm::studio::StudioScreen::MainMenu;

    std::vector<mm::studio::SessionMeta> sessions = mm::studio::list_sessions(sessions_dir);
    std::string new_session_name;
    std::string menu_error;
    std::string pending_delete_id;
    std::string script_status_msg;
    std::string import_status_msg;
    ExpandedOverlays expanded_overlays;
    std::thread worker;

    while (!glfwWindowShouldClose(window)) {
        if (state.clean_mode_active.load()) {
            // Minimize observer effect during Clean Lab measurements.
            glfwWaitEventsTimeout(0.25);
        } else {
            glfwPollEvents();
        }

        // Auto-save whenever a background run finishes.
        if (state.needs_session_save.exchange(false) && !state.active_session_id.empty()) {
            std::string save_err;
            (void)mm::studio::save_session(sessions_dir, state, save_err);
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

        if (state.screen == mm::studio::StudioScreen::MainMenu) {
            render_main_menu(window, sessions_dir, state, sessions, new_session_name, menu_error,
                             pending_delete_id);
        } else {
            // --- TOP CONTROL BAR ---
            const bool is_running = state.running.load();
            const auto& dev = state.device;

            ImGui::BeginDisabled(is_running);
            if (ImGui::Button("<- Main Menu")) {
                std::string save_err;
                (void)mm::studio::save_session(sessions_dir, state, save_err);
                sessions = mm::studio::list_sessions(sessions_dir);
                state.expanded_chart = mm::studio::ChartPanelId::None;
                state.screen = mm::studio::StudioScreen::MainMenu;
            }
            ImGui::SameLine();
            if (ImGui::Button("Save")) {
                std::string save_err;
                if (mm::studio::save_session(sessions_dir, state, save_err)) {
                    std::lock_guard<std::mutex> lock(state.data_mutex);
                    state.status_banner = "Session saved (" + state.last_saved_at + ")";
                } else {
                    std::lock_guard<std::mutex> lock(state.data_mutex);
                    state.status_banner = "Save failed: " + save_err;
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.45f, 0.78f, 1.0f, 1.0f), "Session: %s",
                               state.active_session_name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("| %s (%uC/%uT) | %.1f GiB RAM",
                                dev.cpu.model_name.c_str(), dev.cpu.physical_cores,
                                dev.cpu.logical_threads,
                                static_cast<double>(dev.memory.total_bytes) /
                                    (1024.0 * 1024.0 * 1024.0));

            ImGui::BeginDisabled(is_running);
            ImGui::SetNextItemWidth(150.0f);
            input_text_string("Exp ID", state.config.experiment_id);
            ImGui::SameLine();
            const char* modes[] = {"Live Monitor", "Clean Lab (Paused Render)"};
            int mode_idx = static_cast<int>(state.config.mode);
            ImGui::SetNextItemWidth(195.0f);
            if (ImGui::Combo("Mode", &mode_idx, modes, 2)) {
                state.config.mode = static_cast<mm::studio::RunMode>(mode_idx);
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(240.0f);
            input_text_string("Output Dir", state.config.output_dir);
            ImGui::SameLine();
            ImGui::Checkbox("Auto-Export", &state.config.auto_export);
            ImGui::SameLine();
            if (ImGui::Button("Run Experiment")) {
                std::string save_err;
                (void)mm::studio::save_session(sessions_dir, state, save_err);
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
            const float left_w = std::max(420.0f, total_w * 0.40f);

            ImGui::BeginChild("LeftWorkspace", ImVec2(left_w, -1.0f), true);
            render_left_workspace(state, script_status_msg, import_status_msg);
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("RightTelemetry", ImVec2(-1.0f, -1.0f), true);
            render_right_telemetry(state, expanded_overlays);
            ImGui::EndChild();
        }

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

    // Persist active session cleanly on window close so nothing is lost.
    if (!state.active_session_id.empty()) {
        std::string save_err;
        (void)mm::studio::save_session(sessions_dir, state, save_err);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
