#pragma once

#include <cstdint>
#include <string>

#include "machinemetrics/core/session.hpp"

namespace mm {

struct ChatProbeRequest {
    std::string host = "127.0.0.1";
    uint16_t port = 8080;
    std::string path = "/v1/chat/completions";
    std::string model = "local";
    std::string system_prompt;
    std::string user_prompt;
    uint32_t max_tokens = 128;
    double temperature = 0.1;
    bool stream = true;
    /// Optional GBNF grammar string passed in the request JSON when non-empty.
    std::string grammar;
    uint32_t timeout_ms = 60'000;
    int32_t run_idx = 0;
    bool is_warmup = false;
    std::string input_id = "prompt_0";
    std::string role = "inference_server";
};

struct EmbeddingProbeRequest {
    std::string host = "127.0.0.1";
    uint16_t port = 8080;
    std::string path = "/v1/embeddings";
    std::string model = "local";
    std::string input_text;
    uint32_t timeout_ms = 30'000;
    int32_t run_idx = 0;
    bool is_warmup = false;
    std::string input_id = "embed_0";
    std::string role = "embedding_server";
};

struct HttpProbeResult {
    bool ok = false;
    int http_status = 0;
    std::string error_message;
    std::string output_text;
    uint32_t embedding_dimensions = 0;
    double e2e_ms = 0.0;
    double ttft_ms = 0.0;
    double tpot_ms = 0.0;
    double engine_overhead_ms = 0.0;
    EngineTimings timings;
};

/// Polls an HTTP endpoint until it responds with 2xx or timeout_ms elapses.
bool wait_http_ready(const std::string& host,
                     uint16_t port,
                     const std::string& path = "/v1/models",
                     uint32_t timeout_ms = 30'000,
                     uint32_t poll_ms = 100);

/// Sends an OpenAI-compatible chat completion request (streaming SSE or batch),
/// emitting synchronized prefill/decode/first-token events and recording I/O + timings.
HttpProbeResult probe_chat_completion(LabSession& session, const ChatProbeRequest& req);

/// Sends an OpenAI-compatible embeddings request, emitting synchronized embed phase events.
HttpProbeResult probe_embeddings(LabSession& session, const EmbeddingProbeRequest& req);

}  // namespace mm
