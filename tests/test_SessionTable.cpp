#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/SessionTable.h"
#include "../security/include/Crypto.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestSessionTable
{
public:
    /*
     * Session table test fixture.
     */
    TestSessionTable()
        : mockClock(4000ms, 1000000ms)
        , sessionKey()
        , binding({'a', 'l', 'i', 'c', 'e'})
        , sessionTable(nullptr)
    {
        // the tests need libsodium for the key and the tokens
        REQUIRE(Crypto::initialize());

        // initialize the session table with a random key
        this->sessionKey = Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE);
        REQUIRE(this->sessionKey.size() == LedgerDefinitions::SESSION_KEY_SIZE);
        this->sessionTable.reset(
            new SessionTable::SessionTable(this->mockClock,
                                           this->sessionKey,
                                           LedgerSettings::SESSION_LIFETIME_MSEC));
    }
    ~TestSessionTable()
    {
        // close session table
        this->sessionTable.reset(nullptr);
    }

    /*
     * Count a failed login of a user and get its status, the way the worker does after a wrong hash.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType failLogin(const std::string &userName) const
    {
        // a failure never issues a token
        std::vector<uint8_t> token;
        std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = this->sessionTable->completeLogin(userName, false, this->binding, token, expiryTime);
        REQUIRE(token.empty());
        return ledgerStatusType;
    }

    /*
     * Log a user in with a valid password and get the token.
     */
    [[nodiscard]] std::vector<uint8_t> getToken(const std::string &userName) const
    {
        // the login must succeed
        std::vector<uint8_t> token;
        std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
        REQUIRE(this->sessionTable->completeLogin(userName, true, this->binding, token, expiryTime)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE_FALSE(token.empty());
        return token;
    }

    // delete copy and move operators
    TestSessionTable(const TestSessionTable &other) = delete;
    TestSessionTable &operator=(const TestSessionTable &other) = delete;
    TestSessionTable(TestSessionTable &&other) noexcept = delete;
    TestSessionTable &operator=(TestSessionTable &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;  // clock of the table
    std::vector<uint8_t> sessionKey; // key of the tokens
    std::vector<uint8_t> binding;    // binding of the connection of the tests
    std::unique_ptr<SessionTable::SessionTable> sessionTable; // table under test
};

TEST_CASE_METHOD(TestSessionTable,
                 "Login issues a token that verifies for its connection",
                 "[SessionTable][testLogin]")
{
    // log in and read the expiry
    std::vector<uint8_t> token;
    std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
    REQUIRE(sessionTable->checkLogin("carol") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(sessionTable->completeLogin("carol", true, binding, token, expiryTime)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE_FALSE(token.empty());
    REQUIRE(expiryTime == mockClock.getWallTime() + LedgerSettings::SESSION_LIFETIME_MSEC);
    REQUIRE(sessionTable->getIssuedCount() == static_cast<uint64_t>(1));
    REQUIRE(sessionTable->getFailureCount() == static_cast<uint64_t>(0));

    // the token names the user for the same binding
    std::string userName;
    REQUIRE(sessionTable->verify(token, binding, userName)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(userName == "carol");
}

TEST_CASE_METHOD(TestSessionTable,
                 "Token of another connection is not authenticated",
                 "[SessionTable][testBinding]")
{
    // token of one binding shown with another one
    const std::vector<uint8_t> token = getToken("carol");
    const std::vector<uint8_t> otherBinding({'m', 'a', 'l', 'l', 'o', 'r', 'y'});
    std::string userName;
    REQUIRE(sessionTable->verify(token, otherBinding, userName)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(userName.empty());

    // an empty binding is another binding
    REQUIRE(sessionTable->verify(token, std::vector<uint8_t>(), userName)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
}

TEST_CASE_METHOD(TestSessionTable,
                 "Empty, forged and foreign tokens are not authenticated",
                 "[SessionTable][testForgedToken]")
{
    std::string userName;

    // no token
    REQUIRE(sessionTable->verify(std::vector<uint8_t>(), binding, userName)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);

    // bytes without the layout of a token
    REQUIRE(sessionTable->verify(std::vector<uint8_t>({1, 2, 3}), binding, userName)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);

    // every changed byte of a token breaks it
    const std::vector<uint8_t> token = getToken("carol");
    std::vector<uint8_t> forgedToken = token;
    for (size_t index = 0; index < token.size(); ++index) {
        forgedToken = token;
        forgedToken.at(index) = static_cast<uint8_t>(forgedToken.at(index) ^ 0x01);
        REQUIRE(sessionTable->verify(forgedToken, binding, userName)
                != LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    REQUIRE(userName.empty());

    // a token of a table with another key is refused
    const SessionTable::SessionTable otherTable(mockClock,
                                                Crypto::getRandomBytes(
                                                    LedgerDefinitions::SESSION_KEY_SIZE),
                                                LedgerSettings::SESSION_LIFETIME_MSEC);
    REQUIRE(otherTable.verify(token, binding, userName)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
}

TEST_CASE_METHOD(TestSessionTable,
                 "Expired token is told apart from a forged one",
                 "[SessionTable][testExpiry]")
{
    // token lives until its expiry time
    const std::vector<uint8_t> token = getToken("carol");
    std::string userName;
    mockClock.advanceTime(LedgerSettings::SESSION_LIFETIME_MSEC);
    REQUIRE(sessionTable->verify(token, binding, userName)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // one millisecond later it is expired
    mockClock.advanceTime(1ms);
    REQUIRE(sessionTable->verify(token, binding, userName)
            == LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED);

    // an expired token of another binding is still not authenticated
    REQUIRE(sessionTable->verify(token, std::vector<uint8_t>({'x'}), userName)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
}

TEST_CASE_METHOD(TestSessionTable,
                 "Five failed logins lock the user for the lockout period",
                 "[SessionTable][testLockout]")
{
    // four failures are plain failures
    static constexpr uint32_t beforeLockCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT - 1;
    for (uint32_t count = 0; count < beforeLockCount; ++count) {
        REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
        REQUIRE(sessionTable->checkLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    // the fifth starts the lockout
    REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(sessionTable->checkLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(1));
    REQUIRE(sessionTable->getFailureCount() == static_cast<uint64_t>(5));

    // another user is not affected
    REQUIRE(sessionTable->checkLogin("erin") == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // the right password does not open a locked account
    std::vector<uint8_t> token;
    std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
    REQUIRE(sessionTable->completeLogin("dave", true, binding, token, expiryTime)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(token.empty());
    REQUIRE(sessionTable->getIssuedCount() == static_cast<uint64_t>(0));

    // the lockout lasts until its end
    mockClock.advanceTime(LedgerSettings::LOGIN_LOCKOUT_PERIOD_MSEC - 1ms);
    REQUIRE(sessionTable->checkLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    mockClock.advanceTime(1ms);
    REQUIRE(sessionTable->checkLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(0));

    // the count starts again after the lockout
    REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(sessionTable->completeLogin("dave", true, binding, token, expiryTime)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestSessionTable,
                 "Logins checked before a lockout learn nothing when they finish after it",
                 "[SessionTable][testLoginsInFlight]")
{
    // more logins than the lockout allows pass the check before the first hash ends, as on parallel workers
    static constexpr uint32_t inFlightCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT * 2;
    for (uint32_t count = 0; count < inFlightCount; ++count) {
        REQUIRE(sessionTable->checkLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    // the failures that finish first start the lockout
    static constexpr uint32_t beforeLockCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT - 1;
    for (uint32_t count = 0; count < beforeLockCount; ++count) {
        REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);

    // the rest get the same answer for a wrong and for the right password, and are not counted
    REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    std::vector<uint8_t> token;
    std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
    REQUIRE(sessionTable->completeLogin("dave", true, binding, token, expiryTime)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(token.empty());
    REQUIRE(sessionTable->getIssuedCount() == static_cast<uint64_t>(0));
    REQUIRE(sessionTable->getFailureCount()
            == static_cast<uint64_t>(LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT));
}

TEST_CASE_METHOD(TestSessionTable,
                 "Failures older than the failure period are forgotten",
                 "[SessionTable][testFailurePeriod]")
{
    // four failures, then the period passes
    static constexpr uint32_t beforeLockCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT - 1;
    for (uint32_t count = 0; count < beforeLockCount; ++count) {
        REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    mockClock.advanceTime(LedgerSettings::LOGIN_FAILURE_PERIOD_MSEC);

    // the next failure is the first of a new period
    REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(0));

    // four more in the new period lock the user
    for (uint32_t count = 0; count < beforeLockCount - 1; ++count) {
        REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
}

TEST_CASE_METHOD(TestSessionTable,
                 "Successful login forgets the failures of the user",
                 "[SessionTable][testSuccessResets]")
{
    // four failures, a success, four failures again
    static constexpr uint32_t beforeLockCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT - 1;
    for (uint32_t count = 0; count < beforeLockCount; ++count) {
        REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    REQUIRE_FALSE(getToken("dave").empty());
    for (uint32_t count = 0; count < beforeLockCount; ++count) {
        REQUIRE(failLogin("dave") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestSessionTable,
                 "Failure table is bounded and drops the oldest user first",
                 "[SessionTable][testBoundedTable]")
{
    // the oldest user has four failures, then the table fills up with users of one failure each
    static constexpr uint32_t beforeLockCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT - 1;
    for (uint32_t count = 0; count < beforeLockCount; ++count) {
        REQUIRE(failLogin("oldest") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    for (size_t index = 1; index < LedgerSettings::MAXIMUM_LOGIN_FAILURE_USER_COUNT; ++index) {
        mockClock.advanceTime(1ms);
        REQUIRE(failLogin("user" + std::to_string(index))
                == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }

    // one more user pushes the oldest one out, so its fifth failure is a first one
    mockClock.advanceTime(1ms);
    REQUIRE(failLogin("newcomer") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(failLogin("oldest") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestSessionTable,
                 "Full failure table keeps a locked user",
                 "[SessionTable][testBoundedLocked]")
{
    // the oldest user is locked, the table fills up behind it
    static constexpr uint32_t failureCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT;
    for (uint32_t count = 0; count < failureCount; ++count) {
        REQUIRE_FALSE(failLogin("locked") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    for (size_t index = 1; index < LedgerSettings::MAXIMUM_LOGIN_FAILURE_USER_COUNT; ++index) {
        mockClock.advanceTime(1ms);
        REQUIRE(failLogin("user" + std::to_string(index))
                == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }

    // a newcomer replaces an unlocked user, the lock stays
    mockClock.advanceTime(1ms);
    REQUIRE(failLogin("newcomer") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(sessionTable->checkLogin("locked")
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestSessionTable,
                 "Prune forgets ended failures and lockouts",
                 "[SessionTable][testPrune]")
{
    // one user is locked, one has a single failure
    static constexpr uint32_t failureCount = LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT;
    for (uint32_t count = 0; count < failureCount; ++count) {
        REQUIRE_FALSE(failLogin("locked") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    REQUIRE(failLogin("single") == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);

    // a prune before the periods end forgets nothing
    sessionTable->prune();
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(1));

    // after the lockout every state is old
    mockClock.advanceTime(LedgerSettings::LOGIN_LOCKOUT_PERIOD_MSEC);
    sessionTable->prune();
    REQUIRE(sessionTable->getLockedUserCount() == static_cast<size_t>(0));
    REQUIRE(sessionTable->checkLogin("locked") == LedgerDefinitions::LedgerStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestSessionTable,
                 "Threads count their failures and tokens without loss",
                 "[SessionTable][testThreads]")
{
    // every thread fails logins of its own users and logs in another user
    static constexpr size_t threadCount = 4;
    static constexpr size_t loopCount = 50;
    std::atomic<uint64_t> verifiedCount(0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.emplace_back([this, threadIndex, &verifiedCount]() {
            for (size_t loopIndex = 0; loopIndex < loopCount; ++loopIndex) {
                const std::string userName = "t" + std::to_string(threadIndex) + "u"
                                             + std::to_string(loopIndex);
                std::vector<uint8_t> failedToken;
                std::chrono::milliseconds failedExpiryTime = std::chrono::milliseconds::zero();
                [[maybe_unused]] const LedgerDefinitions::LedgerStatusType failedStatusType
                    = sessionTable->completeLogin(userName,
                                                  false,
                                                  binding,
                                                  failedToken,
                                                  failedExpiryTime);
                std::vector<uint8_t> token;
                std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
                [[maybe_unused]] const LedgerDefinitions::LedgerStatusType loginStatusType
                    = sessionTable->completeLogin("shared", true, binding, token, expiryTime);
                std::string verifiedName;
                const LedgerDefinitions::LedgerStatusType verifyStatusType
                    = sessionTable->verify(token, binding, verifiedName);
                if (verifyStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED
                    && verifiedName == "shared") {
                    ++verifiedCount;
                }
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // no counter lost an update
    REQUIRE(sessionTable->getFailureCount() == static_cast<uint64_t>(threadCount * loopCount));
    REQUIRE(sessionTable->getIssuedCount() == static_cast<uint64_t>(threadCount * loopCount));
    REQUIRE(verifiedCount == static_cast<uint64_t>(threadCount * loopCount));
}
