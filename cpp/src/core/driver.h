#pragma once

#include <ydb-cpp-sdk/client/driver/driver.h>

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

}  // namespace sdk_compare
