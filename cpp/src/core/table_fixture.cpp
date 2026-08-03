#include "table_fixture.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

#include "status.h"

namespace sdk_compare {
namespace {

NYdb::TStatus execute_ddl(NYdb::NQuery::TQueryClient& client,
                          const std::string& query) {
    return client.ExecuteQuery(query, NYdb::NQuery::TTxControl::NoTx())
        .GetValueSync();
}

}  // namespace

TableFixture TableFixture::recreate(NYdb::NQuery::TQueryClient& client,
                                    std::string path,
                                    std::string_view schema) {
    return TableFixture(client, std::move(path), schema);
}

TableFixture::TableFixture(NYdb::NQuery::TQueryClient& client,
                           std::string path,
                           std::string_view schema)
    : client_(client)
    , path_(std::move(path)) {
    const auto drop_status =
        execute_ddl(client_, "DROP TABLE IF EXISTS `" + path_ + "`");
    if (!drop_status.IsSuccess()) {
        throw std::runtime_error(
            status_error("remove stale benchmark table " + path_, drop_status));
    }

    const auto create_status = execute_ddl(
        client_, "CREATE TABLE `" + path_ + "` (" + std::string(schema) + ')');
    if (!create_status.IsSuccess()) {
        throw std::runtime_error(
            status_error("create benchmark table " + path_, create_status));
    }
    active_ = true;
}

void TableFixture::cleanup() noexcept {
    if (!active_) {
        return;
    }
    active_ = false;

    try {
        const auto status =
            execute_ddl(client_, "DROP TABLE IF EXISTS `" + path_ + "`");
        if (!status.IsSuccess()) {
            std::cerr << "warning: "
                      << status_error("clean up benchmark table " + path_,
                                      status)
                      << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "warning: failed to clean up benchmark table " << path_
                  << ": " << error.what() << '\n';
    }
}

}  // namespace sdk_compare
