#include "status.h"

#include <cstddef>
#include <string>

namespace sdk_compare {

std::string status_error(std::string operation, const NYdb::TStatus& status) {
    operation += " failed with YDB status ";
    operation += std::to_string(static_cast<std::size_t>(status.GetStatus()));

    const auto issues = status.GetIssues().ToString(true);
    if (!issues.empty()) {
        operation += ": ";
        operation.append(issues.data(), issues.size());
    }
    return operation;
}

}  // namespace sdk_compare
