#include "machinemetrics/workload/spec_runner.hpp"

#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <sstream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "machinemetrics/core/session.hpp"
#include "machinemetrics/device/device_analyzer.hpp"
#include "machinemetrics/exporters/exporters.hpp"
#include "machinemetrics/util/json_reader.hpp"
#include "machinemetrics/workload/http_probe.hpp"
#include "machinemetrics/workload/runner.hpp"

namespace mm {
namespace {

struct ServiceSpec {
    std::string role;
    std::vector<std::string> argv;
    std::string working_dir;
    std::map<std::string, std::string> env;
    std::string ready_host = "127.0.0.1";
    uint16_t ready_port = 0;
    std::string ready_path = "/v1/models";
    uint32_t ready_timeout_ms = 60'000;
    bool autostart = true;
};

struct ManagedService {
    ServiceSpec spec;
    pid_t pid = -1;
};

std::string read_file_text(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool start_managed_service(LabSession& session, ManagedService& svc, std::string& err_out) {
    if (svc.pid > 0) return true;
    if (svc.spec.argv.empty()) {
        err_out = "Service '" + svc.spec.role + "' has empty argv";
        return false;
    }

    session.emitter().mark_model_load_start(svc.spec.role, svc.spec.role);

    const pid_t child = ::fork();
    if (child < 0) {
        session.emitter().mark_model_load_end(svc.spec.role, svc.spec.role);
        err_out = "fork() failed for service '" + svc.spec.role + "'";
        return false;
    }

    if (child == 0) {
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > 2) ::close(devnull);
        }
        for (const auto& [k, v] : svc.spec.env) {
            ::setenv(k.c_str(), v.c_str(), 1);
        }
        if (!svc.spec.working_dir.empty()) {
            if (::chdir(svc.spec.working_dir.c_str()) != 0) ::_exit(126);
        }
        std::vector<char*> c_argv;
        c_argv.reserve(svc.spec.argv.size() + 1);
        for (const auto& a : svc.spec.argv) {
            c_argv.push_back(const_cast<char*>(a.c_str()));
        }
        c_argv.push_back(nullptr);
        ::execvp(c_argv[0], c_argv.data());
        ::_exit(127);
    }

    svc.pid = child;
    session.emitter().mark_engine_spawn(child, svc.spec.role, svc.spec.argv.front());

    bool ready = true;
    if (svc.spec.ready_port > 0) {
        ready = wait_http_ready(svc.spec.ready_host, svc.spec.ready_port, svc.spec.ready_path,
                                svc.spec.ready_timeout_ms, 150);
    }

    session.emitter().mark_model_load_end(svc.spec.role, svc.spec.role);
    if (!ready) {
        err_out = "Service '" + svc.spec.role + "' timed out waiting for HTTP readiness";
        return false;
    }
    session.emitter().mark_engine_ready(svc.spec.role);
    return true;
}

void stop_managed_service(LabSession& session, ManagedService& svc) {
    if (svc.pid <= 0) return;
    const pid_t pid = svc.pid;
    svc.pid = -1;

    ::kill(pid, SIGTERM);
    for (int i = 0; i < 40; ++i) {
        int status = 0;
        const pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid || w < 0) {
            session.emitter().mark_engine_exit(pid, svc.spec.role);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ::kill(pid, SIGKILL);
    int status = 0;
    ::waitpid(pid, &status, 0);
    session.emitter().mark_engine_exit(pid, svc.spec.role);
}

std::vector<std::string> parse_string_array(const util::JsonValue* node) {
    std::vector<std::string> out;
    if (!node || !node->is_array()) return out;
    for (const auto& item : node->as_array()) {
        if (item.is_string()) out.push_back(item.as_string());
    }
    return out;
}

std::map<std::string, std::string> parse_string_map(const util::JsonValue* node) {
    std::map<std::string, std::string> out;
    if (!node || !node->is_object()) return out;
    for (const auto& [k, v] : node->as_object()) {
        if (v.is_string()) out.emplace(k, v.as_string());
    }
    return out;
}

}  // namespace

SpecExecutionResult run_experiment_spec_file(const std::string& json_file_path,
                                             const std::string& out_dir_override) {
    const std::string text = read_file_text(json_file_path);
    if (text.empty()) {
        SpecExecutionResult res;
        res.error_message = "Could not read spec file: " + json_file_path;
        return res;
    }
    return run_experiment_spec_json(text, out_dir_override);
}

SpecExecutionResult run_experiment_spec_json(const std::string& json_text,
                                             const std::string& out_dir_override) {
    SpecExecutionResult result;
    const auto parsed = util::parse_json(json_text);
    if (!parsed || !parsed->is_object()) {
        result.error_message = "Invalid JSON experiment specification";
        return result;
    }
    result.parsed_ok = true;
    const auto& root = *parsed;

    const std::string exp_id = root.get_string("id", "spec_experiment");
    const uint32_t interval_ms =
        static_cast<uint32_t>(std::max<int64_t>(5, root.get_int("sampling_interval_ms", 25)));
    const uint32_t baseline_ms =
        static_cast<uint32_t>(std::max<int64_t>(0, root.get_int("baseline_ms", 300)));
    const bool record_per_core = root.get_bool("record_per_core", true);
    const bool attach_self = root.get_bool("attach_self", false);
    const std::string out_dir =
        !out_dir_override.empty() ? out_dir_override : root.get_string("out_dir", "");

    // Parse services
    std::vector<ManagedService> services;
    if (const auto* svcs = root.find("services"); svcs && svcs->is_array()) {
        for (const auto& s : svcs->as_array()) {
            if (!s.is_object()) continue;
            ManagedService ms;
            ms.spec.role = s.get_string("role", "service");
            ms.spec.argv = parse_string_array(s.find("argv"));
            ms.spec.working_dir = s.get_string("working_dir", "");
            ms.spec.env = parse_string_map(s.find("env"));
            ms.spec.ready_host = s.get_string("ready_host", "127.0.0.1");
            ms.spec.ready_port = static_cast<uint16_t>(std::max<int64_t>(0, s.get_int("ready_port", 0)));
            ms.spec.ready_path = s.get_string("ready_path", "/v1/models");
            ms.spec.ready_timeout_ms =
                static_cast<uint32_t>(std::max<int64_t>(500, s.get_int("ready_timeout_ms", 60'000)));
            ms.spec.autostart = s.get_bool("autostart", true);
            services.push_back(std::move(ms));
        }
    }

    // Parse budgets
    std::vector<ResourceBudget> budgets;
    if (const auto* bnode = root.find("budgets"); bnode && bnode->is_array()) {
        for (const auto& b : bnode->as_array()) {
            if (!b.is_object()) continue;
            ResourceBudget rb;
            rb.name = b.get_string("name", "budget");
            rb.phase = b.get_string("phase", "");
            if (const auto* v = b.find("max_pss_mb"); v && v->is_number()) rb.max_pss_mb = v->as_number();
            if (const auto* v = b.find("max_e2e_ms"); v && v->is_number()) rb.max_e2e_ms = v->as_number();
            if (const auto* v = b.find("max_ttft_ms"); v && v->is_number()) rb.max_ttft_ms = v->as_number();
            if (const auto* v = b.find("max_cpu_norm_phys_pct"); v && v->is_number()) {
                rb.max_cpu_norm_phys_pct = v->as_number();
            }
            if (const auto* v = b.find("max_oversub_ratio"); v && v->is_number()) {
                rb.max_oversub_ratio = v->as_number();
            }
            if (const auto* v = b.find("max_disk_write_bytes"); v && v->is_number()) {
                rb.max_disk_write_bytes = static_cast<uint64_t>(std::max(0.0, v->as_number()));
            }
            if (const auto* v = b.find("max_energy_net_j"); v && v->is_number()) {
                rb.max_energy_net_j = v->as_number();
            }
            budgets.push_back(std::move(rb));
        }
    }

    const auto device = analyze_device();
    SessionConfig scfg;
    scfg.sampling_interval_ms = interval_ms;
    scfg.record_per_core = record_per_core;
    scfg.attach_self = attach_self;

    LabSession session(exp_id, device, scfg);
    session.start();

    if (baseline_ms > 0) {
        session.calibrate_baseline(baseline_ms);
    }

    auto find_service = [&](const std::string& role) -> ManagedService* {
        for (auto& ms : services) {
            if (ms.spec.role == role) return &ms;
        }
        return nullptr;
    };

    bool steps_ok = true;
    // Start autostart services
    for (auto& ms : services) {
        if (!ms.spec.autostart) continue;
        std::string err;
        if (!start_managed_service(session, ms, err)) {
            steps_ok = false;
            result.error_message = err;
            break;
        }
    }

    // Execute declared steps
    if (steps_ok) {
        if (const auto* steps = root.find("steps"); steps && steps->is_array()) {
            int32_t run_counter = 0;
            for (const auto& st : steps->as_array()) {
                if (!st.is_object()) continue;
                const std::string type = st.get_string("type", "");
                const std::string step_id = st.get_string("id", "step_" + std::to_string(run_counter));
                const int32_t run_idx = static_cast<int32_t>(st.get_int("run", run_counter));
                ++run_counter;

                if (type == "command") {
                    ExternalCommandSpec cspec;
                    cspec.argv = parse_string_array(st.find("argv"));
                    cspec.working_dir = st.get_string("working_dir", "");
                    cspec.env = parse_string_map(st.find("env"));
                    cspec.role = st.get_string("role", "command");
                    cspec.input_id = step_id;
                    cspec.run_idx = run_idx;
                    const auto cres = run_external_command(session, cspec);
                    if (cres.exit_code != 0) {
                        steps_ok = false;
                        result.error_message = "Command step '" + step_id + "' exited with code " +
                                               std::to_string(cres.exit_code);
                    }
                } else if (type == "http_chat") {
                    ChatProbeRequest req;
                    req.host = st.get_string("host", "127.0.0.1");
                    req.port = static_cast<uint16_t>(std::max<int64_t>(0, st.get_int("port", 8080)));
                    req.path = st.get_string("path", "/v1/chat/completions");
                    req.model = st.get_string("model", "local");
                    req.system_prompt = st.get_string("system", "");
                    req.user_prompt = st.get_string("prompt", "");
                    req.max_tokens = static_cast<uint32_t>(std::max<int64_t>(1, st.get_int("max_tokens", 64)));
                    req.temperature = st.get_number("temperature", 0.1);
                    req.stream = st.get_bool("stream", true);
                    const std::string gfile = st.get_string("grammar_file", "");
                    if (!gfile.empty()) req.grammar = read_file_text(gfile);
                    else req.grammar = st.get_string("grammar", "");
                    req.run_idx = run_idx;
                    req.is_warmup = st.get_bool("warmup", false);
                    req.input_id = step_id;
                    req.role = st.get_string("role", "chat_server");
                    const auto pres = probe_chat_completion(session, req);
                    if (!pres.ok) {
                        steps_ok = false;
                        result.error_message = "http_chat step '" + step_id + "' failed: " + pres.error_message;
                    }
                } else if (type == "http_embed") {
                    EmbeddingProbeRequest req;
                    req.host = st.get_string("host", "127.0.0.1");
                    req.port = static_cast<uint16_t>(std::max<int64_t>(0, st.get_int("port", 8084)));
                    req.path = st.get_string("path", "/v1/embeddings");
                    req.input_text = st.get_string("input", "");
                    req.run_idx = run_idx;
                    req.is_warmup = st.get_bool("warmup", false);
                    req.input_id = step_id;
                    req.role = st.get_string("role", "embed_server");
                    const auto pres = probe_embeddings(session, req);
                    if (!pres.ok) {
                        steps_ok = false;
                        result.error_message = "http_embed step '" + step_id + "' failed: " + pres.error_message;
                    }
                } else if (type == "disk_checkpoint") {
                    session.emitter().mark_disk_checkpoint(st.get_string("path", "/"),
                                                           st.get_string("label", step_id));
                } else if (type == "sleep") {
                    const uint32_t dur_ms =
                        static_cast<uint32_t>(std::max<int64_t>(0, st.get_int("duration_ms", 100)));
                    const std::string phase = st.get_string("phase", "idle_window");
                    EventScope scope(session.emitter(), phase, IsolationLayer::Combined);
                    std::this_thread::sleep_for(std::chrono::milliseconds(dur_ms));
                } else if (type == "stop_service") {
                    const std::string role = st.get_string("role", "");
                    if (auto* svc = find_service(role)) {
                        session.emitter().emit(EventKind::IdleEvict, "evict",
                                               IsolationLayer::EngineStatic, role, role, svc->pid);
                        stop_managed_service(session, *svc);
                    }
                } else if (type == "start_service") {
                    const std::string role = st.get_string("role", "");
                    if (auto* svc = find_service(role)) {
                        session.emitter().emit(EventKind::IdleWake, "wake",
                                               IsolationLayer::EngineStatic, role, role);
                        std::string err;
                        if (!start_managed_service(session, *svc, err)) {
                            steps_ok = false;
                            result.error_message = err;
                        }
                    }
                }
            }
        }
    }

    // Always clean up all managed services before finalizing.
    for (auto& ms : services) {
        stop_managed_service(session, ms);
    }

    auto data = session.finalize();
    result.report = analyze_session(std::move(data), budgets);
    result.all_steps_ok = steps_ok;
    result.output_dir = out_dir;

    if (!out_dir.empty()) {
        if (!exporters::export_all(result.report, out_dir)) {
            result.error_message = "Failed to export experiment artifacts to " + out_dir;
            result.all_steps_ok = false;
        }
    }

    return result;
}

}  // namespace mm
