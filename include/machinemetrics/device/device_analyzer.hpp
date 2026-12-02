#pragma once

#include <string>

#include "machinemetrics/device/device_profile.hpp"

namespace mm {

/// Inspects the host Linux device (CPU topology, caches, cpufreq, RAM, disks, GPUs,
/// power/thermal sensors, and kernel telemetry permissions) to calibrate metrics.
DeviceProfile analyze_device(const std::string& target_mount_path = "/");

/// Serializes a DeviceProfile to formatted JSON.
std::string to_json(const DeviceProfile& profile);

/// Produces a concise human-readable report of the device hardware and sensors.
std::string format_device_profile(const DeviceProfile& profile);

}  // namespace mm
