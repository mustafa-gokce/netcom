#ifndef NETCOM_FLEET_SECURITY_H
#define NETCOM_FLEET_SECURITY_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../../../security/include/AccessPolicy.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/FleetDefinitions.h"
#include "../include/TopicAccessTable.h"

namespace netcom::FleetSecurity {

/*
 * Line of the allow-list: a device, a gateway or a consumer with its public key and its prefixes.
 */
struct AllowListEntry
{
    std::string kind; // device, gateway or consumer
    std::string name; // device name or key name, the ZAP User-Id
    FleetDefinitions::ConsumerClassType consumerClassType
        = FleetDefinitions::ConsumerClassType::UNKNOWN; // class of a consumer
    std::string publicKey;                              // Z85 public key
    std::vector<std::string>
        prefixes;          // publish prefixes of a gateway, subscribe prefixes of a consumer
    size_t lineNumber = 0; // line in the allow-list file
};

/*
 * Get the ZAP domain of the socket that a consumer class connects to.
 */
[[nodiscard]] std::string_view getZapDomain(FleetDefinitions::ConsumerClassType consumerClassType);

/*
 * Get the allow-list line of an entry.
 */
[[nodiscard]] std::string getAllowListLine(const AllowListEntry &allowListEntry);

/*
 * Get the one-time enrolment record of a device without the secret key, which only the key file holds.
 * The record holds the device name, its public key, the public key and endpoint of the proxy and the time.
 */
[[nodiscard]] std::string getEnrolmentRecordText(const std::string &deviceName,
                                                 const std::string &publicKey,
                                                 const std::string &proxyPublicKey,
                                                 const std::string &proxyEndpoint,
                                                 std::chrono::milliseconds wallTime);

/*
 * Enrol a device: create its key pair in the key store under its key name and append its line to the allow-list.
 * A device that is enrolled already keeps its old line, so both keys work during the overlap of a rotation.
 * Get false with a reason for a name that is not a device name or a file that cannot be written.
 */
[[nodiscard]] bool enrolDevice(const KeyStore::KeyStore &keyStore,
                               const std::string &allowListPath,
                               const std::string &deviceName,
                               std::string &publicKey,
                               std::string &errorText);

/*
 * Revoke a device: remove its lines from the allow-list through a temporary file and std::rename.
 * With a public key only the line of that key goes, which ends the overlap of a rotation.
 * Get the number of removed lines, or false with a reason for a file that cannot be read or written.
 */
[[nodiscard]] bool revokeDevice(const std::string &allowListPath,
                                const std::string &deviceName,
                                const std::string &publicKey,
                                size_t &removedCount,
                                std::string &errorText);

/*
 * Set the CURVE client options of a consumer of the proxy: its key pair and the public key of the proxy from a directory.
 * The ZAP domain is the one of the socket that the class of the consumer connects to.
 * Get false with a reason when a key can not be read.
 */
[[nodiscard]] bool setConsumerSecurity(const std::string &keyDirectory,
                                       const std::string &keyName,
                                       FleetDefinitions::ConsumerClassType consumerClassType,
                                       SocketOptions::SocketOptions &socketOptions,
                                       std::string &errorText);

class FleetSecurity final
{
public:
    /*
     * The security configuration of the fleet from its allow-list file, one key per line, # starts a comment.
     * A device line reads device site1.dev0042 KEY.
     * A gateway line reads gateway gateway-1 KEY site1. site2.
     * A consumer line reads consumer dashboard-a dashboard KEY site1. site2.
     * It builds the ZAP access policy with one domain per socket that a class connects to.
     * The key name of a line is the User-Id of its connections.
     * It also builds the topic access table of the proxy.
     * A device publishes its own prefix only, a gateway the prefixes of its line.
     * A consumer subscribes to the prefixes of its line only, except an alerter, whose prefixes are not enforced.
     * The file is read again when its text changed, a text that does not parse keeps the last good configuration.
     * Only a whole line whose first character that is not a space is # is a comment, Z85 keys hold # too.
     * A consumer prefix "" is the empty prefix, which allows every topic.
     */
    explicit FleetSecurity(const std::string &allowListPath);
    ~FleetSecurity() = default;

    // delete copy constructor and copy assignment operator
    FleetSecurity(const FleetSecurity &) = delete;
    FleetSecurity &operator=(const FleetSecurity &) = delete;

    // delete move constructor and move assignment operator
    FleetSecurity(FleetSecurity &&) = delete;
    FleetSecurity &operator=(FleetSecurity &&) = delete;

public:
    /*
     * Read the configuration of an allow-list text, all of it or none, false with the line and the reason.
     */
    [[nodiscard]] bool parse(const std::string &allowListText, std::string &errorText);

    /*
     * Read the allow-list file again when its text changed; changed tells whether a new configuration was taken.
     * Get false with a reason when the file cannot be read or does not parse, the last configuration stays.
     * A text that did not parse is reported once and then only when the file changes again.
     */
    [[nodiscard]] bool reload(bool &changed, std::string &errorText);

    /*
     * Get the ZAP access policy of the configuration.
     */
    [[nodiscard]] AccessPolicy::AccessPolicy getAccessPolicy() const;

    /*
     * Get the topic access table of the configuration, shared with the proxy threads.
     */
    [[nodiscard]] std::shared_ptr<const TopicAccessTable::TopicAccessTable> getTopicAccessTable()
        const;

    /*
     * Get the lines of the configuration in their order.
     */
    [[nodiscard]] const std::vector<AllowListEntry> &getAllowListEntries() const;

    /*
     * Get the path of the allow-list file.
     */
    [[nodiscard]] std::string getAllowListPath() const;

private:
    const std::string allowListPath;              // path of the allow-list file
    std::string allowListText;                    // text of the last configuration
    std::string readText;                         // text of the last read, good or refused
    AccessPolicy::AccessPolicy accessPolicy;      // ZAP policy of the last configuration
    std::vector<AllowListEntry> allowListEntries; // lines of the last configuration
    std::shared_ptr<const TopicAccessTable::TopicAccessTable>
        topicAccessTable; // table of the last configuration
};

} // namespace netcom::FleetSecurity

#endif // NETCOM_FLEET_SECURITY_H
