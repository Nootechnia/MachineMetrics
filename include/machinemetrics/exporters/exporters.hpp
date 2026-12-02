#pragma once

#include <string>

#include "machinemetrics/isolation/analyzer.hpp"

namespace mm::exporters {

/// Exports the entire AnalysisReport into a self-contained directory containing:
///   device_profile.json, events.jsonl, timeseries.csv, cpu_cores_timeseries.csv,
///   io_records.jsonl, isolation_report.json, tables.tex, and report.md.
bool export_all(const AnalysisReport& report, const std::string& output_dir);

bool export_device_profile_json(const DeviceProfile& profile, const std::string& file_path);
bool export_events_jsonl(const SessionData& session, const std::string& file_path);
bool export_timeseries_csv(const SessionData& session, const std::string& file_path);
bool export_core_timeseries_csv(const SessionData& session, const std::string& file_path);
bool export_io_records_jsonl(const SessionData& session, const std::string& file_path);
bool export_isolation_report_json(const AnalysisReport& report, const std::string& file_path);
bool export_latex_tables(const AnalysisReport& report, const std::string& file_path);
bool export_markdown_report(const AnalysisReport& report, const std::string& file_path);

}  // namespace mm::exporters
