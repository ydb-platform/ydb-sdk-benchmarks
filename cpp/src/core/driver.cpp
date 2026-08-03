#include "driver.h"

#include <ydb-cpp-sdk/client/helpers/helpers.h>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

#include "scenario.h"

namespace sdk_compare {
namespace {

constexpr char connection_string_environment_variable[] =
    "YDB_CONNECTION_STRING";

NYdb::TDriverConfig driver_config_from_environment(const Execution& execution) {
    const auto* connection_string =
        std::getenv(connection_string_environment_variable);
    if (connection_string == nullptr || connection_string[0] == '\0') {
        throw std::runtime_error(
            std::string(connection_string_environment_variable) +
            " is not set");
    }

    auto config = NYdb::CreateFromEnvironment(connection_string);
    config.SetClientThreadsNum(execution.worker_threads);
    if (config.GetDatabase().empty()) {
        throw std::runtime_error(
            std::string(connection_string_environment_variable) +
            " does not contain a database path");
    }
    return config;
}

}  // namespace

BenchmarkDriver::BenchmarkDriver(const Execution& execution)
    : driver_(driver_config_from_environment(execution)) {}

BenchmarkDriver::~BenchmarkDriver() {
    try {
        driver_.Stop(true);
    } catch (const std::exception& error) {
        std::cerr << "warning: failed to stop YDB driver: " << error.what()
                  << '\n';
    }
}

NYdb::TDriver& BenchmarkDriver::driver() { return driver_; }

std::string resource_path(const NYdb::TDriver& driver, std::string_view name) {
    auto database = driver.GetConfig().GetDatabase();
    while (database.size() > 1 && database.back() == '/') {
        database.pop_back();
    }
    if (database == "/") {
        return database + std::string(name);
    }
    return database + '/' + std::string(name);
}

}  // namespace sdk_compare
