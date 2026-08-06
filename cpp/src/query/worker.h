#pragma once

#include <library/cpp/threading/future/future.h>
#include <ydb-cpp-sdk/client/query/client.h>

#include <cstdint>
#include <string>

#include "core/metrics.h"
#include "core/schedule.h"

namespace sdk_compare {

struct QueryWorkerMeasurements {
    LatencyRecorder execute;
    std::uint64_t rows = 0;
    std::uint64_t payload_bytes = 0;
};

NThreading::TFuture<QueryWorkerMeasurements> run_query_worker(
    NYdb::NQuery::TQueryClient query_client,
    std::string request_payload,
    std::uint64_t row_count,
    BenchmarkSchedule schedule);

}  // namespace sdk_compare
