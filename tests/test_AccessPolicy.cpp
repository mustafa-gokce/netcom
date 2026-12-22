#include <algorithm>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeys.h"

using namespace netcom;

class TestAccessPolicy
{
public:
    /*
     * Access policy test fixture.
     */
    TestAccessPolicy()
        : accessPolicy()
        , userId("stale")
    {
        // the tests need libsodium for the PLAIN passwords
        REQUIRE(Crypto::initialize());
    }
    ~TestAccessPolicy() = default;

    /*
     * Get a ZAP request of a mechanism.
     */
    [[nodiscard]] static AccessPolicy::ZapRequest getRequest(
        const std::string &domain,
        const Definitions::MechanismType mechanismType,
        const std::string &address = "127.0.0.1")
    {
        // fill the common fields
        AccessPolicy::ZapRequest zapRequest;
        zapRequest.domain = domain;
        zapRequest.address = address;
        zapRequest.mechanismType = mechanismType;

        // expose the request
        return zapRequest;
    }

    /*
     * Get a CURVE request of a client key.
     */
    [[nodiscard]] static AccessPolicy::ZapRequest getCurveRequest(
        const std::string &domain,
        const std::string &publicKey,
        const std::string &address = "127.0.0.1")
    {
        // fill the key
        AccessPolicy::ZapRequest zapRequest = getRequest(domain,
                                                         Definitions::MechanismType::CURVE,
                                                         address);
        zapRequest.clientPublicKey = publicKey;

        // expose the request
        return zapRequest;
    }

    /*
     * Get a PLAIN request of a user.
     */
    [[nodiscard]] static AccessPolicy::ZapRequest getPlainRequest(
        const std::string &domain,
        const std::string &userName,
        const std::string &password,
        const std::string &address = "127.0.0.1")
    {
        // fill the credentials
        AccessPolicy::ZapRequest zapRequest = getRequest(domain,
                                                         Definitions::MechanismType::PLAIN,
                                                         address);
        zapRequest.userName = userName;
        zapRequest.password = password;

        // expose the request
        return zapRequest;
    }

    /*
     * Get the hash of the password "secret", computed once because hashing is slow on purpose.
     */
    [[nodiscard]] static const std::string &getSecretHash()
    {
        // hash the password the first time
        static const std::string secretHash = []() {
            std::string passwordHash;
            REQUIRE(Crypto::hashPassword("secret", passwordHash));
            return passwordHash;
        }();

        // expose the hash
        return secretHash;
    }

    /*
     * Generate a public key and require that it worked.
     */
    [[nodiscard]] static std::string getGeneratedKey()
    {
        // generate the pair and keep the public key
        CurveKeyPair::CurveKeyPair curveKeyPair;
        REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        return curveKeyPair.publicKey;
    }

    // delete copy and move operators
    TestAccessPolicy(const TestAccessPolicy &other) = delete;
    TestAccessPolicy &operator=(const TestAccessPolicy &other) = delete;
    TestAccessPolicy(TestAccessPolicy &&other) noexcept = delete;
    TestAccessPolicy &operator=(TestAccessPolicy &&other) noexcept = delete;

protected:
    static constexpr size_t noKeys = 0;  // key count of a domain without keys
    static constexpr size_t oneKey = 1;  // key count of a domain with one key
    static constexpr size_t twoKeys = 2; // key count of a domain with two keys

    AccessPolicy::AccessPolicy accessPolicy; // policy under test
    std::string userId;                      // user id that decisions fill
};

TEST_CASE_METHOD(TestAccessPolicy,
                 "ZAP status type can be converted to integer",
                 "[AccessPolicy][fromZapStatusType]")
{
    // check every value by its status code of RFC 27
    REQUIRE(AccessPolicy::fromZapStatusType(AccessPolicy::ZapStatusType::UNKNOWN) == 0);
    REQUIRE(AccessPolicy::fromZapStatusType(AccessPolicy::ZapStatusType::SUCCESS) == 200);
    REQUIRE(AccessPolicy::fromZapStatusType(AccessPolicy::ZapStatusType::TEMPORARY_ERROR) == 300);
    REQUIRE(AccessPolicy::fromZapStatusType(AccessPolicy::ZapStatusType::FAILURE) == 400);
    REQUIRE(AccessPolicy::fromZapStatusType(AccessPolicy::ZapStatusType::INTERNAL_ERROR) == 500);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "ZAP status type can be converted from integer",
                 "[AccessPolicy][toZapStatusType]")
{
    // check every status code of RFC 27
    REQUIRE(AccessPolicy::toZapStatusType(200) == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(AccessPolicy::toZapStatusType(300) == AccessPolicy::ZapStatusType::TEMPORARY_ERROR);
    REQUIRE(AccessPolicy::toZapStatusType(400) == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(AccessPolicy::toZapStatusType(500) == AccessPolicy::ZapStatusType::INTERNAL_ERROR);

    // check numbers that name no status
    REQUIRE(AccessPolicy::toZapStatusType(0) == AccessPolicy::ZapStatusType::UNKNOWN);
    REQUIRE(AccessPolicy::toZapStatusType(199) == AccessPolicy::ZapStatusType::UNKNOWN);
    REQUIRE(AccessPolicy::toZapStatusType(201) == AccessPolicy::ZapStatusType::UNKNOWN);
    REQUIRE(AccessPolicy::toZapStatusType(401) == AccessPolicy::ZapStatusType::UNKNOWN);
    REQUIRE(AccessPolicy::toZapStatusType(65535) == AccessPolicy::ZapStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "ZAP status type can be converted to text",
                 "[AccessPolicy][getZapStatusTypeText]")
{
    // check every value by its name
    REQUIRE(AccessPolicy::getZapStatusTypeText(AccessPolicy::ZapStatusType::UNKNOWN) == "UNKNOWN");
    REQUIRE(AccessPolicy::getZapStatusTypeText(AccessPolicy::ZapStatusType::SUCCESS) == "SUCCESS");
    REQUIRE(AccessPolicy::getZapStatusTypeText(AccessPolicy::ZapStatusType::TEMPORARY_ERROR)
            == "TEMPORARY_ERROR");
    REQUIRE(AccessPolicy::getZapStatusTypeText(AccessPolicy::ZapStatusType::FAILURE) == "FAILURE");
    REQUIRE(AccessPolicy::getZapStatusTypeText(AccessPolicy::ZapStatusType::INTERNAL_ERROR)
            == "INTERNAL_ERROR");

    // check a value outside the enum
    REQUIRE(AccessPolicy::getZapStatusTypeText(static_cast<AccessPolicy::ZapStatusType>(1))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Request of an unknown domain is denied for every mechanism",
                 "[AccessPolicy][testUnknownDomain]")
{
    // the policy has rules in another domain only
    accessPolicy.allowNull("known");
    accessPolicy.allowCurveKey("known", "alice", "key-a");
    accessPolicy.allowPlainUser("known", "bob", getSecretHash());
    REQUIRE_FALSE(accessPolicy.getDomainKnown("other"));

    // the same requests in the unknown domain are denied
    REQUIRE(accessPolicy.decide(getRequest("other", Definitions::MechanismType::NONE), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("other", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("other", "bob", "secret"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // the empty domain is a domain like any other
    REQUIRE(accessPolicy.decide(getRequest("", Definitions::MechanismType::NONE), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // the user id of a denial is empty
    REQUIRE(userId.empty());

    // a policy without any domain denies everything
    const AccessPolicy::AccessPolicy emptyPolicy;
    REQUIRE(emptyPolicy.decide(getRequest("known", Definitions::MechanismType::NONE), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Domain without rules denies until a rule allows",
                 "[AccessPolicy][testAddDomain]")
{
    // an added domain is known and denies every mechanism
    accessPolicy.addDomain("ledger");
    REQUIRE(accessPolicy.getDomainKnown("ledger"));
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == noKeys);
    REQUIRE(accessPolicy.decide(getRequest("ledger", Definitions::MechanismType::NONE), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "secret"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // adding it again keeps the rules
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.addDomain("ledger");
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == oneKey);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // a rule creates its domain and a removal does not
    accessPolicy.allowNull("created");
    REQUIRE(accessPolicy.getDomainKnown("created"));
    accessPolicy.removeCurveKey("never-created", "key-a");
    REQUIRE_FALSE(accessPolicy.getDomainKnown("never-created"));
    REQUIRE(accessPolicy.getCurveKeyCount("never-created") == noKeys);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "CURVE client is allowed by its public key and gets the key name",
                 "[AccessPolicy][testCurveKeys]")
{
    // two clients with generated keys
    const std::string aliceKey = getGeneratedKey();
    const std::string bobKey = getGeneratedKey();
    const std::string strangerKey = getGeneratedKey();
    accessPolicy.allowCurveKey("ledger", "alice", aliceKey);
    accessPolicy.allowCurveKey("ledger", "bob", bobKey);
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == twoKeys);

    // each client is allowed under its own name
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", aliceKey), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "alice");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", bobKey), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "bob");

    // a stranger is denied and the user id is cleared
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", strangerKey), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());

    // near misses of an allowed key are denied
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", aliceKey + "\n"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", aliceKey.substr(1)), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", ""), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // the same key allowed again under another name renames it
    accessPolicy.allowCurveKey("ledger", "alice-laptop", aliceKey);
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == twoKeys);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", aliceKey), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "alice-laptop");
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Removed CURVE key is denied at its next connection",
                 "[AccessPolicy][testRemoveCurveKey]")
{
    // allow two keys and check that both work
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.allowCurveKey("ledger", "bob", "key-b");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // remove one key and keep the other
    accessPolicy.removeCurveKey("ledger", "key-a");
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == oneKey);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-b"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // removals of a removed key, an unknown key and a key of an unknown domain change nothing
    accessPolicy.removeCurveKey("ledger", "key-a");
    accessPolicy.removeCurveKey("ledger", "key-z");
    accessPolicy.removeCurveKey("other", "key-b");
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == oneKey);

    // the domain stays known without keys
    accessPolicy.removeCurveKey("ledger", "key-b");
    REQUIRE(accessPolicy.getDomainKnown("ledger"));
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == noKeys);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-b"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Keys of one domain do not open another domain",
                 "[AccessPolicy][testDomainSeparation]")
{
    // the key is allowed in the ledger domain only
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.addDomain("arena");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(accessPolicy.decide(getCurveRequest("arena", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // the domain name is compared exactly
    REQUIRE(accessPolicy.decide(getCurveRequest("Ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger ", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // counts are per domain
    REQUIRE(accessPolicy.getCurveKeyCount("ledger") == oneKey);
    REQUIRE(accessPolicy.getCurveKeyCount("arena") == noKeys);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "NULL needs the allow flag of its domain",
                 "[AccessPolicy][testNull]")
{
    // a domain with other rules still denies NULL
    accessPolicy.allowCurveKey("secured", "alice", "key-a");
    REQUIRE(accessPolicy.decide(getRequest("secured", Definitions::MechanismType::NONE), userId)
            == AccessPolicy::ZapStatusType::FAILURE);

    // a domain that allows NULL lets it pass without a user id
    accessPolicy.allowNull("open");
    REQUIRE(accessPolicy.decide(getRequest("open", Definitions::MechanismType::NONE), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId.empty());

    // the flag does not open the other mechanisms
    REQUIRE(accessPolicy.decide(getCurveRequest("open", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("open", "bob", "secret"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "PLAIN user is checked against the password hash",
                 "[AccessPolicy][testPlain]")
{
    // allow one user
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());

    // the right password passes and the user name is the user id
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "secret"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "bob");

    // wrong passwords are denied
    const std::vector<std::string> wrongPasswords = {"", "Secret", "secret ", "secre", "secret\n"};
    std::for_each(wrongPasswords.cbegin(),
                  wrongPasswords.cend(),
                  [this](const std::string &wrongPassword) {
                      CAPTURE(wrongPassword);
                      REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", wrongPassword),
                                                  userId)
                              == AccessPolicy::ZapStatusType::FAILURE);
                      REQUIRE(userId.empty());
                  });

    // unknown users and near misses of the user name are denied (even with the right password)
    const std::vector<std::string> wrongUserNames = {"", "alice", "Bob", "bob ", "bo"};
    std::for_each(wrongUserNames.cbegin(),
                  wrongUserNames.cend(),
                  [this](const std::string &wrongUserName) {
                      CAPTURE(wrongUserName);
                      REQUIRE(accessPolicy.decide(getPlainRequest("ledger", wrongUserName, "secret"),
                                                  userId)
                              == AccessPolicy::ZapStatusType::FAILURE);
                      REQUIRE(userId.empty());
                  });

    // the user is not known in another domain
    accessPolicy.addDomain("arena");
    REQUIRE(accessPolicy.decide(getPlainRequest("arena", "bob", "secret"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "PLAIN user with a damaged hash is denied",
                 "[AccessPolicy][testPlainDamagedHash]")
{
    // the stored text is no hash
    accessPolicy.allowPlainUser("ledger", "bob", "not-a-hash");
    accessPolicy.allowPlainUser("ledger", "eve", "");
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "not-a-hash"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "eve", ""), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());

    // a new hash for the same user replaces the old one
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "secret"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "A request that carries the credentials of another mechanism is denied",
                 "[AccessPolicy][testWrongCredentials]")
{
    // the domain holds a key and a user
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());

    // a CURVE request with a user name and a password but no key
    AccessPolicy::ZapRequest curveRequest = getRequest("ledger", Definitions::MechanismType::CURVE);
    curveRequest.userName = "bob";
    curveRequest.password = "secret";
    REQUIRE(accessPolicy.decide(curveRequest, userId) == AccessPolicy::ZapStatusType::FAILURE);

    // a PLAIN request with a key but no user
    AccessPolicy::ZapRequest plainRequest = getRequest("ledger", Definitions::MechanismType::PLAIN);
    plainRequest.clientPublicKey = "key-a";
    REQUIRE(accessPolicy.decide(plainRequest, userId) == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Mechanisms that netcom does not serve are denied",
                 "[AccessPolicy][testOtherMechanisms]")
{
    // a domain with every rule
    accessPolicy.allowNull("ledger");
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());

    // GSSAPI and the unknown mechanism get no access
    AccessPolicy::ZapRequest zapRequest = getCurveRequest("ledger", "key-a");
    zapRequest.mechanismType = Definitions::MechanismType::GSSAPI;
    REQUIRE(accessPolicy.decide(zapRequest, userId) == AccessPolicy::ZapStatusType::FAILURE);
    zapRequest.mechanismType = Definitions::MechanismType::UNKNOWN;
    REQUIRE(accessPolicy.decide(zapRequest, userId) == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Deny list wins over every allow rule",
                 "[AccessPolicy][testDeniedAddress]")
{
    // every mechanism is allowed in the domain
    accessPolicy.allowNull("ledger");
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());
    accessPolicy.denyAddress("ledger", "10.0.0.66");

    // the denied address gets nothing and the others get what the rules say
    REQUIRE(accessPolicy.decide(getRequest("ledger", Definitions::MechanismType::NONE, "10.0.0.66"),
                                userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "10.0.0.66"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "secret", "10.0.0.66"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "10.0.0.67"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // a longer address is another address (the address is compared as text)
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "10.0.0.660"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // the deny list also wins over the allow list
    accessPolicy.allowAddress("ledger", "10.0.0.66");
    accessPolicy.allowAddress("ledger", "10.0.0.67");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "10.0.0.66"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "10.0.0.67"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Allow list lets only its addresses in once it is not empty",
                 "[AccessPolicy][testAllowedAddress]")
{
    // without an allow list every address passes
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "192.168.1.5"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", ""), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // one allowed address shuts every other address out
    accessPolicy.allowAddress("ledger", "192.168.1.5");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "192.168.1.5"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "192.168.1.6"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", ""), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(userId.empty());

    // a second address joins the list and a repeated one changes nothing
    accessPolicy.allowAddress("ledger", "192.168.1.6");
    accessPolicy.allowAddress("ledger", "192.168.1.6");
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a", "192.168.1.6"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);

    // the list applies to NULL and PLAIN as well and an allowed address still needs a rule
    accessPolicy.allowNull("ledger");
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());
    REQUIRE(accessPolicy.decide(getRequest("ledger", Definitions::MechanismType::NONE, "10.0.0.1"),
                                userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "secret", "10.0.0.1"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(accessPolicy.decide(getPlainRequest("ledger", "bob", "secret", "192.168.1.5"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-z", "192.168.1.5"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "A copy of a policy is independent of its source",
                 "[AccessPolicy][testCopy]")
{
    // copy a policy that allows one key (the way a reload builds the next policy)
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    AccessPolicy::AccessPolicy reloaded = accessPolicy;

    // revoke the key in the copy only
    reloaded.removeCurveKey("ledger", "key-a");
    reloaded.allowCurveKey("ledger", "carol", "key-c");

    // the source still allows the old key and the copy allows the new one
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-c"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(reloaded.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
    REQUIRE(reloaded.decide(getCurveRequest("ledger", "key-c"), userId)
            == AccessPolicy::ZapStatusType::SUCCESS);
    REQUIRE(userId == "carol");

    // assignment replaces every rule
    accessPolicy = reloaded;
    REQUIRE(accessPolicy.decide(getCurveRequest("ledger", "key-a"), userId)
            == AccessPolicy::ZapStatusType::FAILURE);
}

TEST_CASE_METHOD(TestAccessPolicy,
                 "Threads decide on one policy at the same time",
                 "[AccessPolicy][testThreads]")
{
    // a policy with a key and a user
    accessPolicy.allowCurveKey("ledger", "alice", "key-a");
    accessPolicy.allowPlainUser("ledger", "bob", getSecretHash());

    // four threads decide on the shared const policy at once
    static constexpr size_t threadCount = 4;
    const AccessPolicy::AccessPolicy &sharedPolicy = accessPolicy;
    std::vector<size_t> successCounts(threadCount, 0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.emplace_back([&sharedPolicy, &successCounts, threadIndex]() {
            std::string threadUserId;
            const bool curveAllowed = sharedPolicy.decide(getCurveRequest("ledger", "key-a"),
                                                          threadUserId)
                                      == AccessPolicy::ZapStatusType::SUCCESS;
            const bool curveUserIdSet = threadUserId == "alice";
            const bool plainAllowed = sharedPolicy.decide(getPlainRequest("ledger", "bob", "secret"),
                                                          threadUserId)
                                      == AccessPolicy::ZapStatusType::SUCCESS;
            const bool plainUserIdSet = threadUserId == "bob";
            const bool strangerDenied
                = sharedPolicy.decide(getPlainRequest("ledger", "mallory", "x"), threadUserId)
                  == AccessPolicy::ZapStatusType::FAILURE;
            if (curveAllowed && curveUserIdSet && plainAllowed && plainUserIdSet && strangerDenied
                && threadUserId.empty()) {
                ++successCounts.at(threadIndex);
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // every thread decided right
    REQUIRE(successCounts == std::vector<size_t>(threadCount, 1));
}
