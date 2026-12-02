#include "session_store.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "code_runner.hpp"
#include "machinemetrics/util/json_reader.hpp"
#include "machinemetrics/util/json_writer.hpp"

namespace mm::studio {
namespace {

namespace fs = std::filesystem;

std::string utc_now_iso() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_utc{};
    gmtime_r(&tt, &tm_utc);
    std::ostringstream oss;
    oss << std::put_time(&tm_utc, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string local_time_hms() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_loc{};
    localtime_r(&tt, &tm_loc);
    std::ostringstream oss;
    oss << std::put_time(&tm_loc, "%H:%M:%S");
    return oss.str();
}

std::string sanitize_slug(const std::string& raw) {
    std::string out;
    out.reserve(32);
    for (char ch : raw) {
        const auto u = static_cast<unsigned char>(ch);
        if (std::isalnum(u)) {
            out.push_back(static_cast<char>(std::tolower(u)));
        } else if ((ch == ' ' || ch == '-' || ch == '_') && !out.empty() && out.back() != '_') {
            out.push_back('_');
        }
        if (out.size() >= 28) break;
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "session" : out;
}

std::string generate_session_id(const fs::path& root, const std::string& name) {
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now.time_since_epoch())
                        .count();
    const std::string base = sanitize_slug(name) + "_" + std::to_string(ms);
    std::string candidate = base;
    int suffix = 1;
    std::error_code ec;
    while (fs::exists(root / candidate, ec)) {
        candidate = base + "_" + std::to_string(suffix++);
    }
    return candidate;
}

bool write_file_atomic(const fs::path& target, const std::string& content, std::string& err) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
        err = "Failed to create directory: " + target.parent_path().string();
        return false;
    }
    const fs::path tmp = target.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            err = "Failed to open file for writing: " + tmp.string();
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out.good()) {
            err = "Failed to write file: " + tmp.string();
            return false;
        }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        err = "Failed to commit file: " + target.string();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::string read_file_text(const fs::path& path, bool& ok) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        ok = false;
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    ok = true;
    return ss.str();
}

std::string language_to_key(CodeLanguage lang) {
    switch (lang) {
        case CodeLanguage::Python: return "python";
        case CodeLanguage::NodeJs: return "nodejs";
        case CodeLanguage::Cpp20: return "cpp20";
        case CodeLanguage::Shell: return "shell";
    }
    return "python";
}

CodeLanguage language_from_key(const std::string& key) {
    if (key == "nodejs" || key == "node" || key == "js") return CodeLanguage::NodeJs;
    if (key == "cpp20" || key == "cpp") return CodeLanguage::Cpp20;
    if (key == "shell" || key == "bash" || key == "sh") return CodeLanguage::Shell;
    return CodeLanguage::Python;
}

std::string mode_to_key(RunMode mode) {
    return mode == RunMode::CleanLab ? "clean_lab" : "live_monitor";
}

RunMode mode_from_key(const std::string& key) {
    return key == "clean_lab" ? RunMode::CleanLab : RunMode::LiveMonitor;
}

void write_double_array(std::ostringstream& oss, const std::vector<double>& vec) {
    oss << "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) oss << ",";
        oss << util::json_double(vec[i], 4);
    }
    oss << "]";
}

void read_double_array(const util::JsonValue& obj, const std::string& key, std::vector<double>& out) {
    out.clear();
    const auto* arr = obj.find(key);
    if (!arr || !arr->is_array()) return;
    out.reserve(arr->as_array().size());
    for (const auto& v : arr->as_array()) {
        out.push_back(v.as_number(0.0));
    }
}

std::string serialize_plot_series(const LivePlotSeries& s) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"ts_s\": "; write_double_array(oss, s.ts_s); oss << ",\n";
    oss << "  \"sys_cpu_pct\": "; write_double_array(oss, s.sys_cpu_pct); oss << ",\n";
    oss << "  \"proc_cpu_phys_pct\": "; write_double_array(oss, s.proc_cpu_phys_pct); oss << ",\n";
    oss << "  \"proc_pss_mb\": "; write_double_array(oss, s.proc_pss_mb); oss << ",\n";
    oss << "  \"proc_anon_mb\": "; write_double_array(oss, s.proc_anon_mb); oss << ",\n";
    oss << "  \"proc_file_mb\": "; write_double_array(oss, s.proc_file_mb); oss << ",\n";
    oss << "  \"disk_read_kbps\": "; write_double_array(oss, s.disk_read_kbps); oss << ",\n";
    oss << "  \"disk_write_kbps\": "; write_double_array(oss, s.disk_write_kbps); oss << ",\n";
    oss << "  \"power_w\": "; write_double_array(oss, s.power_w); oss << ",\n";
    oss << "  \"temp_c\": "; write_double_array(oss, s.temp_c); oss << ",\n";
    oss << "  \"latest_core_util_pct\": "; write_double_array(oss, s.latest_core_util_pct); oss << ",\n";
    oss << "  \"latest_core_freq_mhz\": "; write_double_array(oss, s.latest_core_freq_mhz); oss << ",\n";
    oss << "  \"events\": [";
    for (std::size_t i = 0; i < s.events.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& ev = s.events[i];
        oss << "{\"ts_rel_ms\":" << util::json_double(ev.ts_rel_ms, 3)
            << ",\"kind\":" << util::json_string(to_string(ev.kind))
            << ",\"phase\":" << util::json_string(ev.phase)
            << ",\"role\":" << util::json_string(ev.role)
            << ",\"detail\":" << util::json_string(ev.detail)
            << "}";
    }
    oss << "]\n}\n";
    return oss.str();
}

EventKind event_kind_from_string(const std::string& s) {
    if (s == "session.start") return EventKind::SessionStart;
    if (s == "session.end") return EventKind::SessionEnd;
    if (s == "baseline.start") return EventKind::BaselineStart;
    if (s == "baseline.end") return EventKind::BaselineEnd;
    if (s == "engine.spawn") return EventKind::EngineSpawn;
    if (s == "engine.ready") return EventKind::EngineReady;
    if (s == "engine.exit") return EventKind::EngineExit;
    if (s == "model.load_start") return EventKind::ModelLoadStart;
    if (s == "model.load_end") return EventKind::ModelLoadEnd;
    if (s == "input.begin") return EventKind::InputBegin;
    if (s == "input.end") return EventKind::InputEnd;
    if (s == "phase.start") return EventKind::PhaseStart;
    if (s == "phase.end") return EventKind::PhaseEnd;
    if (s == "token.first") return EventKind::TokenFirst;
    if (s == "token.tick") return EventKind::TokenTick;
    if (s == "disk.checkpoint") return EventKind::DiskCheckpoint;
    if (s == "idle.start") return EventKind::IdleStart;
    if (s == "idle.evict") return EventKind::IdleEvict;
    if (s == "idle.wake") return EventKind::IdleWake;
    return EventKind::Custom;
}

void deserialize_plot_series(const std::string& content, LivePlotSeries& s) {
    s.clear();
    const auto parsed = util::parse_json(content);
    if (!parsed || !parsed->is_object()) return;
    read_double_array(*parsed, "ts_s", s.ts_s);
    read_double_array(*parsed, "sys_cpu_pct", s.sys_cpu_pct);
    read_double_array(*parsed, "proc_cpu_phys_pct", s.proc_cpu_phys_pct);
    read_double_array(*parsed, "proc_pss_mb", s.proc_pss_mb);
    read_double_array(*parsed, "proc_anon_mb", s.proc_anon_mb);
    read_double_array(*parsed, "proc_file_mb", s.proc_file_mb);
    read_double_array(*parsed, "disk_read_kbps", s.disk_read_kbps);
    read_double_array(*parsed, "disk_write_kbps", s.disk_write_kbps);
    read_double_array(*parsed, "power_w", s.power_w);
    read_double_array(*parsed, "temp_c", s.temp_c);
    read_double_array(*parsed, "latest_core_util_pct", s.latest_core_util_pct);
    read_double_array(*parsed, "latest_core_freq_mhz", s.latest_core_freq_mhz);

    // Ensure all time-series vectors share the same length to prevent ImPlot out-of-bounds.
    const std::size_t n = s.ts_s.size();
    auto align_len = [n](std::vector<double>& v) {
        if (v.size() < n) v.resize(n, 0.0);
        else if (v.size() > n) v.resize(n);
    };
    align_len(s.sys_cpu_pct);
    align_len(s.proc_cpu_phys_pct);
    align_len(s.proc_pss_mb);
    align_len(s.proc_anon_mb);
    align_len(s.proc_file_mb);
    align_len(s.disk_read_kbps);
    align_len(s.disk_write_kbps);
    align_len(s.power_w);
    align_len(s.temp_c);

    if (const auto* evs = parsed->find("events"); evs && evs->is_array()) {
        for (const auto& item : evs->as_array()) {
            if (!item.is_object()) continue;
            EventRecord ev;
            ev.ts_rel_ms = item.get_number("ts_rel_ms", 0.0);
            ev.kind = event_kind_from_string(item.get_string("kind", "custom"));
            ev.phase = item.get_string("phase", "");
            ev.role = item.get_string("role", "");
            ev.detail = item.get_string("detail", "");
            s.events.push_back(std::move(ev));
        }
    }
}

bool parse_session_meta_from_json(const util::JsonValue& root_obj,
                                  const std::string& fallback_id,
                                  SessionMeta& meta) {
    if (!root_obj.is_object()) return false;
    meta.id = root_obj.get_string("id", fallback_id);
    meta.name = root_obj.get_string("name", meta.id);
    meta.created_at = root_obj.get_string("created_at", "");
    meta.updated_at = root_obj.get_string("updated_at", meta.created_at);
    meta.last_export_dir = root_obj.get_string("last_export_dir", "");
    if (const auto* cfg = root_obj.find("config"); cfg && cfg->is_object()) {
        meta.language = language_from_key(cfg->get_string("language", "python"));
    }
    if (const auto* inps = root_obj.find("inputs"); inps && inps->is_array()) {
        meta.input_count = inps->as_array().size();
    } else {
        meta.input_count = 0;
    }
    return true;
}

}  // namespace

std::filesystem::path default_sessions_dir() {
    if (const char* override_dir = std::getenv("MM_STUDIO_SESSIONS_DIR");
        override_dir && override_dir[0] != '\0') {
        return fs::path(override_dir);
    }
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && xdg[0] != '\0') {
        return fs::path(xdg) / "machinemetrics" / "sessions";
    }
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return fs::path(home) / ".local" / "share" / "machinemetrics" / "sessions";
    }
    return fs::path(".mm_studio_sessions");
}

std::vector<SessionMeta> list_sessions(const std::filesystem::path& root) {
    std::vector<SessionMeta> result;
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
        return result;
    }

    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) continue;
        const fs::path meta_path = entry.path() / "session.json";
        if (!fs::exists(meta_path, ec)) continue;

        bool ok = false;
        const std::string content = read_file_text(meta_path, ok);
        if (!ok) continue;
        const auto parsed = util::parse_json(content);
        if (!parsed) continue;

        SessionMeta meta;
        if (parse_session_meta_from_json(*parsed, entry.path().filename().string(), meta)) {
            result.push_back(std::move(meta));
        }
    }

    std::sort(result.begin(), result.end(), [](const SessionMeta& a, const SessionMeta& b) {
        if (a.updated_at != b.updated_at) return a.updated_at > b.updated_at;
        return a.name < b.name;
    });
    return result;
}

std::string create_session(const std::filesystem::path& root,
                           const std::string& name,
                           SharedStudioState& state,
                           std::string& err) {
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        err = "Could not create sessions directory: " + root.string();
        return {};
    }

    const std::string trimmed = name.empty() ? "Untitled Session" : name;
    const std::string id = generate_session_id(root, trimmed);
    const std::string now = utc_now_iso();

    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        state.active_session_id = id;
        state.active_session_name = trimmed;
        state.active_session_created_at = now;
        state.expanded_chart = ChartPanelId::None;
        state.chart_vis = ChartVisibility{};
        state.config = StudioConfig{};
        state.config.experiment_id = sanitize_slug(trimmed);
        state.config.output_dir = (root / id / "last_run").string();
        state.code_buffer = default_template_for(state.config.language);
        state.inputs = {
            {"case_0", "Warmup input prompt"},
            {"case_1", "Measure CPU cores, RAM PSS, and disk I/O"},
            {"case_2", "Export reproducible metrics for reports"},
        };
        state.script_path_buf.clear();
        state.import_path_buf.clear();
        state.footprint_path = ".";
        state.last_footprint.reset();
        state.compare_dir_a.clear();
        state.compare_dir_b.clear();
        state.compare_label_a = "Run A";
        state.compare_label_b = "Run B";
        state.compare_out_dir = (root / id / "compare").string();
        state.last_comparison.reset();
        state.compare_status.clear();
        state.live_series.clear();
        state.console_log.clear();
        state.last_report.reset();
        state.last_export_dir.clear();
        state.status_banner = "Session ready: " + trimmed;
    }

    if (!save_session(root, state, err)) {
        return {};
    }
    return id;
}

bool save_session(const std::filesystem::path& root,
                  SharedStudioState& state,
                  std::string& err) {
    std::string id;
    std::string name;
    std::string created_at;
    StudioConfig cfg;
    std::vector<InputRow> inputs;
    std::string code;
    std::string script_path;
    std::string import_path;
    std::string footprint_path;
    std::string compare_dir_a;
    std::string compare_dir_b;
    std::string compare_label_a;
    std::string compare_label_b;
    std::string compare_out_dir;
    std::string last_export_dir;
    ChartVisibility vis;
    LivePlotSeries series_copy;

    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        id = state.active_session_id;
        name = state.active_session_name;
        created_at = state.active_session_created_at;
        cfg = state.config;
        inputs = state.inputs;
        code = state.code_buffer;
        script_path = state.script_path_buf;
        import_path = state.import_path_buf;
        footprint_path = state.footprint_path;
        compare_dir_a = state.compare_dir_a;
        compare_dir_b = state.compare_dir_b;
        compare_label_a = state.compare_label_a;
        compare_label_b = state.compare_label_b;
        compare_out_dir = state.compare_out_dir;
        last_export_dir = state.last_export_dir;
        vis = state.chart_vis;
        series_copy = state.live_series;
    }

    if (id.empty()) {
        err = "No active session to save.";
        return false;
    }

    const std::string now = utc_now_iso();
    if (created_at.empty()) created_at = now;

    const fs::path session_dir = root / id;

    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"schema_version\": 1,\n";
    oss << "  \"id\": " << util::json_string(id) << ",\n";
    oss << "  \"name\": " << util::json_string(name) << ",\n";
    oss << "  \"created_at\": " << util::json_string(created_at) << ",\n";
    oss << "  \"updated_at\": " << util::json_string(now) << ",\n";
    oss << "  \"script_path\": " << util::json_string(script_path) << ",\n";
    oss << "  \"import_path\": " << util::json_string(import_path) << ",\n";
    oss << "  \"footprint_path\": " << util::json_string(footprint_path) << ",\n";
    oss << "  \"last_export_dir\": " << util::json_string(last_export_dir) << ",\n";
    oss << "  \"config\": {\n";
    oss << "    \"experiment_id\": " << util::json_string(cfg.experiment_id) << ",\n";
    oss << "    \"output_dir\": " << util::json_string(cfg.output_dir) << ",\n";
    oss << "    \"auto_export\": " << (cfg.auto_export ? "true" : "false") << ",\n";
    oss << "    \"mode\": " << util::json_string(mode_to_key(cfg.mode)) << ",\n";
    oss << "    \"language\": " << util::json_string(language_to_key(cfg.language)) << ",\n";
    oss << "    \"sampling_interval_ms\": " << cfg.sampling_interval_ms << ",\n";
    oss << "    \"baseline_ms\": " << cfg.baseline_ms << ",\n";
    oss << "    \"attached_pid\": " << cfg.attached_pid << ",\n";
    oss << "    \"attached_role\": " << util::json_string(cfg.attached_role) << ",\n";
    oss << "    \"budget_max_pss_mb\": " << util::json_double(cfg.budget_max_pss_mb, 2) << ",\n";
    oss << "    \"budget_max_e2e_ms\": " << util::json_double(cfg.budget_max_e2e_ms, 2) << ",\n";
    oss << "    \"enable_budgets\": " << (cfg.enable_budgets ? "true" : "false") << "\n";
    oss << "  },\n";
    oss << "  \"compare\": {\n";
    oss << "    \"dir_a\": " << util::json_string(compare_dir_a) << ",\n";
    oss << "    \"dir_b\": " << util::json_string(compare_dir_b) << ",\n";
    oss << "    \"label_a\": " << util::json_string(compare_label_a) << ",\n";
    oss << "    \"label_b\": " << util::json_string(compare_label_b) << ",\n";
    oss << "    \"out_dir\": " << util::json_string(compare_out_dir) << "\n";
    oss << "  },\n";
    oss << "  \"chart_vis\": {\n";
    oss << "    \"sys_cpu\": " << (vis.sys_cpu ? "true" : "false") << ",\n";
    oss << "    \"proc_cpu\": " << (vis.proc_cpu ? "true" : "false") << ",\n";
    oss << "    \"pss_total\": " << (vis.pss_total ? "true" : "false") << ",\n";
    oss << "    \"anon_mem\": " << (vis.anon_mem ? "true" : "false") << ",\n";
    oss << "    \"file_mem\": " << (vis.file_mem ? "true" : "false") << ",\n";
    oss << "    \"thread_util\": " << (vis.thread_util ? "true" : "false") << ",\n";
    oss << "    \"thread_freq\": " << (vis.thread_freq ? "true" : "false") << ",\n";
    oss << "    \"power_w\": " << (vis.power_w ? "true" : "false") << ",\n";
    oss << "    \"temp_c\": " << (vis.temp_c ? "true" : "false") << ",\n";
    oss << "    \"disk_read_kbps\": " << (vis.disk_read_kbps ? "true" : "false") << ",\n";
    oss << "    \"disk_write_kbps\": " << (vis.disk_write_kbps ? "true" : "false") << ",\n";
    oss << "    \"show_events\": " << (vis.show_events ? "true" : "false") << ",\n";
    oss << "    \"auto_fit_x\": " << (vis.auto_fit_x ? "true" : "false") << ",\n";
    oss << "    \"auto_fit_y\": " << (vis.auto_fit_y ? "true" : "false") << "\n";
    oss << "  },\n";
    oss << "  \"inputs\": [\n";
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        oss << "    {\"id\": " << util::json_string(inputs[i].id)
            << ", \"payload\": " << util::json_string(inputs[i].payload) << "}";
        if (i + 1 < inputs.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n";
    oss << "}\n";

    if (!write_file_atomic(session_dir / "session.json", oss.str(), err)) {
        return false;
    }
    if (!write_file_atomic(session_dir / "code.txt", code, err)) {
        return false;
    }
    if (!series_copy.ts_s.empty() || !series_copy.latest_core_util_pct.empty()) {
        std::string plot_err;
        (void)write_file_atomic(session_dir / "plot_series.json",
                                serialize_plot_series(series_copy), plot_err);
    }

    {
        std::lock_guard<std::mutex> lock(state.data_mutex);
        state.active_session_created_at = created_at;
        state.last_saved_at = local_time_hms();
    }
    return true;
}

bool load_session(const std::filesystem::path& root,
                  const std::string& session_id,
                  SharedStudioState& state,
                  std::string& err) {
    const fs::path session_dir = root / session_id;
    bool ok = false;
    const std::string meta_json = read_file_text(session_dir / "session.json", ok);
    if (!ok) {
        err = "Could not read session.json for session: " + session_id;
        return false;
    }
    const auto parsed = util::parse_json(meta_json);
    if (!parsed || !parsed->is_object()) {
        err = "Corrupt session.json for session: " + session_id;
        return false;
    }

    bool code_ok = false;
    std::string code = read_file_text(session_dir / "code.txt", code_ok);

    LivePlotSeries loaded_series;
    bool plot_ok = false;
    const std::string plot_json = read_file_text(session_dir / "plot_series.json", plot_ok);
    if (plot_ok && !plot_json.empty()) {
        deserialize_plot_series(plot_json, loaded_series);
    }

    std::lock_guard<std::mutex> lock(state.data_mutex);
    state.active_session_id = parsed->get_string("id", session_id);
    state.active_session_name = parsed->get_string("name", state.active_session_id);
    state.active_session_created_at = parsed->get_string("created_at", "");
    state.script_path_buf = parsed->get_string("script_path", "");
    state.import_path_buf = parsed->get_string("import_path", "");
    state.footprint_path = parsed->get_string("footprint_path", ".");
    state.last_export_dir = parsed->get_string("last_export_dir", "");

    state.config = StudioConfig{};
    if (const auto* cfg = parsed->find("config"); cfg && cfg->is_object()) {
        state.config.experiment_id = cfg->get_string("experiment_id", "studio_lab_run");
        state.config.output_dir = cfg->get_string("output_dir", (session_dir / "last_run").string());
        state.config.auto_export = cfg->get_bool("auto_export", true);
        state.config.mode = mode_from_key(cfg->get_string("mode", "live_monitor"));
        state.config.language = language_from_key(cfg->get_string("language", "python"));
        state.config.sampling_interval_ms =
            static_cast<int>(cfg->get_int("sampling_interval_ms", 25));
        state.config.baseline_ms = static_cast<int>(cfg->get_int("baseline_ms", 400));
        state.config.attached_pid = static_cast<int>(cfg->get_int("attached_pid", 0));
        state.config.attached_role = cfg->get_string("attached_role", "inference_server");
        state.config.budget_max_pss_mb = cfg->get_number("budget_max_pss_mb", 4096.0);
        state.config.budget_max_e2e_ms = cfg->get_number("budget_max_e2e_ms", 10000.0);
        state.config.enable_budgets = cfg->get_bool("enable_budgets", true);
    }

    if (const auto* cmp = parsed->find("compare"); cmp && cmp->is_object()) {
        state.compare_dir_a = cmp->get_string("dir_a", "");
        state.compare_dir_b = cmp->get_string("dir_b", "");
        state.compare_label_a = cmp->get_string("label_a", "Run A");
        state.compare_label_b = cmp->get_string("label_b", "Run B");
        state.compare_out_dir = cmp->get_string("out_dir", (session_dir / "compare").string());
    }

    state.chart_vis = ChartVisibility{};
    if (const auto* vis = parsed->find("chart_vis"); vis && vis->is_object()) {
        state.chart_vis.sys_cpu = vis->get_bool("sys_cpu", true);
        state.chart_vis.proc_cpu = vis->get_bool("proc_cpu", true);
        state.chart_vis.pss_total = vis->get_bool("pss_total", true);
        state.chart_vis.anon_mem = vis->get_bool("anon_mem", true);
        state.chart_vis.file_mem = vis->get_bool("file_mem", true);
        state.chart_vis.thread_util = vis->get_bool("thread_util", true);
        state.chart_vis.thread_freq = vis->get_bool("thread_freq", false);
        state.chart_vis.power_w = vis->get_bool("power_w", true);
        state.chart_vis.temp_c = vis->get_bool("temp_c", true);
        state.chart_vis.disk_read_kbps = vis->get_bool("disk_read_kbps", false);
        state.chart_vis.disk_write_kbps = vis->get_bool("disk_write_kbps", false);
        state.chart_vis.show_events = vis->get_bool("show_events", true);
        state.chart_vis.auto_fit_x = vis->get_bool("auto_fit_x", true);
        state.chart_vis.auto_fit_y = vis->get_bool("auto_fit_y", true);
    }

    state.inputs.clear();
    if (const auto* inps = parsed->find("inputs"); inps && inps->is_array()) {
        for (const auto& item : inps->as_array()) {
            if (!item.is_object()) continue;
            state.inputs.push_back(
                {item.get_string("id", "input"), item.get_string("payload", "")});
        }
    }

    state.code_buffer = code_ok ? std::move(code) : default_template_for(state.config.language);
    state.live_series = std::move(loaded_series);
    state.expanded_chart = ChartPanelId::None;
    state.console_log.clear();
    state.last_report.reset();
    state.last_comparison.reset();
    state.compare_status.clear();
    state.last_footprint.reset();
    state.last_saved_at = parsed->get_string("updated_at", "");
    state.status_banner = "Loaded session: " + state.active_session_name;
    return true;
}

std::string duplicate_session(const std::filesystem::path& root,
                              const std::string& src_session_id,
                              std::string& err) {
    SharedStudioState temp;
    if (!load_session(root, src_session_id, temp, err)) {
        return {};
    }
    const std::string new_name = temp.active_session_name + " (Copy)";
    const std::string new_id = generate_session_id(root, new_name);
    temp.active_session_id = new_id;
    temp.active_session_name = new_name;
    temp.active_session_created_at = utc_now_iso();
    temp.config.output_dir = (root / new_id / "last_run").string();
    temp.compare_out_dir = (root / new_id / "compare").string();

    if (!save_session(root, temp, err)) {
        return {};
    }
    return new_id;
}

bool delete_session(const std::filesystem::path& root,
                    const std::string& session_id,
                    std::string& err) {
    if (session_id.empty() || session_id.find("..") != std::string::npos ||
        session_id.find('/') != std::string::npos) {
        err = "Invalid session id.";
        return false;
    }
    std::error_code ec;
    const fs::path target = root / session_id;
    if (!fs::exists(target, ec)) {
        err = "Session does not exist.";
        return false;
    }
    fs::remove_all(target, ec);
    if (ec) {
        err = "Failed to delete session directory: " + target.string();
        return false;
    }
    return true;
}

bool load_script_from_file(const std::string& path,
                           std::string& out_code,
                           CodeLanguage& detected_lang,
                           bool& lang_detected,
                           std::string& err) {
    if (path.empty()) {
        err = "Script path is empty.";
        return false;
    }
    bool ok = false;
    std::string content = read_file_text(fs::path(path), ok);
    if (!ok) {
        err = "Could not open script file: " + path;
        return false;
    }
    out_code = std::move(content);
    lang_detected = false;

    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".py") {
        detected_lang = CodeLanguage::Python;
        lang_detected = true;
    } else if (ext == ".mjs" || ext == ".js" || ext == ".cjs") {
        detected_lang = CodeLanguage::NodeJs;
        lang_detected = true;
    } else if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".hpp") {
        detected_lang = CodeLanguage::Cpp20;
        lang_detected = true;
    } else if (ext == ".sh" || ext == ".bash") {
        detected_lang = CodeLanguage::Shell;
        lang_detected = true;
    }
    return true;
}

}  // namespace mm::studio
