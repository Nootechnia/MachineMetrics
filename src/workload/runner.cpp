#include "machinemetrics/workload/runner.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include "machinemetrics/core/clock.hpp"

namespace mm {
namespace {

/// Minimal JSON field extractor for flat NDJSON event lines emitted by external tools.
std::string extract_json_str(const std::string& line, const std::string& key) {
    const std::string pattern = "\"" + key + "\"";
    auto pos = line.find(pattern);
    if (pos == std::string::npos) return {};
    pos = line.find(':', pos + pattern.size());
    if (pos == std::string::npos) return {};
    pos = line.find('"', pos + 1);
    if (pos == std::string::npos) return {};
    ++pos;
    std::string out;
    bool escaped = false;
    while (pos < line.size()) {
        char c = line[pos++];
        if (escaped) {
            switch (c) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                default: out.push_back(c); break;
            }
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == '"') {
            return out;
        } else {
            out.push_back(c);
        }
    }
    return {};
}

long long extract_json_int(const std::string& line, const std::string& key, long long fallback) {
    const std::string pattern = "\"" + key + "\"";
    auto pos = line.find(pattern);
    if (pos == std::string::npos) return fallback;
    pos = line.find(':', pos + pattern.size());
    if (pos == std::string::npos) return fallback;
    ++pos;
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
    if (pos >= line.size()) return fallback;
    char* endptr = nullptr;
    const long long val = std::strtoll(line.c_str() + pos, &endptr, 10);
    return endptr != (line.c_str() + pos) ? val : fallback;
}

double extract_json_double(const std::string& line, const std::string& key, double fallback) {
    const std::string pattern = "\"" + key + "\"";
    auto pos = line.find(pattern);
    if (pos == std::string::npos) return fallback;
    pos = line.find(':', pos + pattern.size());
    if (pos == std::string::npos) return fallback;
    ++pos;
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
    if (pos >= line.size()) return fallback;
    char* endptr = nullptr;
    const double val = std::strtod(line.c_str() + pos, &endptr);
    return endptr != (line.c_str() + pos) ? val : fallback;
}

struct ActiveInputTracker {
    bool active = false;
    int32_t run_idx = 0;
    std::string input_id;
    std::string input_summary;
    bool is_warmup = false;
    uint64_t start_ns = 0;
    uint64_t first_token_ns = 0;
    uint32_t recorded_io_count = 0;
};

void dispatch_ndjson_event(LabSession& session,
                           const std::string& line,
                           const std::string& default_role,
                           ActiveInputTracker& tracker) {
    const std::string ev = extract_json_str(line, "ev");
    if (ev.empty()) return;

    const std::string phase = extract_json_str(line, "phase");
    const std::string role = extract_json_str(line, "role");
    const std::string detail = extract_json_str(line, "detail");
    const std::string input_id = extract_json_str(line, "input_id");
    const std::string path = extract_json_str(line, "path");
    const auto pid = static_cast<pid_t>(extract_json_int(line, "pid", 0));
    const auto run_idx = static_cast<int32_t>(extract_json_int(line, "run", 0));

    auto& em = session.emitter();
    if (ev == "engine.spawn") {
        em.mark_engine_spawn(pid, role.empty() ? "engine" : role, detail);
    } else if (ev == "engine.ready") {
        em.mark_engine_ready(role.empty() ? "engine" : role, detail);
    } else if (ev == "engine.exit") {
        em.mark_engine_exit(pid, role.empty() ? "engine" : role);
    } else if (ev == "model.load_start") {
        em.mark_model_load_start(detail, role);
    } else if (ev == "model.load_end") {
        em.mark_model_load_end(detail, role);
    } else if (ev == "input.begin") {
        tracker.active = true;
        tracker.run_idx = run_idx;
        tracker.input_id = input_id;
        tracker.input_summary = extract_json_str(line, "input_summary");
        tracker.is_warmup = (extract_json_int(line, "warmup", 0) != 0);
        tracker.start_ns = monotonic_now_ns();
        tracker.first_token_ns = 0;
        em.mark_input_begin(run_idx, input_id);
    } else if (ev == "input.end") {
        const uint64_t end_ns = monotonic_now_ns();
        const std::string status = extract_json_str(line, "status");
        const bool ok = (status.empty() || status == "ok");
        em.mark_input_end(run_idx, input_id, ok);

        const std::string output = extract_json_str(line, "output");
        const double e2e_override = extract_json_double(line, "e2e_ms", -1.0);
        const double ttft_override = extract_json_double(line, "ttft_ms", -1.0);
        const double prompt_ms = extract_json_double(line, "engine_prompt_ms", -1.0);
        const double decode_ms = extract_json_double(line, "engine_decode_ms", -1.0);
        const long long tokens_in = extract_json_int(line, "tokens_in", 0);
        const long long tokens_out = extract_json_int(line, "tokens_out", 0);

        if (tracker.active || !output.empty() || prompt_ms >= 0.0 || decode_ms >= 0.0 ||
            e2e_override >= 0.0) {
            ToolExecutionRecord rec;
            rec.tool_name = role.empty() ? default_role : role;
            rec.run_idx = run_idx;
            rec.is_warmup = tracker.is_warmup || (extract_json_int(line, "warmup", 0) != 0);
            rec.input_id = !input_id.empty() ? input_id : tracker.input_id;
            rec.input_summary = tracker.input_summary;
            rec.output_text = output;
            rec.status_ok = ok;
            rec.start_ns = tracker.start_ns > 0 ? tracker.start_ns : end_ns;
            rec.first_token_ns = tracker.first_token_ns;
            rec.end_ns = end_ns;
            rec.e2e_ms = e2e_override >= 0.0 ? e2e_override : ns_to_ms(end_ns - rec.start_ns);
            if (ttft_override >= 0.0) {
                rec.ttft_ms = ttft_override;
            } else if (tracker.first_token_ns > rec.start_ns && tracker.first_token_ns <= end_ns) {
                rec.ttft_ms = ns_to_ms(tracker.first_token_ns - rec.start_ns);
            }
            if (prompt_ms >= 0.0 || decode_ms >= 0.0) {
                rec.engine_timings.provided = true;
                rec.engine_timings.prompt_tokens =
                    tokens_in > 0 ? static_cast<uint32_t>(tokens_in) : 0U;
                rec.engine_timings.output_tokens =
                    tokens_out > 0 ? static_cast<uint32_t>(tokens_out) : 0U;
                rec.engine_timings.prompt_ms = prompt_ms >= 0.0 ? prompt_ms : 0.0;
                rec.engine_timings.decode_ms = decode_ms >= 0.0 ? decode_ms : 0.0;
                const double internal = rec.engine_timings.prompt_ms + rec.engine_timings.decode_ms;
                rec.engine_overhead_ms = std::max(0.0, rec.e2e_ms - internal);
                if (rec.engine_timings.output_tokens > 0 && rec.engine_timings.decode_ms > 0.0) {
                    rec.tpot_ms = rec.engine_timings.decode_ms /
                                  static_cast<double>(rec.engine_timings.output_tokens);
                }
            }
            session.record_io(std::move(rec));
            ++tracker.recorded_io_count;
        }
        tracker.active = false;
    } else if (ev == "phase.start") {
        em.emit(EventKind::PhaseStart, phase, IsolationLayer::Combined, detail, role, pid);
    } else if (ev == "phase.end") {
        em.emit(EventKind::PhaseEnd, phase, IsolationLayer::Combined, detail, role, pid);
    } else if (ev == "token.first") {
        if (tracker.active && tracker.first_token_ns == 0) {
            tracker.first_token_ns = monotonic_now_ns();
        }
        em.mark_first_token();
    } else if (ev == "disk.checkpoint" && !path.empty()) {
        em.mark_disk_checkpoint(path, detail);
    } else {
        em.emit(EventKind::Custom, phase.empty() ? ev : phase, IsolationLayer::Combined, detail,
                role, pid);
    }
}

void set_nonblocking(int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

}  // namespace

ExternalCommandResult run_external_command(LabSession& session,
                                           const ExternalCommandSpec& spec) {
    ExternalCommandResult result;
    if (spec.argv.empty()) return result;

    int stdout_pipe[2] = {-1, -1};
    int stderr_pipe[2] = {-1, -1};
    int event_pipe[2] = {-1, -1};

    if (::pipe(stdout_pipe) != 0) return result;
    if (::pipe(stderr_pipe) != 0) {
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        return result;
    }
    if (spec.enable_event_pipe && ::pipe(event_pipe) != 0) {
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);
        return result;
    }

    session.emitter().mark_input_begin(spec.run_idx, spec.input_id);
    const uint64_t start_ns = monotonic_now_ns();

    const pid_t child = ::fork();
    if (child < 0) {
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);
        if (event_pipe[0] >= 0) ::close(event_pipe[0]);
        if (event_pipe[1] >= 0) ::close(event_pipe[1]);
        session.emitter().mark_input_end(spec.run_idx, spec.input_id, false);
        return result;
    }

    if (child == 0) {
        ::dup2(stdout_pipe[1], STDOUT_FILENO);
        ::dup2(stderr_pipe[1], STDERR_FILENO);
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);

        if (spec.enable_event_pipe) {
            ::close(event_pipe[0]);
            const std::string fd_str = std::to_string(event_pipe[1]);
            ::setenv("MM_EVENT_FD", fd_str.c_str(), 1);
        }

        for (const auto& [k, v] : spec.env) {
            ::setenv(k.c_str(), v.c_str(), 1);
        }
        if (!spec.working_dir.empty()) {
            if (::chdir(spec.working_dir.c_str()) != 0) {
                ::_exit(126);
            }
        }

        std::vector<char*> c_argv;
        c_argv.reserve(spec.argv.size() + 1);
        for (const auto& arg : spec.argv) {
            c_argv.push_back(const_cast<char*>(arg.c_str()));
        }
        c_argv.push_back(nullptr);

        ::execvp(c_argv[0], c_argv.data());
        ::_exit(127);
    }

    // Parent process: attach child PID tree and drain stdout/stderr/events concurrently.
    ::close(stdout_pipe[1]);
    ::close(stderr_pipe[1]);
    if (spec.enable_event_pipe) {
        ::close(event_pipe[1]);
        set_nonblocking(event_pipe[0]);
    }
    set_nonblocking(stdout_pipe[0]);
    set_nonblocking(stderr_pipe[0]);

    session.emitter().mark_engine_spawn(child, spec.role, spec.argv.front());

    int open_fds = spec.enable_event_pipe ? 3 : 2;
    struct pollfd pfds[3]{};
    pfds[0].fd = stdout_pipe[0];
    pfds[0].events = POLLIN;
    pfds[1].fd = stderr_pipe[0];
    pfds[1].events = POLLIN;
    pfds[2].fd = spec.enable_event_pipe ? event_pipe[0] : -1;
    pfds[2].events = POLLIN;

    std::string event_buf;
    ActiveInputTracker input_tracker;
    char chunk[4096];

    while (open_fds > 0) {
        const int ready = ::poll(pfds, spec.enable_event_pipe ? 3 : 2, 50);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) continue;

        for (int i = 0; i < (spec.enable_event_pipe ? 3 : 2); ++i) {
            if (pfds[i].fd < 0) continue;
            if ((pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) continue;

            for (;;) {
                const ssize_t n = ::read(pfds[i].fd, chunk, sizeof(chunk));
                if (n > 0) {
                    if (i == 0) {
                        result.stdout_text.append(chunk, static_cast<std::size_t>(n));
                    } else if (i == 1) {
                        result.stderr_text.append(chunk, static_cast<std::size_t>(n));
                    } else {
                        event_buf.append(chunk, static_cast<std::size_t>(n));
                        std::size_t nl = 0;
                        while ((nl = event_buf.find('\n')) != std::string::npos) {
                            const std::string line = event_buf.substr(0, nl);
                            event_buf.erase(0, nl + 1);
                            if (!line.empty()) {
                                dispatch_ndjson_event(session, line, spec.role, input_tracker);
                                ++result.received_events;
                            }
                        }
                    }
                } else if (n == 0) {
                    ::close(pfds[i].fd);
                    pfds[i].fd = -1;
                    --open_fds;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    ::close(pfds[i].fd);
                    pfds[i].fd = -1;
                    --open_fds;
                    break;
                }
            }
        }
    }

    if (!event_buf.empty()) {
        dispatch_ndjson_event(session, event_buf, spec.role, input_tracker);
        ++result.received_events;
    }

    int status = 0;
    ::waitpid(child, &status, 0);
    const uint64_t end_ns = monotonic_now_ns();
    result.duration_ms = ns_to_ms(end_ns - start_ns);
    if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exit_code = 128 + WTERMSIG(status);
    }

    session.emitter().mark_engine_exit(child, spec.role);
    session.emitter().mark_input_end(spec.run_idx, spec.input_id, result.exit_code == 0);

    if (input_tracker.recorded_io_count == 0) {
        ToolExecutionRecord io;
        io.tool_name = spec.role;
        io.run_idx = spec.run_idx;
        io.input_id = spec.input_id;
        io.input_summary = spec.argv.front();
        io.output_text = result.stdout_text;
        io.status_ok = (result.exit_code == 0);
        io.start_ns = start_ns;
        io.end_ns = end_ns;
        io.e2e_ms = result.duration_ms;
        session.record_io(std::move(io));
    }

    return result;
}

}  // namespace mm
