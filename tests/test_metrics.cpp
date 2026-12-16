#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <sys/mman.h>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <sys/wait.h>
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

MM_TEST(disjoint_process_tree_prevents_parent_child_double_counting) {
    const auto dev = mm::analyze_device();
    const pid_t parent_pid = ::getpid();

    const pid_t child_pid = ::fork();
    MM_CHECK(child_pid >= 0);
    if (child_pid == 0) {
        // Child allocates and faults 12 MiB of distinct anonymous memory, then sleeps briefly.
        std::vector<uint8_t> child_buf(12ULL * 1024ULL * 1024ULL, 0xA5);
        volatile uint8_t* p = child_buf.data();
        for (std::size_t i = 0; i < child_buf.size(); i += 4096) {
            p[i] = static_cast<uint8_t>(i & 0xFF);
        }
        ::sleep(10);
        ::_exit(0);
    }

    // Wait briefly so the child faults its pages before sampling.
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // 1. Direct tree pruning check
    const auto full_tree = mm::metrics::collect_process_tree(parent_pid);
    MM_CHECK(std::find(full_tree.begin(), full_tree.end(), child_pid) != full_tree.end());

    const auto pruned_tree = mm::metrics::collect_process_tree(parent_pid, {parent_pid, child_pid});
    MM_CHECK(std::find(pruned_tree.begin(), pruned_tree.end(), parent_pid) != pruned_tree.end());
    MM_CHECK(std::find(pruned_tree.begin(), pruned_tree.end(), child_pid) == pruned_tree.end());

    // 2. capture_snapshot with both parent (include_children=true) and child (include_children=true)
    const auto snap_combined = mm::metrics::capture_snapshot(
        dev, {{parent_pid, "parent", true, false}});
    const auto snap_split = mm::metrics::capture_snapshot(
        dev, {{parent_pid, "parent", true, false}, {child_pid, "child", true, false}});
    // Simulate child detached while still exiting: extra_excluded_pids keeps parent from re-absorbing it.
    const auto snap_detached = mm::metrics::capture_snapshot(
        dev, {{parent_pid, "parent", true, false}}, {child_pid});

    ::kill(child_pid, SIGKILL);
    int status = 0;
    ::waitpid(child_pid, &status, 0);

    MM_CHECK(snap_combined.processes.size() == 1);
    MM_CHECK(snap_split.processes.size() == 2);
    MM_CHECK(snap_detached.processes.size() == 1);
    MM_CHECK(snap_detached.processes[0].memory.process_count ==
             snap_split.processes[0].memory.process_count);

    // Total process count across disjoint targets must match the single combined tree count.
    const uint32_t split_proc_count =
        snap_split.processes[0].memory.process_count + snap_split.processes[1].memory.process_count;
    MM_CHECK(split_proc_count == snap_combined.processes[0].memory.process_count);

    // Child's 12 MiB must NOT be counted inside parent once child is tracked explicitly.
    const uint64_t combined_pss = snap_combined.processes[0].memory.pss_kb;
    const uint64_t split_sum_pss =
        snap_split.processes[0].memory.pss_kb + snap_split.processes[1].memory.pss_kb;
    MM_CHECK(snap_split.processes[1].memory.pss_kb >= 10000);
    MM_CHECK(snap_split.processes[0].memory.pss_kb + 8000 < combined_pss);
    // Combined PSS and disjoint sum PSS must agree within small live-allocation tolerance (< 10%).
    const double diff_ratio =
        std::fabs(static_cast<double>(split_sum_pss) - static_cast<double>(combined_pss)) /
        static_cast<double>(std::max<uint64_t>(1, combined_pss));
    MM_CHECK(diff_ratio < 0.10);
}

MM_TEST(memory_system_reports_shmem_and_major_fault_counter) {
    const auto dev = mm::analyze_device();
    const std::string shm_path = "/dev/shm/mm_unit_shm_" + std::to_string(::getpid());
    const auto before = mm::metrics::sample_memory_system(dev);
    {
        std::ofstream out(shm_path, std::ios::binary);
        std::vector<char> block(8ULL * 1024ULL * 1024ULL, 'S');
        out.write(block.data(), static_cast<std::streamsize>(block.size()));
    }
    const auto after = mm::metrics::sample_memory_system(dev);
    std::filesystem::remove(shm_path);

    // tmpfs pages are counted as Shmem: invisible in per-process PSS but they consume RAM.
    MM_CHECK(after.shmem_kb >= before.shmem_kb + 6000);
    MM_CHECK(after.major_faults >= before.major_faults);
    MM_CHECK(after.major_faults > 0);
}

MM_TEST(memory_process_delta_counts_major_faults_of_evicted_mapped_pages) {
    const auto dev = mm::analyze_device();
    // Disk-backed file (the working directory), not tmpfs: its page cache can be dropped.
    const std::string path = "mm_unit_majflt_" + std::to_string(::getpid()) + ".bin";
    constexpr std::size_t kSize = 4ULL * 1024ULL * 1024ULL;
    {
        std::ofstream out(path, std::ios::binary);
        std::vector<char> block(kSize, 'F');
        out.write(block.data(), static_cast<std::streamsize>(block.size()));
    }
    const int fd = ::open(path.c_str(), O_RDONLY);
    MM_CHECK(fd >= 0);
    ::fdatasync(fd);
    ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);

    const auto m0 = mm::metrics::sample_memory_process(::getpid(), dev, false);
    void* map = ::mmap(nullptr, kSize, PROT_READ, MAP_PRIVATE, fd, 0);
    MM_CHECK(map != MAP_FAILED);
    volatile const char* p = static_cast<const char*>(map);
    uint64_t sum = 0;
    for (std::size_t i = 0; i < kSize; i += 4096) sum += static_cast<uint64_t>(p[i]);
    const auto m1 = mm::metrics::sample_memory_process(::getpid(), dev, false);
    ::munmap(map, kSize);
    ::close(fd);
    std::filesystem::remove(path);

    MM_CHECK(sum > 0);
    const auto d = mm::metrics::compute_memory_process_delta(m0, m1);
    MM_CHECK(d.major_faults >= 1);
    MM_CHECK(d.minor_faults + d.major_faults >= 1);
}

MM_TEST(cpu_oversubscription_counts_runnable_threads_not_sleeping_ones) {
    const auto dev = mm::analyze_device();
    std::atomic<bool> stop{false};
    std::vector<std::thread> busy;
    for (int i = 0; i < 2; ++i) {
        busy.emplace_back([&stop]() {
            volatile double acc = 0.0;
            while (!stop.load(std::memory_order_relaxed)) acc = acc + 1.0;
            (void)acc;
        });
    }
    std::vector<std::thread> sleeping;
    for (int i = 0; i < 6; ++i) {
        sleeping.emplace_back([&stop]() {
            while (!stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const auto s0 = mm::metrics::sample_cpu_process(::getpid(), false, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const auto s1 = mm::metrics::sample_cpu_process(::getpid(), false, false);
    stop = true;
    for (auto& t : busy) t.join();
    for (auto& t : sleeping) t.join();

    MM_CHECK(s1.thread_count >= 9);
    MM_CHECK(s1.running_threads >= 2);
    MM_CHECK(s1.running_threads < s1.thread_count);
    const auto d = mm::metrics::compute_cpu_process_delta(s0, s1, dev);
    MM_CHECK(d.running_threads == s1.running_threads);
    MM_CHECK(std::fabs(d.oversubscription_ratio -
                       static_cast<double>(s1.running_threads) /
                           static_cast<double>(dev.cpu.physical_cores)) < 1e-9);
}
