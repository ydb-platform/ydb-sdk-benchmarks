#pragma once

#include <ydb-cpp-sdk/client/query/client.h>

#include <string>
#include <string_view>

namespace sdk_compare {

class TableFixture {
public:
    static TableFixture recreate(NYdb::NQuery::TQueryClient& client,
                                 std::string path,
                                 std::string_view schema);

    TableFixture(const TableFixture&) = delete;
    TableFixture& operator=(const TableFixture&) = delete;
    TableFixture(TableFixture&&) = default;
    TableFixture& operator=(TableFixture&&) = delete;

    void cleanup() noexcept;

private:
    TableFixture(NYdb::NQuery::TQueryClient& client,
                 std::string path,
                 std::string_view schema);

    NYdb::NQuery::TQueryClient& client_;
    std::string path_;
    bool active_ = false;
};

}  // namespace sdk_compare
