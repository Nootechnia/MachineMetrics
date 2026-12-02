#include <vector>

#include "machinemetrics/core/clock.hpp"
#include "machinemetrics/core/ring_buffer.hpp"
#include "machinemetrics/isolation/analyzer.hpp"
#include "test_framework.hpp"

MM_TEST(clock_monotonic_is_non_decreasing) {
    const uint64_t t1 = mm::monotonic_now_ns();
    const uint64_t t2 = mm::monotonic_now_ns();
    MM_CHECK(t1 > 0);
    MM_CHECK(t2 >= t1);
    MM_CHECK(!mm::utc_now_iso8601().empty());
}

MM_TEST(spsc_ring_buffer_fifo_and_overflow) {
    mm::SpscRingBuffer<int> rb(4);  // capacity = 3 usable slots
    MM_CHECK(rb.empty());
    MM_CHECK(rb.try_push(10));
    MM_CHECK(rb.try_push(20));
    MM_CHECK(rb.try_push(30));
    MM_CHECK(!rb.try_push(40));
    MM_CHECK(rb.dropped_count() == 1);

    auto a = rb.try_pop();
    MM_CHECK(a.has_value() && *a == 10);
    MM_CHECK(rb.try_push(40));

    std::vector<int> drained;
    const auto n = rb.drain_into(drained);
    MM_CHECK(n == 3);
    MM_CHECK(drained[0] == 20 && drained[1] == 30 && drained[2] == 40);
    MM_CHECK(rb.empty());
}

MM_TEST(distribution_stats_percentiles_and_ci) {
    const auto stats = mm::compute_distribution({10.0, 20.0, 30.0, 40.0, 50.0});
    MM_CHECK(stats.count == 5);
    MM_CHECK(std::abs(stats.mean - 30.0) < 1e-6);
    MM_CHECK(std::abs(stats.p50 - 30.0) < 1e-6);
    MM_CHECK(stats.min == 10.0);
    MM_CHECK(stats.max == 50.0);
    MM_CHECK(stats.stddev > 15.0 && stats.stddev < 16.0);
    MM_CHECK(stats.ci95_low < stats.mean && stats.ci95_high > stats.mean);
}
