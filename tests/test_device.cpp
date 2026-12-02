#include "machinemetrics/device/device_analyzer.hpp"
#include "test_framework.hpp"

MM_TEST(device_analyzer_populates_hardware_and_topology) {
    const auto dev = mm::analyze_device("/");
    MM_CHECK(!dev.os_name.empty());
    MM_CHECK(!dev.architecture.empty());
    MM_CHECK(dev.cpu.logical_threads >= 1);
    MM_CHECK(dev.cpu.physical_cores >= 1);
    MM_CHECK(dev.cpu.logical_threads >= dev.cpu.physical_cores);
    MM_CHECK(dev.cpu.core_to_threads.size() == dev.cpu.physical_cores);
    MM_CHECK(dev.cpu.thread_to_core.size() == dev.cpu.logical_threads);
    MM_CHECK(dev.memory.total_bytes > 0);
    MM_CHECK(dev.root_filesystem.total_bytes > 0);

    const std::string json = mm::to_json(dev);
    MM_CHECK(json.find("\"physical_cores\"") != std::string::npos);
    MM_CHECK(json.find("\"logical_threads\"") != std::string::npos);

    const std::string text = mm::format_device_profile(dev);
    MM_CHECK(text.find("MachineMetrics Device Profile") != std::string::npos);
}
