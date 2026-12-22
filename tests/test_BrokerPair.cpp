#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../apps/jobq/include/BrokerPair.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../core/include/Definitions.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/ReactorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Row of the transition table: role, events to the start state, tested event and its outcome.
 */
struct TransitionRow
{
    BrokerPair::PairRoleType pairRoleType;              // role of the pair
    std::vector<BrokerPair::PairEventType> setupEvents; // events that lead to the start state
    JobqDefinitions::PairStateType startStateType;      // state before the tested event
    BrokerPair::PairEventType pairEventType; // tested event, a peer event or a client request
    std::chrono::milliseconds eventTime;     // time of the tested event
    JobqDefinitions::PairStateType expectedStateType; // state after the event
    BrokerPair::PairResultType expectedResultType;    // result of the event
};

/*
 * Peer state that a raw subscriber read from the state publisher of a pair.
 */
struct ReceivedPeerState
{
    JobqDefinitions::PairStateType pairStateType
        = JobqDefinitions::PairStateType::UNKNOWN; // state in the message
    std::string brokerName;                        // name of the broker in the message
    uint64_t sequence = 0;                         // sequence of the publication
};

class MockReactorHandler final : public ReactorHandler::ReactorHandler
{
public:
    /*
     * Mock reactor handler that hands the messages of its pairs to them.
     */
    MockReactorHandler()
        : ReactorHandler::ReactorHandler()
        , pairs()
    {}
    ~MockReactorHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockReactorHandler(const MockReactorHandler &) = delete;
    MockReactorHandler &operator=(const MockReactorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockReactorHandler(MockReactorHandler &&) = delete;
    MockReactorHandler &operator=(MockReactorHandler &&) = delete;

public:
    /*
     * Hand a message to the pair that owns the socket.
     */
    void onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames) final
    {
        // find the owner
        std::for_each(this->pairs.cbegin(),
                      this->pairs.cend(),
                      [socketIndex, &frames](BrokerPair::BrokerPair *brokerPair) {
                          if (brokerPair->getOwnSocket(socketIndex)) {
                              brokerPair->onReceivedMessage(frames);
                          }
                      });
    }

    /*
     * Publish the states of the pairs.
     */
    void maintain(const std::chrono::milliseconds currentTime) final
    {
        // let every pair publish
        std::for_each(this->pairs.cbegin(),
                      this->pairs.cend(),
                      [currentTime](BrokerPair::BrokerPair *brokerPair) {
                          brokerPair->maintain(currentTime);
                      });
    }

public:
    std::vector<BrokerPair::BrokerPair *> pairs; // pairs of the test
};

class TestBrokerPair
{
public:
    /*
     * Broker pair test fixture.
     */
    TestBrokerPair()
        : mockClock(1000ms)
        , context(nullptr)
    {
        // initialize the context
        this->context.reset(new Context::Context());
    }
    ~TestBrokerPair()
    {
        // close the context
        this->context.reset(nullptr);
    }

    /*
     * Lead a pair to a state with the events of a row.
     */
    static void reachState(BrokerPair::BrokerPair &brokerPair,
                           const std::vector<BrokerPair::PairEventType> &pairEventTypes,
                           const std::chrono::milliseconds time)
    {
        // run the events
        std::for_each(pairEventTypes.cbegin(),
                      pairEventTypes.cend(),
                      [&brokerPair, time](const BrokerPair::PairEventType pairEventType) {
                          [[maybe_unused]] const BrokerPair::PairResultType pairResultType
                              = brokerPair.handleEvent(pairEventType, time);
                      });
    }

    /*
     * Get the five events of the state machine.
     */
    [[nodiscard]] static std::vector<BrokerPair::PairEventType> getEventTypes()
    {
        // four peer states and a client request
        return {BrokerPair::PairEventType::PEER_PRIMARY,
                BrokerPair::PairEventType::PEER_BACKUP,
                BrokerPair::PairEventType::PEER_ACTIVE,
                BrokerPair::PairEventType::PEER_PASSIVE,
                BrokerPair::PairEventType::CLIENT_REQUEST};
    }

    /*
     * Move the clock and let the pair publish until the raw subscriber got a peer state, decode it.
     */
    [[nodiscard]] bool readPeerState(Socket::Socket &manualSubscriber,
                                     BrokerPair::BrokerPair &brokerPair,
                                     ReceivedPeerState &receivedPeerState)
    {
        // wait for a publication of the topic
        std::vector<zmq::message_t> frames;
        const bool received
            = TestSupport::waitFor(this->mockClock,
                                   1ms,
                                   [this, &manualSubscriber, &brokerPair, &frames]() {
                                       if (manualSubscriber.receive(frames, true)
                                           == Definitions::SocketStatusType::RECEIVED) {
                                           return true;
                                       }
                                       brokerPair.maintain(this->mockClock.getTime());
                                       return false;
                                   });
        if (!received || frames.size() != 2) {
            return false;
        }

        // decode the envelope and the peer state
        Envelope::Envelope envelope;
        if (Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
                != Definitions::MessageStatusType::DECODED
            || envelope.getMessageType()
                   != JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::PEER_STATE)) {
            return false;
        }
        const JobqMessages::PeerStateMessage peerStateMessage(envelope.getBody().data(),
                                                              envelope.getBody().size());
        receivedPeerState.pairStateType = peerStateMessage.getPairStateType();
        receivedPeerState.brokerName = peerStateMessage.getBrokerName();
        receivedPeerState.sequence = envelope.getRequestId();
        return peerStateMessage.getValid();
    }

    /*
     * Move the clock by a peer state period per step and run the pairs until the condition holds.
     */
    [[nodiscard]] bool waitForPairs(MockReactorHandler &reactorHandler,
                                    Reactor::Reactor &reactor,
                                    const std::function<bool()> &condition)
    {
        // publish, receive and check at every step
        return TestSupport::waitFor(this->mockClock,
                                    JobqSettings::PEER_STATE_PERIOD_MSEC,
                                    [this, &reactorHandler, &reactor, &condition]() {
                                        reactorHandler.maintain(this->mockClock.getTime());
                                        [[maybe_unused]] const Poller::PollStatusType pollStatusType
                                            = reactor.runOnce(1ms);
                                        return condition();
                                    });
    }

    // delete copy and move operators
    TestBrokerPair(const TestBrokerPair &other) = delete;
    TestBrokerPair &operator=(const TestBrokerPair &other) = delete;
    TestBrokerPair(TestBrokerPair &&other) noexcept = delete;
    TestBrokerPair &operator=(TestBrokerPair &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;            // clock of the pairs
    std::unique_ptr<Context::Context> context; // context of the sockets
};

} // namespace

TEST_CASE_METHOD(TestBrokerPair,
                 "Converters of the pair names are symmetric",
                 "[BrokerPair][testConverters]")
{
    // roles
    const std::vector<BrokerPair::PairRoleType> pairRoleTypes = {BrokerPair::PairRoleType::SINGLE,
                                                                 BrokerPair::PairRoleType::PRIMARY,
                                                                 BrokerPair::PairRoleType::BACKUP};
    std::for_each(pairRoleTypes.cbegin(),
                  pairRoleTypes.cend(),
                  [](const BrokerPair::PairRoleType pairRoleType) {
                      REQUIRE(BrokerPair::toPairRoleType(BrokerPair::fromPairRoleType(pairRoleType))
                              == pairRoleType);
                  });
    REQUIRE(BrokerPair::fromPairRoleType(BrokerPair::PairRoleType::UNKNOWN) == "UNKNOWN");
    REQUIRE(BrokerPair::toPairRoleType("MIDDLE") == BrokerPair::PairRoleType::UNKNOWN);
    REQUIRE(BrokerPair::toPairRoleType("") == BrokerPair::PairRoleType::UNKNOWN);

    // events
    const std::vector<BrokerPair::PairEventType> pairEventTypes = getEventTypes();
    std::for_each(pairEventTypes.cbegin(),
                  pairEventTypes.cend(),
                  [](const BrokerPair::PairEventType pairEventType) {
                      REQUIRE(
                          BrokerPair::toPairEventType(BrokerPair::fromPairEventType(pairEventType))
                          == pairEventType);
                  });
    REQUIRE(BrokerPair::fromPairEventType(BrokerPair::PairEventType::UNKNOWN) == "UNKNOWN");
    REQUIRE(BrokerPair::toPairEventType("peer_primary") == BrokerPair::PairEventType::UNKNOWN);

    // results
    const std::vector<BrokerPair::PairResultType> pairResultTypes
        = {BrokerPair::PairResultType::ACCEPTED,
           BrokerPair::PairResultType::REFUSED,
           BrokerPair::PairResultType::FATAL};
    std::for_each(pairResultTypes.cbegin(),
                  pairResultTypes.cend(),
                  [](const BrokerPair::PairResultType pairResultType) {
                      REQUIRE(BrokerPair::toPairResultType(
                                  BrokerPair::fromPairResultType(pairResultType))
                              == pairResultType);
                  });
    REQUIRE(BrokerPair::fromPairResultType(BrokerPair::PairResultType::UNKNOWN) == "UNKNOWN");
    REQUIRE(BrokerPair::toPairResultType("DENIED") == BrokerPair::PairResultType::UNKNOWN);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Pair starts in the state of its role",
                 "[BrokerPair][testInitialState]")
{
    // primary
    BrokerPair::BrokerPair primary(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::PRIMARY,
                                   "primary");
    REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::PRIMARY);
    REQUIRE(primary.getPairRoleType() == BrokerPair::PairRoleType::PRIMARY);
    REQUIRE_FALSE(primary.getActive());
    REQUIRE_FALSE(primary.getFatal());
    REQUIRE(primary.getPeerSeenTime() == 0ms);
    REQUIRE(primary.getStateEndpoint().empty());

    // backup
    BrokerPair::BrokerPair backup(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::BACKUP);
    REQUIRE_FALSE(backup.getActive());

    // single
    BrokerPair::BrokerPair single(*context, mockClock, BrokerPair::PairRoleType::SINGLE, "single");
    REQUIRE(single.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(single.getActive());

    // a pair without a role has no state and no state machine
    BrokerPair::BrokerPair unknown(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::UNKNOWN,
                                   "unknown");
    REQUIRE(unknown.getPairStateType() == JobqDefinitions::PairStateType::UNKNOWN);
    REQUIRE(unknown.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, 1000ms)
            == BrokerPair::PairResultType::UNKNOWN);
    REQUIRE_FALSE(unknown.getActive());
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Pair follows every transition of the Binary Star table",
                 "[BrokerPair][testTransitionTable]")
{
    // the peer was heard once, the tested event comes soon after or after the silence timeout
    static constexpr std::chrono::milliseconds peerHeardTime = 5000ms;
    static constexpr std::chrono::milliseconds recentTime = peerHeardTime + 100ms;
    const std::chrono::milliseconds silentTime = peerHeardTime
                                                 + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC;
    const std::vector<BrokerPair::PairEventType> toActive = {BrokerPair::PairEventType::PEER_BACKUP};
    const std::vector<BrokerPair::PairEventType> toPassive = {
        BrokerPair::PairEventType::PEER_ACTIVE};
    const std::vector<BrokerPair::PairEventType> none;

    // the table: every state with every event
    const std::vector<TransitionRow> rows = {
        // primary
        {BrokerPair::PairRoleType::PRIMARY,
         none,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairEventType::PEER_BACKUP,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::PRIMARY,
         none,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairEventType::PEER_ACTIVE,
         recentTime,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::PRIMARY,
         none,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairEventType::PEER_PASSIVE,
         recentTime,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::PRIMARY,
         none,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairEventType::PEER_PRIMARY,
         recentTime,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairResultType::FATAL},
        {BrokerPair::PairRoleType::PRIMARY,
         none,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         1000ms + 1ms,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairResultType::REFUSED},
        {BrokerPair::PairRoleType::PRIMARY,
         none,
         JobqDefinitions::PairStateType::PRIMARY,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         1000ms + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},

        // backup
        {BrokerPair::PairRoleType::BACKUP,
         none,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairEventType::PEER_PRIMARY,
         recentTime,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::BACKUP,
         none,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairEventType::PEER_ACTIVE,
         recentTime,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::BACKUP,
         none,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairEventType::PEER_PASSIVE,
         recentTime,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::BACKUP,
         none,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairEventType::PEER_BACKUP,
         recentTime,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairResultType::FATAL},
        {BrokerPair::PairRoleType::BACKUP,
         none,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         1000ms + 1ms,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairResultType::REFUSED},
        {BrokerPair::PairRoleType::BACKUP,
         none,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         1000ms + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC * 10,
         JobqDefinitions::PairStateType::BACKUP,
         BrokerPair::PairResultType::REFUSED},

        // active, reached from the primary
        {BrokerPair::PairRoleType::PRIMARY,
         toActive,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairEventType::PEER_ACTIVE,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::FATAL},
        {BrokerPair::PairRoleType::PRIMARY,
         toActive,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairEventType::PEER_PRIMARY,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::PRIMARY,
         toActive,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairEventType::PEER_BACKUP,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::PRIMARY,
         toActive,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairEventType::PEER_PASSIVE,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::PRIMARY,
         toActive,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},

        // passive, reached from the backup
        {BrokerPair::PairRoleType::BACKUP,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::PEER_PRIMARY,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::BACKUP,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::PEER_BACKUP,
         recentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::BACKUP,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::PEER_ACTIVE,
         recentTime,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairResultType::ACCEPTED},
        {BrokerPair::PairRoleType::BACKUP,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::PEER_PASSIVE,
         recentTime,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairResultType::FATAL},
        {BrokerPair::PairRoleType::BACKUP,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         recentTime,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairResultType::REFUSED},
        {BrokerPair::PairRoleType::BACKUP,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         silentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},

        // passive, reached from the primary
        {BrokerPair::PairRoleType::PRIMARY,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         recentTime,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairResultType::REFUSED},
        {BrokerPair::PairRoleType::PRIMARY,
         toPassive,
         JobqDefinitions::PairStateType::PASSIVE,
         BrokerPair::PairEventType::CLIENT_REQUEST,
         silentTime,
         JobqDefinitions::PairStateType::ACTIVE,
         BrokerPair::PairResultType::ACCEPTED},
    };

    // run every row on a new pair
    Context::Context &testContext = *context;
    const MockClock::MockClock &testClock = mockClock;
    std::for_each(rows.cbegin(), rows.cend(), [&testContext, &testClock](const TransitionRow &row) {
        const std::string rowText = std::string(BrokerPair::fromPairRoleType(row.pairRoleType))
                                    + " "
                                    + std::string(
                                        JobqDefinitions::getPairStateTypeText(row.startStateType))
                                    + " "
                                    + std::string(BrokerPair::fromPairEventType(row.pairEventType))
                                    + " at " + std::to_string(row.eventTime.count()) + " ms";
        CAPTURE(rowText);
        BrokerPair::BrokerPair brokerPair(testContext, testClock, row.pairRoleType, "broker");
        reachState(brokerPair, row.setupEvents, peerHeardTime);
        REQUIRE(brokerPair.getPairStateType() == row.startStateType);

        // the event gives its result and its state
        REQUIRE(brokerPair.handleEvent(row.pairEventType, row.eventTime) == row.expectedResultType);
        REQUIRE(brokerPair.getPairStateType() == row.expectedStateType);
        REQUIRE(brokerPair.getFatal()
                == (row.expectedResultType == BrokerPair::PairResultType::FATAL));
        REQUIRE(brokerPair.getActive()
                == (row.expectedStateType == JobqDefinitions::PairStateType::ACTIVE
                    && row.expectedResultType != BrokerPair::PairResultType::FATAL));
    });
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Passive broker takes over after the silence timeout and a client",
                 "[BrokerPair][testSilenceTimeout]")
{
    // the backup hears the active primary at 2000 ms
    mockClock.setTime(2000ms);
    BrokerPair::BrokerPair backup(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");
    REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);
    REQUIRE(backup.getPeerSeenTime() == 2000ms);

    // silence alone changes nothing, a time passes without a client
    mockClock.advanceTime(JobqSettings::PEER_SILENCE_TIMEOUT_MSEC * 5);
    backup.maintain(mockClock.getTime());
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);

    // one millisecond before the timeout the client is refused, at the timeout it takes over
    REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    const std::chrono::milliseconds heardTime = mockClock.getTime();
    REQUIRE(backup.onClientRequest(heardTime + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC - 1ms)
            == BrokerPair::PairResultType::REFUSED);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);
    REQUIRE(backup.onClientRequest(heardTime + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC)
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(backup.getActive());

    // an active broker serves every later client
    REQUIRE(backup.onClientRequest(heardTime + 1ms) == BrokerPair::PairResultType::ACCEPTED);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Peer state heard again restarts the silence",
                 "[BrokerPair][testSilenceRestarts]")
{
    // the passive backup hears its peer every second and refuses every client
    BrokerPair::BrokerPair backup(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");
    std::chrono::milliseconds time = 1000ms;
    for (size_t period = 0; period < 20; ++period) {
        CAPTURE(period);
        REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, time)
                == BrokerPair::PairResultType::ACCEPTED);
        REQUIRE(backup.onClientRequest(time + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC - 1ms)
                == BrokerPair::PairResultType::REFUSED);
        time += JobqSettings::PEER_STATE_PERIOD_MSEC;
    }
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);
    REQUIRE(backup.getPeerSeenTime() == time - JobqSettings::PEER_STATE_PERIOD_MSEC);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Primary that never heard its peer waits for the silence timeout",
                 "[BrokerPair][testPrimaryAlone]")
{
    // the primary starts at 1000 ms
    BrokerPair::BrokerPair primary(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::PRIMARY,
                                   "primary");

    // a client that arrives at once is refused, the backup may be active
    REQUIRE(primary.onClientRequest(1000ms) == BrokerPair::PairResultType::REFUSED);
    REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::PRIMARY);

    // a client after the silence timeout turns it active
    REQUIRE(primary.onClientRequest(1000ms + JobqSettings::PEER_SILENCE_TIMEOUT_MSEC)
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(primary.getPeerSeenTime() == 0ms);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Two active or two passive brokers are fatal and stay fatal",
                 "[BrokerPair][testFatal]")
{
    // two actives
    BrokerPair::BrokerPair active(*context, mockClock, BrokerPair::PairRoleType::PRIMARY, "primary");
    REQUIRE(active.handleEvent(BrokerPair::PairEventType::PEER_BACKUP, 2000ms)
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(active.getActive());
    REQUIRE(active.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, 2100ms)
            == BrokerPair::PairResultType::FATAL);
    REQUIRE(active.getFatal());
    REQUIRE_FALSE(active.getActive());

    // a fatal pair refuses to move: every later event is fatal and the state stays
    REQUIRE(active.handleEvent(BrokerPair::PairEventType::PEER_PRIMARY, 2200ms)
            == BrokerPair::PairResultType::FATAL);
    REQUIRE(active.onClientRequest(2300ms) == BrokerPair::PairResultType::FATAL);
    REQUIRE(active.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);

    // two passives
    BrokerPair::BrokerPair passive(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");
    REQUIRE(passive.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, 2000ms)
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(passive.handleEvent(BrokerPair::PairEventType::PEER_PASSIVE, 2100ms)
            == BrokerPair::PairResultType::FATAL);
    REQUIRE(passive.getFatal());
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Single broker is always active and every event is accepted",
                 "[BrokerPair][testSingle]")
{
    // every event of the machine leaves a single broker active
    BrokerPair::BrokerPair single(*context, mockClock, BrokerPair::PairRoleType::SINGLE, "single");
    const std::vector<BrokerPair::PairEventType> pairEventTypes = getEventTypes();
    std::for_each(pairEventTypes.cbegin(),
                  pairEventTypes.cend(),
                  [&single](const BrokerPair::PairEventType pairEventType) {
                      REQUIRE(single.handleEvent(pairEventType, 1ms)
                              == BrokerPair::PairResultType::ACCEPTED);
                      REQUIRE(single.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
                      REQUIRE(single.getActive());
                      REQUIRE_FALSE(single.getFatal());
                  });
    REQUIRE(single.handleEvent(BrokerPair::PairEventType::UNKNOWN, 1ms)
            == BrokerPair::PairResultType::UNKNOWN);

    // it opens nothing and gets true, even without endpoints
    MockReactorHandler reactorHandler;
    Reactor::Reactor reactor(reactorHandler, mockClock);
    REQUIRE(
        single.open(reactor, "", "", SocketOptions::SocketOptions(), SocketOptions::SocketOptions()));
    REQUIRE(single.getStateEndpoint().empty());
    REQUIRE_FALSE(single.getOwnSocket(0));
    single.maintain(5000ms);
    single.close();
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Unknown event is no event of the machine",
                 "[BrokerPair][testUnknownEvent]")
{
    // the unknown event changes nothing, not even the time the peer was heard
    BrokerPair::BrokerPair primary(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::PRIMARY,
                                   "primary");
    REQUIRE(primary.handleEvent(BrokerPair::PairEventType::UNKNOWN, 1ms)
            == BrokerPair::PairResultType::UNKNOWN);
    REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::PRIMARY);
    REQUIRE(primary.getPeerSeenTime() == 0ms);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Pair refuses missing endpoints and endpoints that are bound",
                 "[BrokerPair][testOpenFailures]")
{
    // the pairs of the test share one reactor
    MockReactorHandler reactorHandler;
    Reactor::Reactor reactor(reactorHandler, mockClock);

    // the endpoints are needed
    const std::string peerEndpoint = TestSupport::getUniqueInprocEndpoint("pair-missing-peer");
    const std::string stateEndpoint = TestSupport::getUniqueInprocEndpoint("pair-missing-state");
    const std::string emptyEndpoint;
    BrokerPair::BrokerPair noEndpoints(*context,
                                       mockClock,
                                       BrokerPair::PairRoleType::PRIMARY,
                                       "primary");
    REQUIRE_FALSE(noEndpoints.open(reactor,
                                   emptyEndpoint,
                                   peerEndpoint,
                                   SocketOptions::SocketOptions(),
                                   SocketOptions::SocketOptions()));
    REQUIRE_FALSE(noEndpoints.open(reactor,
                                   stateEndpoint,
                                   emptyEndpoint,
                                   SocketOptions::SocketOptions(),
                                   SocketOptions::SocketOptions()));
    REQUIRE_FALSE(noEndpoints.getOwnSocket(0));

    // a role is needed
    BrokerPair::BrokerPair noRole(*context, mockClock, BrokerPair::PairRoleType::UNKNOWN, "none");
    REQUIRE_FALSE(noRole.open(reactor,
                              stateEndpoint,
                              peerEndpoint,
                              SocketOptions::SocketOptions(),
                              SocketOptions::SocketOptions()));

    // the state endpoint is bound once, a third pair binds the peer so that no connection waits
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pair-bound");
    const std::string thirdEndpoint = TestSupport::getUniqueInprocEndpoint("pair-third");
    BrokerPair::BrokerPair first(*context, mockClock, BrokerPair::PairRoleType::PRIMARY, "first");
    REQUIRE(first.open(reactor,
                       endpoint,
                       thirdEndpoint,
                       SocketOptions::SocketOptions(),
                       SocketOptions::SocketOptions()));
    BrokerPair::BrokerPair third(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "third");
    REQUIRE(third.open(reactor,
                       thirdEndpoint,
                       endpoint,
                       SocketOptions::SocketOptions(),
                       SocketOptions::SocketOptions()));
    BrokerPair::BrokerPair second(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "second");
    REQUIRE_FALSE(second.open(reactor,
                              endpoint,
                              TestSupport::getUniqueInprocEndpoint("pair-peer"),
                              SocketOptions::SocketOptions(),
                              SocketOptions::SocketOptions()));
    REQUIRE_FALSE(second.getOwnSocket(0));

    // an open pair does not open again
    REQUIRE_FALSE(first.open(reactor,
                             TestSupport::getUniqueInprocEndpoint("pair-again"),
                             peerEndpoint,
                             SocketOptions::SocketOptions(),
                             SocketOptions::SocketOptions()));
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Two pairs exchange their states and settle on one active broker",
                 "[BrokerPair][testPairExchange]")
{
    // a primary and a backup publish to each other over inproc
    const std::string primaryEndpoint = TestSupport::getUniqueInprocEndpoint("pair-primary");
    const std::string backupEndpoint = TestSupport::getUniqueInprocEndpoint("pair-backup");
    MockReactorHandler reactorHandler;
    Reactor::Reactor reactor(reactorHandler, mockClock);
    BrokerPair::BrokerPair primary(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::PRIMARY,
                                   "primary");
    BrokerPair::BrokerPair backup(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");
    reactorHandler.pairs = {&primary, &backup};
    REQUIRE(primary.open(reactor,
                         primaryEndpoint,
                         backupEndpoint,
                         SocketOptions::SocketOptions(),
                         SocketOptions::SocketOptions()));
    REQUIRE(backup.open(reactor,
                        backupEndpoint,
                        primaryEndpoint,
                        SocketOptions::SocketOptions(),
                        SocketOptions::SocketOptions()));
    REQUIRE(primary.getStateEndpoint() == primaryEndpoint);
    REQUIRE(primary.getOwnSocket(0));
    REQUIRE(backup.getOwnSocket(1));
    REQUIRE_FALSE(primary.getOwnSocket(1));

    // the backup state turns the primary active, the active state turns the backup passive
    REQUIRE(waitForPairs(reactorHandler, reactor, [&primary, &backup]() {
        return primary.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE
               && backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE;
    }));
    REQUIRE(primary.getActive());
    REQUIRE_FALSE(backup.getActive());
    REQUIRE_FALSE(primary.getFatal());
    REQUIRE_FALSE(backup.getFatal());
    REQUIRE(primary.getPeerSeenTime() > 0ms);
    REQUIRE(backup.getPeerSeenTime() > 0ms);

    // a client of the passive backup is refused while the primary publishes
    REQUIRE(backup.onClientRequest(mockClock.getTime()) == BrokerPair::PairResultType::REFUSED);

    // the primary goes silent: its pair stops publishing, a client of the backup takes it over
    const std::chrono::milliseconds killTime = mockClock.getTime();
    mockClock.advanceTime(JobqSettings::PEER_SILENCE_TIMEOUT_MSEC);
    backup.maintain(mockClock.getTime());
    REQUIRE(backup.onClientRequest(mockClock.getTime()) == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(mockClock.getTime() - killTime >= JobqSettings::PEER_SILENCE_TIMEOUT_MSEC);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Pair publishes its state at once after a change and then every period",
                 "[BrokerPair][testPublication]")
{
    // the peer of the primary is a PUB that never publishes
    const std::string peerEndpoint = TestSupport::getUniqueInprocEndpoint("pair-silent-peer");
    Socket::Socket silentPeer(*context, Definitions::SocketType::PUB, "silent peer");
    REQUIRE(silentPeer.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(silentPeer.bind(peerEndpoint) == Definitions::SocketStatusType::BOUND);

    // a manual subscriber reads the peer states of the pair
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pair-publication");
    MockReactorHandler reactorHandler;
    Reactor::Reactor reactor(reactorHandler, mockClock);
    BrokerPair::BrokerPair primary(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::PRIMARY,
                                   "primary");
    REQUIRE(primary.open(reactor,
                         endpoint,
                         peerEndpoint,
                         SocketOptions::SocketOptions(),
                         SocketOptions::SocketOptions()));
    Socket::Socket manualSubscriber(*context, Definitions::SocketType::SUB, "manual");
    REQUIRE(manualSubscriber.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualSubscriber.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(manualSubscriber.subscribe(JobqDefinitions::PEER_STATE_TOPIC)
            == Definitions::SocketStatusType::OPENED);

    // the first state is the start state
    ReceivedPeerState first;
    REQUIRE(readPeerState(manualSubscriber, primary, first));
    REQUIRE(first.pairStateType == JobqDefinitions::PairStateType::PRIMARY);
    REQUIRE(first.brokerName == "primary");

    // a change is published without waiting for the period
    REQUIRE(primary.handleEvent(BrokerPair::PairEventType::PEER_BACKUP, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    ReceivedPeerState second;
    REQUIRE(readPeerState(manualSubscriber, primary, second));
    REQUIRE(second.pairStateType == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(second.sequence > first.sequence);

    // nothing more before the period is over
    primary.maintain(mockClock.getTime());
    std::vector<zmq::message_t> frames;
    REQUIRE(manualSubscriber.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // the same state again after the period
    mockClock.advanceTime(JobqSettings::PEER_STATE_PERIOD_MSEC);
    ReceivedPeerState third;
    REQUIRE(readPeerState(manualSubscriber, primary, third));
    REQUIRE(third.pairStateType == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(third.sequence == second.sequence + 1);
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Pair ignores publications that are no peer state",
                 "[BrokerPair][testForeignPublication]")
{
    // a backup that waits for its peer
    BrokerPair::BrokerPair backup(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");

    // wrong topic
    const JobqMessages::PeerStateMessage activeState(JobqDefinitions::PairStateType::ACTIVE,
                                                     "primary");
    Envelope::Envelope envelope(JobqDefinitions::fromMessageType(
                                    JobqDefinitions::MessageType::PEER_STATE),
                                1,
                                mockClock.getWallTime(),
                                activeState.getBytes());
    backup.onReceivedPublication("jobq.other", envelope);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::BACKUP);

    // wrong message type
    Envelope::Envelope wrongType(JobqDefinitions::fromMessageType(
                                     JobqDefinitions::MessageType::STATISTICS),
                                 1,
                                 mockClock.getWallTime(),
                                 activeState.getBytes());
    backup.onReceivedPublication(std::string(JobqDefinitions::PEER_STATE_TOPIC), wrongType);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::BACKUP);

    // body that is no peer state
    Envelope::Envelope wrongBody(JobqDefinitions::fromMessageType(
                                     JobqDefinitions::MessageType::PEER_STATE),
                                 1,
                                 mockClock.getWallTime(),
                                 std::vector<uint8_t>({0xC1, 0x00, 0x7F}));
    backup.onReceivedPublication(std::string(JobqDefinitions::PEER_STATE_TOPIC), wrongBody);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::BACKUP);
    REQUIRE(backup.getPeerSeenTime() == 0ms);

    // the real one is taken
    backup.onReceivedPublication(std::string(JobqDefinitions::PEER_STATE_TOPIC), envelope);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);

    // a gap is harmless
    backup.onReceivedGap(std::string(JobqDefinitions::PEER_STATE_TOPIC), 2, 5);
    REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);
    REQUIRE_FALSE(backup.getFatal());
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Restarted primary beside a passive backup settles in every delivery order",
                 "[BrokerPair][testRestartOrders]")
{
    // the backup was passive when the primary died and no client asked it since
    static constexpr size_t orderCount = 2;
    for (size_t order = 0; order < orderCount; ++order) {
        CAPTURE(order);
        BrokerPair::BrokerPair backup(*context,
                                      mockClock,
                                      BrokerPair::PairRoleType::BACKUP,
                                      "backup");
        REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, mockClock.getTime())
                == BrokerPair::PairResultType::ACCEPTED);
        BrokerPair::BrokerPair primary(*context,
                                       mockClock,
                                       BrokerPair::PairRoleType::PRIMARY,
                                       "primary");

        // the first states cross: PRIMARY reaches the backup, PASSIVE the primary, in either order
        const std::chrono::milliseconds time = mockClock.getTime();
        if (order == 0) {
            REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_PRIMARY, time)
                    == BrokerPair::PairResultType::ACCEPTED);
            REQUIRE(primary.handleEvent(BrokerPair::PairEventType::PEER_PASSIVE, time)
                    == BrokerPair::PairResultType::ACCEPTED);
        } else {
            REQUIRE(primary.handleEvent(BrokerPair::PairEventType::PEER_PASSIVE, time)
                    == BrokerPair::PairResultType::ACCEPTED);
            REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_PRIMARY, time)
                    == BrokerPair::PairResultType::ACCEPTED);
        }

        // the backup serves and the primary waits, then the next states settle both
        REQUIRE(backup.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
        REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::PRIMARY);
        REQUIRE(primary.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, time)
                == BrokerPair::PairResultType::ACCEPTED);
        REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_PASSIVE, time)
                == BrokerPair::PairResultType::ACCEPTED);
        REQUIRE(backup.getActive());
        REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);
        REQUIRE_FALSE(primary.getFatal());
        REQUIRE_FALSE(backup.getFatal());
    }
}

TEST_CASE_METHOD(TestBrokerPair,
                 "Restarted primary finds the backup active and stands by",
                 "[BrokerPair][testRestartBesideActive]")
{
    // the backup took over after the silence of the primary and a client
    BrokerPair::BrokerPair backup(*context, mockClock, BrokerPair::PairRoleType::BACKUP, "backup");
    REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    mockClock.advanceTime(JobqSettings::PEER_SILENCE_TIMEOUT_MSEC);
    REQUIRE(backup.onClientRequest(mockClock.getTime()) == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(backup.getActive());

    // the restarted primary hears ACTIVE and stands by, the backup ignores PRIMARY
    BrokerPair::BrokerPair primary(*context,
                                   mockClock,
                                   BrokerPair::PairRoleType::PRIMARY,
                                   "primary");
    REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_PRIMARY, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(primary.handleEvent(BrokerPair::PairEventType::PEER_ACTIVE, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(primary.getPairStateType() == JobqDefinitions::PairStateType::PASSIVE);
    REQUIRE(backup.handleEvent(BrokerPair::PairEventType::PEER_PASSIVE, mockClock.getTime())
            == BrokerPair::PairResultType::ACCEPTED);
    REQUIRE(backup.getActive());

    // a client of the passive primary is dropped while the backup publishes
    REQUIRE(primary.onClientRequest(mockClock.getTime()) == BrokerPair::PairResultType::REFUSED);
}
