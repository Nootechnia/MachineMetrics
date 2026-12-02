#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unistd.h>
#include <vector>

#include "machinemetrics/device/device_analyzer.hpp"
#include "machinemetrics/metrics/cpu.hpp"
#include "machinemetrics/metrics/disk.hpp"
#include "machinemetrics/metrics/gpu.hpp"
#include "machinemetrics/metrics/memory.hpp"
#include "machinemetrics/metrics/power.hpp"
#include "machinemetrics/metrics/snapshot.hpp"
#include "test_framework.hpp"

MM_TEST(cpu_system_and_process_functions_measure_cores_and_threads) {
    const auto dev = mm::analyze_device();
    const pid_t self = ::getpid();

    const auto sys0 = mm::metrics::sample_cpu_system(dev);
    const auto proc0 = mm::metrics::sample_cpu_process(self, true, true);
    MM_CHECK(sys0.logical_cpus.size() == dev.cpu.logical_threads);
    MM_CHECK(proc0.valid);
    MM_CHECK(proc0.thread_count >= 1);
    MM_CHECK(!proc0.threads.empty());

    // Brief CPU work to generate measurable ticks.
    volatile double acc = 0.0;
    for (int i = 1; i < 2'000'000; ++i) {
        acc += std::sin(static_cast<double>(i));
    }
    (void)acc;

    const auto sys1 = mm::metrics::sample_cpu_system(dev);
    const auto proc1 = mm::metrics::sample_cpu_process(self, true, false);

    const auto sys_d = mm::metrics::compute_cpu_system_delta(sys0, sys1, dev);
    const auto proc_d = mm::metrics::compute_cpu_process_delta(proc0, proc1, dev);

    MM_CHECK(sys_d.duration_s > 0.0);
    MM_CHECK(sys_d.threads.size() == dev.cpu.logical_threads);
    MM_CHECK(sys_d.cores.size() == dev.cpu.physical_cores);
    MM_CHECK(proc_d.cpu_pct_single_thread >= 0.0);
    MM_CHECK(proc_d.oversubscription_ratio > 0.0);
}

MM_TEST(memory_system_and_process_functions_separate_anon_and_file) {
    const auto dev = mm::analyze_device();
    const auto mem_sys = mm::metrics::sample_memory_system(dev);
    MM_CHECK(mem_sys.total_kb > 0);
    MM_CHECK(mem_sys.used_pct > 0.0 && mem_sys.used_pct <= 100.0);

    // Allocate and fault in 8 MiB of anonymous heap pages so Release optimization cannot elide it.
    std::vector<uint8_t> buf(8ULL * 1024ULL * 1024ULL);
    volatile uint8_t* ptr = buf.data();
    for (std::size_t i = 0; i < buf.size(); i += 4096) {
        ptr[i] = static_cast<uint8_t>(0x5A ^ (i & 0xFF));
    }
    const auto mem_proc = mm::metrics::sample_memory_process(::getpid(), dev, false);
    MM_CHECK(mem_proc.valid);
    MM_CHECK(mem_proc.rss_kb >= 8000);
    MM_CHECK(mem_proc.pss_kb > 0);
    MM_CHECK(mem_proc.ram_pct_of_device > 0.0);
    MM_CHECK(ptr[0] == 0x5A);
}

MM_TEST(disk_io_and_storage_footprint_functions_work) {
    const auto dev = mm::analyze_device();
    const auto dsys0 = mm::metrics::sample_disk_system(dev);
    const auto dproc0 = mm::metrics::sample_disk_process(::getpid(), false);

    const std::string tmp_file = "/tmp/mm_unit_test_disk_" + std::to_string(::getpid()) + ".bin";
    {
        std::ofstream out(tmp_file, std::ios::binary);
        std::vector<char> block(256 * 1024, 'M');
        out.write(block.data(), static_cast<std::streamsize>(block.size()));
        out.flush();
    }

    const auto fp = mm::metrics::measure_storage_footprint(tmp_file);
    MM_CHECK(fp.exists);
    MM_CHECK(fp.used_bytes == 256ULL * 1024ULL);
    MM_CHECK(fp.file_count == 1);
    MM_CHECK(fp.volume_total_bytes > 0);

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto dsys1 = mm::metrics::sample_disk_system(dev);
    const auto dproc1 = mm::metrics::sample_disk_process(::getpid(), false);
    const auto dsys_d = mm::metrics::compute_disk_system_delta(dsys0, dsys1);
    const auto dproc_d = mm::metrics::compute_disk_process_delta(dproc0, dproc1);

    MM_CHECK(dsys_d.duration_s > 0.0);
    if (dproc0.valid && dproc1.valid) {
        MM_CHECK(dproc_d.wchar_delta_bytes >= 256ULL * 1024ULL);
    }

    std::filesystem::remove(tmp_file);
}

MM_TEST(snapshot_and_gpu_power_degrade_cleanly) {
    const auto dev = mm::analyze_device();
    const auto gpu = mm::metrics::sample_gpu(dev);
    const auto pwr = mm::metrics::sample_power_thermal(dev);
    const auto snap = mm::metrics::capture_snapshot(dev, {{::getpid(), "self", false, false}});

    MM_CHECK(gpu.timestamp_ns > 0);
    MM_CHECK(pwr.timestamp_ns > 0);
    MM_CHECK(snap.processes.size() == 1);
    MM_CHECK(snap.processes[0].memory.valid);
}
