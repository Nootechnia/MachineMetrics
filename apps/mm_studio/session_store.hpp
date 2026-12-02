#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "studio_state.hpp"

namespace mm::studio {

/// Returns the default persistent sessions directory for MachineMetrics Studio.
/// Respects MM_STUDIO_SESSIONS_DIR, XDG_DATA_HOME, and HOME environment variables.
std::filesystem::path default_sessions_dir();

/// Lists all saved sessions under `root`, sorted newest-updated first.
std::vector<SessionMeta> list_sessions(const std::filesystem::path& root);

/// Creates a new session on disk, initializes `state` with clean defaults, and returns its ID.
/// Returns an empty string on error and populates `err`.
std::string create_session(const std::filesystem::path& root,
                           const std::string& name,
                           SharedStudioState& state,
                           std::string& err);

/// Persists the active session's metadata, configuration, inputs, code buffer,
/// chart visibility, and latest plot series to disk.
bool save_session(const std::filesystem::path& root,
                  SharedStudioState& state,
                  std::string& err);

/// Loads an existing session from disk into `state`.
bool load_session(const std::filesystem::path& root,
                  const std::string& session_id,
                  SharedStudioState& state,
                  std::string& err);

/// Creates a duplicate copy of an existing session and returns the new session ID.
std::string duplicate_session(const std::filesystem::path& root,
                              const std::string& src_session_id,
                              std::string& err);

/// Deletes a saved session directory from disk.
bool delete_session(const std::filesystem::path& root,
                    const std::string& session_id,
                    std::string& err);

/// Loads a script file from disk into `out_code` and detects its language by extension.
bool load_script_from_file(const std::string& path,
                           std::string& out_code,
                           CodeLanguage& detected_lang,
                           bool& lang_detected,
                           std::string& err);

}  // namespace mm::studio
