#include "payload.h"

#include <stdexcept>

#include "core/payload.h"
#include "core/scenario.h"

namespace sdk_compare {
namespace {

void write_row_id(std::string& payload, std::uint64_t row_id) {
    for (std::size_t index = 0; index < sizeof(row_id); ++index) {
        payload[topic_payload_header_size_bytes + index] =
            static_cast<char>((row_id >> (index * 8U)) & 0xFFU);
    }
}

}  // namespace

std::string make_query_tx_payload(std::size_t payload_size_bytes,
                                  std::uint64_t row_id,
                                  std::uint64_t sent_at_ns) {
    auto payload = allocate_payload(payload_size_bytes);
    write_timestamp(payload, sent_at_ns);
    write_row_id(payload, row_id);
    return payload;
}

std::uint64_t query_tx_row_id(std::string_view payload) {
    if (payload.size() < query_tx_payload_header_size_bytes) {
        throw std::runtime_error("QueryTx payload is shorter than its header");
    }
    std::uint64_t row_id = 0;
    for (std::size_t index = 0; index < sizeof(row_id); ++index) {
        const auto byte = static_cast<unsigned char>(
            payload[topic_payload_header_size_bytes + index]);
        row_id |= static_cast<std::uint64_t>(byte) << (index * 8U);
    }
    return row_id;
}

}  // namespace sdk_compare
