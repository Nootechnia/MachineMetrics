#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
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

// ---------------------------------------------------------------------------
// Visual theme: neutral graphite surfaces with a single steel-blue accent.
// ---------------------------------------------------------------------------
namespace palette {
constexpr ImVec4 kBgWindow{0.071f, 0.078f, 0.090f, 1.00f};
constexpr ImVec4 kBgPanel{0.090f, 0.098f, 0.114f, 1.00f};
constexpr ImVec4 kBgPlot{0.078f, 0.086f, 0.100f, 1.00f};
constexpr ImVec4 kBgFrame{0.125f, 0.137f, 0.161f, 1.00f};
constexpr ImVec4 kBgFrameHover{0.149f, 0.165f, 0.192f, 1.00f};
constexpr ImVec4 kBgFrameActive{0.173f, 0.192f, 0.224f, 1.00f};
constexpr ImVec4 kBorder{0.161f, 0.176f, 0.204f, 1.00f};
constexpr ImVec4 kText{0.855f, 0.867f, 0.886f, 1.00f};
constexpr ImVec4 kTextMuted{0.525f, 0.553f, 0.596f, 1.00f};
constexpr ImVec4 kTextFaint{0.380f, 0.404f, 0.443f, 1.00f};
constexpr ImVec4 kAccent{0.290f, 0.490f, 0.710f, 1.00f};
constexpr ImVec4 kAccentHover{0.341f, 0.549f, 0.776f, 1.00f};
constexpr ImVec4 kAccentActive{0.243f, 0.427f, 0.635f, 1.00f};
constexpr ImVec4 kSuccess{0.435f, 0.702f, 0.541f, 1.00f};
constexpr ImVec4 kWarning{0.851f, 0.682f, 0.396f, 1.00f};
constexpr ImVec4 kDanger{0.776f, 0.333f, 0.345f, 1.00f};
constexpr ImVec4 kDangerHover{0.851f, 0.396f, 0.404f, 1.00f};
}  // namespace palette

struct StudioFonts {
    ImFont* ui = nullptr;
    ImFont* mono = nullptr;
    ImFont* title = nullptr;
};

StudioFonts g_fonts;

std::string first_existing_path(const char* env_var, std::initializer_list<const char*> candidates) {
    if (env_var != nullptr) {
        if (const char* from_env = std::getenv(env_var); from_env != nullptr && *from_env != '\0') {
            std::error_code ec;
            if (std::filesystem::is_regular_file(from_env, ec)) return from_env;
        }
    }
    for (const char* path : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) return path;
    }
    return {};
}

ImFont* add_font_or_null(const std::string& path, float size_px) {
    if (path.empty()) return nullptr;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = false;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size_px, &cfg);
}

// Loads a proportional UI font and a monospace font from common system locations.
// MM_STUDIO_FONT / MM_STUDIO_MONO_FONT override the search. Falls back to the
// built-in Dear ImGui font when nothing is found.
void load_studio_fonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    const std::string ui_path = first_existing_path(
        "MM_STUDIO_FONT",
        {"/usr/share/fonts/opentype/inter/Inter-Regular.otf",
         "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
         "/usr/share/fonts/inter/Inter-Regular.otf",
         "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/TTF/DejaVuSans.ttf",
         "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
         "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
         "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf"});
    const std::string title_path = first_existing_path(
        nullptr,
        {"/usr/share/fonts/opentype/inter/Inter-SemiBold.otf",
         "/usr/share/fonts/truetype/inter/Inter-SemiBold.ttf",
         "/usr/share/fonts/inter/Inter-SemiBold.otf",
         "/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf",
         "/usr/share/fonts/noto/NotoSans-SemiBold.ttf",
         "/usr/share/fonts/google-noto/NotoSans-SemiBold.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
         "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
         "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf"});
    const std::string mono_path = first_existing_path(
        "MM_STUDIO_MONO_FONT",
        {"/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Regular.ttf",
         "/usr/share/fonts/TTF/JetBrainsMono-Regular.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
         "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
         "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
         "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
         "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
         "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
         "/usr/share/fonts/truetype/ubuntu/UbuntuMono-R.ttf"});

    g_fonts.ui = add_font_or_null(ui_path, std::round(15.0f * scale));
    if (g_fonts.ui == nullptr) {
        ImFontConfig cfg;
        cfg.SizePixels = std::round(13.0f * scale);
        g_fonts.ui = io.Fonts->AddFontDefault(&cfg);
    }
    g_fonts.mono = add_font_or_null(mono_path, std::round(13.5f * scale));
    if (g_fonts.mono == nullptr) g_fonts.mono = g_fonts.ui;
    g_fonts.title = add_font_or_null(title_path.empty() ? ui_path : title_path,
                                     std::round(21.0f * scale));
    if (g_fonts.title == nullptr) g_fonts.title = g_fonts.ui;
    io.FontDefault = g_fonts.ui;
}

void apply_studio_theme(float scale) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark(&st);

    st.WindowRounding = 0.0f;
    st.ChildRounding = 6.0f;
    st.FrameRounding = 4.0f;
    st.PopupRounding = 6.0f;
    st.TabRounding = 4.0f;
    st.GrabRounding = 4.0f;
    st.ScrollbarRounding = 6.0f;
    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 1.0f;
    st.FrameBorderSize = 0.0f;
    st.PopupBorderSize = 1.0f;
    st.TabBorderSize = 0.0f;
    st.TabBarBorderSize = 1.0f;
    st.TabBarOverlineSize = 2.0f;
    st.WindowPadding = ImVec2(14.0f, 12.0f);
    st.FramePadding = ImVec2(8.0f, 5.0f);
    st.CellPadding = ImVec2(8.0f, 4.0f);
    st.ItemSpacing = ImVec2(8.0f, 7.0f);
    st.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    st.ScrollbarSize = 11.0f;
    st.GrabMinSize = 10.0f;
    st.SeparatorTextBorderSize = 1.0f;
    st.SeparatorTextPadding = ImVec2(0.0f, 4.0f);
    st.SeparatorTextAlign = ImVec2(0.0f, 0.5f);

    using namespace palette;
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = kText;
    c[ImGuiCol_TextDisabled] = kTextMuted;
    c[ImGuiCol_WindowBg] = kBgWindow;
    c[ImGuiCol_ChildBg] = kBgPanel;
    c[ImGuiCol_PopupBg] = ImVec4(0.106f, 0.118f, 0.137f, 0.98f);
    c[ImGuiCol_Border] = kBorder;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = kBgFrame;
    c[ImGuiCol_FrameBgHovered] = kBgFrameHover;
    c[ImGuiCol_FrameBgActive] = kBgFrameActive;
    c[ImGuiCol_TitleBg] = kBgWindow;
    c[ImGuiCol_TitleBgActive] = kBgPanel;
    c[ImGuiCol_MenuBarBg] = kBgPanel;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.20f, 0.22f, 0.25f, 1.0f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.25f, 0.27f, 0.31f, 1.0f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.30f, 0.33f, 0.37f, 1.0f);
    c[ImGuiCol_CheckMark] = kAccentHover;
    c[ImGuiCol_SliderGrab] = kAccent;
    c[ImGuiCol_SliderGrabActive] = kAccentHover;
    c[ImGuiCol_Button] = kBgFrame;
    c[ImGuiCol_ButtonHovered] = kBgFrameHover;
    c[ImGuiCol_ButtonActive] = kBgFrameActive;
    c[ImGuiCol_Header] = ImVec4(0.141f, 0.157f, 0.184f, 1.0f);
    c[ImGuiCol_HeaderHovered] = kBgFrameHover;
    c[ImGuiCol_HeaderActive] = kBgFrameActive;
    c[ImGuiCol_Separator] = kBorder;
    c[ImGuiCol_SeparatorHovered] = kAccent;
    c[ImGuiCol_SeparatorActive] = kAccentHover;
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = kAccent;
    c[ImGuiCol_ResizeGripActive] = kAccentHover;
    c[ImGuiCol_Tab] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabHovered] = kBgFrameHover;
    c[ImGuiCol_TabSelected] = kBgFrame;
    c[ImGuiCol_TabSelectedOverline] = kAccent;
    c[ImGuiCol_TabDimmed] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabDimmedSelected] = kBgFrame;
    c[ImGuiCol_TabDimmedSelectedOverline] = kBorder;
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.110f, 0.122f, 0.141f, 1.0f);
    c[ImGuiCol_TableBorderStrong] = kBorder;
    c[ImGuiCol_TableBorderLight] = ImVec4(0.133f, 0.145f, 0.169f, 1.0f);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.018f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(kAccent.x, kAccent.y, kAccent.z, 0.35f);
    c[ImGuiCol_NavHighlight] = kAccent;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);

    st.ScaleAllSizes(scale);

    // ImPlot: quiet grid, transparent frame, muted qualitative colormap.
    ImPlotStyle& ps = ImPlot::GetStyle();
    ps.LineWeight = 1.6f;
    ps.MarkerSize = 3.0f;
    ps.PlotBorderSize = 0.0f;
    ps.MinorAlpha = 0.0f;
    ps.PlotPadding = ImVec2(6.0f * scale, 6.0f * scale);
    ps.LabelPadding = ImVec2(4.0f * scale, 3.0f * scale);
    ps.LegendPadding = ImVec2(6.0f * scale, 4.0f * scale);
    ps.LegendInnerPadding = ImVec2(6.0f * scale, 3.0f * scale);
    ps.LegendSpacing = ImVec2(10.0f * scale, 2.0f * scale);
    ps.MajorTickLen = ImVec2(0.0f, 0.0f);
    ps.MinorTickLen = ImVec2(0.0f, 0.0f);
    ps.FitPadding = ImVec2(0.02f, 0.08f);

    ImVec4* pc = ps.Colors;
    pc[ImPlotCol_FrameBg] = ImVec4(0, 0, 0, 0);
    pc[ImPlotCol_PlotBg] = kBgPlot;
    pc[ImPlotCol_PlotBorder] = ImVec4(0, 0, 0, 0);
    pc[ImPlotCol_LegendBg] = ImVec4(0, 0, 0, 0);
    pc[ImPlotCol_LegendBorder] = ImVec4(0, 0, 0, 0);
    pc[ImPlotCol_LegendText] = kTextMuted;
    pc[ImPlotCol_TitleText] = kText;
    pc[ImPlotCol_InlayText] = kTextMuted;
    pc[ImPlotCol_AxisText] = kTextFaint;
    pc[ImPlotCol_AxisGrid] = ImVec4(1.0f, 1.0f, 1.0f, 0.055f);
    pc[ImPlotCol_AxisTick] = ImVec4(0, 0, 0, 0);
    pc[ImPlotCol_AxisBg] = ImVec4(0, 0, 0, 0);
    pc[ImPlotCol_AxisBgHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
    pc[ImPlotCol_AxisBgActive] = ImVec4(1.0f, 1.0f, 1.0f, 0.05f);
    pc[ImPlotCol_Selection] = kAccentHover;
    pc[ImPlotCol_Crosshairs] = ImVec4(1.0f, 1.0f, 1.0f, 0.35f);

    static const ImVec4 kSeriesColors[] = {
        ImVec4(0.416f, 0.624f, 0.831f, 1.0f),  // steel blue
        ImVec4(0.839f, 0.647f, 0.361f, 1.0f),  // amber
        ImVec4(0.373f, 0.702f, 0.631f, 1.0f),  // teal
        ImVec4(0.788f, 0.447f, 0.478f, 1.0f),  // rose
        ImVec4(0.612f, 0.561f, 0.769f, 1.0f),  // lavender
        ImVec4(0.541f, 0.588f, 0.659f, 1.0f),  // slate
    };
    static ImPlotColormap studio_cmap = -1;
    if (studio_cmap < 0) {
        studio_cmap = ImPlot::AddColormap("MMStudio", kSeriesColors,
                                          static_cast<int>(std::size(kSeriesColors)), true);
    }
    ps.Colormap = studio_cmap;
}

// --- Small UI helpers -------------------------------------------------------

void push_accent_button() {
    ImGui::PushStyleColor(ImGuiCol_Button, palette::kAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, palette::kAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, palette::kAccentActive);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
}

void push_danger_button() {
    ImGui::PushStyleColor(ImGuiCol_Button, palette::kDanger);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, palette::kDangerHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, palette::kDanger);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
}

void push_ghost_button() {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, palette::kBgFrameHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, palette::kBgFrameActive);
    ImGui::PushStyleColor(ImGuiCol_Text, palette::kTextMuted);
}

void pop_button_colors() { ImGui::PopStyleColor(4); }

float button_width(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// Muted label aligned with the frame of the widget that follows it.
void form_label(const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(palette::kTextMuted, "%s", text);
}

void status_dot(const ImVec4& color) {
    const float r = ImGui::GetTextLineHeight() * 0.22f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r + 1.0f, p.y + h * 0.5f), r,
                                                ImGui::GetColorU32(color));
    ImGui::Dummy(ImVec2(r * 2.0f + 2.0f, h));
}

bool contains_ci(const std::string& haystack, const char* needle) {
    std::string lower(haystack.size(), '\0');
    std::transform(haystack.begin(), haystack.end(), lower.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return lower.find(needle) != std::string::npos;
}

bool series_has_signal(const std::vector<double>& data) {
    return std::any_of(data.begin(), data.end(),
                       [](double v) { return std::isfinite(v) && std::fabs(v) > 1e-9; });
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
        case mm::studio::ChartPanelId::Cpu: return "CPU utilization (%)";
        case mm::studio::ChartPanelId::Ram: return "Memory (MiB)";
        case mm::studio::ChartPanelId::Threads: return "Per-thread load (%)";
        case mm::studio::ChartPanelId::PowerDisk: return "Power, thermal & disk I/O";
        case mm::studio::ChartPanelId::None: break;
    }
    return "Telemetry";
}

// Event markers are drawn as thin vertical lines grouped by kind. Text labels on
// the time axis overlap as soon as a run has more than a couple of inputs, so the
// detail lives in the Event Log tab and the expanded view only shows a legend.
void draw_event_markers(const std::vector<mm::EventRecord>& events, bool enabled, bool expanded) {
    if (!enabled || events.empty()) return;
    std::vector<double> input_xs;
    std::vector<double> token_xs;
    std::vector<double> lifecycle_xs;
    for (const auto& ev : events) {
        const double x = ev.ts_rel_ms / 1000.0;
        switch (ev.kind) {
            case mm::EventKind::InputBegin: input_xs.push_back(x); break;
            case mm::EventKind::TokenFirst: token_xs.push_back(x); break;
            case mm::EventKind::ModelLoadStart:
            case mm::EventKind::IdleEvict:
            case mm::EventKind::IdleWake: lifecycle_xs.push_back(x); break;
            default: break;
        }
    }
    const ImPlotItemFlags item_flags = expanded ? ImPlotItemFlags_None : ImPlotItemFlags_NoLegend;
    const float alpha = expanded ? 0.55f : 0.30f;
    auto draw = [&](const char* label, const std::vector<double>& xs, ImVec4 col) {
        if (xs.empty()) return;
        col.w = alpha;
        ImPlot::SetNextLineStyle(col, 1.0f);
        ImPlot::PlotInfLines(label, xs.data(), static_cast<int>(xs.size()), item_flags);
    };
    draw("Input start", input_xs, palette::kTextMuted);
    draw("First token", token_xs, ImVec4(0.373f, 0.702f, 0.631f, 1.0f));
    draw("Model / idle", lifecycle_xs, palette::kWarning);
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

void centered_placeholder(const ImVec2& size, const char* line1, const char* line2) {
    ImVec2 region = size;
    if (region.x <= 0.0f) region.x = ImGui::GetContentRegionAvail().x;
    if (region.y <= 0.0f) region.y = ImGui::GetContentRegionAvail().y;
    const ImVec2 origin = ImGui::GetCursorPos();
    const float line_h = ImGui::GetTextLineHeightWithSpacing();
    const float block_h = line2 ? line_h * 2.0f : line_h;
    const float y = origin.y + std::max(0.0f, (region.y - block_h) * 0.5f);
    const float w1 = ImGui::CalcTextSize(line1).x;
    ImGui::SetCursorPos(ImVec2(origin.x + std::max(0.0f, (region.x - w1) * 0.5f), y));
    ImGui::TextColored(palette::kTextMuted, "%s", line1);
    if (line2 != nullptr) {
        const float w2 = ImGui::CalcTextSize(line2).x;
        ImGui::SetCursorPos(ImVec2(origin.x + std::max(0.0f, (region.x - w2) * 0.5f), y + line_h));
        ImGui::TextColored(palette::kTextFaint, "%s", line2);
    }
    ImGui::SetCursorPos(origin);
    ImGui::Dummy(region);
}

void setup_legend() {
    ImPlot::SetupLegend(ImPlotLocation_North, ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_Outside);
}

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
    // Axis titles only in the expanded view; the card title already carries the unit.
    auto axis_label = [expanded](const char* label) -> const char* {
        return expanded ? label : nullptr;
    };

    std::string plot_id = std::string("##Plot_") + std::to_string(static_cast<int>(panel)) +
                          (expanded ? "_exp" : "_grid");

    if (panel == mm::studio::ChartPanelId::Cpu) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            setup_legend();
            ImPlot::SetupAxes(axis_label("Time (s)"), axis_label("CPU (%)"), x_flags, y_flags);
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
                    ImPlot::PlotLine("System", series.ts_s.data(), series.sys_cpu_pct.data(), n);
                }
                if (vis.proc_cpu) {
                    ImPlot::PlotLine("Process (% phys)", series.ts_s.data(),
                                     series.proc_cpu_phys_pct.data(), n);
                }
                if (need_y2) {
                    ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                    if (ov.cpu_overlay_power && series_has_signal(series.power_w)) {
                        ImPlot::PlotLine("Power (W)", series.ts_s.data(), series.power_w.data(), n);
                    }
                    if (ov.cpu_overlay_pss) {
                        ImPlot::PlotLine("PSS total (MiB)", series.ts_s.data(),
                                         series.proc_pss_mb.data(), n);
                    }
                }
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                draw_event_markers(series.events, vis.show_events, expanded);
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    } else if (panel == mm::studio::ChartPanelId::Ram) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            setup_legend();
            ImPlot::SetupAxes(axis_label("Time (s)"), axis_label("Memory (MiB)"), x_flags, y_flags);
            const bool need_y2 = expanded && (ov.ram_overlay_proc_cpu || ov.ram_overlay_disk_w);
            if (need_y2) {
                ImPlot::SetupAxis(ImAxis_Y2, "Overlay (% / KiB/s)",
                                  ImPlotAxisFlags_AuxDefault | y_flags);
            }
            if (n > 0) {
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (vis.pss_total) {
                    ImPlot::PlotLine("PSS total", series.ts_s.data(), series.proc_pss_mb.data(), n);
                }
                if (vis.anon_mem) {
                    ImPlot::PlotLine("Anon (heap/KV)", series.ts_s.data(),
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
                        ImPlot::PlotLine("Disk write (KiB/s)", series.ts_s.data(),
                                         series.disk_write_kbps.data(), n);
                    }
                }
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                draw_event_markers(series.events, vis.show_events, expanded);
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    } else if (panel == mm::studio::ChartPanelId::Threads) {
        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            setup_legend();
            const int nc = static_cast<int>(series.latest_core_util_pct.size());
            // Logical threads are discrete: integer ticks labelled T0..Tn-1, thinned out
            // when there are too many to read.
            ImPlot::SetupAxes(axis_label("Logical thread"), axis_label("Load (%)"),
                              ImPlotAxisFlags_None, ImPlotAxisFlags_None);
            ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 105.0, ImGuiCond_Always);
            if (nc > 0) {
                ImPlot::SetupAxisLimits(ImAxis_X1, -0.6, static_cast<double>(nc) - 0.4,
                                        ImGuiCond_Always);
                const int step = std::max(1, (nc + 15) / 16);
                std::vector<double> tick_pos;
                std::vector<std::string> tick_txt;
                for (int i = 0; i < nc; i += step) {
                    tick_pos.push_back(static_cast<double>(i));
                    tick_txt.push_back("T" + std::to_string(i));
                }
                std::vector<const char*> tick_ptrs;
                tick_ptrs.reserve(tick_txt.size());
                for (const auto& t : tick_txt) tick_ptrs.push_back(t.c_str());
                ImPlot::SetupAxisTicks(ImAxis_X1, tick_pos.data(), static_cast<int>(tick_pos.size()),
                                       tick_ptrs.data());
            } else {
                ImPlot::SetupAxisTicks(ImAxis_X1, nullptr, 0);
            }
            if (vis.thread_freq) {
                ImPlot::SetupAxis(ImAxis_Y2, axis_label("Freq (MHz)"),
                                  ImPlotAxisFlags_AuxDefault | ImPlotAxisFlags_AutoFit);
            }
            if (nc > 0) {
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (vis.thread_util) {
                    // A single series needs no legend entry; the card title names it.
                    const ImPlotItemFlags bar_flags =
                        vis.thread_freq ? ImPlotItemFlags_None : ImPlotItemFlags_NoLegend;
                    ImPlot::PlotBars("Load (%)", series.latest_core_util_pct.data(), nc, 0.55,
                                     0.0, bar_flags);
                }
                if (vis.thread_freq && series.latest_core_freq_mhz.size() == series.latest_core_util_pct.size()) {
                    ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                    ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle);
                    ImPlot::PlotLine("Freq (MHz)", series.latest_core_freq_mhz.data(), nc);
                }
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    } else if (panel == mm::studio::ChartPanelId::PowerDisk) {
        const bool has_power = series_has_signal(series.power_w);
        const bool has_temp = series_has_signal(series.temp_c);
        const bool show_power = vis.power_w && has_power;
        const bool show_temp = vis.temp_c && has_temp;
        const bool show_proc_cpu = expanded && ov.power_overlay_proc_cpu;
        const bool any_series =
            show_power || show_temp || vis.disk_read_kbps || vis.disk_write_kbps || show_proc_cpu;

        // Hosts without RAPL / hwmon report zeros. Say so instead of drawing a flat line.
        if (n > 0 && !any_series) {
            centered_placeholder(plot_size,
                                 (has_power || has_temp) ? "No series selected"
                                                         : "No power or thermal sensor on this host",
                                 expanded ? "Enable disk read/write in the variables panel"
                                          : "Expand to show disk I/O instead");
            if (clicked_to_expand && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                *clicked_to_expand = true;
            }
            return;
        }

        if (ImPlot::BeginPlot(plot_id.c_str(), plot_size, plot_flags)) {
            setup_legend();
            const bool need_y1 = show_power || show_temp || !(vis.disk_read_kbps || vis.disk_write_kbps || show_proc_cpu);
            const bool need_y2 = need_y1 && (vis.disk_read_kbps || vis.disk_write_kbps || show_proc_cpu);
            ImPlot::SetupAxes(axis_label("Time (s)"),
                              axis_label(need_y1 ? "Power (W) / Temp (C)" : "Disk (KiB/s) / CPU (%)"),
                              x_flags, y_flags);
            if (need_y2) {
                ImPlot::SetupAxis(ImAxis_Y2, axis_label("Disk (KiB/s) / CPU (%)"),
                                  ImPlotAxisFlags_AuxDefault | y_flags);
            }
            if (n > 0) {
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                if (show_power) {
                    ImPlot::PlotLine("Power (W)", series.ts_s.data(), series.power_w.data(), n);
                }
                if (show_temp) {
                    ImPlot::PlotLine("Temp (C)", series.ts_s.data(), series.temp_c.data(), n);
                }
                if (need_y2) ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
                if (vis.disk_read_kbps) {
                    ImPlot::PlotLine("Disk read (KiB/s)", series.ts_s.data(),
                                     series.disk_read_kbps.data(), n);
                }
                if (vis.disk_write_kbps) {
                    ImPlot::PlotLine("Disk write (KiB/s)", series.ts_s.data(),
                                     series.disk_write_kbps.data(), n);
                }
                if (show_proc_cpu) {
                    ImPlot::PlotLine("Process CPU (%)", series.ts_s.data(),
                                     series.proc_cpu_phys_pct.data(), n);
                }
                ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);
                draw_event_markers(series.events, vis.show_events, expanded);
            }
            if (clicked_to_expand && clicked_plot_without_drag()) {
                *clicked_to_expand = true;
            }
            ImPlot::EndPlot();
        }
    }
}

// `sensor_backed` marks series that read zeros when the host has no sensor.
void draw_stat_row(const char* name, const std::vector<double>& data, const char* unit,
                   bool sensor_backed = false) {
    const auto st = compute_series_stats(data);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(name);
    if (!st.valid || (sensor_backed && !series_has_signal(data))) {
        const char* empty = st.valid ? "n/a" : "-";
        for (int col = 1; col <= 3; ++col) {
            ImGui::TableSetColumnIndex(col);
            ImGui::TextDisabled("%s", empty);
        }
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
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginChild(child_id.c_str(), card_size, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(chart_panel_title(panel));
        const char* expand_label = "Expand";
        const float btn_w = button_width(expand_label);
        ImGui::SameLine(std::max(0.0f, ImGui::GetWindowContentRegionMax().x - btn_w));
        push_ghost_button();
        if (ImGui::Button(expand_label)) {
            expanded_out = panel;
        }
        pop_button_colors();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Open the interactive view with variables and statistics");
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
    const bool has_power = series_has_signal(series.power_w);
    const bool has_temp = series_has_signal(series.temp_c);

    // Pressing Escape when not typing returns to the 2x2 grid view.
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        state.expanded_chart = mm::studio::ChartPanelId::None;
        return;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginChild("ExpandedChartContainer", panel_size, ImGuiChildFlags_Borders)) {
        // --- Toolbar: back, chart switcher (segmented), view actions on the right ---
        push_ghost_button();
        const bool go_back = ImGui::Button("< Grid");
        pop_button_colors();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the grid view (Esc)");
        if (go_back) {
            state.expanded_chart = mm::studio::ChartPanelId::None;
            ImGui::EndChild();
            ImGui::PopStyleVar();
            return;
        }
        ImGui::SameLine();

        auto switcher_btn = [&](const char* label, mm::studio::ChartPanelId target) {
            const bool is_sel = (active == target);
            if (is_sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, palette::kBgFrameActive);
                ImGui::PushStyleColor(ImGuiCol_Text, palette::kText);
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_Text, palette::kTextMuted);
            }
            if (ImGui::Button(label)) {
                state.expanded_chart = target;
            }
            ImGui::PopStyleColor(2);
            ImGui::SameLine(0.0f, 2.0f);
        };
        switcher_btn("CPU", mm::studio::ChartPanelId::Cpu);
        switcher_btn("Memory", mm::studio::ChartPanelId::Ram);
        switcher_btn("Threads", mm::studio::ChartPanelId::Threads);
        switcher_btn("Power / Disk", mm::studio::ChartPanelId::PowerDisk);

        const char* vars_label = state.show_chart_controls ? "Hide panel" : "Variables";
        const float right_w = button_width("Fit axes") + button_width("Show all") +
                              button_width("Hide all") + button_width(vars_label) +
                              ImGui::GetStyle().ItemSpacing.x * 3.0f;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 8.0f,
                                 ImGui::GetWindowContentRegionMax().x - right_w));
        if (ImGui::Button("Fit axes")) {
            force_fit_once = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Show all")) {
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
        if (ImGui::Button("Hide all")) {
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
        if (ImGui::Button(vars_label)) {
            state.show_chart_controls = !state.show_chart_controls;
        }

        ImGui::Spacing();

        // --- Body: large plot + collapsible variable inspector ---
        const float ctrl_w = state.show_chart_controls ? 290.0f : 0.0f;
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float plot_w =
            state.show_chart_controls ? std::max(260.0f, avail_w - ctrl_w - 8.0f) : -1.0f;

        render_single_plot(active, series, vis, ov, ImVec2(plot_w, -1.0f), true, force_fit_once,
                           nullptr);

        if (state.show_chart_controls) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, palette::kBgWindow);
            if (ImGui::BeginChild("ChartVarInspector", ImVec2(-1.0f, -1.0f), ImGuiChildFlags_Borders)) {
                ImGui::TextUnformatted(chart_panel_title(active));
                ImGui::PushStyleColor(ImGuiCol_Text, palette::kTextFaint);
                ImGui::TextWrapped("Drag to pan, scroll to zoom.");
                ImGui::PopStyleColor();

                auto sensor_checkbox = [](const char* label, bool* value, bool available) {
                    ImGui::BeginDisabled(!available);
                    ImGui::Checkbox(label, value);
                    ImGui::EndDisabled();
                    if (!available) {
                        ImGui::SameLine();
                        ImGui::TextColored(palette::kTextFaint, "no sensor");
                    }
                };

                ImGui::SeparatorText("Series");
                if (active == mm::studio::ChartPanelId::Cpu) {
                    ImGui::Checkbox("System CPU (%)", &vis.sys_cpu);
                    ImGui::Checkbox("Process CPU (% phys)", &vis.proc_cpu);
                } else if (active == mm::studio::ChartPanelId::Ram) {
                    ImGui::Checkbox("PSS total (MiB)", &vis.pss_total);
                    ImGui::Checkbox("Anon heap/KV (MiB)", &vis.anon_mem);
                    ImGui::Checkbox("File mmap (MiB)", &vis.file_mem);
                } else if (active == mm::studio::ChartPanelId::Threads) {
                    ImGui::Checkbox("Thread load (%)", &vis.thread_util);
                    ImGui::Checkbox("Thread frequency (MHz)", &vis.thread_freq);
                } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                    sensor_checkbox("Power (W)", &vis.power_w, has_power);
                    sensor_checkbox("Temperature (C)", &vis.temp_c, has_temp);
                    ImGui::Checkbox("Disk read (KiB/s)", &vis.disk_read_kbps);
                    ImGui::Checkbox("Disk write (KiB/s)", &vis.disk_write_kbps);
                }

                if (active != mm::studio::ChartPanelId::Threads) {
                    ImGui::SeparatorText("Overlay (right axis)");
                    if (active == mm::studio::ChartPanelId::Cpu) {
                        sensor_checkbox("Power (W)", &ov.cpu_overlay_power, has_power);
                        ImGui::Checkbox("PSS total (MiB)", &ov.cpu_overlay_pss);
                    } else if (active == mm::studio::ChartPanelId::Ram) {
                        ImGui::Checkbox("Process CPU (%)", &ov.ram_overlay_proc_cpu);
                        ImGui::Checkbox("Disk write (KiB/s)", &ov.ram_overlay_disk_w);
                    } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                        ImGui::Checkbox("Process CPU (%)", &ov.power_overlay_proc_cpu);
                    }
                }

                ImGui::SeparatorText("View");
                ImGui::Checkbox("Event markers", &vis.show_events);
                ImGui::Checkbox("Auto-fit X axis", &vis.auto_fit_x);
                ImGui::Checkbox("Auto-fit Y axis", &vis.auto_fit_y);

                ImGui::SeparatorText("Statistics");
                if (ImGui::BeginTable("SeriesStatsTbl", 4,
                                      ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
                    const float num_w = ImGui::CalcTextSize("000.0%").x;
                    ImGui::TableSetupColumn("Series", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Mean", ImGuiTableColumnFlags_WidthFixed, num_w);
                    ImGui::TableSetupColumn("Peak", ImGuiTableColumnFlags_WidthFixed, num_w);
                    ImGui::TableSetupColumn("Last", ImGuiTableColumnFlags_WidthFixed, num_w);
                    ImGui::TableHeadersRow();

                    if (active == mm::studio::ChartPanelId::Cpu) {
                        if (vis.sys_cpu) draw_stat_row("System", series.sys_cpu_pct, "%");
                        if (vis.proc_cpu) draw_stat_row("Process", series.proc_cpu_phys_pct, "%");
                        if (ov.cpu_overlay_power) draw_stat_row("Power", series.power_w, "W", true);
                        if (ov.cpu_overlay_pss) draw_stat_row("PSS", series.proc_pss_mb, "");
                    } else if (active == mm::studio::ChartPanelId::Ram) {
                        if (vis.pss_total) draw_stat_row("PSS", series.proc_pss_mb, "");
                        if (vis.anon_mem) draw_stat_row("Anon", series.proc_anon_mb, "");
                        if (vis.file_mem) draw_stat_row("File", series.proc_file_mb, "");
                        if (ov.ram_overlay_proc_cpu) draw_stat_row("CPU", series.proc_cpu_phys_pct, "%");
                        if (ov.ram_overlay_disk_w) draw_stat_row("Disk W", series.disk_write_kbps, "");
                    } else if (active == mm::studio::ChartPanelId::Threads) {
                        if (vis.thread_util) draw_stat_row("Load", series.latest_core_util_pct, "%");
                        if (vis.thread_freq) draw_stat_row("MHz", series.latest_core_freq_mhz, "", true);
                    } else if (active == mm::studio::ChartPanelId::PowerDisk) {
                        if (vis.power_w) draw_stat_row("Power", series.power_w, "W", true);
                        if (vis.temp_c) draw_stat_row("Temp", series.temp_c, "C", true);
                        if (vis.disk_read_kbps) draw_stat_row("Disk R", series.disk_read_kbps, "");
                        if (vis.disk_write_kbps) draw_stat_row("Disk W", series.disk_write_kbps, "");
                        if (ov.power_overlay_proc_cpu) draw_stat_row("CPU", series.proc_cpu_phys_pct, "%");
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// Two-column settings form: muted label on the left, field stretched on the right.
bool begin_form(const char* id, int pairs) {
    const int columns = pairs * 2;
    if (!ImGui::BeginTable(id, columns, ImGuiTableFlags_SizingStretchProp)) return false;
    for (int i = 0; i < pairs; ++i) {
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch);
    }
    return true;
}

void form_cell_label(const char* text) {
    ImGui::TableNextColumn();
    form_label(text);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void render_left_workspace(mm::studio::SharedStudioState& state,
                           std::string& script_status_msg,
                           std::string& import_status_msg) {
    const bool is_running = state.running.load();

    if (ImGui::BeginTabBar("WorkspaceTabs")) {
        // --- TAB 1: CODE LAB ---
        if (ImGui::BeginTabItem("Code Lab")) {
            ImGui::Spacing();
            ImGui::BeginDisabled(is_running);
            if (begin_form("CodeLabForm", 2)) {
                const char* langs[] = {"Python 3", "Node.js (ESM)", "C++20 (Native)", "Bash / Shell"};
                int lang_idx = static_cast<int>(state.config.language);
                form_cell_label("Language");
                if (ImGui::Combo("##Language", &lang_idx, langs, 4)) {
                    state.config.language = static_cast<mm::studio::CodeLanguage>(lang_idx);
                }
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                if (ImGui::Button("Load template")) {
                    state.code_buffer = mm::studio::default_template_for(state.config.language);
                    script_status_msg = "Loaded default template.";
                }

                form_cell_label("Sampling (ms)");
                ImGui::InputInt("##IntervalMs", &state.config.sampling_interval_ms, 0, 0);
                state.config.sampling_interval_ms =
                    std::clamp(state.config.sampling_interval_ms, 5, 1000);
                form_cell_label("Baseline (ms)");
                ImGui::InputInt("##BaselineMs", &state.config.baseline_ms, 0, 0);
                state.config.baseline_ms = std::clamp(state.config.baseline_ms, 0, 10000);

                form_cell_label("Attach PID");
                ImGui::InputInt("##AttachPid", &state.config.attached_pid, 0, 0);
                form_cell_label("Role");
                input_text_string("##Role", state.config.attached_role);

                ImGui::TableNextColumn();
                form_label("Budgets");
                ImGui::TableNextColumn();
                ImGui::Checkbox("##Budgets", &state.config.enable_budgets);
                if (state.config.enable_budgets) {
                    ImGui::SameLine();
                    ImGui::TextColored(palette::kTextFaint, "enforced");
                }
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();

                if (state.config.enable_budgets) {
                    form_cell_label("Max PSS (MiB)");
                    ImGui::InputDouble("##MaxPss", &state.config.budget_max_pss_mb, 0.0, 0.0, "%.0f");
                    form_cell_label("Max E2E (ms)");
                    ImGui::InputDouble("##MaxE2e", &state.config.budget_max_e2e_ms, 0.0, 0.0, "%.0f");
                }
                ImGui::EndTable();
            }

            // Load script from disk with automatic language detection
            const char* load_label = "Load script";
            ImGui::SetNextItemWidth(-(button_width(load_label) + ImGui::GetStyle().ItemSpacing.x));
            input_text_string_hint("##ScriptPath", "Script path (.py, .mjs, .cpp, .sh)",
                                   state.script_path_buf);
            ImGui::SameLine();
            if (ImGui::Button(load_label)) {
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
                ImGui::PushStyleColor(ImGuiCol_Text, palette::kTextMuted);
                ImGui::TextWrapped("%s", script_status_msg.c_str());
                ImGui::PopStyleColor();
            }

            const float avail_h = ImGui::GetContentRegionAvail().y;
            const float editor_h = std::max(160.0f, avail_h * 0.66f);
            ImGui::PushFont(g_fonts.mono);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, palette::kBgPlot);
            input_text_multiline_string("##CodeEditor", state.code_buffer,
                                        ImVec2(-1.0f, editor_h),
                                        ImGuiInputTextFlags_AllowTabInput);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::EndDisabled();

            ImGui::SeparatorText("Console");
            std::string log_copy;
            {
                std::lock_guard<std::mutex> lock(state.data_mutex);
                log_copy = state.console_log;
            }
            ImGui::PushStyleColor(ImGuiCol_ChildBg, palette::kBgPlot);
            ImGui::BeginChild("ConsoleRegion", ImVec2(-1.0f, -1.0f), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::PushFont(g_fonts.mono);
            if (log_copy.empty()) {
                ImGui::TextColored(palette::kTextFaint, "No output yet. stdout, stderr and compiler messages appear here.");
            } else {
                ImGui::TextUnformatted(log_copy.c_str());
            }
            ImGui::PopFont();
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::EndTabItem();
        }

        // --- TAB 2: INPUTS DECK ---
        if (ImGui::BeginTabItem("Inputs")) {
            ImGui::Spacing();
            ImGui::BeginDisabled(is_running);
            if (ImGui::Button("Add input")) {
                const std::size_t n = state.inputs.size();
                state.inputs.push_back({"input_" + std::to_string(n), "Sample test input"});
            }
            ImGui::SameLine();
            if (ImGui::Button("Generate samples")) {
                state.inputs.clear();
                state.inputs.push_back({"short_0", "Hello world"});
                state.inputs.push_back({"short_1", "Summarize resource telemetry"});
                state.inputs.push_back({"med_2", "Explain how memory isolation separates mapped weights from dynamic KV buffers."});
                state.inputs.push_back({"med_3", "Compare single-core latency against multi-thread CPU oversubscription."});
                state.inputs.push_back({"long_4", "Provide a structured comparison of CPU, RAM PSS, disk physical I/O, and energy per token over time."});
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replace the list with 5 synthetic inputs");
            ImGui::SameLine();
            ImGui::BeginDisabled(state.inputs.empty());
            if (ImGui::Button("Clear")) {
                state.inputs.clear();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextColored(palette::kTextFaint, "%zu input%s", state.inputs.size(),
                               state.inputs.size() == 1 ? "" : "s");

            const char* import_label = "Import";
            ImGui::SetNextItemWidth(-(button_width(import_label) + ImGui::GetStyle().ItemSpacing.x));
            input_text_string_hint("##ImportPath", "Inputs file (.json, .jsonl, .txt)",
                                   state.import_path_buf);
            ImGui::SameLine();
            if (ImGui::Button(import_label)) {
                std::string err;
                if (mm::studio::import_inputs_from_file(state.import_path_buf, state.inputs, err)) {
                    import_status_msg = "Imported " + std::to_string(state.inputs.size()) + " inputs.";
                } else {
                    import_status_msg = err;
                }
            }
            if (!import_status_msg.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, palette::kTextMuted);
                ImGui::TextWrapped("%s", import_status_msg.c_str());
                ImGui::PopStyleColor();
            }

            const float footer_h = ImGui::GetFrameHeightWithSpacing() * 3.0f + 8.0f;
            const float table_h = std::max(160.0f, ImGui::GetContentRegionAvail().y - footer_h);
            if (ImGui::BeginTable("InputsTable", 3,
                                  ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
                                      ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                      ImGuiTableFlags_Resizable,
                                  ImVec2(-1.0f, table_h))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                ImGui::TableSetupColumn("Payload", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed |
                                                ImGuiTableColumnFlags_NoResize,
                                        button_width("Remove"));
                ImGui::TableHeadersRow();

                int remove_idx = -1;
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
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
                    push_ghost_button();
                    if (ImGui::Button("Remove")) remove_idx = static_cast<int>(i);
                    pop_button_colors();
                    ImGui::PopID();
                }
                ImGui::PopStyleColor();
                if (remove_idx >= 0) {
                    state.inputs.erase(state.inputs.begin() + remove_idx);
                }
                ImGui::EndTable();
            }

            ImGui::SeparatorText("Storage footprint");
            const char* measure_label = "Measure";
            ImGui::SetNextItemWidth(-(button_width(measure_label) + ImGui::GetStyle().ItemSpacing.x));
            input_text_string_hint("##FootprintPath", "Model, cache or artifact directory",
                                   state.footprint_path);
            ImGui::SameLine();
            if (ImGui::Button(measure_label)) {
                state.last_footprint = mm::metrics::measure_storage_footprint(state.footprint_path);
            }
            if (state.last_footprint.has_value()) {
                const auto& fp = *state.last_footprint;
                if (fp.exists) {
                    ImGui::TextColored(palette::kTextMuted,
                                       "%.2f MiB in %llu files  ·  volume %.1f of %.1f GiB free",
                                       static_cast<double>(fp.used_bytes) / (1024.0 * 1024.0),
                                       static_cast<unsigned long long>(fp.file_count),
                                       static_cast<double>(fp.volume_available_bytes) / (1024.0 * 1024.0 * 1024.0),
                                       static_cast<double>(fp.volume_total_bytes) / (1024.0 * 1024.0 * 1024.0));
                } else {
                    ImGui::TextColored(palette::kDanger, "Path does not exist.");
                }
            }
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }

        // --- TAB 3: A/B COMPARE ---
        if (ImGui::BeginTabItem("A/B Compare")) {
            ImGui::Spacing();
            if (begin_form("CompareForm", 1)) {
                form_cell_label("Run A directory");
                input_text_string_hint("##RunADir", "Folder with isolation_report.json", state.compare_dir_a);
                form_cell_label("Label A");
                input_text_string("##LabelA", state.compare_label_a);
                form_cell_label("Run B directory");
                input_text_string_hint("##RunBDir", "Folder with isolation_report.json", state.compare_dir_b);
                form_cell_label("Label B");
                input_text_string("##LabelB", state.compare_label_b);
                form_cell_label("Export to");
                input_text_string("##CompareOut", state.compare_out_dir);
                ImGui::EndTable();
            }

            push_accent_button();
            const bool do_compare = ImGui::Button("Compare runs");
            pop_button_colors();
            if (do_compare) {
                mm::RunSummaryMetrics ma, mb;
                if (!mm::load_run_summary(state.compare_dir_a, state.compare_label_a, ma)) {
                    state.compare_status = "Could not load isolation_report.json for run A.";
                } else if (!mm::load_run_summary(state.compare_dir_b, state.compare_label_b, mb)) {
                    state.compare_status = "Could not load isolation_report.json for run B.";
                } else {
                    state.last_comparison = mm::compare_runs(ma, mb);
                    state.compare_status = "Comparison ready.";
                }
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!state.last_comparison.has_value());
            if (ImGui::Button("Export (MD, LaTeX, JSON)")) {
                if (mm::export_comparison(*state.last_comparison, state.compare_out_dir)) {
                    state.compare_status = "Exported comparison to " + state.compare_out_dir;
                } else {
                    state.compare_status = "Export failed.";
                }
            }
            ImGui::EndDisabled();
            if (!state.compare_status.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, palette::kTextMuted);
                ImGui::TextWrapped("%s", state.compare_status.c_str());
                ImGui::PopStyleColor();
            }

            if (state.last_comparison.has_value()) {
                const auto& cmp = *state.last_comparison;
                if (ImGui::BeginTable("CompareTable", 5,
                                      ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
                                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                                      ImVec2(-1.0f, -1.0f))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn(cmp.run_a.label.c_str());
                    ImGui::TableSetupColumn(cmp.run_b.label.c_str());
                    ImGui::TableSetupColumn("Delta");
                    ImGui::TableSetupColumn("Delta %");
                    ImGui::TableHeadersRow();
                    for (const auto& r : cmp.rows) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::Text("%s", r.metric.c_str());
                        ImGui::SameLine();
                        ImGui::TextColored(palette::kTextFaint, "%s", r.unit.c_str());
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
            ImGui::Spacing();
            if (ImGui::Button("Refresh analysis")) {
                state.device = mm::analyze_device();
            }
            const std::string formatted = mm::format_device_profile(state.device);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, palette::kBgPlot);
            ImGui::BeginChild("DeviceInfoScroll", ImVec2(-1.0f, -1.0f), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::PushFont(g_fonts.mono);
            ImGui::TextUnformatted(formatted.c_str());
            ImGui::PopFont();
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
}

void summary_cell(const char* label, const char* value, const ImVec4* color = nullptr) {
    ImGui::TableNextColumn();
    ImGui::TextColored(palette::kTextFaint, "%s", label);
    if (color != nullptr) {
        ImGui::TextColored(*color, "%s", value);
    } else {
        ImGui::TextUnformatted(value);
    }
}

std::string fmt_or_na(bool available, const char* fmt, double value) {
    if (!available) return "n/a";
    char buf[64];
    std::snprintf(buf, sizeof(buf), fmt, value);
    return buf;
}

void render_right_telemetry(mm::studio::SharedStudioState& state, ExpandedOverlays& ov) {
    if (state.clean_mode_active.load()) {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        centered_placeholder(ImVec2(avail.x, avail.y * 0.6f),
                             "Clean Lab run in progress, live charts paused",
                             "Sampling continues without UI rendering. Charts load when the run ends.");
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
        const float exp_h = std::max(360.0f, avail_h * 0.72f);
        render_expanded_chart_panel(state, series, ov, ImVec2(-1.0f, exp_h));
    } else {
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float charts_h = std::max(300.0f, avail_h * 0.64f);
        const float half_plot_h = std::max(140.0f, (charts_h - gap) * 0.5f);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        const bool charts_open = ImGui::BeginChild("ChartsPanel", ImVec2(-1.0f, charts_h), ImGuiChildFlags_None,
                                                   ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (charts_open) {
            const float half_w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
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

    // Bottom inspector tabs
    ImGui::Spacing();
    if (ImGui::BeginTabBar("InspectorTabs")) {
        const ImGuiTableFlags list_flags = ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
                                           ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
        if (ImGui::BeginTabItem("Outputs")) {
            if (report_copy.has_value() && !report_copy->session.io_records.empty()) {
                if (ImGui::BeginTable("IoTable", 6, list_flags | ImGuiTableFlags_Resizable,
                                      ImVec2(-1.0f, -1.0f))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("Input", ImGuiTableColumnFlags_WidthFixed, 95.0f);
                    ImGui::TableSetupColumn("E2E ms", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                    ImGui::TableSetupColumn("TTFT ms", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                    ImGui::TableSetupColumn("TPOT ms", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                    ImGui::TableSetupColumn("Engine ms", ImGuiTableColumnFlags_WidthFixed, 78.0f);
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
                        ImGui::TextColored(palette::kTextMuted, "%s", r.output_text.c_str());
                        if (ImGui::IsItemHovered() && !r.output_text.empty()) {
                            ImGui::SetTooltip("%s", r.output_text.c_str());
                        }
                    }
                    ImGui::EndTable();
                }
            } else {
                centered_placeholder(ImVec2(-1.0f, 80.0f), "No outputs yet",
                                     "Run an experiment to see per-input outputs and latencies.");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Isolation & Roles")) {
            if (report_copy.has_value()) {
                const auto& rep = *report_copy;
                const auto& iso = rep.isolation;
                const bool has_energy = iso.l0_baseline_power_w > 0.0 || iso.total_energy_gross_j > 0.0;
                const std::string base_cpu = fmt_or_na(true, "%.1f%%", iso.l0_baseline_cpu_pct);
                const std::string base_pwr = fmt_or_na(has_energy, "%.2f W", iso.l0_baseline_power_w);
                const std::string energy = has_energy
                                               ? fmt_or_na(true, "%.2f J", iso.total_energy_net_j) +
                                                     " net"
                                               : std::string("n/a");
                const std::string tps = fmt_or_na(iso.tokens_per_sec > 0.0, "%.2f", iso.tokens_per_sec);
                const std::string jpt =
                    fmt_or_na(has_energy && iso.j_per_output_token > 0.0, "%.3f", iso.j_per_output_token);
                const ImVec4 pass_col = rep.all_assertions_passed ? palette::kSuccess : palette::kDanger;

                if (ImGui::BeginTable("IsoSummary", 6, ImGuiTableFlags_SizingStretchSame)) {
                    summary_cell("Baseline CPU", base_cpu.c_str());
                    summary_cell("Baseline power", base_pwr.c_str());
                    summary_cell("Energy", energy.c_str());
                    summary_cell("Tokens/s", tps.c_str());
                    summary_cell("J/token", jpt.c_str());
                    summary_cell("Budgets", rep.all_assertions_passed ? "Pass" : "Fail", &pass_col);
                    ImGui::EndTable();
                }
                ImGui::Spacing();

                if (ImGui::BeginTable("RolesTable", 7, list_flags, ImVec2(-1.0f, -1.0f))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("Role", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("CPU % phys");
                    ImGui::TableSetupColumn("Max threads");
                    ImGui::TableSetupColumn("PSS MiB");
                    ImGui::TableSetupColumn("Anon MiB");
                    ImGui::TableSetupColumn("File MiB");
                    ImGui::TableSetupColumn("Disk R / W KiB");
                    ImGui::TableHeadersRow();
                    for (const auto& [rname, rs] : rep.roles) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(rname.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::Text("%.2f", rs.cpu_mean_phys_pct);
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%u", rs.max_threads);
                        ImGui::SameLine();
                        ImGui::TextColored(palette::kTextFaint, "(%.2fx)", rs.oversub_peak_ratio);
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
                centered_placeholder(ImVec2(-1.0f, 80.0f), "No report yet",
                                     "Isolation layers and per-role usage appear after a run.");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Event Log")) {
            if (series.events.empty()) {
                centered_placeholder(ImVec2(-1.0f, 80.0f), "No events yet",
                                     "Lifecycle events emitted by the tool are listed here.");
            } else if (ImGui::BeginTable("EventTable", 5, list_flags, ImVec2(-1.0f, -1.0f))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Time ms", ImGuiTableColumnFlags_WidthFixed, 80.0f);
                ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthFixed, 120.0f);
                ImGui::TableSetupColumn("Phase", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                ImGui::TableSetupColumn("Role", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();
                for (const auto& ev : series.events) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(palette::kTextMuted, "%.2f", ev.ts_rel_ms);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(mm::to_string(ev.kind));
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextColored(palette::kTextMuted, "%s", ev.phase.c_str());
                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextColored(palette::kTextMuted, "%s", ev.role.c_str());
                    ImGui::TableSetColumnIndex(4);
                    ImGui::TextColored(palette::kTextMuted, "%s", ev.detail.c_str());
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
    const float card_w = std::min(880.0f, std::max(520.0f, avail.x - 48.0f));
    const float card_h = std::min(640.0f, std::max(400.0f, avail.y - 36.0f));
    const float offset_x = std::max(0.0f, (avail.x - card_w) * 0.5f);
    const float offset_y = std::max(0.0f, (avail.y - card_h) * 0.5f);

    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + offset_x,
                               ImGui::GetCursorPosY() + offset_y));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f, 24.0f));
    if (ImGui::BeginChild("MainMenuCard", ImVec2(card_w, card_h), ImGuiChildFlags_Borders)) {
        const auto& dev = state.device;
        ImGui::PushFont(g_fonts.title);
        ImGui::TextUnformatted("MachineMetrics Studio");
        ImGui::PopFont();
        ImGui::TextColored(palette::kTextMuted, "%s  ·  %u cores / %u threads  ·  %.1f GiB RAM  ·  %zu GPU%s",
                           dev.cpu.model_name.c_str(), dev.cpu.physical_cores,
                           dev.cpu.logical_threads,
                           static_cast<double>(dev.memory.total_bytes) / (1024.0 * 1024.0 * 1024.0),
                           dev.gpus.size(), dev.gpus.size() == 1 ? "" : "s");

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::SeparatorText("New session");
        const char* create_label = "Create session";
        ImGui::SetNextItemWidth(-(button_width(create_label) + ImGui::GetStyle().ItemSpacing.x));
        const bool enter_pressed = input_text_string_hint(
            "##NewSessionName", "Session name, e.g. Llama 8B baseline", new_session_name,
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        push_accent_button();
        const bool create_clicked = ImGui::Button(create_label);
        pop_button_colors();
        if (create_clicked || enter_pressed) {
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
            ImGui::PushStyleColor(ImGuiCol_Text, palette::kDanger);
            ImGui::TextWrapped("%s", menu_error.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        ImGui::SeparatorText("Saved sessions");

        const float footer_h = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        const float list_h = std::max(160.0f, ImGui::GetContentRegionAvail().y - footer_h);
        if (sessions.empty()) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, palette::kBgWindow);
            ImGui::BeginChild("EmptySessionsBox", ImVec2(-1.0f, list_h), ImGuiChildFlags_Borders);
            centered_placeholder(ImVec2(-1.0f, -1.0f), "No saved sessions",
                                 "Sessions keep code, inputs, settings and charts across restarts.");
            ImGui::EndChild();
            ImGui::PopStyleColor();
        } else if (ImGui::BeginTable("SessionsTable", 5,
                                     ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
                                         ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                                     ImVec2(-1.0f, list_h))) {
            const float actions_w = button_width("Open") + button_width("Duplicate") +
                                    button_width("Delete") + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Language", ImGuiTableColumnFlags_WidthFixed, 115.0f);
            ImGui::TableSetupColumn("Inputs", ImGuiTableColumnFlags_WidthFixed, 52.0f);
            ImGui::TableSetupColumn("Updated", ImGuiTableColumnFlags_WidthFixed, 150.0f);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize,
                                    actions_w);
            ImGui::TableHeadersRow();

            bool refresh_needed = false;
            for (const auto& meta : sessions) {
                ImGui::PushID(meta.id.c_str());
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(meta.name.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(palette::kTextMuted, "%s", mm::studio::language_label(meta.language));
                ImGui::TableSetColumnIndex(2);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(palette::kTextMuted, "%zu", meta.input_count);
                ImGui::TableSetColumnIndex(3);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(palette::kTextMuted, "%s", meta.updated_at.c_str());
                ImGui::TableSetColumnIndex(4);

                if (ImGui::Button("Open")) {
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
                push_ghost_button();
                if (pending_delete_id == meta.id) {
                    pop_button_colors();
                    push_danger_button();
                    if (ImGui::Button("Delete")) {
                        std::string err;
                        if (mm::studio::delete_session(sessions_dir, meta.id, err)) {
                            pending_delete_id.clear();
                            menu_error.clear();
                            refresh_needed = true;
                        } else {
                            menu_error = err;
                        }
                    }
                    pop_button_colors();
                    ImGui::SameLine();
                    push_ghost_button();
                    if (ImGui::Button("Cancel")) {
                        pending_delete_id.clear();
                    }
                    pop_button_colors();
                } else {
                    if (ImGui::Button("Duplicate")) {
                        std::string err;
                        if (!mm::studio::duplicate_session(sessions_dir, meta.id, err).empty()) {
                            menu_error.clear();
                            refresh_needed = true;
                        } else {
                            menu_error = err;
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Delete")) {
                        pending_delete_id = meta.id;
                    }
                    pop_button_colors();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (refresh_needed) {
                sessions = mm::studio::list_sessions(sessions_dir);
            }
        }

        ImGui::Spacing();
        if (ImGui::Button("Refresh")) {
            sessions = mm::studio::list_sessions(sessions_dir);
            pending_delete_id.clear();
            menu_error.clear();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(palette::kTextFaint, "%s", sessions_dir.string().c_str());
        const char* quit_label = "Quit";
        const float quit_w = button_width(quit_label);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - quit_w));
        push_ghost_button();
        if (ImGui::Button(quit_label)) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
        pop_button_colors();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

ImVec4 status_color(const std::string& status, bool running) {
    if (running) return palette::kWarning;
    if (contains_ci(status, "fail") || contains_ci(status, "error") || contains_ci(status, "exit=1")) {
        return palette::kDanger;
    }
    return palette::kSuccess;
}

void render_workspace(const std::filesystem::path& sessions_dir,
                      mm::studio::SharedStudioState& state,
                      std::vector<mm::studio::SessionMeta>& sessions,
                      std::thread& worker,
                      std::string& script_status_msg,
                      std::string& import_status_msg,
                      ExpandedOverlays& overlays) {
    const bool is_running = state.running.load();
    const auto& dev = state.device;
    const ImGuiStyle& style = ImGui::GetStyle();

    // --- Row 1: navigation, session identity, host summary ---
    ImGui::BeginDisabled(is_running);
    push_ghost_button();
    if (ImGui::Button("< Sessions")) {
        std::string save_err;
        (void)mm::studio::save_session(sessions_dir, state, save_err);
        sessions = mm::studio::list_sessions(sessions_dir);
        state.expanded_chart = mm::studio::ChartPanelId::None;
        state.screen = mm::studio::StudioScreen::MainMenu;
    }
    pop_button_colors();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(state.active_session_name.c_str());
    ImGui::SameLine(0.0f, 14.0f);
    ImGui::TextColored(palette::kTextFaint, "%s  ·  %u C / %u T  ·  %.1f GiB",
                       dev.cpu.model_name.c_str(), dev.cpu.physical_cores, dev.cpu.logical_threads,
                       static_cast<double>(dev.memory.total_bytes) / (1024.0 * 1024.0 * 1024.0));

    bool has_report = false;
    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        has_report = state.last_report.has_value();
    }

    // --- Row 2: run configuration, actions right-aligned (primary action last) ---
    const char* run_label = is_running ? "Running..." : "Run experiment";
    const float actions_w = button_width("Save") + button_width("Calibrate") + button_width("Export") +
                            button_width("Run experiment") + style.ItemSpacing.x * 3.0f;

    ImGui::BeginDisabled(is_running);
    form_label("Experiment");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    input_text_string("##ExpId", state.config.experiment_id);
    ImGui::SameLine(0.0f, 16.0f);
    form_label("Mode");
    ImGui::SameLine();
    const char* modes[] = {"Live monitor", "Clean lab"};
    int mode_idx = static_cast<int>(state.config.mode);
    ImGui::SetNextItemWidth(130.0f);
    if (ImGui::Combo("##Mode", &mode_idx, modes, 2)) {
        state.config.mode = static_cast<mm::studio::RunMode>(mode_idx);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Clean lab pauses chart rendering during the run to reduce observer effect");
    }
    ImGui::SameLine(0.0f, 16.0f);
    form_label("Output");
    ImGui::SameLine();
    const float auto_export_w = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                                ImGui::CalcTextSize("Auto-export").x;
    const float right_edge = ImGui::GetWindowContentRegionMax().x;
    const float path_w = right_edge - ImGui::GetCursorPosX() - auto_export_w - actions_w -
                         style.ItemSpacing.x * 2.0f - 16.0f;
    ImGui::SetNextItemWidth(std::max(140.0f, path_w));
    input_text_string("##OutputDir", state.config.output_dir);
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) {
        ImGui::SetTooltip("%s", state.config.output_dir.c_str());
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-export", &state.config.auto_export);

    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 8.0f, right_edge - actions_w));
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
    ImGui::SameLine();
    if (ImGui::Button("Calibrate")) {
        if (worker.joinable()) worker.join();
        worker = std::thread([&state]() { mm::studio::run_studio_calibration(state); });
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Measure idle baseline (L0) and profiler overhead (L1)");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_report || state.config.output_dir.empty());
    if (ImGui::Button("Export")) {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        if (state.last_report.has_value()) {
            if (mm::exporters::export_all(*state.last_report, state.config.output_dir)) {
                state.status_banner = "Exported all artifacts to " + state.config.output_dir;
            } else {
                state.status_banner = "Failed to export to " + state.config.output_dir;
            }
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(has_report ? "Write CSV, JSON, Markdown and LaTeX to the output folder"
                                     : "Run an experiment first");
    }
    ImGui::SameLine();
    push_accent_button();
    if (ImGui::Button(run_label, ImVec2(button_width("Run experiment"), 0.0f))) {
        std::string save_err;
        (void)mm::studio::save_session(sessions_dir, state, save_err);
        if (worker.joinable()) worker.join();
        worker = std::thread([&state]() { mm::studio::run_studio_experiment(state); });
    }
    pop_button_colors();
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0.0f, 2.0f));

    // --- Split main workspace, leaving room for the status bar ---
    const float status_h = ImGui::GetFrameHeight() + 2.0f;
    const float body_h = ImGui::GetContentRegionAvail().y - status_h - style.ItemSpacing.y;
    const float total_w = ImGui::GetContentRegionAvail().x;
    const float left_w = std::max(440.0f, total_w * 0.40f);

    ImGui::BeginChild("LeftWorkspace", ImVec2(left_w, body_h), ImGuiChildFlags_Borders);
    render_left_workspace(state, script_status_msg, import_status_msg);
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("RightTelemetry", ImVec2(-1.0f, body_h), ImGuiChildFlags_Borders);
    render_right_telemetry(state, overlays);
    ImGui::EndChild();

    // --- Status bar ---
    std::string status_copy;
    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        status_copy = state.status_banner;
    }
    status_dot(status_color(status_copy, is_running));
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(palette::kTextMuted, "%s", status_copy.c_str());
    char right_info[128];
    std::snprintf(right_info, sizeof(right_info), "%s  ·  sampling %d ms  ·  baseline %d ms",
                  state.config.mode == mm::studio::RunMode::CleanLab ? "Clean lab" : "Live monitor",
                  state.config.sampling_interval_ms, state.config.baseline_ms);
    const float info_w = ImGui::CalcTextSize(right_info).x;
    const float info_x = ImGui::GetWindowContentRegionMax().x - info_w;
    if (ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + 24.0f < info_x) {
        ImGui::SameLine(info_x);
        ImGui::TextColored(palette::kTextFaint, "%s", right_info);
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
        glfwCreateWindow(1440, 880, "MachineMetrics Studio", nullptr, nullptr);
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
    float ui_scale = 1.0f;
    {
        float sx = 1.0f, sy = 1.0f;
        glfwGetWindowContentScale(window, &sx, &sy);
        ui_scale = std::clamp(std::max(sx, sy), 1.0f, 3.0f);
    }
    load_studio_fonts(ui_scale);
    apply_studio_theme(ui_scale);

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
            render_workspace(sessions_dir, state, sessions, worker, script_status_msg,
                             import_status_msg, expanded_overlays);
        }

        ImGui::End();

        ImGui::Render();
        int display_w = 0, display_h = 0;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(palette::kBgWindow.x, palette::kBgWindow.y, palette::kBgWindow.z, 1.0f);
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
