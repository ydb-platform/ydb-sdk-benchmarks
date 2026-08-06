#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sdk_compare {

std::string make_query_tx_payload(std::size_t payload_size_bytes,
                                  std::uint64_t row_id,
                                  std::uint64_t sent_at_ns);
std::uint64_t query_tx_row_id(std::string_view payload);

}  // namespace sdk_compare
