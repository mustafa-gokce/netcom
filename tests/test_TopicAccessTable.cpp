#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/TopicAccessTable.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestTopicAccessTable
{
public:
    /*
     * Topic access table test fixture.
     */
    TestTopicAccessTable()
        : topicAccessTable()
    {}
    ~TestTopicAccessTable() = default;

    // delete copy and move operators
    TestTopicAccessTable(const TestTopicAccessTable &other) = delete;
    TestTopicAccessTable &operator=(const TestTopicAccessTable &other) = delete;
    TestTopicAccessTable(TestTopicAccessTable &&other) noexcept = delete;
    TestTopicAccessTable &operator=(TestTopicAccessTable &&other) noexcept = delete;

protected:
    TopicAccessTable::TopicAccessTable topicAccessTable; // table under test
};

TEST_CASE_METHOD(TestTopicAccessTable,
                 "A device publishes its own prefix and nothing else",
                 "[TopicAccessTable][testPublish]")
{
    // a device may publish the topics of its own prefix
    topicAccessTable.allowPublish("site1.dev0042", "site1.dev0042.");
    REQUIRE(topicAccessTable.getPublishAllowed("site1.dev0042", "site1.dev0042.temp"));
    REQUIRE(topicAccessTable.getPublishAllowed("site1.dev0042", "site1.dev0042.humidity"));

    // the topic of another device, of another site and a prefix of its own name are not its own
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("site1.dev0042", "site1.dev0043.temp"));
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("site1.dev0042", "site2.dev0042.temp"));
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("site1.dev0042", "site1.dev00421.temp"));
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("site1.dev0042", "site1."));

    // a publish right is no subscribe right
    REQUIRE_FALSE(topicAccessTable.getSubscribeAllowed("site1.dev0042", "site1.dev0042."));

    // a gateway publishes every prefix of its line, the same prefix twice is kept once
    topicAccessTable.allowPublish("gateway-1", "site1.");
    topicAccessTable.allowPublish("gateway-1", "site2.");
    topicAccessTable.allowPublish("gateway-1", "site2.");
    REQUIRE(topicAccessTable.getPublishAllowed("gateway-1", "site1.dev0001.temp"));
    REQUIRE(topicAccessTable.getPublishAllowed("gateway-1", "site2.dev0007.voltage"));
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("gateway-1", "site3.dev0001.temp"));
    REQUIRE(topicAccessTable.getUserCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestTopicAccessTable,
                 "A consumer subscribes inside its prefixes only",
                 "[TopicAccessTable][testSubscribe]")
{
    // a dashboard of one customer may subscribe to its site and to any narrower prefix
    topicAccessTable.allowSubscribe("dashboard-a", "site1.");
    REQUIRE(topicAccessTable.getSubscribeAllowed("dashboard-a", "site1."));
    REQUIRE(topicAccessTable.getSubscribeAllowed("dashboard-a", "site1.dev0042."));
    REQUIRE(topicAccessTable.getSubscribeAllowed("dashboard-a", "site1.dev0042.temp"));

    // a wider prefix, the empty one of every topic and the site of another customer are refused
    REQUIRE_FALSE(topicAccessTable.getSubscribeAllowed("dashboard-a", "site"));
    REQUIRE_FALSE(topicAccessTable.getSubscribeAllowed("dashboard-a", ""));
    REQUIRE_FALSE(topicAccessTable.getSubscribeAllowed("dashboard-a", "site2."));

    // a subscribe right is no publish right
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("dashboard-a", "site1.dev0042.temp"));

    // the empty allowed prefix lets an operator subscribe to every topic
    topicAccessTable.allowSubscribe("operator", "");
    REQUIRE(topicAccessTable.getSubscribeAllowed("operator", ""));
    REQUIRE(topicAccessTable.getSubscribeAllowed("operator", "site2."));
}

TEST_CASE_METHOD(TestTopicAccessTable,
                 "A user id without an entry and a removed user may do nothing",
                 "[TopicAccessTable][testUnknownAndRemoved]")
{
    // an empty table allows nothing, not even to the empty user id of an open connection
    REQUIRE(topicAccessTable.getUserCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("", "site1.dev0001.temp"));
    REQUIRE_FALSE(topicAccessTable.getSubscribeAllowed("", "site1."));
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("site1.dev0001", "site1.dev0001.temp"));

    // a device and a dashboard with rights
    topicAccessTable.allowPublish("site1.dev0001", "site1.dev0001.");
    topicAccessTable.allowSubscribe("dashboard-a", "site1.");
    REQUIRE(topicAccessTable.getUserCount() == static_cast<size_t>(2));

    // a removed device loses every right, the other user keeps its own
    topicAccessTable.removeUser("site1.dev0001");
    REQUIRE_FALSE(topicAccessTable.getPublishAllowed("site1.dev0001", "site1.dev0001.temp"));
    REQUIRE(topicAccessTable.getSubscribeAllowed("dashboard-a", "site1."));
    REQUIRE(topicAccessTable.getUserCount() == static_cast<size_t>(1));

    // removing an unknown user changes nothing
    topicAccessTable.removeUser("site9.dev0009");
    REQUIRE(topicAccessTable.getUserCount() == static_cast<size_t>(1));
}
