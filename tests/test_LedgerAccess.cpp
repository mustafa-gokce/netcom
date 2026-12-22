#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerAccess.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../core/include/Utils.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"

using namespace netcom;

class TestLedgerAccess
{
public:
    /*
     * Ledger access test fixture.
     */
    TestLedgerAccess()
        : accessListPath("netcom_test_ledger_access.access")
        , sessionKeyPath("netcom_test_ledger_access.secret")
        , keyStore(".")
        , keyNames()
        , publicKeys()
    {
        // start without files of an earlier run
        REQUIRE(Crypto::initialize());
        this->removeFiles();
    }
    ~TestLedgerAccess()
    {
        // remove the files of the test
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the key files of the keys that a test wrote.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        std::vector<std::string> paths(
            {this->accessListPath, this->accessListPath + ".tmp", this->sessionKeyPath});
        std::for_each(this->keyNames.cbegin(),
                      this->keyNames.cend(),
                      [this, &paths](const std::string &keyName) {
                          paths.push_back(this->keyStore.getPublicKeyPath(keyName));
                          paths.push_back(this->keyStore.getSecretKeyPath(keyName));
                      });
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Split a text at the bars into its parts.
     */
    [[nodiscard]] static std::vector<std::string> getParts(const std::string &text)
    {
        // collect the text between two bars
        std::vector<std::string> parts;
        size_t start = 0;
        size_t bar = text.find('|');
        while (bar != std::string::npos) {
            parts.push_back(text.substr(start, bar - start));
            start = bar + 1;
            bar = text.find('|', start);
        }
        parts.push_back(text.substr(start));

        // expose the parts
        return parts;
    }

    /*
     * Write a text file byte for byte.
     */
    static void writeFile(const std::string &path, const std::string &content)
    {
        // write in binary mode
        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << content;
        stream.close();
        REQUIRE_FALSE(stream.fail());
    }

    /*
     * Read a whole file, empty when it does not exist.
     */
    [[nodiscard]] static std::string readFile(const std::string &path)
    {
        // read in binary mode
        std::ifstream stream(path, std::ios::in | std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    }

    /*
     * Get whether a file exists.
     */
    [[nodiscard]] static bool getExists(const std::string &path)
    {
        // a file exists when it opens
        const std::ifstream stream(path, std::ios::in | std::ios::binary);
        return stream.is_open();
    }

    /*
     * Generate a key pair under a unique name in the working directory and get its public key.
     */
    [[nodiscard]] std::string addKey(const std::string &keyName)
    {
        // the name carries random digits so that no other test and no earlier run shares it
        const std::vector<uint8_t> randomBytes = Crypto::getRandomBytes(4);
        const uint64_t randomValue = (static_cast<uint64_t>(randomBytes.at(0)) << 24)
                                     + (static_cast<uint64_t>(randomBytes.at(1)) << 16)
                                     + (static_cast<uint64_t>(randomBytes.at(2)) << 8)
                                     + static_cast<uint64_t>(randomBytes.at(3));
        const std::string uniqueName = keyName + "-" + Utils::getHexText(randomValue, 8);
        CurveKeyPair::CurveKeyPair curveKeyPair;
        REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(keyStore.saveKeyPair(uniqueName, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        this->keyNames.push_back(uniqueName);
        this->publicKeys[uniqueName] = curveKeyPair.publicKey;

        // expose the unique name
        return uniqueName;
    }

    /*
     * Get the decision of a policy for a key in a domain.
     */
    [[nodiscard]] AccessPolicy::ZapStatusType getDecision(
        const AccessPolicy::AccessPolicy &accessPolicy,
        const std::string &domain,
        const std::string &keyName,
        std::string &userId) const
    {
        // a CURVE request of the key
        AccessPolicy::ZapRequest zapRequest;
        zapRequest.domain = domain;
        zapRequest.address = "127.0.0.1";
        zapRequest.mechanismType = Definitions::MechanismType::CURVE;
        zapRequest.clientPublicKey = this->publicKeys.at(keyName);
        return accessPolicy.decide(zapRequest, userId);
    }

    // delete copy and move operators
    TestLedgerAccess(const TestLedgerAccess &other) = delete;
    TestLedgerAccess &operator=(const TestLedgerAccess &other) = delete;
    TestLedgerAccess(TestLedgerAccess &&other) noexcept = delete;
    TestLedgerAccess &operator=(TestLedgerAccess &&other) noexcept = delete;

protected:
    const std::string accessListPath;              // allow-list of a test
    const std::string sessionKeyPath;              // session key file of a test
    const KeyStore::KeyStore keyStore;             // key files of the working directory
    std::vector<std::string> keyNames;             // names of the keys that a test wrote
    std::map<std::string, std::string> publicKeys; // public key of every written name
};

TEST_CASE_METHOD(TestLedgerAccess,
                 "Paths of the allow-list and the session key follow the key directory",
                 "[LedgerAccess][testPaths]")
{
    // one separator between the directory and the file
    REQUIRE(LedgerAccess::getAccessListPath("keys") == "keys/ledger.access");
    REQUIRE(LedgerAccess::getAccessListPath("keys/") == "keys/ledger.access");
    REQUIRE(LedgerAccess::getAccessListPath("keys\\") == "keys\\ledger.access");
    REQUIRE(LedgerAccess::getSessionKeyPath("keys") == "keys/session.secret");

    // an empty directory is the working directory
    REQUIRE(LedgerAccess::getAccessListPath(std::string()) == "ledger.access");
    REQUIRE(LedgerAccess::getSessionKeyPath(std::string()) == "session.secret");
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Missing allow-list is an empty list",
                 "[LedgerAccess][testMissingList]")
{
    // nobody is allowed, and an old result is replaced
    std::vector<LedgerAccess::AccessEntry> accessEntries(1);
    REQUIRE(LedgerAccess::readAccessList(accessListPath, accessEntries));
    REQUIRE(accessEntries.empty());
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Allow-list reads roles and names and skips comments and blank lines",
                 "[LedgerAccess][testReadList]")
{
    // a file with comments, blank lines, extra blanks and Windows line ends
    writeFile(accessListPath,
              "# the peers of the ledger\r\n"
              "\r\n"
              "client alice\r\n"
              "   clearing    clearing-1   \n"
              "auditor auditor_2\n"
              "   # indented comment\n"
              "\n"
              "client bob");
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    REQUIRE(LedgerAccess::readAccessList(accessListPath, accessEntries));
    REQUIRE(accessEntries.size() == static_cast<size_t>(4));
    REQUIRE(accessEntries.at(0).ledgerRoleType == LedgerDefinitions::LedgerRoleType::CLIENT);
    REQUIRE(accessEntries.at(0).keyName == "alice");
    REQUIRE(accessEntries.at(1).ledgerRoleType == LedgerDefinitions::LedgerRoleType::CLEARING);
    REQUIRE(accessEntries.at(1).keyName == "clearing-1");
    REQUIRE(accessEntries.at(2).ledgerRoleType == LedgerDefinitions::LedgerRoleType::AUDITOR);
    REQUIRE(accessEntries.at(2).keyName == "auditor_2");
    REQUIRE(accessEntries.at(3).keyName == "bob");

    // an empty file is an empty list too
    writeFile(accessListPath, "");
    REQUIRE(LedgerAccess::readAccessList(accessListPath, accessEntries));
    REQUIRE(accessEntries.empty());
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Malformed line fails the whole allow-list",
                 "[LedgerAccess][testMalformedList]")
{
    // every case has a good line before the bad one, so nothing may be half read
    const std::vector<std::string> badLines = getParts(
        "client|client alice extra|owner alice|CLIENT alice|client ../alice|client al.ice|client "
        "a/b|alice client");
    std::for_each(badLines.cbegin(), badLines.cend(), [this](const std::string &badLine) {
        CAPTURE(badLine);
        writeFile(accessListPath, "client good\n" + badLine + "\nclient fine\n");
        std::vector<LedgerAccess::AccessEntry> accessEntries(2);
        REQUIRE_FALSE(LedgerAccess::readAccessList(accessListPath, accessEntries));
        REQUIRE(accessEntries.size() == static_cast<size_t>(2));
    });
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Duplicate name fails the allow-list in any role",
                 "[LedgerAccess][testDuplicateName]")
{
    // the ZAP user id is the key name, so a name has one role
    const std::vector<std::string> duplicates = getParts(
        "client alice\nclient alice\n|client alice\nauditor alice\n|client alice\nclient "
        "bob\nclearing alice\n");
    std::for_each(duplicates.cbegin(), duplicates.cend(), [this](const std::string &content) {
        CAPTURE(content);
        writeFile(accessListPath, content);
        std::vector<LedgerAccess::AccessEntry> accessEntries;
        REQUIRE_FALSE(LedgerAccess::readAccessList(accessListPath, accessEntries));
        REQUIRE(accessEntries.empty());
    });
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Unreadable allow-list fails",
                 "[LedgerAccess][testUnreadableList]")
{
    // a directory name is no file that can be read as a list
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    REQUIRE_FALSE(LedgerAccess::readAccessList(".", accessEntries));
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Allow-list is written through a temporary file and reads back",
                 "[LedgerAccess][testWriteList]")
{
    // write three entries
    LedgerAccess::AccessEntry clientEntry;
    clientEntry.ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
    clientEntry.keyName = "alice";
    LedgerAccess::AccessEntry clearingEntry;
    clearingEntry.ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLEARING;
    clearingEntry.keyName = "clearing";
    LedgerAccess::AccessEntry auditorEntry;
    auditorEntry.ledgerRoleType = LedgerDefinitions::LedgerRoleType::AUDITOR;
    auditorEntry.keyName = "auditor";
    const std::vector<LedgerAccess::AccessEntry> accessEntries(
        {clientEntry, clearingEntry, auditorEntry});
    REQUIRE(LedgerAccess::writeAccessList(accessListPath, accessEntries));
    REQUIRE(readFile(accessListPath) == "client alice\nclearing clearing\nauditor auditor\n");
    REQUIRE_FALSE(getExists(accessListPath + ".tmp"));

    // read them back in order
    std::vector<LedgerAccess::AccessEntry> readEntries;
    REQUIRE(LedgerAccess::readAccessList(accessListPath, readEntries));
    REQUIRE(readEntries.size() == accessEntries.size());
    REQUIRE(readEntries.at(1).keyName == "clearing");
    REQUIRE(readEntries.at(1).ledgerRoleType == LedgerDefinitions::LedgerRoleType::CLEARING);

    // a second write replaces the file, a revoked key is gone
    REQUIRE(LedgerAccess::writeAccessList(accessListPath,
                                          std::vector<LedgerAccess::AccessEntry>({clientEntry})));
    REQUIRE(readFile(accessListPath) == "client alice\n");
    REQUIRE_FALSE(getExists(accessListPath + ".tmp"));
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Allow-list that would not read back is not written",
                 "[LedgerAccess][testWriteInvalidList]")
{
    // a good file is already there
    LedgerAccess::AccessEntry clientEntry;
    clientEntry.ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
    clientEntry.keyName = "alice";
    REQUIRE(LedgerAccess::writeAccessList(accessListPath,
                                          std::vector<LedgerAccess::AccessEntry>({clientEntry})));

    // a duplicate, an unknown role and a wrong name are refused and the old file stays
    LedgerAccess::AccessEntry unknownEntry;
    unknownEntry.keyName = "bob";
    LedgerAccess::AccessEntry wrongNameEntry;
    wrongNameEntry.ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
    wrongNameEntry.keyName = "../bob";
    REQUIRE_FALSE(LedgerAccess::writeAccessList(accessListPath,
                                                std::vector<LedgerAccess::AccessEntry>(
                                                    {clientEntry, clientEntry})));
    REQUIRE_FALSE(
        LedgerAccess::writeAccessList(accessListPath,
                                      std::vector<LedgerAccess::AccessEntry>({unknownEntry})));
    REQUIRE_FALSE(
        LedgerAccess::writeAccessList(accessListPath,
                                      std::vector<LedgerAccess::AccessEntry>({wrongNameEntry})));
    REQUIRE(readFile(accessListPath) == "client alice\n");

    // a path in a directory that does not exist fails without a leftover
    REQUIRE_FALSE(
        LedgerAccess::writeAccessList("netcom_test_no_such_directory/ledger.access",
                                      std::vector<LedgerAccess::AccessEntry>({clientEntry})));
}

TEST_CASE_METHOD(
    TestLedgerAccess,
    "Policy admits every entry to the ledger domain and only auditors to the audit domain",
    "[LedgerAccess][testPolicy]")
{
    // three peers with their keys
    const std::string clientName = addKey("client");
    const std::string clearingName = addKey("clearing");
    const std::string auditorName = addKey("auditor");
    const std::string strangerName = addKey("stranger");
    std::vector<LedgerAccess::AccessEntry> accessEntries(3);
    accessEntries.at(0).ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
    accessEntries.at(0).keyName = clientName;
    accessEntries.at(1).ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLEARING;
    accessEntries.at(1).keyName = clearingName;
    accessEntries.at(2).ledgerRoleType = LedgerDefinitions::LedgerRoleType::AUDITOR;
    accessEntries.at(2).keyName = auditorName;
    AccessPolicy::AccessPolicy accessPolicy;
    std::map<std::string, LedgerDefinitions::LedgerRoleType> roles;
    REQUIRE(LedgerAccess::getAccessPolicy(keyStore, accessEntries, accessPolicy, roles));

    // the roles are kept by key name
    REQUIRE(roles.size() == static_cast<size_t>(3));
    REQUIRE(roles.at(clientName) == LedgerDefinitions::LedgerRoleType::CLIENT);
    REQUIRE(roles.at(clearingName) == LedgerDefinitions::LedgerRoleType::CLEARING);
    REQUIRE(roles.at(auditorName) == LedgerDefinitions::LedgerRoleType::AUDITOR);

    // every entry is admitted to the ledger domain under its key name
    const std::string ledgerDomain(LedgerSettings::LEDGER_ZAP_DOMAIN);
    const std::string auditDomain(LedgerSettings::AUDIT_ZAP_DOMAIN);
    std::string userId;
    REQUIRE(getDecision(accessPolicy, ledgerDomain, clientName, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == clientName);
    REQUIRE(getDecision(accessPolicy, ledgerDomain, clearingName, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == clearingName);
    REQUIRE(getDecision(accessPolicy, ledgerDomain, auditorName, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == auditorName);

    // only the auditor reads the audit feed
    REQUIRE(getDecision(accessPolicy, auditDomain, auditorName, userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == auditorName);
    REQUIRE(getDecision(accessPolicy, auditDomain, clientName, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(getDecision(accessPolicy, auditDomain, clearingName, userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // a key outside the list is denied everywhere, and so is any other domain
    REQUIRE(getDecision(accessPolicy, ledgerDomain, strangerName, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(getDecision(accessPolicy, auditDomain, strangerName, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(getDecision(accessPolicy, "global", clientName, userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.getCurveKeyCount(ledgerDomain) == static_cast<size_t>(3));
    REQUIRE(accessPolicy.getCurveKeyCount(auditDomain) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Empty allow-list gives a policy that denies everybody",
                 "[LedgerAccess][testEmptyPolicy]")
{
    // both domains are known, so that their requests are denied and not unknown
    const std::string clientName = addKey("client");
    AccessPolicy::AccessPolicy accessPolicy;
    std::map<std::string, LedgerDefinitions::LedgerRoleType> roles;
    REQUIRE(LedgerAccess::getAccessPolicy(keyStore,
                                          std::vector<LedgerAccess::AccessEntry>(),
                                          accessPolicy,
                                          roles));
    REQUIRE(roles.empty());
    REQUIRE(accessPolicy.getDomainKnown(std::string(LedgerSettings::LEDGER_ZAP_DOMAIN)));
    REQUIRE(accessPolicy.getDomainKnown(std::string(LedgerSettings::AUDIT_ZAP_DOMAIN)));
    std::string userId;
    REQUIRE(
        getDecision(accessPolicy, std::string(LedgerSettings::LEDGER_ZAP_DOMAIN), clientName, userId)
        == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Missing or malformed key fails the whole policy",
                 "[LedgerAccess][testPolicyMissingKey]")
{
    // the second entry has no key file
    const std::string clientName = addKey("client");
    std::vector<LedgerAccess::AccessEntry> accessEntries(2);
    accessEntries.at(0).ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
    accessEntries.at(0).keyName = clientName;
    accessEntries.at(1).ledgerRoleType = LedgerDefinitions::LedgerRoleType::AUDITOR;
    accessEntries.at(1).keyName = "netcom-test-no-such-key";
    AccessPolicy::AccessPolicy accessPolicy;
    std::map<std::string, LedgerDefinitions::LedgerRoleType> roles;
    roles["old"] = LedgerDefinitions::LedgerRoleType::CLIENT;
    REQUIRE_FALSE(LedgerAccess::getAccessPolicy(keyStore, accessEntries, accessPolicy, roles));

    // nothing of the half loaded list is kept
    REQUIRE(roles.size() == static_cast<size_t>(1));
    REQUIRE(roles.count("old") == static_cast<size_t>(1));
    REQUIRE_FALSE(accessPolicy.getDomainKnown(std::string(LedgerSettings::LEDGER_ZAP_DOMAIN)));

    // a key file with a wrong key fails too
    const std::string brokenName = addKey("broken");
    writeFile(keyStore.getPublicKeyPath(brokenName), "not a key\n");
    accessEntries.at(1).keyName = brokenName;
    REQUIRE_FALSE(LedgerAccess::getAccessPolicy(keyStore, accessEntries, accessPolicy, roles));
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Session key is written once and reads back",
                 "[LedgerAccess][testSessionKey]")
{
    // a random key of 32 bytes
    const std::vector<uint8_t> sessionKey = Crypto::getRandomBytes(
        LedgerDefinitions::SESSION_KEY_SIZE);
    REQUIRE(LedgerAccess::writeSessionKey(sessionKeyPath, sessionKey));
    std::vector<uint8_t> readKey;
    REQUIRE(LedgerAccess::readSessionKey(sessionKeyPath, readKey));

    // NOTE: random bytes are compared as hex text, Catch2 asserts on a raw 0xFF byte that it prints
    REQUIRE(Utils::getHexText(readKey.data(), readKey.size())
            == Utils::getHexText(sessionKey.data(), sessionKey.size()));

    // the file is one line of Z85 text, not the raw bytes
    const std::string content = readFile(sessionKeyPath);
    REQUIRE(content.size() == static_cast<size_t>(41));
    REQUIRE(content.back() == '\n');

    // a second key never overwrites the first, the tokens of every shard depend on it
    const std::vector<uint8_t> otherKey = Crypto::getRandomBytes(
        LedgerDefinitions::SESSION_KEY_SIZE);
    REQUIRE_FALSE(LedgerAccess::writeSessionKey(sessionKeyPath, otherKey));
    REQUIRE(readFile(sessionKeyPath) == content);
}

TEST_CASE_METHOD(TestLedgerAccess,
                 "Session key of another size or file is refused",
                 "[LedgerAccess][testSessionKeyInvalid]")
{
    // a key of the wrong size is not written
    REQUIRE_FALSE(LedgerAccess::writeSessionKey(sessionKeyPath, std::vector<uint8_t>(16, 1)));
    REQUIRE_FALSE(LedgerAccess::writeSessionKey(sessionKeyPath, std::vector<uint8_t>()));
    REQUIRE_FALSE(getExists(sessionKeyPath));

    // a missing file is no key
    std::vector<uint8_t> sessionKey;
    REQUIRE_FALSE(LedgerAccess::readSessionKey(sessionKeyPath, sessionKey));

    // a file with text that is no key of 32 bytes is no key, and the output stays empty
    const std::vector<std::string> badContents = getParts(
        "|\n|short\n|this is not z85 text with 40 "
        "chars!!!!!!!\n|"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n");
    std::for_each(badContents.cbegin(),
                  badContents.cend(),
                  [this, &sessionKey](const std::string &badContent) {
                      CAPTURE(badContent);
                      writeFile(sessionKeyPath, badContent);
                      REQUIRE_FALSE(LedgerAccess::readSessionKey(sessionKeyPath, sessionKey));
                      REQUIRE(sessionKey.empty());
                  });
}
