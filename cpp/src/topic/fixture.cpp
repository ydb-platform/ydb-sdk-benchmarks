#include "fixture.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/status.h"

namespace sdk_compare {
namespace {

std::string build_topic_path(const NYdb::TDriver& driver,
                             const TopicWorkload& workload) {
    auto database = driver.GetConfig().GetDatabase();
    while (database.size() > 1 && database.back() == '/') {
        database.pop_back();
    }
    return database + '/' + workload.topic_name;
}

NYdb::NTopic::TCreateTopicSettings topic_settings(
    const TopicWorkload& workload) {
    const auto partition_count =
        static_cast<std::uint64_t>(workload.partition_count);
    auto settings = NYdb::NTopic::TCreateTopicSettings();
    settings.PartitioningSettings(partition_count, partition_count)
        .SetSupportedCodecs({NYdb::NTopic::ECodec::RAW})
        .PartitionWriteSpeedBytesPerSecond(static_cast<std::uint64_t>(
            workload.partition_write_speed_bytes_per_second));
    settings.BeginAddConsumer()
        .ConsumerName(workload.consumer_name)
        .Important(true)
        .EndAddConsumer();
    return settings;
}

}  // namespace

TopicFixture::TopicFixture(const Execution& execution,
                           const TopicWorkload& workload)
    : driver_(execution)
    , topic_client_(driver_.driver())
    , topic_path_(build_topic_path(driver_.driver(), workload)) {
    const auto status =
        topic_client_.CreateTopic(topic_path_, topic_settings(workload))
            .GetValueSync();
    if (!status.IsSuccess()) {
        throw std::runtime_error(
            status_error("create topic " + topic_path_, status));
    }
    topic_created_ = true;
}

TopicFixture::~TopicFixture() {
    if (topic_created_) {
        try {
            const auto status =
                topic_client_.DropTopic(topic_path_).GetValueSync();
            if (!status.IsSuccess()) {
                std::cerr << "warning: "
                          << status_error("drop benchmark topic " + topic_path_,
                                          status)
                          << '\n';
            }
        } catch (const std::exception& error) {
            std::cerr << "warning: failed to drop benchmark topic "
                      << topic_path_ << ": " << error.what() << '\n';
        }
    }
}

NYdb::NTopic::TTopicClient& TopicFixture::topic_client() {
    return topic_client_;
}

const std::string& TopicFixture::topic_path() const { return topic_path_; }

}  // namespace sdk_compare
