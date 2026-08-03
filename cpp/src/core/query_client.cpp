#include "query_client.h"

#include <cstdint>
#include <stdexcept>
#include <vector>

#include "status.h"

namespace sdk_compare {

NYdb::NQuery::TQueryClient make_warmed_query_client(NYdb::TDriver& driver,
                                                    std::size_t session_count) {
    const auto pool_size = static_cast<std::uint32_t>(session_count);
    auto pool_settings = NYdb::NQuery::TSessionPoolSettings();
    pool_settings.MaxActiveSessions(pool_size).MinPoolSize(pool_size);
    auto client_settings = NYdb::NQuery::TClientSettings();
    client_settings.SessionPoolSettings(pool_settings);
    auto client = NYdb::NQuery::TQueryClient(driver, client_settings);

    std::vector<NYdb::NQuery::TAsyncCreateSessionResult> pending;
    pending.reserve(session_count);
    for (std::size_t index = 0; index < session_count; ++index) {
        pending.push_back(client.GetSession());
    }

    std::vector<NYdb::NQuery::TSession> sessions;
    sessions.reserve(session_count);
    for (const auto& future : pending) {
        const auto& result = future.GetValueSync();
        if (!result.IsSuccess()) {
            throw std::runtime_error(
                status_error("warm Query session pool", result));
        }
        sessions.push_back(result.GetSession());
    }

    return client;
}

}  // namespace sdk_compare
