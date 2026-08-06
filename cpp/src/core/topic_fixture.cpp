#include "topic_fixture.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

#include "status.h"

namespace sdk_compare {

TopicFixture TopicFixture::recreate(
    NYdb::TDriver& driver,
    std::string path,
    const NYdb::NTopic::TCreateTopicSettings& settings) {
    return TopicFixture(driver, std::move(path), settings);
}

TopicFixture::TopicFixture(NYdb::TDriver& driver,
                           std::string path,
                           const NYdb::NTopic::TCreateTopicSettings& settings)
    : client_(driver)
    , path_(std::move(path)) {
    static_cast<void>(client_.DropTopic(path_).GetValueSync());

    const auto create_status =
        client_.CreateTopic(path_, settings).GetValueSync();
    if (!create_status.IsSuccess()) {
        throw std::runtime_error(
            status_error("create benchmark topic " + path_, create_status));
    }
    active_ = true;
}

NYdb::NTopic::TTopicClient& TopicFixture::client() { return client_; }

const std::string& TopicFixture::path() const { return path_; }

void TopicFixture::cleanup() noexcept {
    if (!active_) {
        return;
    }
    active_ = false;

    try {
        const auto status = client_.DropTopic(path_).GetValueSync();
        if (!status.IsSuccess()) {
            std::cerr << "warning: "
                      << status_error("clean up benchmark topic " + path_,
                                      status)
                      << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "warning: failed to clean up benchmark topic " << path_
                  << ": " << error.what() << '\n';
    }
}

}  // namespace sdk_compare
