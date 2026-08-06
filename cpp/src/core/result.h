#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <variant>

#include "metrics.h"
#include "scenario.h"

namespace sdk_compare {

struct Implementation {
    std::string language;
    std::string build_profile;

    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Implementation, language, build_profile)
};

struct TopicMetrics {
    LatencyMetric write_ack;
    LatencyMetric end_to_end;
    LatencyMetric commit_ack;
    double write_messages_per_second;
    double write_bytes_per_second;
    double read_messages_per_second;
    double read_bytes_per_second;
};

void to_json(nlohmann::json& value, const TopicMetrics& metrics);

struct QueryMetrics {
    LatencyMetric execute;
    double queries_per_second;
    double rows_per_second;
    double payload_bytes_per_second;
};

void to_json(nlohmann::json& value, const QueryMetrics& metrics);

struct QueryTxMetrics {
    LatencyMetric transaction;
    LatencyMetric end_to_end;
    double transactions_per_second;
};

void to_json(nlohmann::json& value, const QueryTxMetrics& metrics);

using BenchmarkMetrics =
    std::variant<TopicMetrics, QueryMetrics, QueryTxMetrics>;

void to_json(nlohmann::json& value, const BenchmarkMetrics& metrics);

struct BenchmarkResult {
    Scenario scenario;
    Implementation implementation;
    BenchmarkMetrics metrics;
};

void to_json(nlohmann::json& value, const BenchmarkResult& result);

Implementation cpp_implementation();

}  // namespace sdk_compare
