#pragma once

#include <ydb-cpp-sdk/client/driver/driver.h>

#include <string>
#include <string_view>

namespace sdk_compare {

struct Execution;

class BenchmarkDriver {
public:
    explicit BenchmarkDriver(const Execution& execution);
    ~BenchmarkDriver();

    BenchmarkDriver(const BenchmarkDriver&) = delete;
    BenchmarkDriver& operator=(const BenchmarkDriver&) = delete;
    BenchmarkDriver(BenchmarkDriver&&) = delete;
    BenchmarkDriver& operator=(BenchmarkDriver&&) = delete;

    NYdb::TDriver& driver();

private:
    NYdb::TDriver driver_;
};

std::string resource_path(const NYdb::TDriver& driver, std::string_view name);

}  // namespace sdk_compare
