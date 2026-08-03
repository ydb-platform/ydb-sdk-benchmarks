#include "worker.h"

#include <library/cpp/threading/future/core/coroutine_traits.h>
#include <ydb-cpp-sdk/client/params/params.h>
#include <ydb-cpp-sdk/client/topic/read_events.h>
#include <ydb-cpp-sdk/client/topic/write_events.h>
#include <ydb-cpp-sdk/client/topic/write_session.h>

#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#include "core/payload.h"
#include "core/status.h"
#include "payload.h"

namespace sdk_compare {
namespace {

using ReadEvent = NYdb::NTopic::TReadSessionEvent;
using WriteEvent = NYdb::NTopic::TWriteSessionEvent;

struct TransactionInput {
    std::string payload;
    std::uint64_t received_at_ns;
};

NYdb::NTopic::TReadSessionSettings reader_settings(
    const std::string& topic_path,
    const std::string& consumer_name,
    std::size_t worker_id) {
    auto topic = NYdb::NTopic::TTopicReadSettings().Path(topic_path);
    topic.AppendPartitionIds(static_cast<std::uint64_t>(worker_id));
    auto settings = NYdb::NTopic::TReadSessionSettings();
    settings.ConsumerName(consumer_name)
        .AppendTopics(std::move(topic))
        .Decompress(true);
    return settings;
}

NYdb::NTopic::TWriteSessionSettings writer_settings(
    const std::string& topic_path, std::size_t worker_id) {
    auto settings = NYdb::NTopic::TWriteSessionSettings();
    settings.Path(topic_path)
        .ProducerId("sdk-compare-query-tx-partition-" +
                    std::to_string(worker_id))
        .PartitionId(static_cast<std::uint32_t>(worker_id))
        .DirectWriteToPartition(false)
        .Codec(NYdb::NTopic::ECodec::RAW);
    return settings;
}

NYdb::NTopic::TContinuationToken wait_for_initial_writer_token(
    NYdb::NTopic::IWriteSession& writer, std::size_t worker_id) {
    auto event = writer.GetEvent(true);
    auto* ready =
        event ? std::get_if<WriteEvent::TReadyToAcceptEvent>(&*event) : nullptr;
    if (!ready) {
        throw std::runtime_error("QueryTx writer " + std::to_string(worker_id) +
                                 " did not become ready");
    }
    return std::move(ready->ContinuationToken);
}

NThreading::TFuture<TransactionInput> read_transaction_input(
    NYdb::NTopic::IReadSession& reader,
    NYdb::NQuery::TTransaction& transaction,
    BenchmarkSchedule schedule,
    std::size_t payload_size_bytes) {
    for (;;) {
        co_await reader.WaitEvent();
        auto settings = NYdb::NTopic::TReadSessionGetEventSettings();
        settings.Block(false)
            .MaxEventsCount(1)
            .MaxByteSize(payload_size_bytes)
            .Tx(transaction);
        auto events = reader.GetEvents(settings);
        const auto received_at_ns = schedule.now_ns();

        for (auto& event : events) {
            if (auto* data =
                    std::get_if<ReadEvent::TDataReceivedEvent>(&event)) {
                const auto& message = data->GetMessages().front();
                co_return TransactionInput{
                    .payload = std::string(message.GetData()),
                    .received_at_ns = received_at_ns,
                };
            }
            if (auto* start =
                    std::get_if<ReadEvent::TStartPartitionSessionEvent>(
                        &event)) {
                start->Confirm();
                continue;
            }
            if (auto* stop = std::get_if<ReadEvent::TStopPartitionSessionEvent>(
                    &event)) {
                stop->Confirm();
                continue;
            }
            if (auto* end =
                    std::get_if<ReadEvent::TEndPartitionSessionEvent>(&event)) {
                end->Confirm();
                continue;
            }
            if (std::holds_alternative<ReadEvent::TPartitionSessionStatusEvent>(
                    event) ||
                std::holds_alternative<ReadEvent::TPartitionSessionClosedEvent>(
                    event)) {
                continue;
            }

            const auto& closed =
                std::get<NYdb::NTopic::TSessionClosedEvent>(event);
            throw std::runtime_error("QueryTx reader closed: " +
                                     closed.DebugString());
        }
    }
}

NThreading::TFuture<void> write_transaction_message(
    NYdb::NTopic::IWriteSession& writer,
    std::optional<NYdb::NTopic::TContinuationToken>& token,
    NYdb::NQuery::TTransaction& transaction,
    const std::string& payload) {
    if (!token) {
        throw std::logic_error("QueryTx writer has no continuation token");
    }
    writer.Write(
        std::move(*token), NYdb::NTopic::TWriteMessage(payload), &transaction);
    token.reset();

    bool acknowledged = false;
    while (!acknowledged || !token) {
        co_await writer.WaitEvent();
        for (auto& event : writer.GetEvents(false)) {
            if (auto* ready =
                    std::get_if<WriteEvent::TReadyToAcceptEvent>(&event)) {
                token = std::move(ready->ContinuationToken);
                continue;
            }
            if (auto* acknowledgements =
                    std::get_if<WriteEvent::TAcksEvent>(&event)) {
                for (const auto& acknowledgement : acknowledgements->Acks) {
                    if (acknowledgement.State !=
                        WriteEvent::TWriteAck::EES_WRITTEN_IN_TX) {
                        throw std::runtime_error(
                            "QueryTx Topic write was not accepted in the "
                            "transaction");
                    }
                    acknowledged = true;
                }
                continue;
            }
            const auto& closed =
                std::get<NYdb::NTopic::TSessionClosedEvent>(event);
            throw std::runtime_error("QueryTx writer closed: " +
                                     closed.DebugString());
        }
    }
    co_return;
}

NYdb::TParams replace_parameters(std::uint64_t previous_id,
                                 std::uint64_t next_id,
                                 const std::string& payload) {
    return NYdb::TParamsBuilder()
        .AddParam("$previous_id")
        .Uint64(previous_id)
        .Build()
        .AddParam("$next_id")
        .Uint64(next_id)
        .Build()
        .AddParam("$payload")
        .String(payload)
        .Build()
        .Build();
}

}  // namespace

QueryTxWorker::QueryTxWorker(NYdb::NQuery::TQueryClient& query_client,
                             NYdb::NTopic::TTopicClient& topic_client,
                             std::string table_path,
                             std::string topic_path,
                             const std::string& consumer_name,
                             std::size_t worker_id,
                             std::size_t payload_size_bytes)
    : query_client_(query_client)
    , topic_client_(topic_client)
    , reader_settings_(reader_settings(topic_path, consumer_name, worker_id))
    , reader_(topic_client_.CreateReadSession(reader_settings_))
    , writer_(topic_client.CreateWriteSession(
          writer_settings(topic_path, worker_id)))
    , table_path_(std::move(table_path))
    , payload_size_bytes_(payload_size_bytes) {
    if (!reader_) {
        throw std::runtime_error("failed to create QueryTx reader " +
                                 std::to_string(worker_id));
    }
    if (!writer_) {
        throw std::runtime_error("failed to create QueryTx writer " +
                                 std::to_string(worker_id));
    }
    writer_token_ = wait_for_initial_writer_token(*writer_, worker_id);
}

QueryTxWorker::~QueryTxWorker() { shutdown(); }

void QueryTxWorker::reset_reader() {
    static_cast<void>(reader_->Close(TDuration::Zero()));
    reader_ = topic_client_.CreateReadSession(reader_settings_);
    if (!reader_) {
        throw std::runtime_error("failed to recreate QueryTx reader");
    }
}

NThreading::TFuture<QueryTxWorkerMeasurements> QueryTxWorker::start(
    BenchmarkSchedule schedule) {
    if (started_) {
        throw std::logic_error("QueryTx worker was already started");
    }
    started_ = true;
    result_ = run(schedule);
    return result_;
}

NThreading::TFuture<QueryTxWorkerMeasurements> QueryTxWorker::run(
    BenchmarkSchedule schedule) {
    const auto replace = "DELETE FROM `" + table_path_ +
                         "` WHERE id = $previous_id;\n\n"
                         "UPSERT INTO `" +
                         table_path_ +
                         "` (id, payload) "
                         "VALUES ($next_id, $payload);";
    const auto measurement_start_ns =
        schedule.ns_at(schedule.measurement_start());
    QueryTxWorkerMeasurements measurements;

    for (;;) {
        const auto started_at = BenchmarkSchedule::Clock::now();
        if (started_at >= schedule.measurement_end()) {
            break;
        }

        TransactionInput input;
        const auto transaction_status = co_await query_client_.RetryQuery(
            [&](NYdb::NQuery::TSession session) -> NYdb::TAsyncStatus {
                const auto begin_result = co_await session.BeginTransaction(
                    NYdb::NQuery::TTxSettings::SerializableRW());
                if (!begin_result.IsSuccess()) {
                    co_return begin_result;
                }
                auto transaction = begin_result.GetTransaction();
                auto attempt_input = co_await read_transaction_input(
                    *reader_, transaction, schedule, payload_size_bytes_);
                const auto previous_id = query_tx_row_id(attempt_input.payload);
                const auto next_id = previous_id + 1;
                const auto successor = make_query_tx_payload(
                    payload_size_bytes_, next_id, schedule.now_ns());

                const auto query_result = co_await session.ExecuteQuery(
                    replace,
                    NYdb::NQuery::TTxControl::Tx(transaction),
                    replace_parameters(previous_id, next_id, successor));
                if (!query_result.IsSuccess()) {
                    reset_reader();
                    co_return query_result;
                }

                co_await write_transaction_message(
                    *writer_, writer_token_, transaction, successor);
                const auto commit_result = co_await transaction.Commit();
                if (commit_result.IsSuccess()) {
                    input = std::move(attempt_input);
                } else {
                    reset_reader();
                }
                co_return commit_result;
            });
        if (!transaction_status.IsSuccess()) {
            throw std::runtime_error(
                status_error("run QueryTx transaction", transaction_status));
        }

        if (schedule.is_measurement_instant(started_at)) {
            measurements.transaction.record(BenchmarkSchedule::Clock::now() -
                                            started_at);
        }
        const auto input_sent_at_ns = read_timestamp(input.payload);
        if (input_sent_at_ns >= measurement_start_ns) {
            if (input_sent_at_ns > input.received_at_ns) {
                throw std::runtime_error(
                    "QueryTx payload timestamp is ahead of the benchmark "
                    "clock");
            }
            measurements.end_to_end.record(std::chrono::nanoseconds(
                input.received_at_ns - input_sent_at_ns));
        }
    }

    if (!reader_->Close(remaining_timeout(schedule.completion_deadline()))) {
        throw std::runtime_error("close QueryTx reader");
    }
    if (!writer_->Close(remaining_timeout(schedule.completion_deadline()))) {
        throw std::runtime_error("close QueryTx writer");
    }
    stopped_ = true;
    co_return std::move(measurements);
}

void QueryTxWorker::shutdown() noexcept {
    if (stopped_) {
        return;
    }
    stopped_ = true;
    try {
        static_cast<void>(reader_->Close(TDuration::Zero()));
    } catch (...) {
    }
    try {
        static_cast<void>(writer_->Close(TDuration::Zero()));
    } catch (...) {
    }
    if (started_ && result_.Initialized()) {
        result_.Wait();
    }
}

}  // namespace sdk_compare
