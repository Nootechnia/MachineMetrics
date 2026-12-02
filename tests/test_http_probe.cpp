#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "machinemetrics/machinemetrics.hpp"
#include "test_framework.hpp"

namespace {

/// Minimal loopback mock HTTP server supporting /v1/models, /v1/chat/completions (SSE + JSON),
/// and /v1/embeddings for deterministic unit testing without external services.
class MockInferenceServer {
public:
    MockInferenceServer() {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        int opt = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        struct sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;  // Ephemeral port
        ::bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));

        socklen_t len = sizeof(addr);
        ::getsockname(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        ::listen(listen_fd_, 8);

        running_ = true;
        thread_ = std::thread([this]() { serve(); });
    }

    ~MockInferenceServer() {
        running_ = false;
        ::shutdown(listen_fd_, SHUT_RDWR);
        ::close(listen_fd_);
        if (thread_.joinable()) thread_.join();
    }

    [[nodiscard]] uint16_t port() const noexcept { return port_; }

private:
    void serve() {
        while (running_) {
            struct sockaddr_in cli {};
            socklen_t clen = sizeof(cli);
            const int cfd = ::accept(listen_fd_, reinterpret_cast<struct sockaddr*>(&cli), &clen);
            if (cfd < 0) break;

            char req_buf[4096]{};
            const ssize_t n = ::recv(cfd, req_buf, sizeof(req_buf) - 1, 0);
            if (n > 0) {
                const std::string req(req_buf, static_cast<std::size_t>(n));
                if (req.find("GET /v1/models") == 0) {
                    const std::string body = "{\"data\":[{\"id\":\"mock-model\"}]}";
                    const std::string resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                    (void)::send(cfd, resp.data(), resp.size(), 0);
                } else if (req.find("POST /v1/embeddings") == 0) {
                    const std::string body =
                        "{\"data\":[{\"embedding\":[0.1,0.2,0.3,0.4]}]}";
                    const std::string resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                    (void)::send(cfd, resp.data(), resp.size(), 0);
                } else if (req.find("POST /v1/chat/completions") == 0 &&
                           req.find("\"stream\":true") != std::string::npos) {
                    const std::string hdr =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n";
                    (void)::send(cfd, hdr.data(), hdr.size(), 0);
                    std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    const std::string c1 =
                        "data: {\"choices\":[{\"delta\":{\"content\":\"Hello \"}}]}\n\n";
                    (void)::send(cfd, c1.data(), c1.size(), 0);
                    std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    const std::string c2 =
                        "data: {\"choices\":[{\"delta\":{\"content\":\"world\"}}],"
                        "\"timings\":{\"prompt_n\":10,\"prompt_ms\":12.0,\"predicted_n\":2,\"predicted_ms\":14.0}}\n\n"
                        "data: [DONE]\n\n";
                    (void)::send(cfd, c2.data(), c2.size(), 0);
                } else if (req.find("POST /v1/chat/completions") == 0) {
                    const std::string body =
                        "{\"choices\":[{\"message\":{\"content\":\"batch reply\"}}],"
                        "\"timings\":{\"prompt_n\":8,\"prompt_ms\":4.0,\"predicted_n\":2,\"predicted_ms\":6.0}}";
                    const std::string resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                    (void)::send(cfd, resp.data(), resp.size(), 0);
                }
            }
            ::close(cfd);
        }
    }

    int listen_fd_ = -1;
    uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

}  // namespace

MM_TEST(http_probe_supports_ready_sse_batch_and_embeddings) {
    MockInferenceServer srv;
    MM_CHECK(mm::wait_http_ready("127.0.0.1", srv.port(), "/v1/models", 2000, 20));

    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    mm::LabSession session("http_probe_test", cfg);
    session.start();

    // 1. Streaming SSE chat completion
    mm::ChatProbeRequest sse_req;
    sse_req.host = "127.0.0.1";
    sse_req.port = srv.port();
    sse_req.user_prompt = "Say hello";
    sse_req.stream = true;
    sse_req.input_id = "sse_0";

    const auto sse_res = mm::probe_chat_completion(session, sse_req);
    MM_CHECK(sse_res.ok);
    MM_CHECK(sse_res.output_text == "Hello world");
    MM_CHECK(sse_res.ttft_ms >= 10.0);
    MM_CHECK(sse_res.timings.provided);
    MM_CHECK(sse_res.timings.prompt_tokens == 10);
    MM_CHECK(sse_res.timings.output_tokens == 2);
    MM_CHECK(sse_res.tpot_ms > 0.0);

    // 2. Non-streaming batch chat completion
    mm::ChatProbeRequest batch_req;
    batch_req.host = "127.0.0.1";
    batch_req.port = srv.port();
    batch_req.user_prompt = "Batch test";
    batch_req.stream = false;
    batch_req.input_id = "batch_0";

    const auto batch_res = mm::probe_chat_completion(session, batch_req);
    MM_CHECK(batch_res.ok);
    MM_CHECK(batch_res.output_text == "batch reply");
    MM_CHECK(batch_res.timings.output_tokens == 2);

    // 3. Embeddings probe
    mm::EmbeddingProbeRequest emb_req;
    emb_req.host = "127.0.0.1";
    emb_req.port = srv.port();
    emb_req.input_text = "embed me";
    emb_req.input_id = "emb_0";

    const auto emb_res = mm::probe_embeddings(session, emb_req);
    MM_CHECK(emb_res.ok);
    MM_CHECK(emb_res.embedding_dimensions == 4);

    const auto data = session.finalize();
    const auto report = mm::analyze_session(data);
    MM_CHECK(report.e2e_latency_ms.count == 3);
    MM_CHECK(report.ttft_latency_ms.count == 2);
}

MM_TEST(external_runner_parses_rich_input_end_io_metrics) {
    mm::SessionConfig cfg;
    cfg.sampling_interval_ms = 20;
    cfg.attach_self = false;
    mm::LabSession session("rich_ndjson_io", cfg);
    session.start();

    mm::ExternalCommandSpec spec;
    spec.role = "driver";
    spec.argv = {
        "/bin/sh",
        "-c",
        "printf '{\"ev\":\"input.begin\",\"run\":0,\"input_id\":\"q1\",\"input_summary\":\"hi\"}\\n' > /proc/self/fd/$MM_EVENT_FD; "
        "sleep 0.03; "
        "printf '{\"ev\":\"token.first\"}\\n' > /proc/self/fd/$MM_EVENT_FD; "
        "sleep 0.02; "
        "printf '{\"ev\":\"input.end\",\"run\":0,\"input_id\":\"q1\",\"status\":\"ok\",\"output\":\"hello\",\"tokens_in\":20,\"tokens_out\":10,\"engine_prompt_ms\":20.0,\"engine_decode_ms\":15.0}\\n' > /proc/self/fd/$MM_EVENT_FD;",
    };

    const auto res = mm::run_external_command(session, spec);
    MM_CHECK(res.exit_code == 0);
    MM_CHECK(res.received_events == 3);

    const auto data = session.finalize();
    const auto report = mm::analyze_session(data);
    MM_CHECK(report.session.io_records.size() == 1);
    MM_CHECK(report.session.io_records[0].output_text == "hello");
    MM_CHECK(report.session.io_records[0].engine_timings.output_tokens == 10);
    MM_CHECK(report.ttft_latency_ms.count == 1);
    MM_CHECK(report.tpot_latency_ms.count == 1);
}
