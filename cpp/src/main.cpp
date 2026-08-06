#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <type_traits>

#include "core/scenario.h"
#include "query/benchmark.h"
#include "query_tx/benchmark.h"
#include "topic/benchmark.h"

namespace {

std::filesystem::path scenario_path(int argc, char* argv[]) {
    if (argc < 2) {
        throw std::runtime_error("usage: " + std::string(argv[0]) +
                                 " <scenario.json>");
    }
    if (argc > 2) {
        throw std::runtime_error("expected exactly one scenario file argument");
    }
    return argv[1];
}

sdk_compare::BenchmarkResult run_benchmark(
    const sdk_compare::Scenario& scenario) {
    return std::visit(
        [&scenario](const auto& workload) -> sdk_compare::BenchmarkResult {
            using Workload = std::decay_t<decltype(workload)>;
            if constexpr (std::is_same_v<Workload,
                                         sdk_compare::TopicWorkload>) {
                return sdk_compare::run_topic_benchmark(scenario, workload);
            } else if constexpr (std::is_same_v<Workload,
                                                sdk_compare::QueryWorkload>) {
                return sdk_compare::run_query_benchmark(scenario, workload);
            } else {
                return sdk_compare::run_query_tx_benchmark(scenario, workload);
            }
        },
        scenario.workload);
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const auto scenario =
            sdk_compare::load_scenario(scenario_path(argc, argv));
        const auto result = run_benchmark(scenario);
        std::cout << nlohmann::json(result).dump(2) << '\n';
        if (!std::cout) {
            throw std::runtime_error("failed to write result JSON");
        }
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
