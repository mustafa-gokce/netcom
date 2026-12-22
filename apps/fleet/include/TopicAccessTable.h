#ifndef NETCOM_TOPIC_ACCESS_TABLE_H
#define NETCOM_TOPIC_ACCESS_TABLE_H

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace netcom::TopicAccessTable {

class TopicAccessTable final
{
public:
    /*
     * Topic prefixes that every ZAP user id may publish to and subscribe to, the table of the ACLs of the proxy.
     * A user id without an entry may do nothing, so a revoked device loses its rights with the next table.
     * A subscription is allowed only when its whole prefix lies inside an allowed prefix.
     * So the empty subscription, which means every topic, needs the empty allowed prefix.
     * The table is built by FleetSecurity from the allow-list and handed to the proxy as a whole.
     */
    TopicAccessTable();
    ~TopicAccessTable() = default;

    // default copy constructor and copy assignment operator
    TopicAccessTable(const TopicAccessTable &) = default;
    TopicAccessTable &operator=(const TopicAccessTable &) = default;

    // default move constructor and move assignment operator
    TopicAccessTable(TopicAccessTable &&) = default;
    TopicAccessTable &operator=(TopicAccessTable &&) = default;

public:
    /*
     * Allow a user id to publish topics that start with a prefix.
     */
    void allowPublish(const std::string &userId, const std::string &prefix);

    /*
     * Allow a user id to subscribe to prefixes that start with a prefix.
     */
    void allowSubscribe(const std::string &userId, const std::string &prefix);

    /*
     * Forget every right of a user id.
     */
    void removeUser(const std::string &userId);

    /*
     * Get whether a user id may publish a topic.
     */
    [[nodiscard]] bool getPublishAllowed(const std::string &userId, std::string_view topic) const;

    /*
     * Get whether a user id may subscribe to a prefix.
     */
    [[nodiscard]] bool getSubscribeAllowed(const std::string &userId, std::string_view prefix) const;

    /*
     * Get the number of user ids with at least one right.
     */
    [[nodiscard]] size_t getUserCount() const;

private:
    std::map<std::string, std::vector<std::string>> publishPrefixes; // publish prefixes by user id
    std::map<std::string, std::vector<std::string>> subscribePrefixes; // subscribe prefixes by user id
};

} // namespace netcom::TopicAccessTable

#endif // NETCOM_TOPIC_ACCESS_TABLE_H
