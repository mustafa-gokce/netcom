#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Settings.h"
#include "../patterns/include/HeartbeatTracker.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestHeartbeatTracker
{
public:
    /*
     * Heartbeat tracker test fixture.
     */
    TestHeartbeatTracker()
        : mockClock(Settings::HEARTBEAT_PERIOD_MSEC)
        , heartbeatTracker()
    {}
    ~TestHeartbeatTracker() = default;

    // delete copy and move operators
    TestHeartbeatTracker(const TestHeartbeatTracker &other) = delete;
    TestHeartbeatTracker &operator=(const TestHeartbeatTracker &other) = delete;
    TestHeartbeatTracker(TestHeartbeatTracker &&other) noexcept = delete;
    TestHeartbeatTracker &operator=(TestHeartbeatTracker &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock; // clock that starts one heartbeat period in
    HeartbeatTracker::HeartbeatTracker heartbeatTracker; // tracker of the settings timeout under test
};

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Default tracker takes the heartbeat timeout of the settings",
                 "[HeartbeatTracker][testDefaultTimeout]")
{
    // check the default and a given timeout
    REQUIRE(heartbeatTracker.getHeartbeatTimeout() == Settings::HEARTBEAT_TIMEOUT_MSEC);
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(0));
    const HeartbeatTracker::HeartbeatTracker shortTracker(Settings::HEARTBEAT_PERIOD_MSEC);
    REQUIRE(shortTracker.getHeartbeatTimeout() == Settings::HEARTBEAT_PERIOD_MSEC);
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Unknown peer is not alive and nothing expires",
                 "[HeartbeatTracker][testUnknownPeer]")
{
    // check an empty tracker
    REQUIRE_FALSE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime() + 1h).empty());

    // remove an unknown peer
    heartbeatTracker.removePeer("worker-1");
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Peer is alive until the timeout and expires exactly at it",
                 "[HeartbeatTracker][testBoundary]")
{
    // hear from the peer
    heartbeatTracker.setSeen("worker-1", mockClock.getTime());
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(1));
    REQUIRE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));

    // check one millisecond before the timeout
    mockClock.advanceTime(Settings::HEARTBEAT_TIMEOUT_MSEC - 1ms);
    REQUIRE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()).empty());
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(1));

    // check the timeout itself (the peer is not alive and expires)
    mockClock.advanceTime(1ms);
    REQUIRE_FALSE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(1));
    const std::vector<std::string> expiredPeers = heartbeatTracker.getExpiredPeers(
        mockClock.getTime());
    REQUIRE(expiredPeers == std::vector<std::string>({"worker-1"}));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Expired peer is forgotten and reported once",
                 "[HeartbeatTracker][testExpiryForgets]")
{
    // let the peer fall silent
    heartbeatTracker.setSeen("worker-1", mockClock.getTime());
    mockClock.advanceTime(Settings::HEARTBEAT_TIMEOUT_MSEC);
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()).size() == static_cast<size_t>(1));

    // check again (the peer is unknown now)
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()).empty());
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));

    // hear from the peer again (it comes back as a new peer)
    heartbeatTracker.setSeen("worker-1", mockClock.getTime());
    REQUIRE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));
    mockClock.advanceTime(Settings::HEARTBEAT_TIMEOUT_MSEC - 1ms);
    REQUIRE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Every message moves the expiry of the peer",
                 "[HeartbeatTracker][testRefresh]")
{
    // hear from the peer every heartbeat period (it never expires)
    heartbeatTracker.setSeen("worker-1", mockClock.getTime());
    for (size_t beat = 0; beat < 20; ++beat) {
        CAPTURE(beat);
        mockClock.advanceTime(Settings::HEARTBEAT_PERIOD_MSEC);
        REQUIRE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));
        REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()).empty());
        heartbeatTracker.setSeen("worker-1", mockClock.getTime());
    }

    // let it fall silent (it expires one timeout after the last message)
    mockClock.advanceTime(Settings::HEARTBEAT_TIMEOUT_MSEC - 1ms);
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()).empty());
    mockClock.advanceTime(1ms);
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()).size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Older time of a late call does not shorten the life of a peer",
                 "[HeartbeatTracker][testOlderTime]")
{
    // hear from the peer and then get a call with an older time
    const std::chrono::milliseconds heardTime = mockClock.getTime();
    heartbeatTracker.setSeen("worker-1", heardTime);
    heartbeatTracker.setSeen("worker-1", heardTime - Settings::HEARTBEAT_PERIOD_MSEC);

    // check that the newer time counts
    REQUIRE(
        heartbeatTracker.getAlive("worker-1", heardTime + Settings::HEARTBEAT_TIMEOUT_MSEC - 1ms));
    REQUIRE_FALSE(
        heartbeatTracker.getAlive("worker-1", heardTime + Settings::HEARTBEAT_TIMEOUT_MSEC));

    // check with a time before the message (the peer does not expire)
    REQUIRE(heartbeatTracker.getAlive("worker-1", heardTime - Settings::HEARTBEAT_PERIOD_MSEC));
    REQUIRE(heartbeatTracker.getExpiredPeers(heardTime - Settings::HEARTBEAT_PERIOD_MSEC).empty());
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Only the silent peers expire and they come in name order",
                 "[HeartbeatTracker][testSeveralPeers]")
{
    // hear from c and a now and from b and d one and two periods later
    heartbeatTracker.setSeen("c", mockClock.getTime());
    heartbeatTracker.setSeen("a", mockClock.getTime());
    mockClock.advanceTime(Settings::HEARTBEAT_PERIOD_MSEC);
    heartbeatTracker.setSeen("b", mockClock.getTime());
    mockClock.advanceTime(Settings::HEARTBEAT_PERIOD_MSEC);
    heartbeatTracker.setSeen("d", mockClock.getTime());

    // expire a and c one timeout after their message
    mockClock.advanceTime(Settings::HEARTBEAT_TIMEOUT_MSEC - 2 * Settings::HEARTBEAT_PERIOD_MSEC);
    const std::vector<std::string> expectedFirstPeers = {"a", "c"};
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()) == expectedFirstPeers);
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(2));
    REQUIRE(heartbeatTracker.getAlive("b", mockClock.getTime()));
    REQUIRE(heartbeatTracker.getAlive("d", mockClock.getTime()));

    // expire the rest later
    mockClock.advanceTime(2 * Settings::HEARTBEAT_PERIOD_MSEC);
    const std::vector<std::string> expectedSecondPeers = {"b", "d"};
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime()) == expectedSecondPeers);
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Removed peer does not expire",
                 "[HeartbeatTracker][testRemovePeer]")
{
    // remove a peer that left on purpose
    heartbeatTracker.setSeen("worker-1", mockClock.getTime());
    heartbeatTracker.setSeen("worker-2", mockClock.getTime());
    heartbeatTracker.removePeer("worker-1");
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(1));
    REQUIRE_FALSE(heartbeatTracker.getAlive("worker-1", mockClock.getTime()));

    // expire only the other peer
    mockClock.advanceTime(Settings::HEARTBEAT_TIMEOUT_MSEC);
    REQUIRE(heartbeatTracker.getExpiredPeers(mockClock.getTime())
            == std::vector<std::string>({"worker-2"}));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Empty peer name and peers of similar names are separate peers",
                 "[HeartbeatTracker][testPeerNames]")
{
    // compare the names byte by byte
    heartbeatTracker.setSeen("", mockClock.getTime());
    heartbeatTracker.setSeen("w", mockClock.getTime());
    heartbeatTracker.setSeen("W", mockClock.getTime());
    REQUIRE(heartbeatTracker.getPeerCount() == static_cast<size_t>(3));
    REQUIRE(heartbeatTracker.getAlive("", mockClock.getTime()));
    REQUIRE_FALSE(heartbeatTracker.getAlive("ww", mockClock.getTime()));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Zero timeout expires every peer at once and a negative one becomes zero",
                 "[HeartbeatTracker][testZeroTimeout]")
{
    // hear from a peer of a zero timeout (it is silent for the timeout already)
    HeartbeatTracker::HeartbeatTracker zeroTracker(0ms);
    zeroTracker.setSeen("worker-1", mockClock.getTime());
    REQUIRE_FALSE(zeroTracker.getAlive("worker-1", mockClock.getTime()));
    REQUIRE(zeroTracker.getExpiredPeers(mockClock.getTime()).size() == static_cast<size_t>(1));

    // check that a negative timeout acts as zero
    HeartbeatTracker::HeartbeatTracker negativeTracker(-Settings::HEARTBEAT_PERIOD_MSEC);
    REQUIRE(negativeTracker.getHeartbeatTimeout() == 0ms);
    negativeTracker.setSeen("worker-1", mockClock.getTime());
    REQUIRE_FALSE(negativeTracker.getAlive("worker-1", mockClock.getTime()));
    REQUIRE(negativeTracker.getExpiredPeers(mockClock.getTime()).size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestHeartbeatTracker,
                 "Worker and server that send each other heartbeats notice when the other stops",
                 "[HeartbeatTracker][testPeerExchange]")
{
    // let both sides send a heartbeat every period (the worker stops first)
    static constexpr int workerBeatCount = 5;
    static constexpr int serverBeatCount = 8;
    HeartbeatTracker::HeartbeatTracker serverTracker;
    HeartbeatTracker::HeartbeatTracker workerTracker;
    const std::chrono::milliseconds startTime = mockClock.getTime();
    const std::chrono::milliseconds workerStopTime = startTime
                                                     + workerBeatCount
                                                           * Settings::HEARTBEAT_PERIOD_MSEC;
    const std::chrono::milliseconds serverStopTime = startTime
                                                     + serverBeatCount
                                                           * Settings::HEARTBEAT_PERIOD_MSEC;
    const std::chrono::milliseconds endTime = serverStopTime + Settings::HEARTBEAT_TIMEOUT_MSEC
                                              + Settings::HEARTBEAT_PERIOD_MSEC;
    std::chrono::milliseconds workerExpiryTime = std::chrono::milliseconds::zero();
    std::chrono::milliseconds serverExpiryTime = std::chrono::milliseconds::zero();
    size_t workerExpiryCount = 0;
    size_t serverExpiryCount = 0;
    while (mockClock.getTime() < endTime) {
        // send the heartbeats of the running sides
        CAPTURE(mockClock.getTime().count());
        if (mockClock.getTime() < workerStopTime) {
            serverTracker.setSeen("worker", mockClock.getTime());
        }
        if (mockClock.getTime() < serverStopTime) {
            workerTracker.setSeen("server", mockClock.getTime());
        }

        // check for silence on both sides
        const std::vector<std::string> serverExpiredPeers = serverTracker.getExpiredPeers(
            mockClock.getTime());
        const std::vector<std::string> workerExpiredPeers = workerTracker.getExpiredPeers(
            mockClock.getTime());
        if (!serverExpiredPeers.empty()) {
            REQUIRE(serverExpiredPeers == std::vector<std::string>({"worker"}));
            workerExpiryTime = mockClock.getTime();
            ++workerExpiryCount;
        }
        if (!workerExpiredPeers.empty()) {
            REQUIRE(workerExpiredPeers == std::vector<std::string>({"server"}));
            serverExpiryTime = mockClock.getTime();
            ++serverExpiryCount;
        }
        mockClock.advanceTime(Settings::HEARTBEAT_PERIOD_MSEC);
    }

    // check that each side noticed the other once (at the first check one timeout after its last beat)
    const std::chrono::milliseconds workerDeadline = workerStopTime
                                                     - Settings::HEARTBEAT_PERIOD_MSEC
                                                     + Settings::HEARTBEAT_TIMEOUT_MSEC;
    const std::chrono::milliseconds serverDeadline = serverStopTime
                                                     - Settings::HEARTBEAT_PERIOD_MSEC
                                                     + Settings::HEARTBEAT_TIMEOUT_MSEC;
    REQUIRE(workerExpiryCount == static_cast<size_t>(1));
    REQUIRE(serverExpiryCount == static_cast<size_t>(1));
    REQUIRE(workerExpiryTime >= workerDeadline);
    REQUIRE(workerExpiryTime < workerDeadline + Settings::HEARTBEAT_PERIOD_MSEC);
    REQUIRE(serverExpiryTime >= serverDeadline);
    REQUIRE(serverExpiryTime < serverDeadline + Settings::HEARTBEAT_PERIOD_MSEC);
}
