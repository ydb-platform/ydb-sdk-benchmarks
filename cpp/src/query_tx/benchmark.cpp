#include "benchmark.h"

#include <library/cpp/threading/future/core/coroutine_traits.h>
#include <library/cpp/threading/future/wait/wait.h>
#include <ydb-cpp-sdk/client/params/params.h>
#include <ydb-cpp-sdk/client/query/client.h>
#include <ydb-cpp-sdk/client/topic/client.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/driver.h"
#include "core/query_client.h"
#include "core/schedule.h"
#include "core/status.h"
#include "core/table_fixture.h"
#include "core/topic_fixture.h"
#include "payload.h"
#include "worker.h"

namespace sdk_compare {
namespace {

constexpr std::string_view table_schema =
    "id Uint64 NOT NULL, "
    "payload String NOT NULL, "
    "PRIMARY KEY (id)";

void execute_query(NYdb::NQuery::TQueryClient& client,
                   const std::string& operation,
                   const std::string& query,
                   const NYdb::TParams& parameters) {
    auto tx_control = NYdb::NQuery::TTxControl::BeginTx(
        NYdb::NQuery::TTxSettings::SerializableRW());
    tx_control.CommitTx();
    const auto result =
        client.ExecuteQuery(query, tx_control, parameters).GetValueSync();
    if (!result.IsSuccess()) {
        throw std::runtime_error(status_error(operation, result));
    }
}

NYdb::NTopic::TCreateTopicSettings topic_settings(
    const QueryTxWorkload& workload) {
    const auto partition_count =
        static_cast<std::uint64_t>(workload.concurrent_transactions);
    auto settings = NYdb::NTopic::TCreateTopicSettings();
    settings.PartitioningSettings(partition_count, partition_count)
        .SetSupportedCodecs({NYdb::NTopic::ECodec::RAW})
        .BeginAddConsumer()
        .ConsumerName(workload.consumer_name)
        .Important(true)
        .EndAddConsumer();
    return settings;
}

NYdb::NTopic::TWriteSessionSettings initial_writer_settings(
    const std::string& topic_path, std::size_t worker_id) {
    auto settings = NYdb::NTopic::TWriteSessionSettings();
    settings.Path(topic_path)
        .ProducerId("sdk-compare-query-tx-init-" + std::to_string(worker_id))
        .PartitionId(static_cast<std::uint32_t>(worker_id))
        .DirectWriteToPartition(false)
        .Codec(NYdb::NTopic::ECodec::RAW);
    return settings;
}

void initialize_chains(NYdb::NQuery::TQueryClient& query_client,
                       NYdb::NTopic::TTopicClient& topic_client,
                       const std::vector<std::string>& table_paths,
                       const std::string& topic_path,
                       const QueryTxWorkload& workload) {
    for (std::size_t worker_id = 0; worker_id < table_paths.size();
         ++worker_id) {
        const auto row_id = std::uint64_t{0};
        const auto upsert = "UPSERT INTO `" + table_paths[worker_id] +
                            "` (id, payload) VALUES ($id, $payload)";
        const auto payload =
            make_query_tx_payload(workload.payload_size_bytes, row_id, 0);
        const auto parameters = NYdb::TParamsBuilder()
                                    .AddParam("$id")
                                    .Uint64(row_id)
                                    .Build()
                                    .AddParam("$payload")
                                    .String(payload)
                                    .Build()
                                    .Build();
        execute_query(
            query_client, "initialize QueryTx table chain", upsert, parameters);

        auto writer = topic_client.CreateSimpleBlockingWriteSession(
            initial_writer_settings(topic_path, worker_id));
        if (!writer) {
            throw std::runtime_error("create QueryTx initialization writer");
        }
        if (!writer->Write(NYdb::NTopic::TWriteMessage(payload))) {
            throw std::runtime_error("submit QueryTx initialization message");
        }
        if (!writer->Close()) {
            throw std::runtime_error("close QueryTx initialization writer");
        }
    }
}

NThreading::TFuture<QueryTxWorkerMeasurements> collect_worker_measurements(
    std::vector<NThreading::TFuture<QueryTxWorkerMeasurements>> results) {
    co_await NThreading::WaitAll(results);
    QueryTxWorkerMeasurements combined;
    for (const auto& result : results) {
        const auto& measurements = result.GetValue();
        combined.transaction.merge(measurements.transaction);
        combined.end_to_end.merge(measurements.end_to_end);
    }
    co_return std::move(combined);
}

BenchmarkResult run_workload(NYdb::NQuery::TQueryClient& query_client,
                             NYdb::NTopic::TTopicClient& topic_client,
                             const std::vector<std::string>& table_paths,
                             const std::string& topic_path,
                             const Scenario& scenario,
                             const QueryTxWorkload& workload) {
    std::vector<std::unique_ptr<QueryTxWorker>> workers;
    workers.reserve(workload.concurrent_transactions);
    for (std::size_t worker_id = 0;
         worker_id < workload.concurrent_transactions;
         ++worker_id) {
        workers.push_back(
            std::make_unique<QueryTxWorker>(query_client,
                                            topic_client,
                                            table_paths[worker_id],
                                            topic_path,
                                            workload.consumer_name,
                                            worker_id,
                                            workload.payload_size_bytes));
    }

    const auto schedule = BenchmarkSchedule::start(scenario.execution);
    std::vector<NThreading::TFuture<QueryTxWorkerMeasurements>> results;
    results.reserve(workers.size());
    for (auto& worker : workers) {
        results.push_back(worker->start(schedule));
    }
    const auto combined = collect_worker_measurements(std::move(results));
    if (!combined.Wait(remaining_timeout(schedule.completion_deadline()))) {
        throw std::runtime_error("QueryTx workers drain timed out");
    }
    const auto& measurements = combined.GetValue();
    const auto transaction = measurements.transaction.summary();
    const auto measurement_seconds =
        static_cast<double>(scenario.execution.measurement_seconds);
    return BenchmarkResult{
        .scenario = scenario,
        .implementation = cpp_implementation(),
        .metrics =
            QueryTxMetrics{
                .transaction = transaction,
                .end_to_end = measurements.end_to_end.summary(),
                .transactions_per_second =
                    static_cast<double>(transaction.count) /
                    measurement_seconds,
            },
    };
}

}  // namespace

BenchmarkResult run_query_tx_benchmark(const Scenario& scenario,
                                       const QueryTxWorkload& workload) {
    BenchmarkDriver driver(scenario.execution);
    auto query_client = make_warmed_query_client(
        driver.driver(), workload.concurrent_transactions);
    std::vector<std::string> table_paths;
    table_paths.reserve(workload.concurrent_transactions);
    for (std::size_t worker_id = 0;
         worker_id < workload.concurrent_transactions;
         ++worker_id) {
        table_paths.push_back(resource_path(
            driver.driver(),
            workload.table_name + '-' + std::to_string(worker_id)));
    }
    const auto topic_path = resource_path(driver.driver(), workload.topic_name);

    std::vector<TableFixture> tables;
    tables.reserve(table_paths.size());
    for (const auto& table_path : table_paths) {
        tables.push_back(
            TableFixture::recreate(query_client, table_path, table_schema));
    }
    auto topic = TopicFixture::recreate(
        driver.driver(), topic_path, topic_settings(workload));

    initialize_chains(
        query_client, topic.client(), table_paths, topic.path(), workload);
    auto result = run_workload(query_client,
                               topic.client(),
                               table_paths,
                               topic.path(),
                               scenario,
                               workload);

    topic.cleanup();
    for (auto& table : tables) {
        table.cleanup();
    }
    return result;
}

}  // namespace sdk_compare
