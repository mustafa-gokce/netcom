#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetSecurity.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../security/include/ZapHandler.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestFleetSecurity
{
public:
    /*
     * Fleet security test fixture: allow-list texts and the directory that CMake creates for files.
     */
    TestFleetSecurity()
        : directory(NETCOM_TEST_FLEET_DIRECTORY)
        , deviceKeys()
        , otherDeviceKeys()
        , gatewayKeys()
        , dashboardKeys()
        , alerterKeys()
        , recorderKeys()
    {
        // every key of the tests is new, a key is never a constant of a test
        REQUIRE(CurveKeys::generate(this->deviceKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->otherDeviceKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->gatewayKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->dashboardKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->alerterKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->recorderKeys) == CurveKeys::KeyStatusType::VALID);
    }
    ~TestFleetSecurity() = default;

    // delete copy and move operators
    TestFleetSecurity(const TestFleetSecurity &other) = delete;
    TestFleetSecurity &operator=(const TestFleetSecurity &other) = delete;
    TestFleetSecurity(TestFleetSecurity &&other) noexcept = delete;
    TestFleetSecurity &operator=(TestFleetSecurity &&other) noexcept = delete;

    /*
     * Get the allow-list text of the fleet of the tests: two devices, a gateway and three consumers.
     */
    [[nodiscard]] std::string getFleetText() const
    {
        // a comment, an empty line and a Windows line end belong to a real file too
        return "# allow-list of the test fleet\n"
               "device site1.dev0001 "
               + this->deviceKeys.publicKey + "\n" + "device site2.dev0002 "
               + this->otherDeviceKeys.publicKey + "\r\n" + "\n" + "gateway gateway-1 "
               + this->gatewayKeys.publicKey + " site9. site8.dev0001.\n"
               + "  # an indented comment\n" + "consumer dashboard-a dashboard "
               + this->dashboardKeys.publicKey + " site1.\n" + "consumer alerter-1 ALERTER "
               + this->alerterKeys.publicKey + " \"\"\n" + "consumer recorder-1 recorder "
               + this->recorderKeys.publicKey + "\n";
    }

    /*
     * Get the path of a file of a test in the directory of the tests.
     */
    [[nodiscard]] std::string getPath(const std::string &fileName) const
    {
        // the file lies in the directory that CMake created, a run before may have left it
        const std::string path = this->directory + "/" + fileName;
        return path;
    }

    /*
     * Write a text into a file, replacing it.
     */
    static void writeFile(const std::string &path, const std::string &text)
    {
        // write the bytes as they are
        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();
        REQUIRE(stream.good());
    }

    /*
     * Read the text of a file, empty for a missing one.
     */
    [[nodiscard]] static std::string readFile(const std::string &path)
    {
        // read every byte
        std::ifstream stream(path, std::ios::in | std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    }

    /*
     * Remove a file of a test and its temporary file, a missing file is fine.
     */
    static void removeFile(const std::string &path)
    {
        // remove both
        [[maybe_unused]] const int removeResult = std::remove(path.c_str());
        [[maybe_unused]] const int temporaryRemoveResult = std::remove((path + ".tmp").c_str());
    }

    /*
     * Get the decision of a policy for a CURVE key in a domain and the User-Id it gives.
     */
    [[nodiscard]] static AccessPolicy::ZapStatusType decide(
        const AccessPolicy::AccessPolicy &accessPolicy,
        const std::string_view domain,
        const std::string &publicKey,
        std::string &userId)
    {
        // a CURVE request of the loopback address
        AccessPolicy::ZapRequest zapRequest;
        zapRequest.domain = std::string(domain);
        zapRequest.address = std::string(Settings::LOOPBACK_ADDRESS);
        zapRequest.mechanismType = Definitions::MechanismType::CURVE;
        zapRequest.clientPublicKey = publicKey;
        userId.clear();
        return accessPolicy.decide(zapRequest, userId);
    }

protected:
    const std::string directory; // directory of the key files and the allow-list, it exists
    CurveKeyPair::CurveKeyPair deviceKeys;      // keys of site1.dev0001
    CurveKeyPair::CurveKeyPair otherDeviceKeys; // keys of site2.dev0002
    CurveKeyPair::CurveKeyPair gatewayKeys;     // keys of gateway-1
    CurveKeyPair::CurveKeyPair dashboardKeys;   // keys of dashboard-a
    CurveKeyPair::CurveKeyPair alerterKeys;     // keys of alerter-1
    CurveKeyPair::CurveKeyPair recorderKeys;    // keys of recorder-1
};

TEST_CASE_METHOD(TestFleetSecurity,
                 "The allow-list builds one ZAP domain per socket with the key names as User-Ids",
                 "[FleetSecurity][testAccessPolicy]")
{
    // every line of the fleet is an entry, comments and empty lines are not
    FleetSecurity::FleetSecurity fleetSecurity(getPath("security-policy.txt"));
    std::string errorText;
    REQUIRE(fleetSecurity.parse(getFleetText(), errorText));
    const std::vector<FleetSecurity::AllowListEntry> &entries = fleetSecurity.getAllowListEntries();
    REQUIRE(entries.size() == static_cast<size_t>(6));
    REQUIRE(entries.at(0).kind == "device");
    REQUIRE(entries.at(0).name == "site1.dev0001");
    REQUIRE(entries.at(0).lineNumber == static_cast<size_t>(2));
    REQUIRE(entries.at(1).name == "site2.dev0002");
    REQUIRE(entries.at(2).kind == "gateway");
    REQUIRE(entries.at(2).prefixes == std::vector<std::string>({"site9.", "site8.dev0001."}));
    REQUIRE(entries.at(3).consumerClassType == FleetDefinitions::ConsumerClassType::DASHBOARD);
    REQUIRE(entries.at(3).lineNumber == static_cast<size_t>(7));
    REQUIRE(entries.at(4).consumerClassType == FleetDefinitions::ConsumerClassType::ALERTER);
    REQUIRE(entries.at(4).prefixes == std::vector<std::string>({""}));
    REQUIRE(entries.at(5).prefixes.empty());

    // a line of an entry reads back the same
    REQUIRE(FleetSecurity::getAllowListLine(entries.at(0))
            == "device site1.dev0001 " + deviceKeys.publicKey);
    REQUIRE(FleetSecurity::getAllowListLine(entries.at(3))
            == "consumer dashboard-a dashboard " + dashboardKeys.publicKey + " site1.");
    REQUIRE(FleetSecurity::getAllowListLine(entries.at(4))
            == "consumer alerter-1 alerter " + alerterKeys.publicKey + " \"\"");

    // a consumer class connects to the socket of its domain
    REQUIRE(FleetSecurity::getZapDomain(FleetDefinitions::ConsumerClassType::DASHBOARD)
            == FleetSettings::LIVE_ZAP_DOMAIN);
    REQUIRE(FleetSecurity::getZapDomain(FleetDefinitions::ConsumerClassType::ANALYTICS)
            == FleetSettings::LIVE_ZAP_DOMAIN);
    REQUIRE(FleetSecurity::getZapDomain(FleetDefinitions::ConsumerClassType::ALERTER)
            == FleetSettings::ALERTER_ZAP_DOMAIN);
    REQUIRE(FleetSecurity::getZapDomain(FleetDefinitions::ConsumerClassType::RECORDER)
            == FleetSettings::RECORDER_ZAP_DOMAIN);
    REQUIRE(FleetSecurity::getZapDomain(FleetDefinitions::ConsumerClassType::UNKNOWN).empty());

    // every domain exists with the keys of its sockets
    const AccessPolicy::AccessPolicy accessPolicy = fleetSecurity.getAccessPolicy();
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(FleetSettings::DEVICES_ZAP_DOMAIN))
            == static_cast<size_t>(3));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(FleetSettings::LIVE_ZAP_DOMAIN))
            == static_cast<size_t>(3));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(FleetSettings::ALERTER_ZAP_DOMAIN))
            == static_cast<size_t>(1));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(FleetSettings::RECORDER_ZAP_DOMAIN))
            == static_cast<size_t>(1));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(FleetSettings::ROLLOUT_ZAP_DOMAIN))
            == static_cast<size_t>(2));

    // the name of a line is the User-Id of its key in its domains only
    std::string userId;
    REQUIRE(decide(accessPolicy, FleetSettings::DEVICES_ZAP_DOMAIN, deviceKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "site1.dev0001");
    REQUIRE(
        decide(accessPolicy, FleetSettings::ROLLOUT_ZAP_DOMAIN, otherDeviceKeys.publicKey, userId)
        == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "site2.dev0002");
    REQUIRE(decide(accessPolicy, FleetSettings::DEVICES_ZAP_DOMAIN, gatewayKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "gateway-1");
    REQUIRE(decide(accessPolicy, FleetSettings::LIVE_ZAP_DOMAIN, dashboardKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "dashboard-a");
    REQUIRE(decide(accessPolicy, FleetSettings::RECORDER_ZAP_DOMAIN, recorderKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "recorder-1");

    // a dashboard can not publish, a gateway can not fetch firmware, an alerter can not record
    REQUIRE(decide(accessPolicy, FleetSettings::DEVICES_ZAP_DOMAIN, dashboardKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(decide(accessPolicy, FleetSettings::ROLLOUT_ZAP_DOMAIN, gatewayKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(decide(accessPolicy, FleetSettings::RECORDER_ZAP_DOMAIN, alerterKeys.publicKey, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());

    // the empty configuration has every domain and no key
    const FleetSecurity::FleetSecurity emptySecurity(getPath("security-empty.txt"));
    const AccessPolicy::AccessPolicy emptyPolicy = emptySecurity.getAccessPolicy();
    REQUIRE(emptyPolicy.getDomainKnown(std::string(FleetSettings::ROLLOUT_ZAP_DOMAIN)));
    REQUIRE(emptyPolicy.getCurveKeyCount(std::string(FleetSettings::DEVICES_ZAP_DOMAIN))
            == static_cast<size_t>(0));
    REQUIRE_FALSE(emptySecurity.getTopicAccessTable() == nullptr);
    REQUIRE(emptySecurity.getAllowListPath() == getPath("security-empty.txt"));
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "Devices, gateways and consumers get the prefixes of their lines",
                 "[FleetSecurity][testTopicAccessTable]")
{
    // the table of the fleet
    FleetSecurity::FleetSecurity fleetSecurity(getPath("security-table.txt"));
    std::string errorText;
    REQUIRE(fleetSecurity.parse(getFleetText(), errorText));
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> topicAccessTable
        = fleetSecurity.getTopicAccessTable();
    REQUIRE_FALSE(topicAccessTable == nullptr);
    REQUIRE(topicAccessTable->getUserCount() == static_cast<size_t>(5));

    // a device publishes its own topics and reads the manifests of its site only
    REQUIRE(topicAccessTable->getPublishAllowed("site1.dev0001", "site1.dev0001.temp"));
    REQUIRE_FALSE(topicAccessTable->getPublishAllowed("site1.dev0001", "site1.dev0002.temp"));
    REQUIRE_FALSE(topicAccessTable->getPublishAllowed("site1.dev0001", "site1.dev00010.temp"));
    REQUIRE(topicAccessTable->getSubscribeAllowed("site1.dev0001", "rollout.site1"));
    REQUIRE_FALSE(topicAccessTable->getSubscribeAllowed("site1.dev0001", "rollout.site2"));
    REQUIRE_FALSE(topicAccessTable->getSubscribeAllowed("site1.dev0001", "site1."));

    // a gateway publishes its prefixes
    REQUIRE(topicAccessTable->getPublishAllowed("gateway-1", "site9.dev0004.temp"));
    REQUIRE(topicAccessTable->getPublishAllowed("gateway-1", "site8.dev0001.voltage"));
    REQUIRE_FALSE(topicAccessTable->getPublishAllowed("gateway-1", "site8.dev0002.voltage"));
    REQUIRE_FALSE(topicAccessTable->getSubscribeAllowed("gateway-1", "site9."));

    // a dashboard reads its customer only, the alerter reads everything, nobody of them publishes
    REQUIRE(topicAccessTable->getSubscribeAllowed("dashboard-a", "site1.dev0001."));
    REQUIRE_FALSE(topicAccessTable->getSubscribeAllowed("dashboard-a", "site2."));
    REQUIRE_FALSE(topicAccessTable->getPublishAllowed("dashboard-a", "site1.dev0001.temp"));
    REQUIRE(topicAccessTable->getSubscribeAllowed("alerter-1", ""));
    REQUIRE_FALSE(topicAccessTable->getPublishAllowed("alerter-1", "site1.dev0001.temp"));
    REQUIRE_FALSE(topicAccessTable->getSubscribeAllowed("recorder-1", "site1."));
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "A line that does not parse keeps the last good configuration",
                 "[FleetSecurity][testParseError]")
{
    // a good configuration first
    FleetSecurity::FleetSecurity fleetSecurity(getPath("security-errors.txt"));
    std::string errorText;
    REQUIRE(fleetSecurity.parse(getFleetText(), errorText));
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> goodTable
        = fleetSecurity.getTopicAccessTable();

    // every broken text is refused with its line number
    const std::string goodLine = "device site1.dev0001 " + deviceKeys.publicKey + "\n";
    const std::string longPrefix(FleetDefinitions::MAXIMUM_TOPIC_SIZE + 1, 'x');
    const std::vector<std::string> brokenLines
        = {"sensor site1.dev0003 " + otherDeviceKeys.publicKey,
           "device site1.dev3 " + otherDeviceKeys.publicKey,
           "device site1.dev0003 " + otherDeviceKeys.publicKey + " site1.",
           std::string("device site1.dev0003 not-a-key"),
           "gateway gateway-2 " + gatewayKeys.publicKey,
           "gateway gateway.2 " + gatewayKeys.publicKey + " site9.",
           "consumer dashboard-b viewer " + dashboardKeys.publicKey + " site1.",
           "consumer dashboard-b dashboard " + deviceKeys.publicKey + " site1.",
           "consumer dashboard-b dashboard " + dashboardKeys.publicKey + " " + longPrefix,
           "gateway dashboard-b " + dashboardKeys.publicKey
               + " site9.\nconsumer dashboard-b dashboard " + alerterKeys.publicKey + " site1.",
           "device"};
    std::for_each(brokenLines.cbegin(),
                  brokenLines.cend(),
                  [&fleetSecurity, &goodLine](const std::string &brokenLine) {
                      // the broken line follows a good one, so it is line 2 or 3
                      std::string lineErrorText;
                      REQUIRE_FALSE(
                          fleetSecurity.parse(goodLine + brokenLine + "\n", lineErrorText));
                      REQUIRE((lineErrorText.find("line 2:") == 0
                               || lineErrorText.find("line 3:") == static_cast<size_t>(0)));
                  });

    // the last good configuration stayed
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(6));
    REQUIRE(fleetSecurity.getTopicAccessTable() == goodTable);
    std::string userId;
    REQUIRE(decide(fleetSecurity.getAccessPolicy(),
                   FleetSettings::LIVE_ZAP_DOMAIN,
                   dashboardKeys.publicKey,
                   userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // a Z85 key holds #, so only a whole line is a comment and a key with # parses
    const std::string hashKeyLine = []() {
        // draw keys until one holds the character, a few tries are enough
        CurveKeyPair::CurveKeyPair hashKeys;
        static constexpr int mostTries = 1000;
        for (int tryIndex = 0; tryIndex < mostTries; ++tryIndex) {
            REQUIRE(CurveKeys::generate(hashKeys) == CurveKeys::KeyStatusType::VALID);
            if (hashKeys.publicKey.find('#') != std::string::npos) {
                return "device site3.dev0003 " + hashKeys.publicKey + "\n";
            }
        }
        return std::string();
    }();
    REQUIRE_FALSE(hashKeyLine.empty());
    REQUIRE(fleetSecurity.parse(hashKeyLine, errorText));
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "Reload takes a changed file and ignores an unchanged one",
                 "[FleetSecurity][testReload]")
{
    // the first reload takes the file
    const std::string path = getPath("security-reload.txt");
    removeFile(path);
    FleetSecurity::FleetSecurity fleetSecurity(path);
    bool changed = true;
    std::string errorText;
    REQUIRE_FALSE(fleetSecurity.reload(changed, errorText));
    REQUIRE_FALSE(changed);
    const std::string firstText = "device site1.dev0001 " + deviceKeys.publicKey + "\n";
    writeFile(path, firstText);
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE(changed);
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(1));

    // the same text changes nothing
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE_FALSE(changed);

    // a new line is taken
    writeFile(path, firstText + "device site2.dev0002 " + otherDeviceKeys.publicKey + "\n");
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE(changed);
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(2));

    // a broken text is reported once and keeps the configuration
    writeFile(path, firstText + "device broken\n");
    REQUIRE_FALSE(fleetSecurity.reload(changed, errorText));
    REQUIRE_FALSE(changed);
    REQUIRE_FALSE(errorText.find("line 2") == std::string::npos);
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(2));
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE_FALSE(changed);
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(2));

    // a file above the maximum size is refused without being taken
    writeFile(path, std::string(FleetSettings::MAXIMUM_ALLOW_LIST_SIZE + 1, '#'));
    REQUIRE_FALSE(fleetSecurity.reload(changed, errorText));
    REQUIRE_FALSE(errorText.find("larger") == std::string::npos);
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(2));

    // a fixed file is taken again
    writeFile(path, firstText);
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE(changed);
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(1));
    removeFile(path);
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "Enrolment writes the key pair, the line and a record without the secret key",
                 "[FleetSecurity][testEnrolment]")
{
    // the enrolment creates the missing allow-list
    const std::string path = getPath("security-enrol.txt");
    removeFile(path);
    const KeyStore::KeyStore keyStore(directory);
    std::string publicKey;
    std::string errorText;
    REQUIRE(FleetSecurity::enrolDevice(keyStore, path, "site1.dev0042", publicKey, errorText));
    REQUIRE(CurveKeys::getKeyStatusType(publicKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(readFile(path) == "device site1.dev0042 " + publicKey + "\n");

    // the key files hold the pair under the key name
    CurveKeyPair::CurveKeyPair storedKeys;
    REQUIRE(keyStore.loadKeyPair("site1_dev0042", storedKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(storedKeys.publicKey == publicKey);

    // the record holds the public keys, the endpoint and the time, never the secret key
    const std::string proxyEndpoint = "tcp://10.0.0.5:5561";
    const std::string recordText = FleetSecurity::getEnrolmentRecordText("site1.dev0042",
                                                                         publicKey,
                                                                         gatewayKeys.publicKey,
                                                                         proxyEndpoint,
                                                                         1700000000000ms);
    REQUIRE_FALSE(recordText.find("site1.dev0042") == std::string::npos);
    REQUIRE_FALSE(recordText.find("site1_dev0042") == std::string::npos);
    REQUIRE_FALSE(recordText.find(publicKey) == std::string::npos);
    REQUIRE_FALSE(recordText.find(gatewayKeys.publicKey) == std::string::npos);
    REQUIRE_FALSE(recordText.find("tcp://10.0.0.5:5561") == std::string::npos);
    REQUIRE_FALSE(recordText.find("1700000000000") == std::string::npos);
    REQUIRE(recordText.find(storedKeys.secretKey) == std::string::npos);

    // a name that is no device and a broken allow-list are refused and change no file
    REQUIRE_FALSE(FleetSecurity::enrolDevice(keyStore, path, "gateway-1", publicKey, errorText));
    REQUIRE_FALSE(FleetSecurity::enrolDevice(keyStore, path, "site1.dev42", publicKey, errorText));
    REQUIRE(readFile(path) == "device site1.dev0042 " + storedKeys.publicKey + "\n");
    writeFile(path, "device broken\n");
    REQUIRE_FALSE(FleetSecurity::enrolDevice(keyStore, path, "site1.dev0043", publicKey, errorText));
    REQUIRE_FALSE(errorText.find("does not parse") == std::string::npos);
    REQUIRE(readFile(path) == "device broken\n");

    // a list without a last line feed gets one before the new line
    writeFile(path, "# devices");
    REQUIRE(FleetSecurity::enrolDevice(keyStore, path, "site1.dev0044", publicKey, errorText));
    REQUIRE(readFile(path) == "# devices\ndevice site1.dev0044 " + publicKey + "\n");
    REQUIRE(readFile(path + ".tmp").empty());
    removeFile(path);
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "Two keys of one device work during a rotation, revoke ends the old one",
                 "[FleetSecurity][testRotationOverlap]")
{
    // the device is enrolled twice, the second key goes beside the first
    const std::string path = getPath("security-rotation.txt");
    removeFile(path);
    const KeyStore::KeyStore keyStore(directory);
    std::string oldKey;
    std::string newKey;
    std::string errorText;
    REQUIRE(FleetSecurity::enrolDevice(keyStore, path, "site1.dev0007", oldKey, errorText));
    REQUIRE(FleetSecurity::enrolDevice(keyStore, path, "site1.dev0007", newKey, errorText));
    REQUIRE_FALSE(oldKey == newKey);

    // during the overlap both keys are the device
    FleetSecurity::FleetSecurity fleetSecurity(path);
    bool changed = false;
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE(fleetSecurity.getAllowListEntries().size() == static_cast<size_t>(2));
    std::string userId;
    REQUIRE(
        decide(fleetSecurity.getAccessPolicy(), FleetSettings::DEVICES_ZAP_DOMAIN, oldKey, userId)
        == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "site1.dev0007");
    REQUIRE(
        decide(fleetSecurity.getAccessPolicy(), FleetSettings::DEVICES_ZAP_DOMAIN, newKey, userId)
        == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "site1.dev0007");

    // revoking the old key ends the overlap, the new key stays
    size_t removedCount = 0;
    REQUIRE(FleetSecurity::revokeDevice(path, "site1.dev0007", oldKey, removedCount, errorText));
    REQUIRE(removedCount == static_cast<size_t>(1));
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE(changed);
    REQUIRE(
        decide(fleetSecurity.getAccessPolicy(), FleetSettings::DEVICES_ZAP_DOMAIN, oldKey, userId)
        == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(
        decide(fleetSecurity.getAccessPolicy(), FleetSettings::DEVICES_ZAP_DOMAIN, newKey, userId)
        == AccessPolicy::ZapStatusType::SUCCESS);
    removeFile(path);
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "Revoke removes every line of a device",
                 "[FleetSecurity][testRevoke]")
{
    // a list with comments, a Windows line end and a last line without its line feed
    const std::string path = getPath("security-revoke.txt");
    removeFile(path);
    const std::string keptHead = "# fleet\r\ndevice site1.dev0001 " + deviceKeys.publicKey + "\r\n";
    const std::string keptTail = "gateway gateway-1 " + gatewayKeys.publicKey + " site9.";
    writeFile(path,
              keptHead + "device site2.dev0002 " + otherDeviceKeys.publicKey + "\n"
                  + "device site2.dev0002 " + dashboardKeys.publicKey + "\n" + keptTail);

    // every line of the device goes, the others stay byte for byte
    size_t removedCount = 0;
    std::string errorText;
    REQUIRE(
        FleetSecurity::revokeDevice(path, "site2.dev0002", std::string(), removedCount, errorText));
    REQUIRE(removedCount == static_cast<size_t>(2));
    REQUIRE(readFile(path) == keptHead + keptTail);
    REQUIRE(readFile(path + ".tmp").empty());

    // a device without lines removes nothing and leaves the file alone
    REQUIRE(
        FleetSecurity::revokeDevice(path, "site2.dev0002", std::string(), removedCount, errorText));
    REQUIRE(removedCount == static_cast<size_t>(0));
    REQUIRE(readFile(path) == keptHead + keptTail);

    // a key that the device does not have removes nothing
    const std::string keptDeviceName = "site1.dev0001";
    REQUIRE(FleetSecurity::revokeDevice(path,
                                        keptDeviceName,
                                        gatewayKeys.publicKey,
                                        removedCount,
                                        errorText));
    REQUIRE(removedCount == static_cast<size_t>(0));

    // a missing file can not be revoked from
    removeFile(path);
    REQUIRE_FALSE(
        FleetSecurity::revokeDevice(path, "site1.dev0001", std::string(), removedCount, errorText));
}

TEST_CASE_METHOD(TestFleetSecurity,
                 "A revoked device fails the handshake with the reloaded policy",
                 "[FleetSecurity][testRevokedHandshake]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // the allow-list of one device and the ZAP handler of its policy
    const std::string path = getPath("security-handshake.txt");
    writeFile(path, "device site1.dev0001 " + deviceKeys.publicKey + "\n");
    FleetSecurity::FleetSecurity fleetSecurity(path);
    bool changed = false;
    std::string errorText;
    REQUIRE(fleetSecurity.reload(changed, errorText));
    HostClock::HostClock hostClock;
    std::unique_ptr<Context::Context> context(new Context::Context());
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler(
        new ZapHandler::ZapHandler(*context, hostClock, fleetSecurity.getAccessPolicy()));
    REQUIRE(zapHandler->start());

    // the proxy side is a CURVE server of the device domain
    CurveKeyPair::CurveKeyPair serverKeys;
    REQUIRE(CurveKeys::generate(serverKeys) == CurveKeys::KeyStatusType::VALID);
    SocketOptions::SocketOptions serverOptions;
    serverOptions.lingerTimeout = std::chrono::milliseconds::zero();
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curvePublicKey = serverKeys.publicKey;
    serverOptions.curveSecretKey = serverKeys.secretKey;
    serverOptions.zapDomain = std::string(FleetSettings::DEVICES_ZAP_DOMAIN);
    std::unique_ptr<Socket::Socket> serverSocket(
        new Socket::Socket(*context, Definitions::SocketType::PULL, "proxy"));
    REQUIRE(serverSocket->open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string endpoint = serverSocket->getLastEndpoint();

    // the device key passes and its messages carry the device name as User-Id
    SocketOptions::SocketOptions clientOptions;
    clientOptions.lingerTimeout = std::chrono::milliseconds::zero();
    clientOptions.mechanismType = Definitions::MechanismType::CURVE;
    clientOptions.curvePublicKey = deviceKeys.publicKey;
    clientOptions.curveSecretKey = deviceKeys.secretKey;
    clientOptions.curveServerKey = serverKeys.publicKey;
    clientOptions.reconnectPeriod = 5000ms;
    clientOptions.reconnectMaximumPeriod = 5000ms;
    const auto sendText = [](Socket::Socket &socket, const std::string &text) {
        // queue the message, it leaves when the handshake passed
        std::vector<zmq::message_t> frames;
        frames.emplace_back(text.data(), text.size());
        REQUIRE(TestSupport::waitFor([&socket, &frames]() {
            return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    };
    const auto receiveText = [&serverSocket](std::string &text, std::string &userId) {
        // wait for the message and read its User-Id
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([&serverSocket, &frames]() {
            return serverSocket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        }));
        text = frames.front().to_string();
        userId = Socket::getMessageProperty(frames.front(), Definitions::USER_ID_PROPERTY);
    };
    std::unique_ptr<Socket::Socket> firstSocket(
        new Socket::Socket(*context, Definitions::SocketType::PUSH, "device"));
    REQUIRE(firstSocket->open(clientOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    sendText(*firstSocket, "before");
    std::string text;
    std::string userId;
    receiveText(text, userId);
    REQUIRE(text == "before");
    REQUIRE(userId == "site1.dev0001");

    // revoke the device and hand the reloaded policy to the handler
    size_t removedCount = 0;
    REQUIRE(
        FleetSecurity::revokeDevice(path, "site1.dev0001", std::string(), removedCount, errorText));
    REQUIRE(removedCount == static_cast<size_t>(1));
    REQUIRE(fleetSecurity.reload(changed, errorText));
    REQUIRE(changed);
    zapHandler->reloadAccessPolicy(fleetSecurity.getAccessPolicy());

    // a new handshake with the revoked key fails and nothing arrives
    const uint64_t deniedCount = zapHandler->getDeniedCount();
    std::unique_ptr<Socket::Socket> secondSocket(
        new Socket::Socket(*context, Definitions::SocketType::PUSH, "revoked device"));
    REQUIRE(secondSocket->open(clientOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> frames;
    frames.emplace_back("after", 5);

    // the denial may close the connection before the message is queued, so both results of the send are right
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
        = secondSocket->send(frames, true);
    REQUIRE(TestSupport::waitFor(
        [&zapHandler, deniedCount]() { return zapHandler->getDeniedCount() > deniedCount; }));
    REQUIRE(serverSocket->receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // ZAP decides only at the handshake, the open connection lasts until it closes
    sendText(*firstSocket, "open");
    receiveText(text, userId);
    REQUIRE(text == "open");

    // close the sockets and the handler before the context
    secondSocket.reset(nullptr);
    firstSocket.reset(nullptr);
    serverSocket.reset(nullptr);
    zapHandler.reset(nullptr);
    context.reset(nullptr);
    removeFile(path);
}
