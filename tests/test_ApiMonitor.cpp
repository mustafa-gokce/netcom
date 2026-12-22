#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

/*
 * One monitor event: the event id, its value and the endpoint it names.
 */
struct SocketEvent
{
    uint16_t id = 0;      // event id, one of the ZMQ_EVENT_ constants
    uint32_t value = 0;   // errno, descriptor, interval or protocol error of the event
    std::string endpoint; // endpoint the event happened on
};

/*
 * A handshake that a raw peer breaks on purpose and the protocol error that the monitor reports for it.
 */
struct BrokenHandshake
{
    std::string description;    // what the raw peer does wrong
    bool plainServer = false;   // monitored socket is a PLAIN server, a NULL socket otherwise
    std::string mechanism;      // mechanism name in the greeting of the raw peer
    std::string commandBody;    // body of the command that the raw peer sends after the greeting
    uint32_t protocolError = 0; // value of the handshake failed protocol event
};

class MockMonitor final : public zmq::monitor_t
{
public:
    /*
     * Mock monitor, the monitor_t subclass of the lecture, that records every event its callbacks see.
     */
    MockMonitor()
        : zmq::monitor_t()
        , events()
        , startedCount(0)
        , stoppedCount(0)
    {}
    ~MockMonitor() final {}

    // delete copy constructor and copy assignment operator
    MockMonitor(const MockMonitor &) = delete;
    MockMonitor &operator=(const MockMonitor &) = delete;

    // delete move constructor and move assignment operator
    MockMonitor(MockMonitor &&) = delete;
    MockMonitor &operator=(MockMonitor &&) = delete;

public:
    /*
     * Listen for the start of the monitor.
     */
    void on_monitor_started() final
    {
        // the socket that reads the events never waits at close either
        this->monitor_socket().set(zmq::sockopt::linger, 0);

        // count the start
        ++this->startedCount;
    }

    /*
     * Listen for the end of the monitor.
     */
    void on_monitor_stopped() final
    {
        // count the stop
        ++this->stoppedCount;
    }

    /*
     * Listen for a connected socket.
     */
    void on_event_connected(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a connect that waits.
     */
    void on_event_connect_delayed(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a connect that is tried again later.
     */
    void on_event_connect_retried(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a socket that listens.
     */
    void on_event_listening(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a bind that failed.
     */
    void on_event_bind_failed(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for an accepted connection.
     */
    void on_event_accepted(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a connection that could not be accepted.
     */
    void on_event_accept_failed(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a closed listener or connection.
     */
    void on_event_closed(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a descriptor that could not be closed.
     */
    void on_event_close_failed(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a disconnected peer.
     */
    void on_event_disconnected(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a successful handshake.
     */
    void on_event_handshake_succeeded(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a handshake that failed with a protocol error.
     */
    void on_event_handshake_failed_protocol(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a handshake that failed without detail.
     */
    void on_event_handshake_failed_no_detail(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for a handshake that failed in the authentication.
     */
    void on_event_handshake_failed_auth(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

    /*
     * Listen for an event that no other callback takes.
     */
    void on_event_unknown(const zmq_event_t &event, const char *address) final
    {
        // record the event
        this->record(event, address);
    }

public:
    /*
     * Run the callbacks for every event that waits, without waiting for more.
     */
    void pump()
    {
        // check events until none waits or the stop event arrived
        while (this->check_event(0)) {
        }
    }

    /*
     * Get the recorded events in arrival order.
     */
    [[nodiscard]] const std::vector<SocketEvent> &getEvents() const
    {
        // expose the events
        return this->events;
    }

    /*
     * Get how often the monitor started.
     */
    [[nodiscard]] size_t getStartedCount() const
    {
        // expose the count
        return this->startedCount;
    }

    /*
     * Get how often the monitor stopped.
     */
    [[nodiscard]] size_t getStoppedCount() const
    {
        // expose the count
        return this->stoppedCount;
    }

private:
    /*
     * Keep one event.
     */
    void record(const zmq_event_t &event, const char *address)
    {
        // keep the id, the value and the endpoint, the value travels as 32 bits without a sign
        SocketEvent socketEvent;
        socketEvent.id = event.event;
        socketEvent.value = static_cast<uint32_t>(event.value);
        socketEvent.endpoint = address;
        this->events.push_back(socketEvent);
    }

private:
    std::vector<SocketEvent> events; // events in arrival order
    size_t startedCount;             // starts of the monitor
    size_t stoppedCount;             // stops of the monitor
};

} // namespace

class TestApiMonitor
{
public:
    /*
     * ZeroMQ monitor API test fixture.
     */
    TestApiMonitor()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiMonitor()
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
     * Get the first event of one id in a list, an event with the id zero when there is none.
     */
    [[nodiscard]] static SocketEvent getFirstEvent(const std::vector<SocketEvent> &events,
                                                   const int eventId)
    {
        // look for the first event with the id
        const std::vector<SocketEvent>::const_iterator found
            = std::find_if(events.cbegin(),
                           events.cend(),
                           [eventId](const SocketEvent &socketEvent) {
                               return socketEvent.id == eventId;
                           });

        // there is none
        if (found == events.cend()) {
            return SocketEvent();
        }

        // expose the event
        return *found;
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType) const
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
     * Get an endpoint on the loopback address that nobody listens on.
     */
    [[nodiscard]] static std::string getRefusedEndpoint()
    {
        // bind a socket of a context of its own, whose end waits until libzmq closed the listener
        zmq::context_t listenerContext;
        zmq::socket_t listener(listenerContext, zmq::socket_type::pull);

        // expose the endpoint
        return bindWildcard(listener);
    }

    /*
     * Start the monitor of a socket and connect a PAIR socket that reads the raw events.
     */
    [[nodiscard]] bool startMonitor(zmq::socket_t &socket,
                                    zmq::socket_t &monitorSocket,
                                    const int eventMask) const
    {
        // start the monitor on an in-process endpoint of its own
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("monitor");
        if (zmq_socket_monitor(socket.handle(), endpoint.c_str(), eventMask) != 0) {
            return false;
        }

        // connect the socket that reads the events
        monitorSocket = this->openSocket(zmq::socket_type::pair);
        monitorSocket.connect(endpoint);
        return true;
    }

    /*
     * Stop the monitor of a socket while the socket that reads its events is still open.
     * A monitored socket that sends events to a reader that does not read blocks its I/O thread.
     */
    [[nodiscard]] static bool stopMonitor(zmq::socket_t &socket)
    {
        // stop the monitor
        return zmq_socket_monitor(socket.handle(), nullptr, 0) == 0;
    }

    /*
     * Read the two frames of one raw event: the event id with its value and the endpoint.
     * Get false when no event waits.
     */
    [[nodiscard]] static bool receiveRawEvent(zmq::socket_t &monitorSocket,
                                              SocketEvent &socketEvent,
                                              size_t &eventFrameSize,
                                              bool &eventFrameMore)
    {
        // read the frame with the event id and the value
        zmq::message_t eventFrame;
        const zmq::recv_result_t eventResult = monitorSocket.recv(eventFrame,
                                                                  zmq::recv_flags::dontwait);
        if (!eventResult.has_value()) {
            return false;
        }
        eventFrameSize = eventFrame.size();
        eventFrameMore = eventFrame.more();

        // read the frame with the endpoint
        static constexpr size_t expectedFrameSize = sizeof(uint16_t) + sizeof(uint32_t);
        zmq::message_t endpointFrame;
        const zmq::recv_result_t endpointResult = monitorSocket.recv(endpointFrame,
                                                                     zmq::recv_flags::none);
        if (!endpointResult.has_value() || eventFrameSize != expectedFrameSize) {
            return false;
        }

        // decode the numbers of the event frame, which are in the byte order of this machine
        std::memcpy(&socketEvent.id, eventFrame.data(), sizeof(socketEvent.id));
        std::memcpy(&socketEvent.value,
                    static_cast<const uint8_t *>(eventFrame.data()) + sizeof(socketEvent.id),
                    sizeof(socketEvent.value));
        socketEvent.endpoint = endpointFrame.to_string();
        return true;
    }

    /*
     * Move every event that waits at the monitor socket to the list.
     */
    static void collectEvents(zmq::socket_t &monitorSocket, std::vector<SocketEvent> &events)
    {
        // read events until none waits
        SocketEvent socketEvent;
        size_t eventFrameSize = 0;
        bool eventFrameMore = false;
        while (receiveRawEvent(monitorSocket, socketEvent, eventFrameSize, eventFrameMore)) {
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
     * Wait until the callbacks of a monitor saw at least the number of events of one id.
     * Get false when they do not show in time.
     */
    [[nodiscard]] static bool waitForCallbacks(MockMonitor &monitor,
                                               const int eventId,
                                               const size_t count)
    {
        // run the callbacks until enough events of the id arrived
        return TestSupport::waitFor([&monitor, eventId, count]() {
            monitor.pump();
            return getEventCount(monitor.getEvents(), eventId) >= count;
        });
    }

    /*
     * Get the intervals of the connect retries in a list of events.
     */
    [[nodiscard]] static std::vector<uint32_t> getRetryIntervals(
        const std::vector<SocketEvent> &events)
    {
        // take the value of every retry event, which is its interval in milliseconds
        std::vector<uint32_t> intervals;
        std::for_each(events.cbegin(), events.cend(), [&intervals](const SocketEvent &socketEvent) {
            if (socketEvent.id == ZMQ_EVENT_CONNECT_RETRIED) {
                intervals.push_back(socketEvent.value);
            }
        });

        // expose the intervals
        return intervals;
    }

    /*
     * Get the greeting of ZMTP 3.1 of a client with a mechanism name, which is 64 bytes long.
     */
    [[nodiscard]] static std::string getGreeting(const std::string &mechanismName)
    {
        // build the signature: a byte of all ones, eight padding bytes and the byte 0x7F
        static constexpr size_t paddingSize = 8;
        std::string greeting;
        greeting.push_back(static_cast<char>(0xFF));
        greeting.append(paddingSize, '\0');
        greeting.push_back(static_cast<char>(0x7F));

        // add the version 3.1 and the mechanism name in a field of 20 bytes
        static constexpr size_t mechanismSize = 20;
        std::string mechanism = mechanismName;
        mechanism.resize(mechanismSize, '\0');
        greeting.push_back(static_cast<char>(3));
        greeting.push_back(static_cast<char>(1));
        greeting += mechanism;

        // add the as-server byte, which is zero for a client, and the filler
        static constexpr size_t fillerSize = 31;
        greeting.push_back('\0');
        greeting.append(fillerSize, '\0');

        // expose the greeting
        return greeting;
    }

    /*
     * Get the greeting of ZMTP 2.0 of a PUSH: the signature, the revision 1 and the socket type.
     */
    [[nodiscard]] static std::string getOldGreeting()
    {
        // the signature is the one of ZMTP 3.1
        static constexpr size_t signatureSize = 10;
        std::string greeting = getGreeting("NULL").substr(0, signatureSize);
        greeting.push_back(static_cast<char>(1));
        greeting.push_back(static_cast<char>(ZMQ_PUSH));

        // expose the greeting
        return greeting;
    }

    /*
     * Get the body of a command: the name with a one byte length in front and the data behind it.
     */
    [[nodiscard]] static std::string getCommandBody(const std::string &name, const std::string &data)
    {
        // build the body
        std::string body;
        body.push_back(static_cast<char>(name.size()));
        body += name;
        body += data;

        // expose the body
        return body;
    }

    /*
     * Get the bytes of a short command frame around a command body.
     */
    [[nodiscard]] static std::string getCommandFrame(const std::string &body)
    {
        // build the frame with the command flag and the one byte size
        static constexpr uint8_t commandFlag = 0x04;
        std::string frame;
        frame.push_back(static_cast<char>(commandFlag));
        frame.push_back(static_cast<char>(body.size()));
        frame += body;

        // expose the frame
        return frame;
    }

    /*
     * Connect a raw STREAM socket to an endpoint, wait for its connect notification and send bytes to the peer.
     * Get false when the connection or the send fails.
     */
    [[nodiscard]] static bool sendRawBytes(zmq::socket_t &streamPeer,
                                           const std::string &endpoint,
                                           const std::string &bytes)
    {
        // connect and wait for the routing id of the connection
        streamPeer.connect(endpoint);
        std::string routingId;
        if (!TestSupport::waitFor([&streamPeer, &routingId]() {
                zmq::message_t routingIdFrame;
                if (!streamPeer.recv(routingIdFrame, zmq::recv_flags::dontwait).has_value()) {
                    return false;
                }
                zmq::message_t notificationFrame;
                if (!streamPeer.recv(notificationFrame, zmq::recv_flags::none).has_value()) {
                    return false;
                }
                routingId = routingIdFrame.to_string();
                return true;
            })) {
            return false;
        }

        // send the bytes
        if (!streamPeer.send(zmq::buffer(routingId), zmq::send_flags::sndmore).has_value()) {
            return false;
        }
        return streamPeer.send(zmq::buffer(bytes), zmq::send_flags::none).has_value();
    }

    // delete copy and move operators
    TestApiMonitor(const TestApiMonitor &other) = delete;
    TestApiMonitor &operator=(const TestApiMonitor &other) = delete;
    TestApiMonitor(TestApiMonitor &&other) noexcept = delete;
    TestApiMonitor &operator=(TestApiMonitor &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiMonitor,
                 "The event ids are distinct bit flags and all of them are part of the all mask",
                 "[ApiMonitor][testEventIds]")
{
    // list the event ids of the stable API
    const std::vector<int> eventIds = {ZMQ_EVENT_CONNECTED,
                                       ZMQ_EVENT_CONNECT_DELAYED,
                                       ZMQ_EVENT_CONNECT_RETRIED,
                                       ZMQ_EVENT_LISTENING,
                                       ZMQ_EVENT_BIND_FAILED,
                                       ZMQ_EVENT_ACCEPTED,
                                       ZMQ_EVENT_ACCEPT_FAILED,
                                       ZMQ_EVENT_CLOSED,
                                       ZMQ_EVENT_CLOSE_FAILED,
                                       ZMQ_EVENT_DISCONNECTED,
                                       ZMQ_EVENT_MONITOR_STOPPED,
                                       ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL,
                                       ZMQ_EVENT_HANDSHAKE_SUCCEEDED,
                                       ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL,
                                       ZMQ_EVENT_HANDSHAKE_FAILED_AUTH};

    // check that every id is a single bit inside the mask of all events and that no two ids share a bit
    int usedBits = 0;
    std::for_each(eventIds.cbegin(), eventIds.cend(), [&usedBits](const int eventId) {
        CAPTURE(eventId);
        REQUIRE((eventId & (eventId - 1)) == 0);
        REQUIRE((eventId & ZMQ_EVENT_ALL) == eventId);
        REQUIRE((usedBits & eventId) == 0);
        usedBits |= eventId;
    });

    // the all mask is not a bit but the whole 16 bit range
    REQUIRE(ZMQ_EVENT_ALL == 0xFFFF);
}

TEST_CASE_METHOD(TestApiMonitor,
                 "The protocol errors of a failed handshake name their layer in the top byte",
                 "[ApiMonitor][testProtocolErrorValues]")
{
    // list the errors of the ZMTP layer, the malformed commands among them
    const std::vector<uint32_t> zmtpErrors = {ZMQ_PROTOCOL_ERROR_ZMTP_UNSPECIFIED,
                                              ZMQ_PROTOCOL_ERROR_ZMTP_UNEXPECTED_COMMAND,
                                              ZMQ_PROTOCOL_ERROR_ZMTP_INVALID_SEQUENCE,
                                              ZMQ_PROTOCOL_ERROR_ZMTP_KEY_EXCHANGE,
                                              ZMQ_PROTOCOL_ERROR_ZMTP_INVALID_METADATA};
    const std::vector<uint32_t> malformedCommandErrors
        = {ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_UNSPECIFIED,
           ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_MESSAGE,
           ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_HELLO,
           ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_INITIATE,
           ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_ERROR,
           ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_READY,
           ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_WELCOME};

    // list the errors of the security mechanisms and of the WebSocket transport
    const std::vector<uint32_t> mechanismErrors = {ZMQ_PROTOCOL_ERROR_ZMTP_CRYPTOGRAPHIC,
                                                   ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH};
    const uint32_t webSocketError = ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED;

    // the top byte names the layer: 0x10 for ZMTP, 0x11 for the mechanisms and 0x30 for WebSocket
    static constexpr uint32_t layerShift = 24;
    static constexpr uint32_t zmtpLayer = 0x10;
    static constexpr uint32_t mechanismLayer = 0x11;
    static constexpr uint32_t webSocketLayer = 0x30;
    std::for_each(zmtpErrors.cbegin(), zmtpErrors.cend(), [](const uint32_t protocolError) {
        CAPTURE(protocolError);
        REQUIRE(protocolError >> layerShift == zmtpLayer);
    });
    std::for_each(mechanismErrors.cbegin(),
                  mechanismErrors.cend(),
                  [](const uint32_t protocolError) {
                      CAPTURE(protocolError);
                      REQUIRE(protocolError >> layerShift == mechanismLayer);
                  });
    REQUIRE(webSocketError >> layerShift == webSocketLayer);

    // the malformed commands share the ZMTP range 0x10000010 to 0x1000001F
    static constexpr uint32_t malformedCommandRange = 0x10000010;
    static constexpr uint32_t commandMask = 0x0F;
    std::for_each(malformedCommandErrors.cbegin(),
                  malformedCommandErrors.cend(),
                  [](const uint32_t protocolError) {
                      CAPTURE(protocolError);
                      REQUIRE((protocolError & ~commandMask) == malformedCommandRange);
                  });

    // no two errors share a value
    std::set<uint32_t> values(zmtpErrors.cbegin(), zmtpErrors.cend());
    values.insert(malformedCommandErrors.cbegin(), malformedCommandErrors.cend());
    values.insert(mechanismErrors.cbegin(), mechanismErrors.cend());
    values.insert(webSocketError);
    REQUIRE(values.size()
            == zmtpErrors.size() + malformedCommandErrors.size() + mechanismErrors.size() + 1);
}

TEST_CASE_METHOD(TestApiMonitor,
                 "A raw event has two frames: the id with the value and the endpoint",
                 "[ApiMonitor][testRawEvent]")
{
    // monitor a socket before it binds
    zmq::socket_t listener = openSocket(zmq::socket_type::pull);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(listener, monitorSocket, ZMQ_EVENT_ALL));
    const std::string endpoint = bindWildcard(listener);

    // wait for the first event
    SocketEvent socketEvent;
    size_t eventFrameSize = 0;
    bool eventFrameMore = false;
    REQUIRE(TestSupport::waitFor([&monitorSocket, &socketEvent, &eventFrameSize, &eventFrameMore]() {
        return receiveRawEvent(monitorSocket, socketEvent, eventFrameSize, eventFrameMore);
    }));

    // the first frame holds 16 bits for the id and 32 bits for the value and announces a second frame
    REQUIRE(eventFrameSize == sizeof(uint16_t) + sizeof(uint32_t));
    REQUIRE(eventFrameMore);

    // the event is the listening of the socket, its value is a real descriptor and its endpoint is the bound one
    CAPTURE(socketEvent.value);
    REQUIRE(socketEvent.id == ZMQ_EVENT_LISTENING);
    REQUIRE_FALSE(socketEvent.value == std::numeric_limits<uint32_t>::max());
    REQUIRE(socketEvent.endpoint == endpoint);

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(listener));
}

TEST_CASE_METHOD(
    TestApiMonitor,
    "A monitor_t subclass sees the events of a listener, its peer and the end of the monitor",
    "[ApiMonitor][testMonitorSubclass]")
{
    // monitor a bound socket with a subclass of monitor_t, which is destroyed before the socket
    zmq::socket_t listener = openSocket(zmq::socket_type::pull);
    MockMonitor monitor;
    monitor.init(listener, TestSupport::getUniqueInprocEndpoint("monitor-class"), ZMQ_EVENT_ALL);
    const std::string endpoint = bindWildcard(listener);
    REQUIRE(monitor.getStartedCount() == static_cast<size_t>(1));

    // connect a peer and send a message so that the handshake is complete
    zmq::socket_t peer = openSocket(zmq::socket_type::push);
    peer.connect(endpoint);
    REQUIRE(peer.send(zmq::str_buffer("hello"), zmq::send_flags::none).has_value());
    zmq::message_t message;
    REQUIRE(TestSupport::waitFor([&listener, &message]() {
        return listener.recv(message, zmq::recv_flags::dontwait).has_value();
    }));

    // the listener told about the bind, the accepted connection and the handshake
    REQUIRE(waitForCallbacks(monitor, ZMQ_EVENT_HANDSHAKE_SUCCEEDED, 1));
    REQUIRE(getEventCount(monitor.getEvents(), ZMQ_EVENT_LISTENING) == static_cast<size_t>(1));
    REQUIRE(getEventCount(monitor.getEvents(), ZMQ_EVENT_ACCEPTED) == static_cast<size_t>(1));
    REQUIRE(monitor.getEvents().front().id == ZMQ_EVENT_LISTENING);
    REQUIRE(monitor.getEvents().front().endpoint == endpoint);

    // closing the peer shows as a disconnection
    peer.close();
    REQUIRE(waitForCallbacks(monitor, ZMQ_EVENT_DISCONNECTED, 1));

    // the abort ends the monitor and the stop callback runs once the stop event arrives
    monitor.abort();
    REQUIRE(TestSupport::waitFor([&monitor]() {
        monitor.pump();
        return monitor.getStoppedCount() == static_cast<size_t>(1);
    }));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "The connecting side sees the connect, the handshake and the disconnect",
                 "[ApiMonitor][testConnectingSide]")
{
    // bind a listener and monitor a connecting socket that does not try again during the test
    static constexpr int reconnectInterval = 5000;
    zmq::socket_t listener = openSocket(zmq::socket_type::pull);
    const std::string endpoint = bindWildcard(listener);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    MockMonitor monitor;
    monitor.init(pusher, TestSupport::getUniqueInprocEndpoint("monitor-client"), ZMQ_EVENT_ALL);
    pusher.set(zmq::sockopt::reconnect_ivl, reconnectInterval);
    pusher.connect(endpoint);

    // the connection comes up after a delayed connect
    REQUIRE(waitForCallbacks(monitor, ZMQ_EVENT_HANDSHAKE_SUCCEEDED, 1));
    REQUIRE(getEventCount(monitor.getEvents(), ZMQ_EVENT_CONNECTED) == static_cast<size_t>(1));
    REQUIRE(monitor.getEvents().front().id == ZMQ_EVENT_CONNECT_DELAYED);
    REQUIRE(monitor.getEvents().front().endpoint == endpoint);

    // the listener goes away and the connecting side sees the disconnect
    listener.close();
    REQUIRE(waitForCallbacks(monitor, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(getFirstEvent(monitor.getEvents(), ZMQ_EVENT_DISCONNECTED).endpoint == endpoint);
}

TEST_CASE_METHOD(TestApiMonitor,
                 "An event mask hides the events that it leaves out",
                 "[ApiMonitor][testEventMask]")
{
    // monitor a listener for the bind, the accept and the disconnect only
    zmq::socket_t listener = openSocket(zmq::socket_type::pull);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(listener,
                         monitorSocket,
                         ZMQ_EVENT_LISTENING | ZMQ_EVENT_ACCEPTED | ZMQ_EVENT_DISCONNECTED));
    const std::string endpoint = bindWildcard(listener);

    // connect a peer and move a message through, the handshake is over when the message arrives
    zmq::socket_t peer = openSocket(zmq::socket_type::push);
    peer.connect(endpoint);
    REQUIRE(peer.send(zmq::str_buffer("hello"), zmq::send_flags::none).has_value());
    zmq::message_t message;
    REQUIRE(TestSupport::waitFor([&listener, &message]() {
        return listener.recv(message, zmq::recv_flags::dontwait).has_value();
    }));

    // close the peer and wait for the disconnect, which is the last event of the mask
    peer.close();
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_DISCONNECTED, 1));

    // the stop event is not in the mask either, so the stop sends nothing more
    REQUIRE(stopMonitor(listener));
    collectEvents(monitorSocket, events);

    // the monitor showed the three events of the mask in their order and nothing else
    REQUIRE(events.size() == static_cast<size_t>(3));
    REQUIRE(events.at(0).id == ZMQ_EVENT_LISTENING);
    REQUIRE(events.at(1).id == ZMQ_EVENT_ACCEPTED);
    REQUIRE(events.at(2).id == ZMQ_EVENT_DISCONNECTED);
}

TEST_CASE_METHOD(TestApiMonitor,
                 "A stopped monitor ends with the stop event, a second monitor takes over",
                 "[ApiMonitor][testStopAndRestart]")
{
    // start a monitor and take its listening event
    zmq::socket_t listener = openSocket(zmq::socket_type::pull);
    zmq::socket_t firstMonitor;
    REQUIRE(startMonitor(listener, firstMonitor, ZMQ_EVENT_ALL));
    const std::string endpoint = bindWildcard(listener);
    std::vector<SocketEvent> firstEvents;
    REQUIRE(waitForEvents(firstMonitor, firstEvents, ZMQ_EVENT_LISTENING, 1));

    // a second monitor call replaces the first one, which ends with the stop event
    zmq::socket_t secondMonitor;
    REQUIRE(startMonitor(listener, secondMonitor, ZMQ_EVENT_ALL));
    REQUIRE(waitForEvents(firstMonitor, firstEvents, ZMQ_EVENT_MONITOR_STOPPED, 1));

    // the second monitor sees what happens from now on
    zmq::socket_t peer = openSocket(zmq::socket_type::push);
    peer.connect(endpoint);
    std::vector<SocketEvent> secondEvents;
    REQUIRE(waitForEvents(secondMonitor, secondEvents, ZMQ_EVENT_ACCEPTED, 1));
    REQUIRE(getEventCount(secondEvents, ZMQ_EVENT_LISTENING) == static_cast<size_t>(0));

    // the stop call ends the second monitor in the same way
    REQUIRE(stopMonitor(listener));
    REQUIRE(waitForEvents(secondMonitor, secondEvents, ZMQ_EVENT_MONITOR_STOPPED, 1));
    REQUIRE(secondEvents.back().id == ZMQ_EVENT_MONITOR_STOPPED);
}

TEST_CASE_METHOD(
    TestApiMonitor,
    "The monitor call refuses a bad endpoint, a used endpoint, a wide mask and a bad socket",
    "[ApiMonitor][testMonitorErrors]")
{
    // open a socket
    zmq::socket_t socket = openSocket(zmq::socket_type::pull);

    // the events travel over in-process sockets only
    const std::string tcpEndpoint = TestSupport::getWildcardEndpoint();
    REQUIRE(zmq_socket_monitor(socket.handle(), tcpEndpoint.c_str(), ZMQ_EVENT_ALL) == -1);
    REQUIRE(zmq_errno() == EPROTONOSUPPORT);

    // an endpoint without a transport is an invalid argument
    REQUIRE(zmq_socket_monitor(socket.handle(), "monitor", ZMQ_EVENT_ALL) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the monitor call takes the 16 event bits of the stable API only
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("monitor-error");
    static constexpr int firstDraftEvent = 0x10000;
    REQUIRE(zmq_socket_monitor(socket.handle(), endpoint.c_str(), firstDraftEvent) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // NOTE: the stop event is sent with a blocking send, a monitor without a reader leaves it out of the mask
    REQUIRE(zmq_socket_monitor(socket.handle(), endpoint.c_str(), ZMQ_EVENT_LISTENING) == 0);

    // a second socket cannot monitor on an endpoint that is in use
    zmq::socket_t otherSocket = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_socket_monitor(otherSocket.handle(), endpoint.c_str(), ZMQ_EVENT_LISTENING) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);
    REQUIRE(stopMonitor(socket));

    // a missing socket is refused
    REQUIRE(zmq_socket_monitor(nullptr, endpoint.c_str(), ZMQ_EVENT_ALL) == -1);
    REQUIRE(zmq_errno() == ENOTSOCK);
}

TEST_CASE_METHOD(
    TestApiMonitor,
    "A bind to a used endpoint is reported as a bind failure with the address in use code",
    "[ApiMonitor][testBindFailed]")
{
    // bind a first socket
    zmq::socket_t first = openSocket(zmq::socket_type::pull);
    const std::string endpoint = bindWildcard(first);

    // monitor a second socket and bind it to the same endpoint
    zmq::socket_t second = openSocket(zmq::socket_type::pull);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(second, monitorSocket, ZMQ_EVENT_ALL));
    REQUIRE(zmq_bind(second.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);

    // the monitor tells about the failure with the error code as the value
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_BIND_FAILED, 1));
    const SocketEvent bindFailed = getFirstEvent(events, ZMQ_EVENT_BIND_FAILED);
    REQUIRE(bindFailed.value == static_cast<uint32_t>(EADDRINUSE));

    // NOTE: the bind failure names no transport, unlike the other events that name an endpoint
    const std::string transportPrefix = "tcp://";
    REQUIRE(endpoint.compare(0, transportPrefix.size(), transportPrefix) == 0);
    REQUIRE(bindFailed.endpoint == endpoint.substr(transportPrefix.size()));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(second));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "An unbind closes the listener and the monitor reports it",
                 "[ApiMonitor][testClosed]")
{
    // bind a monitored socket
    zmq::socket_t listener = openSocket(zmq::socket_type::pull);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(listener, monitorSocket, ZMQ_EVENT_ALL));
    const std::string endpoint = bindWildcard(listener);

    // unbind the endpoint
    listener.unbind(endpoint);

    // the listener closed its descriptor, which the value names
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_CLOSED, 1));
    const SocketEvent closed = getFirstEvent(events, ZMQ_EVENT_CLOSED);
    REQUIRE(closed.endpoint == endpoint);
    REQUIRE(closed.value == getFirstEvent(events, ZMQ_EVENT_LISTENING).value);

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(listener));
}

TEST_CASE_METHOD(
    TestApiMonitor,
    "A connect to a closed port retries with the reconnect interval doubled up to its maximum",
    "[ApiMonitor][testReconnectBackoff]")
{
    // connect to a port that nobody listens on, 20 ms at first and 80 ms at most
    const std::string endpoint = getRefusedEndpoint();
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.set(zmq::sockopt::reconnect_ivl, 20);
    pusher.set(zmq::sockopt::reconnect_ivl_max, 80);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(pusher, monitorSocket, ZMQ_EVENT_ALL));
    pusher.connect(endpoint);

    // wait for four retries
    static constexpr size_t retryCount = 4;
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_CONNECT_RETRIED, retryCount));

    // every retry follows a delayed connect, and the connection never came up
    REQUIRE(getEventCount(events, ZMQ_EVENT_CONNECT_DELAYED) >= retryCount);
    REQUIRE(getEventCount(events, ZMQ_EVENT_CONNECTED) == static_cast<size_t>(0));

    // the value of a retry is its interval in milliseconds, it doubles and stops at the maximum
    std::vector<uint32_t> intervals = getRetryIntervals(events);
    intervals.resize(retryCount);
    REQUIRE(intervals == std::vector<uint32_t>({20, 40, 80, 80}));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(pusher));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "Without a maximum the reconnect interval stays at its base plus a random part",
                 "[ApiMonitor][testReconnectWithoutMaximum]")
{
    // connect to a port that nobody listens on, 20 ms and no maximum
    static constexpr int reconnectInterval = 20;
    const std::string endpoint = getRefusedEndpoint();
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.set(zmq::sockopt::reconnect_ivl, reconnectInterval);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(pusher, monitorSocket, ZMQ_EVENT_CONNECT_RETRIED));
    pusher.connect(endpoint);

    // wait for four retries
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_CONNECT_RETRIED, 4));

    // every interval is between the base and twice the base, the random part keeps peers apart
    const std::vector<uint32_t> intervals = getRetryIntervals(events);
    std::for_each(intervals.cbegin(), intervals.cend(), [](const uint32_t interval) {
        CAPTURE(interval);
        REQUIRE(interval >= static_cast<uint32_t>(reconnectInterval));
        REQUIRE(interval < static_cast<uint32_t>(2 * reconnectInterval));
    });

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(pusher));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "A maximum that equals the base keeps the interval constant",
                 "[ApiMonitor][testReconnectConstantInterval]")
{
    // connect to a port that nobody listens on, 20 ms with a maximum of 20 ms
    static constexpr int reconnectInterval = 20;
    const std::string endpoint = getRefusedEndpoint();
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.set(zmq::sockopt::reconnect_ivl, reconnectInterval);
    pusher.set(zmq::sockopt::reconnect_ivl_max, reconnectInterval);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(pusher, monitorSocket, ZMQ_EVENT_CONNECT_RETRIED));
    pusher.connect(endpoint);

    // wait for three retries
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_CONNECT_RETRIED, 3));

    // every interval is the base
    const std::vector<uint32_t> intervals = getRetryIntervals(events);
    std::for_each(intervals.cbegin(), intervals.cend(), [](const uint32_t interval) {
        REQUIRE(interval == static_cast<uint32_t>(reconnectInterval));
    });

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(pusher));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "A peer with another mechanism fails the handshake with a protocol event",
                 "[ApiMonitor][testHandshakeFailedProtocol]")
{
    // bind a monitored DEALER, which speaks the NULL mechanism
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(dealer, monitorSocket, ZMQ_EVENT_ALL));
    const std::string endpoint = bindWildcard(dealer);

    // let a raw peer greet it with the PLAIN mechanism
    zmq::socket_t streamPeer = openSocket(zmq::socket_type::stream);
    REQUIRE(sendRawBytes(streamPeer, endpoint, getGreeting("PLAIN")));

    // the handshake fails with the mechanism mismatch and never succeeds
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL, 1));
    REQUIRE(getFirstEvent(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == static_cast<size_t>(0));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(dealer));
}

TEST_CASE_METHOD(
    TestApiMonitor,
    "A ZMTP 2.0 peer talks to a socket without ZAP and is disconnected by one with ZAP",
    "[ApiMonitor][testOldPeer]")
{
    // an empty identity frame and a message of one frame, in the framing of ZMTP 2.0
    const std::string oldFrames("\x00\x00\x00\x05hello", 9);

    // a PULL without a ZAP domain takes the message of the old peer
    zmq::socket_t openPull = openSocket(zmq::socket_type::pull);
    zmq::socket_t openPeer = openSocket(zmq::socket_type::stream);
    REQUIRE(sendRawBytes(openPeer, bindWildcard(openPull), getOldGreeting() + oldFrames));
    zmq::message_t message;
    REQUIRE(TestSupport::waitFor([&openPull, &message]() {
        return openPull.recv(message, zmq::recv_flags::dontwait).has_value();
    }));
    REQUIRE(message.to_string() == "hello");

    // a PULL with a domain has ZAP, a peer without a mechanism can not be authenticated
    zmq::socket_t zapPull = openSocket(zmq::socket_type::pull);
    zapPull.set(zmq::sockopt::zap_domain, "global");
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(zapPull, monitorSocket, ZMQ_EVENT_ALL));
    zmq::socket_t zapPeer = openSocket(zmq::socket_type::stream);
    REQUIRE(sendRawBytes(zapPeer, bindWildcard(zapPull), getOldGreeting() + oldFrames));

    // the connection ends without an event that names the reason, and the message never arrives
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == static_cast<size_t>(0));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL) == static_cast<size_t>(0));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL) == static_cast<size_t>(0));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH) == static_cast<size_t>(0));
    REQUIRE_FALSE(zapPull.recv(message, zmq::recv_flags::dontwait).has_value());

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(zapPull));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "A command that the handshake does not expect fails it with a protocol event",
                 "[ApiMonitor][testUnexpectedCommand]")
{
    // bind a monitored DEALER
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(dealer, monitorSocket, ZMQ_EVENT_ALL));
    const std::string endpoint = bindWildcard(dealer);

    // let a raw peer greet it correctly and send a command that is not the ready command
    zmq::socket_t streamPeer = openSocket(zmq::socket_type::stream);
    REQUIRE(sendRawBytes(streamPeer,
                         endpoint,
                         getGreeting("NULL") + getCommandFrame(getCommandBody("BOGUS", ""))));

    // the handshake fails with an unexpected command
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL, 1));
    REQUIRE(getFirstEvent(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_UNEXPECTED_COMMAND));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(dealer));
}

TEST_CASE_METHOD(TestApiMonitor,
                 "A malformed handshake command fails the handshake with the error of its command",
                 "[ApiMonitor][testMalformedCommand]")
{
    // list broken commands for the NULL mechanism and for a PLAIN server
    static constexpr char tooLongReason = 10;
    static constexpr char tooLongUsername = 8;
    const std::string helloBody = getCommandBody("HELLO", "");
    const std::vector<BrokenHandshake> brokenHandshakes
        = {{"an ERROR command without the reason length",
            false,
            "NULL",
            getCommandBody("ERROR", ""),
            ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_ERROR},
           {"an ERROR command with a reason longer than the command",
            false,
            "NULL",
            getCommandBody("ERROR", std::string(1, tooLongReason) + "abc"),
            ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_ERROR},
           {"a HELLO command without a user name",
            true,
            "PLAIN",
            helloBody,
            ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_HELLO},
           {"a HELLO command with a user name longer than the command",
            true,
            "PLAIN",
            getCommandBody("HELLO", std::string(1, tooLongUsername) + "ab"),
            ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_HELLO},
           {"a HELLO command cut inside its name, so the name length covers the whole command",
            true,
            "PLAIN",
            helloBody.substr(0, helloBody.size() - 1),
            ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_UNSPECIFIED}};

    // break one handshake after the other with fresh sockets
    std::for_each(brokenHandshakes.cbegin(),
                  brokenHandshakes.cend(),
                  [this](const BrokenHandshake &brokenHandshake) {
                      // bind a monitored DEALER of the mechanism
                      CAPTURE(brokenHandshake.description);
                      zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
                      dealer.set(zmq::sockopt::plain_server, brokenHandshake.plainServer);
                      zmq::socket_t monitorSocket;
                      REQUIRE(startMonitor(dealer, monitorSocket, ZMQ_EVENT_ALL));
                      const std::string endpoint = bindWildcard(dealer);

                      // let a raw peer greet it and send the broken command
                      zmq::socket_t streamPeer = openSocket(zmq::socket_type::stream);
                      REQUIRE(sendRawBytes(streamPeer,
                                           endpoint,
                                           getGreeting(brokenHandshake.mechanism)
                                               + getCommandFrame(brokenHandshake.commandBody)));

                      // the handshake fails with the error of the command
                      std::vector<SocketEvent> events;
                      REQUIRE(waitForEvents(monitorSocket,
                                            events,
                                            ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL,
                                            1));
                      REQUIRE(getFirstEvent(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL).value
                              == brokenHandshake.protocolError);
                      REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED)
                              == static_cast<size_t>(0));

                      // stop the monitor before its reader closes
                      REQUIRE(stopMonitor(dealer));
                  });
}
