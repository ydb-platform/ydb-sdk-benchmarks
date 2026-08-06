#include "benchmark.h"

#include <library/cpp/threading/future/core/coroutine_traits.h>
#include <library/cpp/threading/future/wait/wait.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "core/driver.h"
#include "core/payload.h"
#include "core/query_client.h"
#include "core/schedule.h"
#include "worker.h"

namespace sdk_compare {
namespace {

NThreading::TFuture<QueryWorkerMeasurements> run_workers(
    NYdb::NQuery::TQueryClient query_client,
    const std::string& request_payload,
    const QueryWorkload& workload,
    BenchmarkSchedule schedule) {
    std::vector<NThreading::TFuture<QueryWorkerMeasurements>> results;
    results.reserve(workload.concurrent_requests);
    for (std::size_t index = 0; index < workload.concurrent_requests; ++index) {
        results.push_back(run_query_worker(
            query_client, request_payload, workload.row_count, schedule));
    }

    co_await NThreading::WaitAll(results);

    QueryWorkerMeasurements combined;
    for (const auto& result : results) {
        const auto& measurements = result.GetValue();
        combined.execute.merge(measurements.execute);
        combined.rows += measurements.rows;
        combined.payload_bytes += measurements.payload_bytes;
    }
    co_return std::move(combined);
}

QueryMetrics query_metrics(const QueryWorkerMeasurements& measurements,
                           const Scenario& scenario) {
    const auto measurement_seconds =
        static_cast<double>(scenario.execution.measurement_seconds);
    const auto execute = measurements.execute.summary();
    return QueryMetrics{
        .execute = execute,
        .queries_per_second =
            static_cast<double>(execute.count) / measurement_seconds,
        .rows_per_second =
            static_cast<double>(measurements.rows) / measurement_seconds,
        .payload_bytes_per_second =
            static_cast<double>(measurements.payload_bytes) /
            measurement_seconds,
    };
}

}  // namespace

BenchmarkResult run_query_benchmark(const Scenario& scenario,
                                    const QueryWorkload& workload) {
    BenchmarkDriver driver(scenario.execution);
    auto client =
        make_warmed_query_client(driver.driver(), workload.concurrent_requests);
    const auto request_payload = allocate_payload(workload.payload_size_bytes);
    const auto schedule = BenchmarkSchedule::start(scenario.execution);
    const auto result =
        run_workers(client, request_payload, workload, schedule);

    if (!result.Wait(remaining_timeout(schedule.completion_deadline()))) {
        throw std::runtime_error("Query workers drain timed out");
    }
    const auto& measurements = result.GetValue();
    return BenchmarkResult{
        .scenario = scenario,
        .implementation = cpp_implementation(),
        .metrics = query_metrics(measurements, scenario),
    };
}

}  // namespace sdk_compare
