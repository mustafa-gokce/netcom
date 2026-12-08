#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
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
 * One command of the ZMTP stream, the name and the bytes behind the name.
 */
struct ZmtpCommand
{
    std::string name; // command name such as READY, PING or PONG
    std::string data; // bytes behind the name
};

/*
 * The raw TCP peer that a STREAM socket plays, which speaks just enough ZMTP to greet a ZeroMQ socket.
 */
struct ScriptedPeer
{
    std::string routingId;               // routing id of the newest connection
    std::vector<std::string> routingIds; // routing ids of every connection so far
    std::string received;                // bytes of the newest connection that are not taken yet
    bool greetingTaken = false;          // greeting of the ZeroMQ socket is removed from the bytes
    size_t connectCount = 0;             // connections that the STREAM socket announced
    size_t disconnectCount = 0;          // disconnections that the STREAM socket announced
    bool handshakeAnswered = true;       // send greeting and ready command on a new connection
};

/*
 * An option of the liveness group and a value that the option refuses.
 */
struct RefusedValue
{
    int option = 0; // option name, one of the ZMQ_ constants
    int value = 0;  // value outside the range of the option
};

} // namespace

class TestApiHeartbeat
{
public:
    /*
     * ZeroMQ heartbeat API test fixture.
     */
    TestApiHeartbeat()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiHeartbeat()
    {
        // close context
        this->context.reset(nullptr);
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
     * Start the monitor of a socket for every event and connect a PAIR socket that reads the events.
     */
    [[nodiscard]] bool startMonitor(zmq::socket_t &socket, zmq::socket_t &monitorSocket) const
    {
        // start the monitor on an in-process endpoint of its own
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("heartbeat-monitor");
        if (zmq_socket_monitor(socket.handle(), endpoint.c_str(), ZMQ_EVENT_ALL) != 0) {
            return false;
        }

        // connect the socket that reads the events
        monitorSocket = this->openSocket(zmq::socket_type::pair);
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
            socketEvent.endpoint = endpointFrame.to_string();
            events.push_back(socketEvent);
        }
    }

    /*
     * Count the events of one id in the list.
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
     * Get the greeting of ZMTP 3.1 for the NULL mechanism, which is 64 bytes long.
     */
    [[nodiscard]] static std::string getGreeting()
    {
        // build the signature: a byte of all ones, eight padding bytes and the byte 0x7F
        static constexpr size_t paddingSize = 8;
        std::string greeting;
        greeting.push_back(static_cast<char>(0xFF));
        greeting.append(paddingSize, '\0');
        greeting.push_back(static_cast<char>(0x7F));

        // add the version 3.1 and the mechanism name in a field of 20 bytes
        static constexpr size_t mechanismSize = 20;
        std::string mechanism = "NULL";
        mechanism.resize(mechanismSize, '\0');
        greeting.push_back(static_cast<char>(3));
        greeting.push_back(static_cast<char>(1));
        greeting += mechanism;

        // add the as-server byte, which is zero for the NULL mechanism, and the filler
        static constexpr size_t fillerSize = 31;
        greeting.push_back('\0');
        greeting.append(fillerSize, '\0');

        // expose the greeting
        return greeting;
    }

    /*
     * Get the bytes of a short command frame with the name and the data behind the name.
     */
    [[nodiscard]] static std::string getCommandFrame(const std::string &name,
                                                     const std::string &data)
    {
        // build the command body, the name has a one byte length in front
        std::string body;
        body.push_back(static_cast<char>(name.size()));
        body += name;
        body += data;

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
     * Get the ready command that names the socket type of a ROUTER, which a DEALER accepts as a peer.
     */
    [[nodiscard]] static std::string getReadyCommand()
    {
        // build the property Socket-Type with a one byte name size and a four byte big-endian value size
        const std::string name = "Socket-Type";
        const std::string value = "ROUTER";
        std::string property;
        property.push_back(static_cast<char>(name.size()));
        property += name;
        property.append(3, '\0');
        property.push_back(static_cast<char>(value.size()));
        property += value;

        // expose the command
        return getCommandFrame("READY", property);
    }

    /*
     * Get the ping command with a time to live in deciseconds and a context.
     */
    [[nodiscard]] static std::string getPingCommand(const uint16_t timeToLive,
                                                    const std::string &pingContext)
    {
        // build the big-endian time to live and the context
        std::string data;
        data.push_back(static_cast<char>(timeToLive >> 8));
        data.push_back(static_cast<char>(timeToLive & 0xFF));
        data += pingContext;

        // expose the command
        return getCommandFrame("PING", data);
    }

    /*
     * Send bytes to a connection of a STREAM socket.
     */
    [[nodiscard]] static bool sendBytes(zmq::socket_t &socket,
                                        const std::string &routingId,
                                        const std::string &bytes)
    {
        // send the routing id frame
        const zmq::send_result_t routingIdResult = socket.send(zmq::buffer(routingId),
                                                               zmq::send_flags::sndmore);
        if (!routingIdResult.has_value()) {
            return false;
        }

        // send the frame with the bytes
        const zmq::send_result_t bytesResult = socket.send(zmq::buffer(bytes),
                                                           zmq::send_flags::none);
        return bytesResult.has_value();
    }

    /*
     * Serve the STREAM socket of the scripted peer: take what arrived and greet a new connection.
     * The messages of two connections may arrive in any order, so the routing id tells them apart.
     * Get false when sending the greeting failed.
     */
    [[nodiscard]] static bool servePeer(zmq::socket_t &socket, ScriptedPeer &peer)
    {
        // take every message that waits
        while (true) {
            // read the routing id frame
            zmq::message_t routingIdFrame;
            const zmq::recv_result_t routingIdResult = socket.recv(routingIdFrame,
                                                                   zmq::recv_flags::dontwait);
            if (!routingIdResult.has_value()) {
                return true;
            }

            // read the frame with the bytes
            zmq::message_t bytesFrame;
            const zmq::recv_result_t bytesResult = socket.recv(bytesFrame, zmq::recv_flags::none);
            if (!bytesResult.has_value()) {
                return true;
            }

            // keep the bytes of the newest connection, older connections have nothing to say
            const std::string routingId = routingIdFrame.to_string();
            if (!bytesFrame.empty()) {
                if (routingId == peer.routingId) {
                    peer.received += bytesFrame.to_string();
                }
                continue;
            }

            // an empty frame of a known connection announces its end
            if (std::find(peer.routingIds.cbegin(), peer.routingIds.cend(), routingId)
                != peer.routingIds.cend()) {
                ++peer.disconnectCount;
                continue;
            }

            // an empty frame of an unknown connection announces it, the stream starts clean
            ++peer.connectCount;
            peer.routingIds.push_back(routingId);
            peer.routingId = routingId;
            peer.received.clear();
            peer.greetingTaken = false;

            // greet the ZeroMQ socket and announce the socket type
            if (peer.handshakeAnswered
                && !sendBytes(socket, peer.routingId, getGreeting() + getReadyCommand())) {
                return false;
            }
        }
    }

    /*
     * Take the next command out of the bytes that the peer received, message frames are skipped.
     * Get false when the bytes hold no complete command yet.
     */
    [[nodiscard]] static bool takeCommand(ScriptedPeer &peer, ZmtpCommand &command)
    {
        // remove the greeting of the ZeroMQ socket first
        static constexpr size_t greetingSize = 64;
        if (!peer.greetingTaken) {
            if (peer.received.size() < greetingSize) {
                return false;
            }
            peer.received.erase(0, greetingSize);
            peer.greetingTaken = true;
        }

        // walk the frames until a command is complete
        static constexpr uint8_t longFlag = 0x02;
        static constexpr uint8_t commandFlag = 0x04;
        static constexpr size_t shortSizeLength = 1;
        static constexpr size_t longSizeLength = 8;
        while (!peer.received.empty()) {
            // read the flags and the size, a long frame has an eight byte size
            const uint8_t flags = static_cast<uint8_t>(peer.received.at(0));
            const size_t sizeLength = (flags & longFlag) == longFlag ? longSizeLength
                                                                     : shortSizeLength;
            if (peer.received.size() < 1 + sizeLength) {
                return false;
            }
            size_t bodySize = 0;
            for (size_t index = 0; index < sizeLength; ++index) {
                bodySize = bodySize * 256 + static_cast<uint8_t>(peer.received.at(1 + index));
            }

            // wait until the whole frame arrived
            const size_t frameSize = 1 + sizeLength + bodySize;
            if (peer.received.size() < frameSize) {
                return false;
            }
            const std::string body = peer.received.substr(1 + sizeLength, bodySize);
            peer.received.erase(0, frameSize);

            // skip message frames and empty commands, which carry no name
            if ((flags & commandFlag) != commandFlag || body.empty()) {
                continue;
            }

            // split the command body into the name and the data behind it
            const size_t nameSize = static_cast<uint8_t>(body.at(0));
            command.name = body.substr(1, nameSize);
            command.data = body.size() > 1 + nameSize ? body.substr(1 + nameSize) : std::string();
            return true;
        }

        // no complete frame yet
        return false;
    }

    /*
     * Wait until the peer received a command of a name and get it.
     * Commands of other names are dropped on the way.
     * Get false when it does not arrive in time.
     */
    [[nodiscard]] static bool waitForCommand(zmq::socket_t &socket,
                                             ScriptedPeer &peer,
                                             const std::string &name,
                                             ZmtpCommand &command)
    {
        // serve the peer and take commands until the name matches
        return TestSupport::waitFor([&socket, &peer, &name, &command]() {
            // serve the socket
            if (!servePeer(socket, peer)) {
                return false;
            }

            // look at every complete command
            while (takeCommand(peer, command)) {
                if (command.name == name) {
                    return true;
                }
            }
            return false;
        });
    }

    /*
     * Wait until the peer saw a number of connections.
     * Get false when they do not show in time.
     */
    [[nodiscard]] static bool waitForConnections(zmq::socket_t &socket,
                                                 ScriptedPeer &peer,
                                                 const size_t count)
    {
        // serve the peer until enough connections arrived
        return TestSupport::waitFor([&socket, &peer, count]() {
            return servePeer(socket, peer) && peer.connectCount >= count;
        });
    }

    /*
     * Wait until the peer saw a number of disconnections.
     * Get false when they do not show in time.
     */
    [[nodiscard]] static bool waitForDisconnections(zmq::socket_t &socket,
                                                    ScriptedPeer &peer,
                                                    const size_t count)
    {
        // serve the peer until enough connections ended
        return TestSupport::waitFor([&socket, &peer, count]() {
            return servePeer(socket, peer) && peer.disconnectCount >= count;
        });
    }

    // delete copy and move operators
    TestApiHeartbeat(const TestApiHeartbeat &other) = delete;
    TestApiHeartbeat &operator=(const TestApiHeartbeat &other) = delete;
    TestApiHeartbeat(TestApiHeartbeat &&other) noexcept = delete;
    TestApiHeartbeat &operator=(TestApiHeartbeat &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiHeartbeat,
                 "The liveness options have their documented defaults",
                 "[ApiHeartbeat][testDefaults]")
{
    // open a socket that connects
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);

    // check the heartbeat defaults, which are off
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ivl) == 0);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_timeout) == -1);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 0);

    // check the handshake and reconnect defaults in milliseconds
    REQUIRE(socket.get(zmq::sockopt::handshake_ivl) == 30000);
    REQUIRE(socket.get(zmq::sockopt::reconnect_ivl) == 100);
    REQUIRE(socket.get(zmq::sockopt::reconnect_ivl_max) == 0);

    // check the keepalive group, which leaves the system defaults alone
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive) == -1);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_idle) == -1);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_cnt) == -1);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_intvl) == -1);

    // check the limits of the connection, zero leaves them to the system
    REQUIRE(socket.get(zmq::sockopt::tcp_maxrt) == 0);
    REQUIRE(socket.get(zmq::sockopt::connect_timeout) == 0);
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "The liveness options are read back as they were set",
                 "[ApiHeartbeat][testSetAndGet]")
{
    // open a socket that connects
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);

    // set the heartbeat options
    socket.set(zmq::sockopt::heartbeat_ivl, 250);
    socket.set(zmq::sockopt::heartbeat_timeout, 1500);
    socket.set(zmq::sockopt::heartbeat_ttl, 3000);

    // set the handshake and reconnect options
    socket.set(zmq::sockopt::handshake_ivl, 2000);
    socket.set(zmq::sockopt::reconnect_ivl, 50);
    socket.set(zmq::sockopt::reconnect_ivl_max, 800);

    // set the keepalive group in seconds and the connection limits in milliseconds
    socket.set(zmq::sockopt::tcp_keepalive, 1);
    socket.set(zmq::sockopt::tcp_keepalive_idle, 30);
    socket.set(zmq::sockopt::tcp_keepalive_cnt, 4);
    socket.set(zmq::sockopt::tcp_keepalive_intvl, 5);
    socket.set(zmq::sockopt::tcp_maxrt, 7000);
    socket.set(zmq::sockopt::connect_timeout, 900);

    // check the heartbeat options
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ivl) == 250);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_timeout) == 1500);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 3000);

    // check the handshake and reconnect options
    REQUIRE(socket.get(zmq::sockopt::handshake_ivl) == 2000);
    REQUIRE(socket.get(zmq::sockopt::reconnect_ivl) == 50);
    REQUIRE(socket.get(zmq::sockopt::reconnect_ivl_max) == 800);

    // check the keepalive group and the connection limits
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive) == 1);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_idle) == 30);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_cnt) == 4);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_intvl) == 5);
    REQUIRE(socket.get(zmq::sockopt::tcp_maxrt) == 7000);
    REQUIRE(socket.get(zmq::sockopt::connect_timeout) == 900);
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "The time to live is cut to whole deciseconds and has an upper limit",
                 "[ApiHeartbeat][testTimeToLive]")
{
    // open a socket
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);

    // a value between two deciseconds is cut down
    socket.set(zmq::sockopt::heartbeat_ttl, 1550);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 1500);

    // the largest value that fits the two byte field of the ping command is accepted
    socket.set(zmq::sockopt::heartbeat_ttl, 6553599);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 6553500);

    // a time to live of zero turns the announcement off again
    socket.set(zmq::sockopt::heartbeat_ttl, 0);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 0);

    // NOTE: libzmq divides by 100 before the range check, so a small negative value is taken as zero
    const int slightlyNegative = -50;
    REQUIRE(zmq_setsockopt(socket.handle(),
                           ZMQ_HEARTBEAT_TTL,
                           &slightlyNegative,
                           sizeof(slightlyNegative))
            == 0);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 0);

    // a value above the field is refused
    const int tooLarge = 6553600;
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_HEARTBEAT_TTL, &tooLarge, sizeof(tooLarge)) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "Values that no option accepts are refused with an invalid argument error",
                 "[ApiHeartbeat][testInvalidValues]")
{
    // open a socket
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);

    // list option and value pairs that the options refuse
    const std::vector<RefusedValue> refusedValues = {{ZMQ_HEARTBEAT_IVL, -1},
                                                     {ZMQ_HEARTBEAT_TIMEOUT, -2},
                                                     {ZMQ_HEARTBEAT_TTL, -100},
                                                     {ZMQ_HANDSHAKE_IVL, -1},
                                                     {ZMQ_RECONNECT_IVL, -2},
                                                     {ZMQ_RECONNECT_IVL_MAX, -1},
                                                     {ZMQ_TCP_KEEPALIVE, 2},
                                                     {ZMQ_TCP_KEEPALIVE_IDLE, -2},
                                                     {ZMQ_TCP_KEEPALIVE_CNT, -2},
                                                     {ZMQ_TCP_KEEPALIVE_INTVL, -2},
                                                     {ZMQ_TCP_MAXRT, -1},
                                                     {ZMQ_CONNECT_TIMEOUT, -1}};

    // check that every pair is refused
    std::for_each(refusedValues.cbegin(),
                  refusedValues.cend(),
                  [&socket](const RefusedValue &refusedValue) {
                      CAPTURE(refusedValue.option, refusedValue.value);
                      REQUIRE(zmq_setsockopt(socket.handle(),
                                             refusedValue.option,
                                             &refusedValue.value,
                                             sizeof(refusedValue.value))
                              == -1);
                      REQUIRE(zmq_errno() == EINVAL);
                  });

    // a value of the wrong size is refused too
    const uint8_t oneByte = 1;
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_HEARTBEAT_IVL, &oneByte, sizeof(oneByte)) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "A ZeroMQ peer that goes silent is dropped after the heartbeat timeout",
                 "[ApiHeartbeat][testDeadPeerDetected]")
{
    // bind the scripted peer, a STREAM socket that plays a ZMTP peer by hand
    zmq::socket_t server = openSocket(zmq::socket_type::stream);
    const std::string endpoint = bindWildcard(server);
    ScriptedPeer peer;

    // let a DEALER connect that pings every 50 ms, waits 300 ms for an answer and asks for 1500 ms
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::heartbeat_ivl, 50);
    dealer.set(zmq::sockopt::heartbeat_timeout, 300);
    dealer.set(zmq::sockopt::heartbeat_ttl, 1500);
    dealer.set(zmq::sockopt::reconnect_ivl, 50);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(dealer, monitorSocket));
    dealer.connect(endpoint);

    // the first ping names the time to live of the DEALER in deciseconds
    ZmtpCommand ping;
    REQUIRE(waitForCommand(server, peer, "PING", ping));
    REQUIRE(ping.data.size() >= static_cast<size_t>(2));
    const uint16_t timeToLive = static_cast<uint16_t>(static_cast<uint8_t>(ping.data.at(0)) * 256
                                                      + static_cast<uint8_t>(ping.data.at(1)));
    REQUIRE(timeToLive == 15);

    // never answer, the DEALER closes the connection and the monitor shows it
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) >= static_cast<size_t>(1));

    // the scripted peer sees the connection end with an empty frame
    REQUIRE(waitForDisconnections(server, peer, 1));

    // the DEALER connects again after the reconnect interval
    REQUIRE(waitForConnections(server, peer, 2));
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_CONNECTED, 2));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(dealer));
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "A peer that answers every ping is kept for longer than the heartbeat timeout",
                 "[ApiHeartbeat][testPongKeepsConnection]")
{
    // bind the scripted peer
    zmq::socket_t server = openSocket(zmq::socket_type::stream);
    const std::string endpoint = bindWildcard(server);
    ScriptedPeer peer;

    // let a DEALER connect that pings every 50 ms and waits 400 ms for the answer
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::heartbeat_ivl, 50);
    dealer.set(zmq::sockopt::heartbeat_timeout, 400);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(dealer, monitorSocket));
    dealer.connect(endpoint);

    // answer ten pings with a pong that repeats the context, ten pings span more than the timeout
    static constexpr size_t pingCount = 10;
    for (size_t pingIndex = 0; pingIndex < pingCount; ++pingIndex) {
        // wait for a ping, its data starts with the two byte time to live
        CAPTURE(pingIndex);
        ZmtpCommand ping;
        REQUIRE(waitForCommand(server, peer, "PING", ping));
        REQUIRE(ping.data.size() >= static_cast<size_t>(2));

        // answer it with a pong that carries the context behind the time to live
        const std::string pingContext = ping.data.substr(2);
        REQUIRE(sendBytes(server, peer.routingId, getCommandFrame("PONG", pingContext)));
    }

    // the connection survived the whole time
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED, 1));
    collectEvents(monitorSocket, events);
    REQUIRE(getEventCount(events, ZMQ_EVENT_DISCONNECTED) == static_cast<size_t>(0));
    REQUIRE(peer.connectCount == static_cast<size_t>(1));
    REQUIRE(peer.disconnectCount == static_cast<size_t>(0));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(dealer));
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "A ping with a time to live makes the receiver drop a peer that stays silent",
                 "[ApiHeartbeat][testPeerTimeToLive]")
{
    // bind a DEALER that does not ping by itself, with a monitor
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    const std::string endpoint = bindWildcard(dealer);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(dealer, monitorSocket));

    // let the scripted peer connect, it greets the DEALER at once
    zmq::socket_t peerSocket = openSocket(zmq::socket_type::stream);
    peerSocket.connect(endpoint);
    ScriptedPeer peer;
    REQUIRE(waitForConnections(peerSocket, peer, 1));
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED, 1));

    // ping with a time to live of two deciseconds and a context of three bytes
    REQUIRE(sendBytes(peerSocket, peer.routingId, getPingCommand(2, "abc")));

    // the DEALER answers with a pong that repeats the context
    ZmtpCommand pong;
    REQUIRE(waitForCommand(peerSocket, peer, "PONG", pong));
    REQUIRE(pong.data == "abc");

    // the peer stays silent, so the DEALER drops it when the time to live is over
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(waitForDisconnections(peerSocket, peer, 1));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(dealer));
}

TEST_CASE_METHOD(TestApiHeartbeat,
                 "The handshake interval drops a raw peer that never greets",
                 "[ApiHeartbeat][testHandshakeInterval]")
{
    // bind a DEALER that waits 200 ms for a handshake, with a monitor
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::handshake_ivl, 200);
    const std::string endpoint = bindWildcard(dealer);
    zmq::socket_t monitorSocket;
    REQUIRE(startMonitor(dealer, monitorSocket));

    // let a raw peer connect that stays silent
    zmq::socket_t peerSocket = openSocket(zmq::socket_type::stream);
    peerSocket.connect(endpoint);
    ScriptedPeer peer;
    peer.handshakeAnswered = false;
    REQUIRE(waitForConnections(peerSocket, peer, 1));

    // the raw peer gets the ten byte signature of the DEALER, which then waits for an answer
    static constexpr size_t signatureSize = 10;
    REQUIRE(TestSupport::waitFor([&peerSocket, &peer]() {
        return servePeer(peerSocket, peer) && peer.received.size() >= signatureSize;
    }));
    REQUIRE(static_cast<uint8_t>(peer.received.front()) == 0xFF);

    // the handshake fails without a protocol detail and the connection ends
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL, 1));
    REQUIRE(waitForEvents(monitorSocket, events, ZMQ_EVENT_DISCONNECTED, 1));
    REQUIRE(getEventCount(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == static_cast<size_t>(0));

    // the raw peer sees the end of the connection
    REQUIRE(waitForDisconnections(peerSocket, peer, 1));

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(dealer));
}

TEST_CASE_METHOD(
    TestApiHeartbeat,
    "A connection with the keepalive group and the retransmission limit still carries messages",
    "[ApiHeartbeat][testKeepaliveConnection]")
{
    // bind a PULL socket with the keepalive group in seconds and a retransmission limit of 10 s
    zmq::socket_t pull = openSocket(zmq::socket_type::pull);
    pull.set(zmq::sockopt::tcp_keepalive, 1);
    pull.set(zmq::sockopt::tcp_keepalive_idle, 30);
    pull.set(zmq::sockopt::tcp_keepalive_cnt, 3);
    pull.set(zmq::sockopt::tcp_keepalive_intvl, 5);
    pull.set(zmq::sockopt::tcp_maxrt, 10000);
    const std::string endpoint = bindWildcard(pull);

    // connect a PUSH socket with the same group and a connect timeout of 2 s
    zmq::socket_t push = openSocket(zmq::socket_type::push);
    push.set(zmq::sockopt::tcp_keepalive, 1);
    push.set(zmq::sockopt::tcp_keepalive_idle, 30);
    push.set(zmq::sockopt::tcp_keepalive_cnt, 3);
    push.set(zmq::sockopt::tcp_keepalive_intvl, 5);
    push.set(zmq::sockopt::connect_timeout, 2000);
    push.connect(endpoint);

    // send one message
    const std::string text = "alive";
    REQUIRE(push.send(zmq::buffer(text), zmq::send_flags::none).has_value());

    // check that it arrives
    zmq::message_t message;
    REQUIRE(TestSupport::waitFor(
        [&pull, &message]() { return pull.recv(message, zmq::recv_flags::dontwait).has_value(); }));
    REQUIRE(message.to_string() == text);
}
