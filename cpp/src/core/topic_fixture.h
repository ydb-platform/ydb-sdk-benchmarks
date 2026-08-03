#pragma once

#include <ydb-cpp-sdk/client/topic/client.h>

#include <string>

namespace sdk_compare {

class TopicFixture {
public:
    static TopicFixture recreate(
        NYdb::TDriver& driver,
        std::string path,
        const NYdb::NTopic::TCreateTopicSettings& settings);

    TopicFixture(const TopicFixture&) = delete;
    TopicFixture& operator=(const TopicFixture&) = delete;
    TopicFixture(TopicFixture&&) = delete;
    TopicFixture& operator=(TopicFixture&&) = delete;

    NYdb::NTopic::TTopicClient& client();
    const std::string& path() const;
    void cleanup() noexcept;

private:
    TopicFixture(NYdb::TDriver& driver,
                 std::string path,
                 const NYdb::NTopic::TCreateTopicSettings& settings);

    NYdb::NTopic::TTopicClient client_;
    std::string path_;
    bool active_ = false;
};

}  // namespace sdk_compare
