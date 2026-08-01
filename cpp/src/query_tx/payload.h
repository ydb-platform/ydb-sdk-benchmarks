#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sdk_compare {

void write_query_tx_header(std::string& payload,
                           std::uint64_t row_id,
                           std::uint64_t sent_at_ns);
std::uint64_t query_tx_row_id(std::string_view payload);

}  // namespace sdk_compare
