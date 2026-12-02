#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mm_session mm_session_t;

typedef struct mm_device_summary_c {
    uint32_t sockets;
    uint32_t physical_cores;
    uint32_t logical_threads;
    uint32_t smt_factor;
    uint64_t ram_total_bytes;
    uint64_t ram_available_bytes;
    uint32_t block_device_count;
    uint32_t gpu_count;
} mm_device_summary_c;

typedef struct mm_engine_timings_c {
    uint32_t prompt_tokens;
    uint32_t output_tokens;
    double prompt_ms;
    double decode_ms;
} mm_engine_timings_c;

typedef struct mm_io_record_c {
    const char* tool_name;
    int32_t run_idx;
    int is_warmup;
    const char* input_id;
    const char* input_summary;
    const char* output_text;
    int status_ok;
    double e2e_ms;
    double ttft_ms;
    double tpot_ms;
    int has_engine_timings;
    mm_engine_timings_c engine_timings;
} mm_io_record_c;

/// Analyzes the host device and populates a lightweight summary struct.
/// Returns 0 on success, non-zero on invalid arguments.
int mm_analyze_device_summary(const char* mount_path, mm_device_summary_c* out_summary);

/// Analyzes the host device and writes its JSON profile into out_buf (NUL-terminated).
/// Returns bytes written (excluding NUL), or negative value if buffer is too small or invalid.
int64_t mm_analyze_device_json(const char* mount_path, char* out_buf, size_t out_buf_size);

/// Creates a new profiling session. attach_self != 0 tracks the calling process automatically.
mm_session_t* mm_session_create(const char* experiment_id,
                                uint32_t sampling_interval_ms,
                                int attach_self);

/// Destroys a session handle created by mm_session_create().
void mm_session_destroy(mm_session_t* session);

/// Starts background telemetry sampling. Returns 0 on success.
int mm_session_start(mm_session_t* session);

/// Runs a quiet baseline calibration window for duration_ms milliseconds.
int mm_session_calibrate_baseline(mm_session_t* session, uint32_t duration_ms);

/// Attaches a target PID (and optionally its descendants) under a role label.
int mm_session_attach_pid(mm_session_t* session,
                          int32_t pid,
                          const char* role,
                          int include_children);

/// Detaches a previously attached PID.
int mm_session_detach_pid(mm_session_t* session, int32_t pid);

/// Emits a named event point (e.g., "phase.start", "phase.end", "model.load_start",
/// "model.load_end", "input.begin", "input.end", "token.first", "disk.checkpoint").
int mm_session_emit_event(mm_session_t* session,
                          const char* kind,
                          const char* phase,
                          const char* role,
                          const char* detail,
                          int32_t run_idx,
                          const char* input_id);

/// Records an input/output execution entry correlated with the session timeline.
int mm_session_record_io(mm_session_t* session, const mm_io_record_c* record);

/// Stops sampling, computes isolation summaries, and exports all report files to output_dir.
int mm_session_finalize_and_export(mm_session_t* session, const char* output_dir);

#ifdef __cplusplus
}  // extern "C"
#endif
