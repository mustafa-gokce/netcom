#include "../include/TopicAccessTable.h"

#include <algorithm>
#include <set>

#include "../include/FleetDefinitions.h"

namespace netcom::TopicAccessTable {

namespace {

/*
 * Add a prefix to the prefixes of a user id once.
 */
void addPrefix(std::map<std::string, std::vector<std::string>> &prefixesByUser,
               const std::string &userId,
               const std::string &prefix)
{
    // a prefix that the user id has already changes nothing
    std::vector<std::string> &prefixes = prefixesByUser[userId];
    if (std::find(prefixes.cbegin(), prefixes.cend(), prefix) != prefixes.cend()) {
        return;
    }

    // keep the prefix
    prefixes.push_back(prefix);
}

/*
 * Get whether a topic or a prefix lies inside one of the prefixes of a user id.
 */
bool getAllowed(const std::map<std::string, std::vector<std::string>> &prefixesByUser,
                const std::string &userId,
                const std::string_view topicOrPrefix)
{
    // user id must have prefixes
    const std::map<std::string, std::vector<std::string>>::const_iterator prefixes
        = prefixesByUser.find(userId);
    if (prefixes == prefixesByUser.cend()) {
        return false;
    }

    // topic or prefix must start with one of them
    return FleetDefinitions::getPrefixAllowed(topicOrPrefix, prefixes->second);
}

} // namespace

TopicAccessTable::TopicAccessTable()
    : publishPrefixes()
    , subscribePrefixes()
{}

void TopicAccessTable::allowPublish(const std::string &userId, const std::string &prefix)
{
    // add the publish prefix
    addPrefix(this->publishPrefixes, userId, prefix);
}

void TopicAccessTable::allowSubscribe(const std::string &userId, const std::string &prefix)
{
    // add the subscribe prefix
    addPrefix(this->subscribePrefixes, userId, prefix);
}

void TopicAccessTable::removeUser(const std::string &userId)
{
    // forget both kinds of rights
    this->publishPrefixes.erase(userId);
    this->subscribePrefixes.erase(userId);
}

bool TopicAccessTable::getPublishAllowed(const std::string &userId,
                                         const std::string_view topic) const
{
    // check the publish prefixes
    return getAllowed(this->publishPrefixes, userId, topic);
}

bool TopicAccessTable::getSubscribeAllowed(const std::string &userId,
                                           const std::string_view prefix) const
{
    // check the subscribe prefixes
    return getAllowed(this->subscribePrefixes, userId, prefix);
}

size_t TopicAccessTable::getUserCount() const
{
    // count every user id of both tables once
    std::set<std::string> userIds;
    std::for_each(this->publishPrefixes.cbegin(),
                  this->publishPrefixes.cend(),
                  [&userIds](const std::pair<const std::string, std::vector<std::string>> &entry) {
                      // keep the user id
                      userIds.insert(entry.first);
                  });
    std::for_each(this->subscribePrefixes.cbegin(),
                  this->subscribePrefixes.cend(),
                  [&userIds](const std::pair<const std::string, std::vector<std::string>> &entry) {
                      // keep the user id
                      userIds.insert(entry.first);
                  });
    return userIds.size();
}

} // namespace netcom::TopicAccessTable
