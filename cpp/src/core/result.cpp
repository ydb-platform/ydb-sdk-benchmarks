#include "result.h"

namespace sdk_compare {

void to_json(nlohmann::json& value, const TopicMetrics& metrics) {
    value = nlohmann::json{
        {"topic.write_ack", metrics.write_ack},
        {"topic.end_to_end", metrics.end_to_end},
        {"topic.commit_ack", metrics.commit_ack},
        {"write_messages_per_second", metrics.write_messages_per_second},
        {"write_bytes_per_second", metrics.write_bytes_per_second},
        {"read_messages_per_second", metrics.read_messages_per_second},
        {"read_bytes_per_second", metrics.read_bytes_per_second},
    };
}

void to_json(nlohmann::json& value, const QueryMetrics& metrics) {
    value = nlohmann::json{
        {"query.execute", metrics.execute},
        {"queries_per_second", metrics.queries_per_second},
        {"rows_per_second", metrics.rows_per_second},
        {"payload_bytes_per_second", metrics.payload_bytes_per_second},
    };
}

void to_json(nlohmann::json& value, const QueryTxMetrics& metrics) {
    value = nlohmann::json{
        {"query_tx.transaction", metrics.transaction},
        {"query_tx.end_to_end", metrics.end_to_end},
        {"transactions_per_second", metrics.transactions_per_second},
    };
}

void to_json(nlohmann::json& value, const BenchmarkMetrics& metrics) {
    std::visit([&value](const auto& selected) { value = selected; }, metrics);
}

void to_json(nlohmann::json& value, const BenchmarkResult& result) {
    value = nlohmann::json{
        {"scenario", result.scenario},
        {"implementation", result.implementation},
        {"metrics", result.metrics},
    };
}

Implementation cpp_implementation() {
    return {
        .language = "cpp",
#ifdef NDEBUG
        .build_profile = "release",
#else
        .build_profile = "debug",
#endif
    };
}

}  // namespace sdk_compare
