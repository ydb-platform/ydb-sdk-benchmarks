#pragma once

#include <ydb-cpp-sdk/client/query/client.h>

#include <cstddef>

namespace sdk_compare {

NYdb::NQuery::TQueryClient make_warmed_query_client(NYdb::TDriver& driver,
                                                    std::size_t session_count);

}  // namespace sdk_compare
