#include "worker.h"

#include <library/cpp/threading/future/core/coroutine_traits.h>
#include <ydb-cpp-sdk/client/params/params.h>
#include <ydb-cpp-sdk/client/query/query.h>
#include <ydb-cpp-sdk/client/result/result.h>
#include <ydb-cpp-sdk/client/value/value.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#include "core/status.h"

namespace sdk_compare {
namespace {

const std::string generated_row_query = R"(DECLARE $row_count AS Uint64;
DECLARE $payload AS String;

$rows = SELECT ListFromRange(0ul, $row_count) AS row_ids;

SELECT
    row_id,
    $payload AS payload,
    CAST(row_id AS Double) AS value
FROM $rows
FLATTEN LIST BY row_ids AS row_id;
)";

struct QueryExecution {
    std::uint64_t rows = 0;
    std::uint64_t payload_bytes = 0;
};

void decode_result_set(const NYdb::TResultSet& result_set,
                       QueryExecution& execution) {
    auto parser = NYdb::TResultSetParser(result_set);
    while (parser.TryNextRow()) {
        static_cast<void>(parser.ColumnParser("row_id").GetUint64());
        const auto row_payload_bytes =
            parser.ColumnParser("payload").GetString().size();
        static_cast<void>(parser.ColumnParser("value").GetDouble());

        ++execution.rows;
        execution.payload_bytes +=
            static_cast<std::uint64_t>(row_payload_bytes);
    }
}

NYdb::TParams query_parameters(std::uint64_t row_count,
                               const std::string& request_payload) {
    return NYdb::TParamsBuilder()
        .AddParam("$row_count")
        .Uint64(row_count)
        .Build()
        .AddParam("$payload")
        .String(request_payload)
        .Build()
        .Build();
}

struct QueryAttemptState {
    const std::string& request_payload;
    std::uint64_t row_count;
    QueryExecution execution;
    const char* failed_operation = "execute generated-row Query";
};

NYdb::TAsyncStatus execute_query_attempt(NYdb::NQuery::TSession session,
                                         QueryAttemptState* state) {
    const auto parameters =
        query_parameters(state->row_count, state->request_payload);
    auto iterator = co_await session.StreamExecuteQuery(
        generated_row_query, NYdb::NQuery::TTxControl::NoTx(), parameters);
    if (!iterator.IsSuccess()) {
        state->failed_operation = "execute generated-row Query";
        co_return static_cast<const NYdb::TStatus&>(iterator);
    }

    QueryExecution execution;
    for (;;) {
        auto part = co_await iterator.ReadNext();
        if (!part.IsSuccess()) {
            if (part.EOS()) {
                break;
            }
            state->failed_operation = "consume Query result stream";
            co_return static_cast<const NYdb::TStatus&>(part);
        }
        if (part.HasResultSet()) {
            decode_result_set(part.GetResultSet(), execution);
        }
    }
    state->execution = execution;
    co_return static_cast<const NYdb::TStatus&>(iterator);
}

NThreading::TFuture<QueryExecution> execute_query(
    NYdb::NQuery::TQueryClient& query_client,
    const std::string& request_payload,
    std::uint64_t row_count) {
    QueryAttemptState state{
        .request_payload = request_payload,
        .row_count = row_count,
        .execution = {},
    };
    const auto session_result = co_await query_client.GetSession();
    if (!session_result.IsSuccess()) {
        throw std::runtime_error(
            status_error("acquire Query session", session_result));
    }
    const auto status =
        co_await execute_query_attempt(session_result.GetSession(), &state);
    if (!status.IsSuccess()) {
        throw std::runtime_error(status_error(state.failed_operation, status));
    }
    co_return state.execution;
}

}  // namespace

NThreading::TFuture<QueryWorkerMeasurements> run_query_worker(
    NYdb::NQuery::TQueryClient query_client,
    std::string request_payload,
    std::uint64_t row_count,
    BenchmarkSchedule schedule) {
    QueryWorkerMeasurements measurements;

    // Keep one continuous query loop across warm-up and measurement.
    for (;;) {
        const auto started_at = BenchmarkSchedule::Clock::now();
        if (started_at >= schedule.measurement_end()) {
            break;
        }

        const auto execution =
            co_await execute_query(query_client, request_payload, row_count);
        if (schedule.is_measurement_instant(started_at)) {
            measurements.execute.record(BenchmarkSchedule::Clock::now() -
                                        started_at);
            measurements.rows += execution.rows;
            measurements.payload_bytes += execution.payload_bytes;
        }
    }

    co_return std::move(measurements);
}

}  // namespace sdk_compare
