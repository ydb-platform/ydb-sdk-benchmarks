#pragma once

#include <library/cpp/threading/future/future.h>
#include <ydb-cpp-sdk/client/query/client.h>
#include <ydb-cpp-sdk/client/topic/client.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/metrics.h"
#include "core/schedule.h"

namespace sdk_compare {

struct QueryTxWorkerMeasurements {
    LatencyRecorder transaction;
    LatencyRecorder end_to_end;
};

class QueryTxWorker {
public:
    QueryTxWorker(NYdb::NQuery::TQueryClient& query_client,
                  NYdb::NTopic::TTopicClient& topic_client,
                  std::string table_path,
                  std::string topic_path,
                  const std::string& consumer_name,
                  std::size_t worker_id,
                  std::size_t payload_size_bytes);
    ~QueryTxWorker();

    NThreading::TFuture<QueryTxWorkerMeasurements> start(
        BenchmarkSchedule schedule);
    void shutdown() noexcept;

private:
    NThreading::TFuture<QueryTxWorkerMeasurements> run(
        BenchmarkSchedule schedule);
    void reset_reader();

    NYdb::NQuery::TQueryClient& query_client_;
    NYdb::NTopic::TTopicClient& topic_client_;
    NYdb::NTopic::TReadSessionSettings reader_settings_;
    std::shared_ptr<NYdb::NTopic::IReadSession> reader_;
    std::shared_ptr<NYdb::NTopic::IWriteSession> writer_;
    std::optional<NYdb::NTopic::TContinuationToken> writer_token_;
    std::string table_path_;
    std::size_t payload_size_bytes_;
    NThreading::TFuture<QueryTxWorkerMeasurements> result_;
    bool started_ = false;
    bool stopped_ = false;
};

}  // namespace sdk_compare
