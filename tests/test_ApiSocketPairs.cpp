#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

/*
 * One monitor event: the event id and its value.
 */
struct SocketEvent
{
    uint16_t id = 0;    // event id, one of the ZMQ_EVENT_ constants
    uint32_t value = 0; // errno, descriptor or protocol error of the event
};

/*
 * What the monitors saw while two sockets of a pair met.
 */
struct PairOutcome
{
    bool accepted = false;           // the binding socket accepted the connection
    bool connected = false;          // the connecting socket reached the other side
    bool handshakeSucceeded = false; // the binding socket completed the handshake
    bool disconnected = false;       // the binding socket lost the connection
    bool handshakeFailed = false;    // a handshake failed event came up on either side
    bool failedBeyondRace = false;   // a failure other than no detail on one side alone
};

} // namespace

class TestApiSocketPairs
{
public:
    /*
     * ZeroMQ socket pair API test fixture.
     */
    TestApiSocketPairs()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiSocketPairs()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get the number of events of one id in a list.
     */
    [[nodiscard]] static size_t getEventCount(const std::vector<SocketEvent> &events,
                                              const int eventId)
    {
        // count the events with the id
        return static_cast<size_t>(
            std::count_if(events.cbegin(), events.cend(), [eventId](const SocketEvent &socketEvent) {
                return socketEvent.id == eventId;
            }));
    }

    /*
     * Get the position of the first event of one id in a list, the size of the list when there is none.
     */
    [[nodiscard]] static size_t getEventIndex(const std::vector<SocketEvent> &events,
                                              const int eventId)
    {
        // look for the first event with the id
        const std::vector<SocketEvent>::const_iterator found
            = std::find_if(events.cbegin(),
                           events.cend(),
                           [eventId](const SocketEvent &socketEvent) {
                               return socketEvent.id == eventId;
                           });
        return static_cast<size_t>(std::distance(events.cbegin(), found));
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const int socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);

        // never wait for unsent messages on close
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Bind a socket to the loopback address and get the endpoint with the port the system picked.
     */
    [[nodiscard]] static std::string bindWildcard(zmq::socket_t &socket)
    {
        // bind to the wildcard port
        socket.bind(TestSupport::getWildcardEndpoint());

        // expose the endpoint that the system picked
        return socket.get(zmq::sockopt::last_endpoint);
    }

    /*
     * Get the name of a socket type for the report of a failed check.
     */
    [[nodiscard]] static std::string getTypeName(const int socketType)
    {
        // name the type
        switch (socketType) {
        case ZMQ_PAIR: {
            return "PAIR";
        }
        case ZMQ_PUB: {
            return "PUB";
        }
        case ZMQ_SUB: {
            return "SUB";
        }
        case ZMQ_REQ: {
            return "REQ";
        }
        case ZMQ_REP: {
            return "REP";
        }
        case ZMQ_DEALER: {
            return "DEALER";
        }
        case ZMQ_ROUTER: {
            return "ROUTER";
        }
        case ZMQ_PULL: {
            return "PULL";
        }
        case ZMQ_PUSH: {
            return "PUSH";
        }
        case ZMQ_XPUB: {
            return "XPUB";
        }
        case ZMQ_XSUB: {
            return "XSUB";
        }
        default: {
            return "UNKNOWN";
        }
        }
    }

    /*
     * Get the socket types that speak ZMTP, STREAM speaks raw TCP and has no handshake.
     */
    [[nodiscard]] static std::vector<int> getZmtpTypes()
    {
        // list the types
        return {ZMQ_PAIR,
                ZMQ_PUB,
                ZMQ_SUB,
                ZMQ_REQ,
                ZMQ_REP,
                ZMQ_DEALER,
                ZMQ_ROUTER,
                ZMQ_PULL,
                ZMQ_PUSH,
                ZMQ_XPUB,
                ZMQ_XSUB};
    }

    /*
     * Get whether two socket types are compatible, in either order of bind and connect.
     */
    [[nodiscard]] static bool getCompatible(const int first, const int second)
    {
        // list the pairs that the ZMTP socket type check accepts
        static const std::vector<std::pair<int, int>> compatiblePairs = {{ZMQ_PAIR, ZMQ_PAIR},
                                                                         {ZMQ_PUB, ZMQ_SUB},
                                                                         {ZMQ_PUB, ZMQ_XSUB},
                                                                         {ZMQ_XPUB, ZMQ_SUB},
                                                                         {ZMQ_XPUB, ZMQ_XSUB},
                                                                         {ZMQ_REQ, ZMQ_REP},
                                                                         {ZMQ_REQ, ZMQ_ROUTER},
                                                                         {ZMQ_REP, ZMQ_DEALER},
                                                                         {ZMQ_DEALER, ZMQ_DEALER},
                                                                         {ZMQ_DEALER, ZMQ_ROUTER},
                                                                         {ZMQ_ROUTER, ZMQ_ROUTER},
                                                                         {ZMQ_PUSH, ZMQ_PULL}};

        // look for the pair in both orders
        return std::any_of(compatiblePairs.cbegin(),
                           compatiblePairs.cend(),
                           [first, second](const std::pair<int, int> &compatiblePair) {
                               return (compatiblePair.first == first
                                       && compatiblePair.second == second)
                                      || (compatiblePair.first == second
                                          && compatiblePair.second == first);
                           });
    }

    /*
     * Start the monitor of a socket for every event and connect a PAIR socket that reads the events.
     */
    [[nodiscard]] bool startMonitor(zmq::socket_t &socket, zmq::socket_t &monitorSocket) const
    {
        // start the monitor on an in-process endpoint of its own
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pairs-monitor");
        if (zmq_socket_monitor(socket.handle(), endpoint.c_str(), ZMQ_EVENT_ALL) != 0) {
            return false;
        }

        // connect the socket that reads the events
        monitorSocket = this->openSocket(ZMQ_PAIR);
        monitorSocket.connect(endpoint);
        return true;
    }

    /*
     * Stop the monitor of a socket while the socket that reads its events is still open.
     * A monitored socket that sends events to a closed reader blocks its I/O thread.
     */
    [[nodiscard]] static bool stopMonitor(zmq::socket_t &socket)
    {
        // stop the monitor
        return zmq_socket_monitor(socket.handle(), nullptr, 0) == 0;
    }

    /*
     * Move every event that waits at the monitor socket to the list.
     */
    static void collectEvents(zmq::socket_t &monitorSocket, std::vector<SocketEvent> &events)
    {
        // read events until none waits
        static constexpr size_t eventFrameSize = sizeof(uint16_t) + sizeof(uint32_t);
        while (true) {
            // read the frame with the event id and the value
            zmq::message_t eventFrame;
            const zmq::recv_result_t eventResult = monitorSocket.recv(eventFrame,
                                                                      zmq::recv_flags::dontwait);
            if (!eventResult.has_value() || eventFrame.size() != eventFrameSize) {
                return;
            }

            // read the frame with the endpoint
            zmq::message_t endpointFrame;
            const zmq::recv_result_t endpointResult = monitorSocket.recv(endpointFrame,
                                                                         zmq::recv_flags::none);
            if (!endpointResult.has_value()) {
                return;
            }

            // decode the numbers of the event frame, which are in the byte order of this machine
            SocketEvent socketEvent;
            std::memcpy(&socketEvent.id, eventFrame.data(), sizeof(socketEvent.id));
            std::memcpy(&socketEvent.value,
                        static_cast<const uint8_t *>(eventFrame.data()) + sizeof(socketEvent.id),
                        sizeof(socketEvent.value));
            events.push_back(socketEvent);
        }
    }

    /*
     * Wait until the monitor shows at least the number of events of one id.
     * Get false when they do not show in time.
     */
    [[nodiscard]] static bool waitForEvents(zmq::socket_t &monitorSocket,
                                            std::vector<SocketEvent> &events,
                                            const int eventId,
                                            const size_t count)
    {
        // collect events until enough of the id arrived
        return TestSupport::waitFor([&monitorSocket, &events, eventId, count]() {
            collectEvents(monitorSocket, events);
            return getEventCount(events, eventId) >= count;
        });
    }

    /*
     * Let two sockets of the given types meet on a TCP connection and tell what the monitors saw.
     * The function checks nothing itself, so both monitors stop before the sockets close whatever happens.
     * Get false when the pair did not finish in time.
     */
    [[nodiscard]] bool meet(const int binderType,
                            const int connectorType,
                            PairOutcome &outcome) const
    {
        // open and bind the first socket with its monitor
        zmq::socket_t binder = this->openSocket(binderType);
        zmq::socket_t binderMonitor;
        if (!this->startMonitor(binder, binderMonitor)) {
            return false;
        }
        const std::string endpoint = bindWildcard(binder);

        // open the second socket with its monitor and connect it
        zmq::socket_t connector = this->openSocket(connectorType);
        zmq::socket_t connectorMonitor;
        const bool connectorMonitored = this->startMonitor(connector, connectorMonitor);
        connector.connect(endpoint);

        // wait until the binding socket knows if the pair works, it completes the handshake or loses the connection
        std::vector<SocketEvent> binderEvents;
        const bool finished = TestSupport::waitFor([&binderMonitor, &binderEvents]() {
            collectEvents(binderMonitor, binderEvents);
            return getEventCount(binderEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) > 0
                   || getEventCount(binderEvents, ZMQ_EVENT_DISCONNECTED) > 0;
        });

        // stop both monitors while their readers are open and read what is left
        const bool stopped = stopMonitor(binder) && stopMonitor(connector);
        std::vector<SocketEvent> connectorEvents;
        collectEvents(binderMonitor, binderEvents);
        collectEvents(connectorMonitor, connectorEvents);

        // sum up the events
        outcome.accepted = getEventCount(binderEvents, ZMQ_EVENT_ACCEPTED) > 0;
        outcome.connected = getEventCount(connectorEvents, ZMQ_EVENT_CONNECTED) > 0;
        outcome.handshakeSucceeded = getEventCount(binderEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) > 0;
        outcome.disconnected = getEventCount(binderEvents, ZMQ_EVENT_DISCONNECTED) > 0;
        const bool binderNoDetail = getEventCount(binderEvents, ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL)
                                    > 0;
        const bool connectorNoDetail = getEventCount(connectorEvents,
                                                     ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL)
                                       > 0;
        const bool failedWithDetail
            = getEventCount(binderEvents, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL) > 0
              || getEventCount(binderEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH) > 0
              || getEventCount(connectorEvents, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL) > 0
              || getEventCount(connectorEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH) > 0;
        outcome.handshakeFailed = failedWithDetail || binderNoDetail || connectorNoDetail;
        outcome.failedBeyondRace = failedWithDetail || (binderNoDetail && connectorNoDetail);
        return connectorMonitored && finished && stopped;
    }

    /*
     * Send the texts as the frames of one multipart message.
     */
    [[nodiscard]] static bool sendTexts(zmq::socket_t &socket, const std::vector<std::string> &texts)
    {
        // send every frame, the last one without the more flag
        for (size_t index = 0; index < texts.size(); ++index) {
            const zmq::send_flags flags = index + 1 < texts.size() ? zmq::send_flags::sndmore
                                                                   : zmq::send_flags::none;
            if (!socket.send(zmq::buffer(texts.at(index)), flags).has_value()) {
                return false;
            }
        }

        // all frames are sent
        return true;
    }

    /*
     * Wait for one multipart message and get the texts of its frames.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveTexts(zmq::socket_t &socket, std::vector<std::string> &texts)
    {
        // wait for the first frame
        zmq::message_t frame;
        if (!TestSupport::waitFor([&socket, &frame]() {
                return socket.recv(frame, zmq::recv_flags::dontwait).has_value();
            })) {
            return false;
        }

        // take the frames of the message, they arrive together
        texts.clear();
        texts.push_back(frame.to_string());
        while (frame.more()) {
            if (!socket.recv(frame, zmq::recv_flags::none).has_value()) {
                return false;
            }
            texts.push_back(frame.to_string());
        }

        // the whole message is taken
        return true;
    }

    // delete copy and move operators
    TestApiSocketPairs(const TestApiSocketPairs &other) = delete;
    TestApiSocketPairs &operator=(const TestApiSocketPairs &other) = delete;
    TestApiSocketPairs(TestApiSocketPairs &&other) noexcept = delete;
    TestApiSocketPairs &operator=(TestApiSocketPairs &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(
    TestApiSocketPairs,
    "The compatibility table of the test lists twelve pairs and 21 ordered combinations",
    "[ApiSocketPairs][testCompatibilityTable]")
{
    // count the ordered combinations that the table calls compatible
    const std::vector<int> types = getZmtpTypes();
    size_t compatibleCount = 0;
    for (size_t first = 0; first < types.size(); ++first) {
        for (size_t second = 0; second < types.size(); ++second) {
            if (getCompatible(types.at(first), types.at(second))) {
                ++compatibleCount;
            }
        }
    }

    // eleven types give 121 ordered combinations
    REQUIRE(types.size() == static_cast<size_t>(11));
    REQUIRE(compatibleCount == static_cast<size_t>(21));

    // the table is symmetric
    REQUIRE(getCompatible(ZMQ_PUB, ZMQ_SUB));
    REQUIRE(getCompatible(ZMQ_SUB, ZMQ_PUB));
    REQUIRE_FALSE(getCompatible(ZMQ_PUB, ZMQ_PUB));
    REQUIRE_FALSE(getCompatible(ZMQ_REP, ZMQ_ROUTER));
    REQUIRE_FALSE(getCompatible(ZMQ_ROUTER, ZMQ_REP));

    // STREAM stands outside the table because it speaks no ZMTP
    REQUIRE(std::count(types.cbegin(), types.cend(), ZMQ_STREAM) == 0);
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "Every valid pair completes the handshake in both orders of bind and connect",
                 "[ApiSocketPairs][testValidPairs]")
{
    // meet every ordered combination that the table calls compatible
    const std::vector<int> types = getZmtpTypes();
    size_t tested = 0;
    for (size_t first = 0; first < types.size(); ++first) {
        for (size_t second = 0; second < types.size(); ++second) {
            if (!getCompatible(types.at(first), types.at(second))) {
                continue;
            }
            CAPTURE(getTypeName(types.at(first)), getTypeName(types.at(second)));
            PairOutcome outcome;
            REQUIRE(meet(types.at(first), types.at(second), outcome));

            // the connection comes up and the handshake succeeds, no failure shows
            REQUIRE(outcome.accepted);
            REQUIRE(outcome.connected);
            REQUIRE(outcome.handshakeSucceeded);
            REQUIRE_FALSE(outcome.handshakeFailed);
            ++tested;
        }
    }

    // all 21 combinations were met
    REQUIRE(tested == static_cast<size_t>(21));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "Every invalid pair connects on TCP and is dropped before the handshake succeeds",
                 "[ApiSocketPairs][testInvalidPairs]")
{
    // meet every ordered combination that the table calls incompatible
    const std::vector<int> types = getZmtpTypes();
    size_t tested = 0;
    for (size_t first = 0; first < types.size(); ++first) {
        for (size_t second = 0; second < types.size(); ++second) {
            if (getCompatible(types.at(first), types.at(second))) {
                continue;
            }
            CAPTURE(getTypeName(types.at(first)), getTypeName(types.at(second)));
            PairOutcome outcome;
            REQUIRE(meet(types.at(first), types.at(second), outcome));

            // the TCP connection comes up and the peer type check ends it before the handshake succeeds
            REQUIRE(outcome.accepted);
            REQUIRE(outcome.connected);
            REQUIRE(outcome.disconnected);
            REQUIRE_FALSE(outcome.handshakeSucceeded);

            // NOTE: the side that sees the wrong type reports no failure, the other rarely does
            REQUIRE_FALSE(outcome.failedBeyondRace);
            ++tested;
        }
    }

    // all 100 combinations were met
    REQUIRE(tested == static_cast<size_t>(100));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "A wrong type shows in the events as a connect that is followed by a disconnect",
                 "[ApiSocketPairs][testWrongTypeDiagnosis]")
{
    // let two REQ sockets meet, the typical mistake of a second client in place of a server
    zmq::socket_t binder = openSocket(ZMQ_REQ);
    zmq::socket_t binderMonitor;
    REQUIRE(startMonitor(binder, binderMonitor));
    const std::string endpoint = bindWildcard(binder);
    zmq::socket_t connector = openSocket(ZMQ_REQ);
    zmq::socket_t connectorMonitor;
    REQUIRE(startMonitor(connector, connectorMonitor));
    connector.connect(endpoint);

    // the connecting side sees the connect and then the disconnect
    std::vector<SocketEvent> connectorEvents;
    REQUIRE(waitForEvents(connectorMonitor, connectorEvents, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(getEventIndex(connectorEvents, ZMQ_EVENT_CONNECTED)
            < getEventIndex(connectorEvents, ZMQ_EVENT_DISCONNECTED));
    REQUIRE(getEventCount(connectorEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == static_cast<size_t>(0));

    // the binding side sees the same from its end
    std::vector<SocketEvent> binderEvents;
    REQUIRE(waitForEvents(binderMonitor, binderEvents, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(getEventIndex(binderEvents, ZMQ_EVENT_ACCEPTED)
            < getEventIndex(binderEvents, ZMQ_EVENT_DISCONNECTED));
    REQUIRE(getEventCount(binderEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == static_cast<size_t>(0));

    // stop the monitors before their readers close
    REQUIRE(stopMonitor(connector));
    REQUIRE(stopMonitor(binder));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "A security mismatch fails the handshake with a protocol event on both sides",
                 "[ApiSocketPairs][testMechanismMismatch]")
{
    // CURVE is needed to build the mismatch
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // bind a CURVE server with a monitor, a key in Z85 has 40 characters and the terminating zero
    static constexpr size_t z85KeySize = 41;
    std::vector<char> publicKey(z85KeySize);
    std::vector<char> secretKey(z85KeySize);
    REQUIRE(zmq_curve_keypair(publicKey.data(), secretKey.data()) == 0);
    zmq::socket_t server = openSocket(ZMQ_ROUTER);
    server.set(zmq::sockopt::curve_server, true);
    server.set(zmq::sockopt::curve_secretkey, secretKey.data());
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);

    // connect a client that speaks NULL
    zmq::socket_t client = openSocket(ZMQ_DEALER);
    zmq::socket_t clientMonitor;
    REQUIRE(startMonitor(client, clientMonitor));
    client.connect(endpoint);

    // both sides report the mechanism mismatch
    std::vector<SocketEvent> serverEvents;
    std::vector<SocketEvent> clientEvents;
    REQUIRE(waitForEvents(serverMonitor, serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL, 1));
    REQUIRE(waitForEvents(clientMonitor, clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL, 1));
    REQUIRE(serverEvents.at(getEventIndex(serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL)).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH));
    REQUIRE(clientEvents.at(getEventIndex(clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL)).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH));
    REQUIRE(getEventCount(serverEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == static_cast<size_t>(0));

    // stop the monitors before their readers close
    REQUIRE(stopMonitor(client));
    REQUIRE(stopMonitor(server));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "PUSH feeds PULL and the work arrives in order",
                 "[ApiSocketPairs][testPushPull]")
{
    // connect a PUSH socket to a PULL socket
    zmq::socket_t pull = openSocket(ZMQ_PULL);
    const std::string endpoint = bindWildcard(pull);
    zmq::socket_t push = openSocket(ZMQ_PUSH);
    push.connect(endpoint);

    // send three jobs
    REQUIRE(sendTexts(push, {"job 1"}));
    REQUIRE(sendTexts(push, {"job 2"}));
    REQUIRE(sendTexts(push, {"job 3"}));

    // take them in order
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(pull, texts));
    REQUIRE(texts == std::vector<std::string>({"job 1"}));
    REQUIRE(receiveTexts(pull, texts));
    REQUIRE(texts == std::vector<std::string>({"job 2"}));
    REQUIRE(receiveTexts(pull, texts));
    REQUIRE(texts == std::vector<std::string>({"job 3"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "REQ and REP take turns, a second request before the reply is refused",
                 "[ApiSocketPairs][testRequestReply]")
{
    // connect a REQ socket to a REP socket
    zmq::socket_t reply = openSocket(ZMQ_REP);
    const std::string endpoint = bindWildcard(reply);
    zmq::socket_t request = openSocket(ZMQ_REQ);
    request.connect(endpoint);

    // send a request and answer it
    REQUIRE(sendTexts(request, {"question"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(reply, texts));
    REQUIRE(texts == std::vector<std::string>({"question"}));
    REQUIRE(sendTexts(reply, {"answer"}));
    REQUIRE(receiveTexts(request, texts));
    REQUIRE(texts == std::vector<std::string>({"answer"}));

    // a REQ socket that waits for a reply cannot send again and says so with the state error
    const std::string thirdQuestion = "third question";
    REQUIRE(sendTexts(request, {"second question"}));
    REQUIRE(zmq_send(request.handle(), thirdQuestion.data(), thirdQuestion.size(), ZMQ_DONTWAIT)
            == -1);
    REQUIRE(zmq_errno() == EFSM);
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "REQ talks to ROUTER, which sees the envelope with the empty delimiter",
                 "[ApiSocketPairs][testRequestRouter]")
{
    // connect a REQ socket to a ROUTER socket
    zmq::socket_t router = openSocket(ZMQ_ROUTER);
    const std::string endpoint = bindWildcard(router);
    zmq::socket_t request = openSocket(ZMQ_REQ);
    request.set(zmq::sockopt::routing_id, "client-1");
    request.connect(endpoint);

    // the ROUTER gets the identity, an empty delimiter and the body
    REQUIRE(sendTexts(request, {"hello"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(texts == std::vector<std::string>({"client-1", "", "hello"}));

    // the ROUTER answers with the same envelope
    REQUIRE(sendTexts(router, {"client-1", "", "world"}));
    REQUIRE(receiveTexts(request, texts));
    REQUIRE(texts == std::vector<std::string>({"world"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "DEALER talks to REP when it adds the empty delimiter itself",
                 "[ApiSocketPairs][testDealerReply]")
{
    // connect a DEALER socket to a REP socket
    zmq::socket_t reply = openSocket(ZMQ_REP);
    const std::string endpoint = bindWildcard(reply);
    zmq::socket_t dealer = openSocket(ZMQ_DEALER);
    dealer.connect(endpoint);

    // the DEALER sends the delimiter and the body, the REP socket hides the delimiter
    REQUIRE(sendTexts(dealer, {"", "ping"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(reply, texts));
    REQUIRE(texts == std::vector<std::string>({"ping"}));

    // the answer comes back with the delimiter in front
    REQUIRE(sendTexts(reply, {"pong"}));
    REQUIRE(receiveTexts(dealer, texts));
    REQUIRE(texts == std::vector<std::string>({"", "pong"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "DEALER talks to DEALER in both directions without any envelope",
                 "[ApiSocketPairs][testDealerDealer]")
{
    // connect two DEALER sockets
    zmq::socket_t first = openSocket(ZMQ_DEALER);
    const std::string endpoint = bindWildcard(first);
    zmq::socket_t second = openSocket(ZMQ_DEALER);
    second.connect(endpoint);

    // send a message each way
    REQUIRE(sendTexts(second, {"to first"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(first, texts));
    REQUIRE(texts == std::vector<std::string>({"to first"}));
    REQUIRE(sendTexts(first, {"to second"}));
    REQUIRE(receiveTexts(second, texts));
    REQUIRE(texts == std::vector<std::string>({"to second"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "DEALER talks to ROUTER and the ROUTER answers by identity",
                 "[ApiSocketPairs][testDealerRouter]")
{
    // connect a DEALER socket with an identity to a ROUTER socket
    zmq::socket_t router = openSocket(ZMQ_ROUTER);
    const std::string endpoint = bindWildcard(router);
    zmq::socket_t dealer = openSocket(ZMQ_DEALER);
    dealer.set(zmq::sockopt::routing_id, "worker-7");
    dealer.connect(endpoint);

    // the ROUTER prepends the identity
    REQUIRE(sendTexts(dealer, {"ready"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(texts == std::vector<std::string>({"worker-7", "ready"}));

    // the identity routes the answer
    REQUIRE(sendTexts(router, {"worker-7", "task"}));
    REQUIRE(receiveTexts(dealer, texts));
    REQUIRE(texts == std::vector<std::string>({"task"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "ROUTER talks to ROUTER when each side names the other with a connect routing id",
                 "[ApiSocketPairs][testRouterRouter]")
{
    // bind a ROUTER with its own identity
    zmq::socket_t binder = openSocket(ZMQ_ROUTER);
    binder.set(zmq::sockopt::routing_id, "binder");
    const std::string endpoint = bindWildcard(binder);

    // connect a ROUTER that gives the binder a name and has an identity of its own
    zmq::socket_t connector = openSocket(ZMQ_ROUTER);
    connector.set(zmq::sockopt::routing_id, "connector");
    connector.set(zmq::sockopt::connect_routing_id, "binder");
    connector.connect(endpoint);

    // the connector can send to the name it chose before any message arrived
    REQUIRE(sendTexts(connector, {"binder", "hello binder"}));

    // the binder sees the identity of the connector
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(binder, texts));
    REQUIRE(texts == std::vector<std::string>({"connector", "hello binder"}));

    // the binder answers to that identity
    REQUIRE(sendTexts(binder, {"connector", "hello connector"}));
    REQUIRE(receiveTexts(connector, texts));
    REQUIRE(texts == std::vector<std::string>({"binder", "hello connector"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "PAIR talks to PAIR in both directions",
                 "[ApiSocketPairs][testPairPair]")
{
    // connect two PAIR sockets
    zmq::socket_t first = openSocket(ZMQ_PAIR);
    const std::string endpoint = bindWildcard(first);
    zmq::socket_t second = openSocket(ZMQ_PAIR);
    second.connect(endpoint);

    // send a message each way
    REQUIRE(sendTexts(first, {"one"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(second, texts));
    REQUIRE(texts == std::vector<std::string>({"one"}));
    REQUIRE(sendTexts(second, {"two"}));
    REQUIRE(receiveTexts(first, texts));
    REQUIRE(texts == std::vector<std::string>({"two"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "XPUB shows the subscription of a SUB socket and then publishes to it",
                 "[ApiSocketPairs][testXpubSub]")
{
    // bind an XPUB socket and connect a SUB socket that subscribes to a topic
    zmq::socket_t publisher = openSocket(ZMQ_XPUB);
    const std::string endpoint = bindWildcard(publisher);
    zmq::socket_t subscriber = openSocket(ZMQ_SUB);
    subscriber.set(zmq::sockopt::subscribe, "weather");
    subscriber.connect(endpoint);

    // the subscription reaches the XPUB socket as a message of its own, a one byte then the topic
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(publisher, texts));
    REQUIRE(texts == std::vector<std::string>({std::string("\x01") + "weather"}));

    // a message of the topic arrives and a message of another topic does not
    REQUIRE(sendTexts(publisher, {"sports score"}));
    REQUIRE(sendTexts(publisher, {"weather rain"}));
    REQUIRE(receiveTexts(subscriber, texts));
    REQUIRE(texts == std::vector<std::string>({"weather rain"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "XSUB sends its subscription as a message and receives from a PUB socket",
                 "[ApiSocketPairs][testPubXsub]")
{
    // bind a PUB socket and connect an XSUB socket
    zmq::socket_t publisher = openSocket(ZMQ_PUB);
    const std::string endpoint = bindWildcard(publisher);
    zmq::socket_t subscriber = openSocket(ZMQ_XSUB);
    subscriber.connect(endpoint);

    // subscribe by sending the subscription message, a one byte and the topic
    REQUIRE(sendTexts(subscriber, {std::string("\x01") + "news"}));

    // publish until the subscription is active, the first messages may be lost
    std::vector<std::string> texts;
    REQUIRE(TestSupport::waitFor([&publisher, &subscriber, &texts]() {
        if (!sendTexts(publisher, {"news flash"})) {
            return false;
        }
        zmq::message_t frame;
        if (!subscriber.recv(frame, zmq::recv_flags::dontwait).has_value()) {
            return false;
        }
        texts.push_back(frame.to_string());
        return true;
    }));
    REQUIRE(texts == std::vector<std::string>({"news flash"}));
}

TEST_CASE_METHOD(TestApiSocketPairs,
                 "XPUB and XSUB pass subscriptions and messages like a proxy does",
                 "[ApiSocketPairs][testXpubXsub]")
{
    // bind an XPUB socket and connect an XSUB socket
    zmq::socket_t xpub = openSocket(ZMQ_XPUB);
    const std::string endpoint = bindWildcard(xpub);
    zmq::socket_t xsub = openSocket(ZMQ_XSUB);
    xsub.connect(endpoint);

    // the XSUB subscription arrives at the XPUB socket as a message
    REQUIRE(sendTexts(xsub, {std::string("\x01") + "t"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(xpub, texts));
    REQUIRE(texts == std::vector<std::string>({std::string("\x01") + "t"}));

    // a message of the topic goes back through the pair
    REQUIRE(sendTexts(xpub, {"t1"}));
    REQUIRE(receiveTexts(xsub, texts));
    REQUIRE(texts == std::vector<std::string>({"t1"}));
}
