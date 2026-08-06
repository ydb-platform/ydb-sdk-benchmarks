#pragma once

#include <ydb-cpp-sdk/client/types/status/status.h>

#include <string>

namespace sdk_compare {

std::string status_error(std::string operation, const NYdb::TStatus& status);

}  // namespace sdk_compare
