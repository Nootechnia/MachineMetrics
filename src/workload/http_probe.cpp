#include "machinemetrics/workload/http_probe.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/util/json_writer.hpp"

namespace mm {
namespace {

int connect_tcp(const std::string& host, uint16_t port, uint32_t timeout_ms) {
    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = nullptr;
    const std::string port_str = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        return -1;
    }

    int fd = -1;
    for (struct addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
        fd = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;

        struct timeval tv {};
        tv.tv_sec = static_cast<time_t>(timeout_ms / 1000U);
        tv.tv_usec = static_cast<suseconds_t>((timeout_ms % 1000U) * 1000U);
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        if (::connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            break;
        }
        ::close(fd);
        fd = -1;
    }

    ::freeaddrinfo(res);
    return fd;
}

bool send_all(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

int parse_http_status(const std::string& headers) {
    const auto sp1 = headers.find(' ');
    if (sp1 == std::string::npos) return 0;
    return std::atoi(headers.c_str() + sp1 + 1);
}

std::string decode_chunked_body(const std::string& raw) {
    std::string decoded;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        const auto line_end = raw.find("\r\n", pos);
        if (line_end == std::string::npos) break;
        const std::string hex_len = raw.substr(pos, line_end - pos);
        char* endp = nullptr;
        const unsigned long chunk_len = std::strtoul(hex_len.c_str(), &endp, 16);
        pos = line_end + 2;
        if (chunk_len == 0) break;
        if (pos + chunk_len > raw.size()) {
            decoded.append(raw, pos, raw.size() - pos);
            break;
        }
        decoded.append(raw, pos, chunk_len);
        pos += chunk_len;
        if (pos + 2 <= raw.size() && raw[pos] == '\r' && raw[pos + 1] == '\n') {
            pos += 2;
        }
    }
    return decoded;
}

/// Extracts a JSON string value after a key, unescaping standard JSON escapes.
bool find_json_string_after(const std::string& json,
                            std::size_t start_pos,
                            const std::string& key,
                            std::string& out) {
    const std::string pattern = "\"" + key + "\"";
    auto pos = json.find(pattern, start_pos);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) {
        ++pos;
    }
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;

    std::string val;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '\\' && pos < json.size()) {
            char next = json[pos++];
            switch (next) {
                case '"': val.push_back('"'); break;
                case '\\': val.push_back('\\'); break;
                case '/': val.push_back('/'); break;
                case 'n': val.push_back('\n'); break;
                case 'r': val.push_back('\r'); break;
                case 't': val.push_back('\t'); break;
                default: val.push_back(next); break;
            }
        } else if (c == '"') {
            out = std::move(val);
            return true;
        } else {
            val.push_back(c);
        }
    }
    return false;
}

bool find_json_number_after(const std::string& json,
                            std::size_t start_pos,
                            const std::string& key,
                            double& out) {
    const std::string pattern = "\"" + key + "\"";
    auto pos = json.find(pattern, start_pos);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (pos >= json.size()) return false;
    char* endp = nullptr;
    const double val = std::strtod(json.c_str() + pos, &endp);
    if (endp == json.c_str() + pos) return false;
    out = val;
    return true;
}

void parse_timings_and_usage(const std::string& json, EngineTimings& timings) {
    const auto tpos = json.find("\"timings\"");
    if (tpos != std::string::npos) {
        double pn = 0.0, pm = 0.0, gn = 0.0, gm = 0.0;
        const bool has_pn = find_json_number_after(json, tpos, "prompt_n", pn);
        const bool has_pm = find_json_number_after(json, tpos, "prompt_ms", pm);
        const bool has_gn = find_json_number_after(json, tpos, "predicted_n", gn);
        const bool has_gm = find_json_number_after(json, tpos, "predicted_ms", gm);
        if (has_pn || has_pm || has_gn || has_gm) {
            timings.provided = true;
            if (has_pn && pn >= 0.0) timings.prompt_tokens = static_cast<uint32_t>(pn);
            if (has_pm && pm >= 0.0) timings.prompt_ms = pm;
            if (has_gn && gn >= 0.0) timings.output_tokens = static_cast<uint32_t>(gn);
            if (has_gm && gm >= 0.0) timings.decode_ms = gm;
        }
    }

    const auto upos = json.find("\"usage\"");
    if (upos != std::string::npos) {
        double pt = 0.0, ct = 0.0;
        if (timings.prompt_tokens == 0 && find_json_number_after(json, upos, "prompt_tokens", pt) && pt >= 0.0) {
            timings.prompt_tokens = static_cast<uint32_t>(pt);
        }
        if (timings.output_tokens == 0 && find_json_number_after(json, upos, "completion_tokens", ct) && ct >= 0.0) {
            timings.output_tokens = static_cast<uint32_t>(ct);
        }
    }
}

uint32_t count_embedding_dimensions(const std::string& json) {
    const auto pos = json.find("\"embedding\"");
    if (pos == std::string::npos) return 0;
    const auto lb = json.find('[', pos);
    const auto rb = json.find(']', lb);
    if (lb == std::string::npos || rb == std::string::npos || rb <= lb + 1) return 0;
    uint32_t commas = 0;
    bool has_digit = false;
    for (std::size_t i = lb + 1; i < rb; ++i) {
        if (json[i] == ',') ++commas;
        else if (json[i] >= '0' && json[i] <= '9') has_digit = true;
    }
    return has_digit ? (commas + 1U) : 0U;
}

}  // namespace

bool wait_http_ready(const std::string& host,
                     uint16_t port,
                     const std::string& path,
                     uint32_t timeout_ms,
                     uint32_t poll_ms) {
    const uint64_t deadline_ns =
        monotonic_now_ns() + static_cast<uint64_t>(timeout_ms) * 1'000'000ULL;

    while (monotonic_now_ns() < deadline_ns) {
        const int fd = connect_tcp(host, port, std::min<uint32_t>(timeout_ms, 1500U));
        if (fd >= 0) {
            std::ostringstream req;
            req << "GET " << path << " HTTP/1.1\r\n"
                << "Host: " << host << ":" << port << "\r\n"
                << "Connection: close\r\n\r\n";
            if (send_all(fd, req.str())) {
                char buf[512]{};
                const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
                ::close(fd);
                if (n > 0) {
                    const int status = parse_http_status(std::string(buf, static_cast<std::size_t>(n)));
                    if (status >= 200 && status < 300) {
                        return true;
                    }
                }
            } else {
                ::close(fd);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(poll_ms));
    }
    return false;
}

HttpProbeResult probe_chat_completion(LabSession& session, const ChatProbeRequest& req) {
    using util::json_double;
    using util::json_string;

    HttpProbeResult res;

    // Build OpenAI-compatible JSON payload.
    std::ostringstream body;
    body << "{\"model\":" << json_string(req.model) << ",\"messages\":[";
    bool first_msg = true;
    if (!req.system_prompt.empty()) {
        body << "{\"role\":\"system\",\"content\":" << json_string(req.system_prompt) << "}";
        first_msg = false;
    }
    if (!first_msg) body << ",";
    body << "{\"role\":\"user\",\"content\":" << json_string(req.user_prompt) << "}],"
         << "\"max_tokens\":" << req.max_tokens << ","
         << "\"n_predict\":" << req.max_tokens << ","
         << "\"temperature\":" << json_double(req.temperature, 3) << ","
         << "\"stream\":" << (req.stream ? "true" : "false");
    if (!req.grammar.empty()) {
        body << ",\"grammar\":" << json_string(req.grammar);
    }
    body << "}";
    const std::string payload = body.str();

    std::ostringstream http_req;
    http_req << "POST " << req.path << " HTTP/1.1\r\n"
             << "Host: " << req.host << ":" << req.port << "\r\n"
             << "Content-Type: application/json\r\n"
             << "Content-Length: " << payload.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << payload;
    const std::string wire = http_req.str();

    auto& em = session.emitter();
    em.reset_input_ephemerals();
    em.mark_input_begin(req.run_idx, req.input_id);

    const uint64_t start_ns = monotonic_now_ns();
    uint64_t first_token_ns = 0;

    em.emit(EventKind::PhaseStart, "prefill", IsolationLayer::ModelDynamic, {}, req.role);
    bool in_prefill = true;
    bool in_decode = false;

    const int fd = connect_tcp(req.host, req.port, req.timeout_ms);
    if (fd < 0) {
        em.emit(EventKind::PhaseEnd, "prefill", IsolationLayer::ModelDynamic, {}, req.role);
        res.error_message = "Failed to connect to " + req.host + ":" + std::to_string(req.port);
        em.mark_input_end(req.run_idx, req.input_id, false);
        return res;
    }

    if (!send_all(fd, wire)) {
        ::close(fd);
        em.emit(EventKind::PhaseEnd, "prefill", IsolationLayer::ModelDynamic, {}, req.role);
        res.error_message = "Failed to send HTTP request";
        em.mark_input_end(req.run_idx, req.input_id, false);
        return res;
    }

    std::string raw_buffer;
    std::string headers;
    bool headers_done = false;
    bool is_chunked = false;
    bool is_sse = false;
    std::string sse_line_buf;
    std::string full_body;
    uint32_t streamed_tokens = 0;

    auto process_sse_text = [&](const std::string& text) {
        sse_line_buf += text;
        std::size_t nl = 0;
        while ((nl = sse_line_buf.find('\n')) != std::string::npos) {
            std::string line = sse_line_buf.substr(0, nl);
            sse_line_buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("data:", 0) != 0) continue;
            std::string data = line.substr(5);
            while (!data.empty() && data.front() == ' ') data.erase(data.begin());
            if (data.empty() || data == "[DONE]") continue;

            std::string delta_tok;
            const auto delta_pos = data.find("\"delta\"");
            if (delta_pos != std::string::npos &&
                find_json_string_after(data, delta_pos, "content", delta_tok) &&
                !delta_tok.empty()) {
                if (first_token_ns == 0) {
                    first_token_ns = monotonic_now_ns();
                    if (in_prefill) {
                        em.emit(EventKind::PhaseEnd, "prefill", IsolationLayer::ModelDynamic, {}, req.role);
                        in_prefill = false;
                    }
                    em.mark_first_token();
                    em.emit(EventKind::PhaseStart, "decode", IsolationLayer::ModelDynamic, {}, req.role);
                    in_decode = true;
                }
                res.output_text += delta_tok;
                ++streamed_tokens;
            }
            parse_timings_and_usage(data, res.timings);
        }
    };

    char buf[4096];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            const std::string chunk(buf, static_cast<std::size_t>(n));
            if (!headers_done) {
                raw_buffer += chunk;
                const auto sep = raw_buffer.find("\r\n\r\n");
                if (sep != std::string::npos) {
                    headers = raw_buffer.substr(0, sep);
                    res.http_status = parse_http_status(headers);
                    const std::string lower_h = to_lower_ascii(headers);
                    is_chunked = lower_h.find("transfer-encoding: chunked") != std::string::npos;
                    is_sse = req.stream || (lower_h.find("text/event-stream") != std::string::npos);
                    headers_done = true;

                    const std::string rest = raw_buffer.substr(sep + 4);
                    raw_buffer.clear();
                    if (is_sse) {
                        process_sse_text(rest);
                    } else {
                        full_body += rest;
                    }
                }
            } else {
                if (is_sse) {
                    process_sse_text(chunk);
                } else {
                    full_body += chunk;
                }
            }
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) continue;
            res.error_message = "Socket recv error or timeout";
            break;
        }
    }
    ::close(fd);

    const uint64_t end_ns = monotonic_now_ns();
    if (in_prefill) {
        em.emit(EventKind::PhaseEnd, "prefill", IsolationLayer::ModelDynamic, {}, req.role);
    }
    if (in_decode) {
        em.emit(EventKind::PhaseEnd, "decode", IsolationLayer::ModelDynamic, {}, req.role);
    }

    if (!is_sse && !full_body.empty()) {
        if (is_chunked) {
            full_body = decode_chunked_body(full_body);
        }
        const auto msg_pos = full_body.find("\"message\"");
        std::string content;
        if (msg_pos != std::string::npos &&
            find_json_string_after(full_body, msg_pos, "content", content)) {
            res.output_text = std::move(content);
        } else if (find_json_string_after(full_body, 0, "content", content)) {
            res.output_text = std::move(content);
        }
        parse_timings_and_usage(full_body, res.timings);
    }

    res.e2e_ms = ns_to_ms(end_ns - start_ns);
    if (first_token_ns > start_ns && first_token_ns <= end_ns) {
        res.ttft_ms = ns_to_ms(first_token_ns - start_ns);
    } else if (res.timings.provided && res.timings.prompt_ms > 0.0) {
        res.ttft_ms = res.timings.prompt_ms;
    }

    if (res.timings.output_tokens == 0 && streamed_tokens > 0) {
        res.timings.output_tokens = streamed_tokens;
    }

    if (res.timings.provided) {
        const double internal_ms = res.timings.prompt_ms + res.timings.decode_ms;
        res.engine_overhead_ms = std::max(0.0, res.e2e_ms - internal_ms);
        if (res.timings.output_tokens > 0 && res.timings.decode_ms > 0.0) {
            res.tpot_ms = res.timings.decode_ms / static_cast<double>(res.timings.output_tokens);
        }
    } else if (first_token_ns > start_ns && streamed_tokens > 1) {
        const double decode_ms = ns_to_ms(end_ns - first_token_ns);
        res.tpot_ms = decode_ms / static_cast<double>(streamed_tokens - 1U);
    }

    res.ok = (res.http_status >= 200 && res.http_status < 300 && res.error_message.empty());
    if (!res.ok && res.error_message.empty()) {
        res.error_message = "HTTP status " + std::to_string(res.http_status);
    }

    em.mark_input_end(req.run_idx, req.input_id, res.ok);

    ToolExecutionRecord io;
    io.tool_name = req.role;
    io.run_idx = req.run_idx;
    io.is_warmup = req.is_warmup;
    io.input_id = req.input_id;
    io.input_summary = req.user_prompt.substr(0, 120);
    io.output_text = res.output_text;
    io.status_ok = res.ok;
    io.error_message = res.error_message;
    io.start_ns = start_ns;
    io.first_token_ns = first_token_ns;
    io.end_ns = end_ns;
    io.e2e_ms = res.e2e_ms;
    io.ttft_ms = res.ttft_ms;
    io.tpot_ms = res.tpot_ms;
    io.engine_timings = res.timings;
    io.engine_overhead_ms = res.engine_overhead_ms;
    session.record_io(std::move(io));

    return res;
}

HttpProbeResult probe_embeddings(LabSession& session, const EmbeddingProbeRequest& req) {
    using util::json_string;

    HttpProbeResult res;
    std::ostringstream body;
    body << "{\"model\":" << json_string(req.model)
         << ",\"input\":" << json_string(req.input_text) << "}";
    const std::string payload = body.str();

    std::ostringstream http_req;
    http_req << "POST " << req.path << " HTTP/1.1\r\n"
             << "Host: " << req.host << ":" << req.port << "\r\n"
             << "Content-Type: application/json\r\n"
             << "Content-Length: " << payload.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << payload;
    const std::string wire = http_req.str();

    auto& em = session.emitter();
    em.reset_input_ephemerals();
    em.mark_input_begin(req.run_idx, req.input_id);

    const uint64_t start_ns = monotonic_now_ns();
    em.emit(EventKind::PhaseStart, "embed", IsolationLayer::ModelDynamic, {}, req.role);

    const int fd = connect_tcp(req.host, req.port, req.timeout_ms);
    if (fd < 0) {
        em.emit(EventKind::PhaseEnd, "embed", IsolationLayer::ModelDynamic, {}, req.role);
        res.error_message = "Failed to connect to " + req.host + ":" + std::to_string(req.port);
        em.mark_input_end(req.run_idx, req.input_id, false);
        return res;
    }

    if (!send_all(fd, wire)) {
        ::close(fd);
        em.emit(EventKind::PhaseEnd, "embed", IsolationLayer::ModelDynamic, {}, req.role);
        res.error_message = "Failed to send HTTP embeddings request";
        em.mark_input_end(req.run_idx, req.input_id, false);
        return res;
    }

    std::string raw;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            raw.append(buf, static_cast<std::size_t>(n));
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) continue;
            res.error_message = "Socket recv error or timeout";
            break;
        }
    }
    ::close(fd);

    const uint64_t end_ns = monotonic_now_ns();
    em.emit(EventKind::PhaseEnd, "embed", IsolationLayer::ModelDynamic, {}, req.role);

    const auto sep = raw.find("\r\n\r\n");
    if (sep != std::string::npos) {
        const std::string headers = raw.substr(0, sep);
        res.http_status = parse_http_status(headers);
        std::string resp_body = raw.substr(sep + 4);
        if (to_lower_ascii(headers).find("transfer-encoding: chunked") != std::string::npos) {
            resp_body = decode_chunked_body(resp_body);
        }
        res.embedding_dimensions = count_embedding_dimensions(resp_body);
        parse_timings_and_usage(resp_body, res.timings);
        res.output_text = "embedding_dim=" + std::to_string(res.embedding_dimensions);
    }

    res.e2e_ms = ns_to_ms(end_ns - start_ns);
    res.ok = (res.http_status >= 200 && res.http_status < 300 && res.embedding_dimensions > 0);
    if (!res.ok && res.error_message.empty()) {
        res.error_message = "HTTP status " + std::to_string(res.http_status);
    }

    em.mark_input_end(req.run_idx, req.input_id, res.ok);

    ToolExecutionRecord io;
    io.tool_name = req.role;
    io.run_idx = req.run_idx;
    io.is_warmup = req.is_warmup;
    io.input_id = req.input_id;
    io.input_summary = req.input_text.substr(0, 120);
    io.output_text = res.output_text;
    io.status_ok = res.ok;
    io.error_message = res.error_message;
    io.start_ns = start_ns;
    io.end_ns = end_ns;
    io.e2e_ms = res.e2e_ms;
    io.engine_timings = res.timings;
    session.record_io(std::move(io));

    return res;
}

}  // namespace mm
