#include "benchmark.h"

#include <library/cpp/threading/future/core/coroutine_traits.h>
#include <library/cpp/threading/future/wait/wait.h>
#include <ydb-cpp-sdk/client/params/params.h>
#include <ydb-cpp-sdk/client/query/client.h>
#include <ydb-cpp-sdk/client/topic/client.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/driver.h"
#include "core/payload.h"
#include "core/schedule.h"
#include "core/status.h"
#include "payload.h"
#include "worker.h"

namespace sdk_compare {
namespace {

std::string resource_path(const NYdb::TDriver& driver,
                          const std::string& name) {
    auto database = driver.GetConfig().GetDatabase();
    while (database.size() > 1 && database.back() == '/') {
        database.pop_back();
    }
    return database + '/' + name;
}

NYdb::NQuery::TQueryClient make_query_client(NYdb::TDriver& driver,
                                             const QueryTxWorkload& workload) {
    const auto session_count =
        static_cast<std::uint32_t>(workload.concurrent_transactions);
    auto pool_settings = NYdb::NQuery::TSessionPoolSettings();
    pool_settings.MaxActiveSessions(session_count).MinPoolSize(session_count);
    auto client_settings = NYdb::NQuery::TClientSettings();
    client_settings.SessionPoolSettings(pool_settings);
    return NYdb::NQuery::TQueryClient(driver, client_settings);
}

void execute_query(NYdb::NQuery::TQueryClient& client,
                   const std::string& operation,
                   const std::string& query) {
    const auto result =
        client.ExecuteQuery(query, NYdb::NQuery::TTxControl::NoTx())
            .GetValueSync();
    if (!result.IsSuccess()) {
        throw std::runtime_error(status_error(operation, result));
    }
}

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

void create_table(NYdb::NQuery::TQueryClient& client,
                  const std::string& table_path) {
    execute_query(client,
                  "create QueryTx table " + table_path,
                  "CREATE TABLE `" + table_path +
                      "` ("
                      "id Uint64 NOT NULL, "
                      "payload String NOT NULL, "
                      "PRIMARY KEY (id))");
}

void create_topic(NYdb::NTopic::TTopicClient& client,
                  const std::string& topic_path,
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
    const auto status = client.CreateTopic(topic_path, settings).GetValueSync();
    if (!status.IsSuccess()) {
        throw std::runtime_error(
            status_error("create QueryTx topic " + topic_path, status));
    }
}

NYdb::NTopic::TWriteSessionSettings initial_writer_settings(
    const std::string& topic_path, std::size_t worker_id) {
    auto settings = NYdb::NTopic::TWriteSessionSettings();
    settings.Path(topic_path)
        .ProducerId("sdk-compare-query-tx-init-" + std::to_string(worker_id))
        .PartitionId(static_cast<std::uint32_t>(worker_id))
        .DirectWriteToPartition(false)
        .Codec(NYdb::NTopic::ECodec::RAW)
        .RetryPolicy(NYdb::NTopic::IRetryPolicy::GetNoRetryPolicy());
    return settings;
}

void initialize_chains(NYdb::NQuery::TQueryClient& query_client,
                       NYdb::NTopic::TTopicClient& topic_client,
                       const std::string& table_path,
                       const std::string& topic_path,
                       const QueryTxWorkload& workload) {
    const auto upsert =
        "UPSERT INTO `" + table_path + "` (id, payload) VALUES ($id, $payload)";
    for (std::size_t worker_id = 0;
         worker_id < workload.concurrent_transactions;
         ++worker_id) {
        const auto row_id = static_cast<std::uint64_t>(worker_id);
        auto payload = allocate_payload(workload.payload_size_bytes);
        write_query_tx_header(payload, row_id, 0);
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
                             const std::string& table_path,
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
                                            table_path,
                                            topic_path,
                                            workload.consumer_name,
                                            worker_id,
                                            workload.concurrent_transactions,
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

void drop_topic(NYdb::NTopic::TTopicClient& client,
                const std::string& topic_path) {
    const auto status = client.DropTopic(topic_path).GetValueSync();
    if (!status.IsSuccess()) {
        throw std::runtime_error(
            status_error("drop QueryTx topic " + topic_path, status));
    }
}

void drop_table(NYdb::NQuery::TQueryClient& client,
                const std::string& table_path) {
    execute_query(client,
                  "drop QueryTx table " + table_path,
                  "DROP TABLE `" + table_path + "`");
}

template <typename Operation>
void preserve_error(std::exception_ptr& primary_error, Operation operation) {
    try {
        operation();
    } catch (...) {
        if (!primary_error) {
            primary_error = std::current_exception();
        }
    }
}

}  // namespace

BenchmarkResult run_query_tx_benchmark(const Scenario& scenario,
                                       const QueryTxWorkload& workload) {
    BenchmarkDriver driver(scenario.execution);
    auto query_client = make_query_client(driver.driver(), workload);
    auto topic_client = NYdb::NTopic::TTopicClient(driver.driver());
    const auto table_path = resource_path(driver.driver(), workload.table_name);
    const auto topic_path = resource_path(driver.driver(), workload.topic_name);

    create_table(query_client, table_path);
    std::optional<BenchmarkResult> result;
    std::exception_ptr primary_error;
    try {
        create_topic(topic_client, topic_path, workload);
        initialize_chains(
            query_client, topic_client, table_path, topic_path, workload);
        result = run_workload(query_client,
                              topic_client,
                              table_path,
                              topic_path,
                              scenario,
                              workload);
    } catch (...) {
        primary_error = std::current_exception();
    }

    preserve_error(primary_error,
                   [&] { drop_topic(topic_client, topic_path); });
    preserve_error(primary_error,
                   [&] { drop_table(query_client, table_path); });
    if (primary_error) {
        std::rethrow_exception(primary_error);
    }
    return std::move(result).value();
}

}  // namespace sdk_compare
