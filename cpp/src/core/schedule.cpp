#include "schedule.h"

namespace sdk_compare {

BenchmarkSchedule BenchmarkSchedule::start(const Execution& execution) {
    const auto origin = Clock::now();
    const auto measurement_start =
        origin + std::chrono::seconds(execution.warmup_seconds);
    const auto measurement_end =
        measurement_start + std::chrono::seconds(execution.measurement_seconds);
    const auto completion_deadline =
        measurement_end + std::chrono::seconds(execution.drain_timeout_seconds);
    return {origin, measurement_start, measurement_end, completion_deadline};
}

BenchmarkSchedule::BenchmarkSchedule(TimePoint origin,
                                     TimePoint measurement_start,
                                     TimePoint measurement_end,
                                     TimePoint completion_deadline)
    : origin_(origin)
    , measurement_start_(measurement_start)
    , measurement_end_(measurement_end)
    , completion_deadline_(completion_deadline) {}

bool BenchmarkSchedule::is_measurement_instant(TimePoint instant) const {
    return instant >= measurement_start_ && instant < measurement_end_;
}

std::uint64_t BenchmarkSchedule::ns_at(TimePoint instant) const {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(instant - origin_)
            .count());
}

std::uint64_t BenchmarkSchedule::now_ns() const { return ns_at(Clock::now()); }

BenchmarkSchedule::TimePoint BenchmarkSchedule::measurement_start() const {
    return measurement_start_;
}

BenchmarkSchedule::TimePoint BenchmarkSchedule::measurement_end() const {
    return measurement_end_;
}

BenchmarkSchedule::TimePoint BenchmarkSchedule::completion_deadline() const {
    return completion_deadline_;
}

TDuration remaining_timeout(BenchmarkSchedule::TimePoint deadline) {
    const auto now = BenchmarkSchedule::Clock::now();
    if (now >= deadline) {
        return TDuration::Zero();
    }
    const auto micros =
        std::chrono::duration_cast<std::chrono::microseconds>(deadline - now)
            .count();
    return TDuration::MicroSeconds(static_cast<std::uint64_t>(micros));
}

}  // namespace sdk_compare
