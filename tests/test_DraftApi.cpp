#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

using namespace netcom;
using namespace std::chrono_literals;

namespace {

/*
 * Datagram that a DISH received, its group and its bytes.
 */
struct Datagram
{
    std::string group;          // group of the RADIO message
    std::vector<uint8_t> bytes; // payload of the RADIO message
};

/*
 * Send one snapshot as a RADIO message of a group, the way the arena does it.
 * libzmq 4.3.5 copies the group length, the group and the payload into a buffer of 8192 bytes without a check.
 * A datagram that getDatagramSizeAllowed rejects therefore never reaches zmq_send.
 * Get false for such a datagram.
 */
[[nodiscard]] bool sendSnapshot(zmq::socket_t &radio,
                                const std::string &group,
                                const std::vector<uint8_t> &payload)
{
    // refuse before the socket sees the message
    if (!ArenaMessages::getDatagramSizeAllowed(group.size(), payload.size())) {
        return false;
    }

    // the group is a property of the message
    zmq_msg_t message;
    if (zmq_msg_init_size(&message, payload.size()) != 0) {
        return false;
    }
    if (!payload.empty()) {
        std::memcpy(zmq_msg_data(&message), payload.data(), payload.size());
    }
    if (zmq_msg_set_group(&message, group.c_str()) != 0) {
        [[maybe_unused]] const int closeResult = zmq_msg_close(&message);
        return false;
    }
    const int sentSize = zmq_msg_send(&message, radio.handle(), ZMQ_DONTWAIT);
    if (sentSize < 0) {
        [[maybe_unused]] const int closeResult = zmq_msg_close(&message);
        return false;
    }
    return true;
}

} // namespace

class TestDraftApi
{
public:
    /*
     * Draft API test fixture.
     */
    TestDraftApi()
        : context(nullptr)
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestDraftApi()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestDraftApi(const TestDraftApi &other) = delete;
    TestDraftApi &operator=(const TestDraftApi &other) = delete;
    TestDraftApi(TestDraftApi &&other) noexcept = delete;
    TestDraftApi &operator=(TestDraftApi &&other) noexcept = delete;

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);
        return socket;
    }

    /*
     * Bind a DISH to the first free UDP port of the loopback address, get its endpoint.
     * A star port of udp binds but its number cannot be read back, so the test tries ports one after the other.
     */
    [[nodiscard]] bool bindDish(zmq::socket_t &dish,
                                std::string &endpoint,
                                const std::string &usedEndpoint = std::string()) const
    {
        // try the ports in turn
        static constexpr uint16_t firstPort = 5596; // first UDP port that a test tries for its DISH
        static constexpr uint16_t portCount = 40; // UDP ports that a test tries before it gives up
        for (uint16_t offset = 0; offset < portCount; ++offset) {
            const std::string candidate = "udp://127.0.0.1:" + std::to_string(firstPort + offset);
            if (candidate == usedEndpoint) {
                continue;
            }
            if (zmq_bind(dish.handle(), candidate.c_str()) == 0) {
                endpoint = candidate;
                return true;
            }
        }
        return false;
    }

    /*
     * Send the snapshot until the DISH receives it, UDP gives no delivery guarantee and the first datagram may be early.
     * Get the group and the bytes of the received message and every datagram that the DISH read before it.
     */
    [[nodiscard]] bool sendUntilReceived(zmq::socket_t &radio,
                                         zmq::socket_t &dish,
                                         const std::string &group,
                                         const std::vector<uint8_t> &payload,
                                         std::string &receivedGroup,
                                         std::vector<uint8_t> &receivedBytes,
                                         std::vector<Datagram> &skippedDatagrams) const
    {
        // every round sends once and looks once
        skippedDatagrams.clear();
        return TestSupport::waitFor(
            [&radio, &dish, &group, &payload, &receivedGroup, &receivedBytes, &skippedDatagrams]() {
                REQUIRE(sendSnapshot(radio, group, payload));
                zmq::message_t message;
                const zmq::recv_result_t result = dish.recv(message, zmq::recv_flags::dontwait);
                if (!result.has_value()) {
                    return false;
                }

                // a datagram of an older round, another group or another payload is kept for the test and skipped
                Datagram datagram;
                datagram.group = message.group();
                datagram.bytes.assign(static_cast<const uint8_t *>(message.data()),
                                      static_cast<const uint8_t *>(message.data()) + message.size());
                if (datagram.group != group || datagram.bytes != payload) {
                    skippedDatagrams.push_back(datagram);
                    return false;
                }
                receivedGroup = datagram.group;
                receivedBytes = datagram.bytes;
                return true;
            });
    }

    /*
     * Send the snapshot until the DISH receives it, the datagrams read before it do not matter.
     */
    [[nodiscard]] bool sendUntilReceived(zmq::socket_t &radio,
                                         zmq::socket_t &dish,
                                         const std::string &group,
                                         const std::vector<uint8_t> &payload,
                                         std::string &receivedGroup,
                                         std::vector<uint8_t> &receivedBytes) const
    {
        // forget the skipped datagrams
        std::vector<Datagram> skippedDatagrams;
        return this->sendUntilReceived(radio,
                                       dish,
                                       group,
                                       payload,
                                       receivedGroup,
                                       receivedBytes,
                                       skippedDatagrams);
    }

    /*
     * Receive one message of a socket within the wait timeout of the tests.
     */
    [[nodiscard]] static bool receiveMessage(zmq::socket_t &socket, zmq::message_t &message)
    {
        // wait for the message
        return TestSupport::waitFor([&socket, &message]() {
            const zmq::recv_result_t result = socket.recv(message, zmq::recv_flags::dontwait);
            return result.has_value();
        });
    }

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets
};

TEST_CASE_METHOD(TestDraftApi,
                 "RADIO delivers to the groups that a DISH joined and to none that it left",
                 "[DraftApi][testRadioDish]")
{
    // a DISH on a UDP port and a RADIO that connects to it
    zmq::socket_t dish = openSocket(zmq::socket_type::dish);
    std::string endpoint;
    REQUIRE(bindDish(dish, endpoint));
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.connect(endpoint);

    // the DISH joins the group of room 1 and gets the snapshot of it
    dish.join("room.1.");
    const std::vector<uint8_t> snapshot({1, 2, 3, 4, 5, 6, 7, 8});
    std::string receivedGroup;
    std::vector<uint8_t> receivedBytes;
    REQUIRE(sendUntilReceived(radio, dish, "room.1.", snapshot, receivedGroup, receivedBytes));
    REQUIRE(receivedGroup == "room.1.");
    REQUIRE(receivedBytes == snapshot);

    // a message to a group that the DISH did not join is filtered out, the one UDP path keeps the order
    dish.join("room.2.");
    REQUIRE(sendSnapshot(radio, "room.3.", std::vector<uint8_t>({9})));
    std::vector<Datagram> skippedDatagrams;
    REQUIRE(sendUntilReceived(
        radio, dish, "room.2.", snapshot, receivedGroup, receivedBytes, skippedDatagrams));
    REQUIRE(receivedGroup == "room.2.");
    REQUIRE(std::none_of(skippedDatagrams.cbegin(),
                         skippedDatagrams.cend(),
                         [](const Datagram &datagram) { return datagram.group == "room.3."; }));

    // after the leave the group is filtered out as well, room 2 still arrives, the marker 0xEE follows the leave
    dish.leave("room.1.");
    const std::vector<uint8_t> marker({0xEE});
    REQUIRE(sendSnapshot(radio, "room.1.", marker));
    bool markerSeen = false;
    bool secondReceived = false;
    REQUIRE(TestSupport::waitFor([&radio, &dish, &snapshot, &markerSeen, &secondReceived]() {
        REQUIRE(sendSnapshot(radio, "room.2.", snapshot));
        zmq::message_t message;
        while (dish.recv(message, zmq::recv_flags::dontwait).has_value()) {
            const std::string messageGroup = message.group();
            markerSeen = markerSeen || (message.size() == 1 && messageGroup == "room.1.");
            secondReceived = secondReceived || messageGroup == "room.2.";
        }
        return secondReceived;
    }));
    REQUIRE_FALSE(markerSeen);

    // a leave of a group that was never joined is an error of libzmq
    REQUIRE(zmq_leave(dish.handle(), "never.joined.") == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_join(dish.handle(), "room.2.") == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestDraftApi,
                 "Two DISH members of one group both get the datagram of the RADIO",
                 "[DraftApi][testRadioTwoDishes]")
{
    // a RADIO has one UDP connection for each DISH
    zmq::socket_t firstDish = openSocket(zmq::socket_type::dish);
    zmq::socket_t secondDish = openSocket(zmq::socket_type::dish);
    std::string firstEndpoint;
    std::string secondEndpoint;
    REQUIRE(bindDish(firstDish, firstEndpoint));
    REQUIRE(bindDish(secondDish, secondEndpoint, firstEndpoint));
    REQUIRE_FALSE(firstEndpoint == secondEndpoint);
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.connect(firstEndpoint);
    radio.connect(secondEndpoint);
    firstDish.join("room.7.");
    secondDish.join("room.7.");

    // both get the same snapshot
    const std::vector<uint8_t> snapshot(100, 0x5A);
    std::string group;
    std::vector<uint8_t> bytes;
    REQUIRE(sendUntilReceived(radio, firstDish, "room.7.", snapshot, group, bytes));
    REQUIRE(bytes == snapshot);
    REQUIRE(sendUntilReceived(radio, secondDish, "room.7.", snapshot, group, bytes));
    REQUIRE(bytes == snapshot);
}

TEST_CASE_METHOD(
    TestDraftApi,
    "Group longer than 255 bytes is refused by join and leave and by the snapshot sender",
    "[DraftApi][testGroupLength]")
{
    // a group of 255 bytes is the longest that libzmq takes
    zmq::socket_t dish = openSocket(zmq::socket_type::dish);
    std::string endpoint;
    REQUIRE(bindDish(dish, endpoint));
    const std::string longestGroup(ArenaSettings::MAXIMUM_GROUP_SIZE, 'g');
    const std::string tooLongGroup(ArenaSettings::MAXIMUM_GROUP_SIZE + 1, 'g');
    REQUIRE(zmq_join(dish.handle(), longestGroup.c_str()) == 0);
    REQUIRE(zmq_leave(dish.handle(), longestGroup.c_str()) == 0);

    // one byte more is refused with EINVAL, a socket that refuses stays usable
    REQUIRE(zmq_join(dish.handle(), tooLongGroup.c_str()) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_leave(dish.handle(), tooLongGroup.c_str()) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    dish.join("room.1.");

    // libzmq accepts a message of a longer group, so the sender of the arena refuses it before the socket is touched
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.connect(endpoint);
    REQUIRE_FALSE(sendSnapshot(radio, tooLongGroup, std::vector<uint8_t>({1})));
}

TEST_CASE_METHOD(
    TestDraftApi,
    "Snapshot sender refuses a datagram that libzmq would copy past its buffer, before zmq_send",
    "[DraftApi][testDatagramLimit]")
{
    // a DISH of room 1 and a RADIO
    zmq::socket_t dish = openSocket(zmq::socket_type::dish);
    std::string endpoint;
    REQUIRE(bindDish(dish, endpoint));
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.connect(endpoint);
    dish.join("room.1.");
    std::string group;
    std::vector<uint8_t> bytes;

    // a payload of the size of an Ethernet frame goes through whole
    const std::vector<uint8_t> frameSized(ArenaSettings::DATAGRAM_PAYLOAD_SIZE, 0x11);
    REQUIRE(sendUntilReceived(radio, dish, "room.1.", frameSized, group, bytes));
    REQUIRE(bytes == frameSized);

    // one byte more, the size of the UDP buffer and a payload past it never reach zmq_send
    const std::vector<uint8_t> tooBig(ArenaSettings::DATAGRAM_PAYLOAD_SIZE + 1, 0x22);
    REQUIRE_FALSE(sendSnapshot(radio, "room.1.", tooBig));
    const std::vector<uint8_t> bufferSized(ArenaSettings::MAXIMUM_DATAGRAM_SIZE, 0x33);
    REQUIRE_FALSE(sendSnapshot(radio, "room.1.", bufferSized));
    const std::vector<uint8_t> pastBuffer(4 * ArenaSettings::MAXIMUM_DATAGRAM_SIZE, 0x44);
    REQUIRE_FALSE(sendSnapshot(radio, "room.1.", pastBuffer));

    // the DISH sees none of them: before the next snapshot that passes it reads only the frame-sized ones
    const std::vector<uint8_t> sentinel({0x55, 0x55});
    std::vector<Datagram> skippedDatagrams;
    REQUIRE(sendUntilReceived(radio, dish, "room.1.", sentinel, group, bytes, skippedDatagrams));
    REQUIRE(bytes == sentinel);
    REQUIRE(std::all_of(skippedDatagrams.cbegin(),
                        skippedDatagrams.cend(),
                        [&frameSized](const Datagram &datagram) {
                            return datagram.bytes == frameSized;
                        }));

    // the limit counts the group too, in the sum against the buffer of 8192 bytes, and a group above 127 is refused
    const std::string longGroup(ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE, 'g');
    REQUIRE(ArenaMessages::getDatagramSizeAllowed(longGroup.size(),
                                                  ArenaSettings::DATAGRAM_PAYLOAD_SIZE));
    REQUIRE_FALSE(
        ArenaMessages::getDatagramSizeAllowed(ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE + 1, 1));
    REQUIRE_FALSE(sendSnapshot(radio, longGroup, tooBig));
}

TEST_CASE_METHOD(TestDraftApi,
                 "CLIENT and SERVER answer by routing id and take single-frame messages only",
                 "[DraftApi][testClientServer]")
{
    // a SERVER on a wildcard port and a CLIENT
    zmq::socket_t server = openSocket(zmq::socket_type::server);
    server.bind(TestSupport::getWildcardEndpoint());
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::client);
    client.connect(endpoint);

    // the client sends a request, the server sees the routing id of the client
    const std::string requestText = "where is room 4";
    REQUIRE(client.send(zmq::buffer(requestText), zmq::send_flags::none).has_value());
    zmq::message_t request;
    REQUIRE(receiveMessage(server, request));
    REQUIRE(request.to_string() == requestText);
    const uint32_t routingId = request.routing_id();
    REQUIRE_FALSE(routingId == static_cast<size_t>(0));

    // the answer carries that routing id
    zmq::message_t answer(std::string("node 2"));
    answer.set_routing_id(routingId);
    REQUIRE(server.send(answer, zmq::send_flags::none).has_value());
    zmq::message_t received;
    REQUIRE(receiveMessage(client, received));
    REQUIRE(received.to_string() == "node 2");

    // a second client has another routing id
    zmq::socket_t otherClient = openSocket(zmq::socket_type::client);
    otherClient.connect(endpoint);
    REQUIRE(otherClient.send(zmq::buffer(requestText), zmq::send_flags::none).has_value());
    zmq::message_t otherRequest;
    REQUIRE(receiveMessage(server, otherRequest));
    REQUIRE_FALSE(otherRequest.routing_id() == routingId);

    // a multipart message is no message of these sockets
    REQUIRE(zmq_send(client.handle(), "a", 1, ZMQ_SNDMORE) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestDraftApi,
                 "SCATTER distributes its messages over the GATHER sockets that are connected",
                 "[DraftApi][testScatterGather]")
{
    // two GATHER sockets bound to wildcard ports and one SCATTER
    zmq::socket_t firstGather = openSocket(zmq::socket_type::gather);
    zmq::socket_t secondGather = openSocket(zmq::socket_type::gather);
    firstGather.bind(TestSupport::getWildcardEndpoint());
    secondGather.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t scatter = openSocket(zmq::socket_type::scatter);
    scatter.connect(firstGather.get(zmq::sockopt::last_endpoint));
    scatter.connect(secondGather.get(zmq::sockopt::last_endpoint));

    // ten messages go out, the two GATHER sockets together get all of them and each gets some
    size_t sentCount = 0;
    size_t firstCount = 0;
    size_t secondCount = 0;
    REQUIRE(TestSupport::waitFor(
        [&sentCount, &firstCount, &secondCount, &scatter, &firstGather, &secondGather]() {
            // the connections need a moment, a send that would block is tried again
            while (sentCount < 10) {
                const zmq::send_result_t sendResult = scatter.send(zmq::buffer(std::string("tick")),
                                                                   zmq::send_flags::dontwait);
                if (!sendResult.has_value()) {
                    break;
                }
                ++sentCount;
            }
            zmq::message_t message;
            while (firstGather.recv(message, zmq::recv_flags::dontwait).has_value()) {
                ++firstCount;
            }
            while (secondGather.recv(message, zmq::recv_flags::dontwait).has_value()) {
                ++secondCount;
            }
            return sentCount == 10 && firstCount + secondCount == 10;
        }));
    REQUIRE(firstCount > static_cast<size_t>(0));
    REQUIRE(secondCount > static_cast<size_t>(0));

    // a GATHER does not send and a SCATTER does not receive
    REQUIRE(zmq_send(firstGather.handle(), "a", 1, ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == ENOTSUP);
    std::vector<char> buffer(4);
    REQUIRE(zmq_recv(scatter.handle(), buffer.data(), buffer.size(), ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == ENOTSUP);
}

TEST_CASE_METHOD(TestDraftApi,
                 "PEER connects with a routing id and CHANNEL pairs two thread safe sockets",
                 "[DraftApi][testPeerChannel]")
{
    // a PEER binds, another PEER connects to it and learns the routing id of the connection
    zmq::socket_t bound = openSocket(zmq::socket_type::peer);
    bound.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t connecting = openSocket(zmq::socket_type::peer);
    const uint32_t peerRoutingId = zmq_connect_peer(connecting.handle(),
                                                    bound.get(zmq::sockopt::last_endpoint).c_str());
    REQUIRE_FALSE(peerRoutingId == static_cast<size_t>(0));

    // the connecting PEER sends to that routing id, the bound one answers to the id of the sender
    zmq::message_t hello(std::string("hello from the lobby"));
    hello.set_routing_id(peerRoutingId);
    REQUIRE(connecting.send(hello, zmq::send_flags::none).has_value());
    zmq::message_t received;
    REQUIRE(receiveMessage(bound, received));
    REQUIRE(received.to_string() == "hello from the lobby");
    zmq::message_t reply(std::string("hello from the node"));
    reply.set_routing_id(received.routing_id());
    REQUIRE(bound.send(reply, zmq::send_flags::none).has_value());
    zmq::message_t answer;
    REQUIRE(receiveMessage(connecting, answer));
    REQUIRE(answer.to_string() == "hello from the node");
    REQUIRE(answer.routing_id() == peerRoutingId);

    // a CHANNEL is an exclusive pair that takes single frames
    zmq::socket_t firstChannel = openSocket(zmq::socket_type::channel);
    firstChannel.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t secondChannel = openSocket(zmq::socket_type::channel);
    secondChannel.connect(firstChannel.get(zmq::sockopt::last_endpoint));
    REQUIRE(secondChannel.send(zmq::buffer(std::string("ping")), zmq::send_flags::none).has_value());
    zmq::message_t ping;
    REQUIRE(receiveMessage(firstChannel, ping));
    REQUIRE(ping.to_string() == "ping");
    REQUIRE(firstChannel.send(zmq::buffer(std::string("pong")), zmq::send_flags::none).has_value());
    zmq::message_t pong;
    REQUIRE(receiveMessage(secondChannel, pong));
    REQUIRE(pong.to_string() == "pong");
    REQUIRE(zmq_send(firstChannel.handle(), "a", 1, ZMQ_SNDMORE) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestDraftApi,
                 "Draft pollers see the same readiness as the Poller of netcom",
                 "[DraftApi][testPollers]")
{
    // two PULL sockets with a PUSH each, in-process
    const std::string firstEndpoint = TestSupport::getUniqueInprocEndpoint("draft-poll-one");
    const std::string secondEndpoint = TestSupport::getUniqueInprocEndpoint("draft-poll-two");
    zmq::socket_t firstPull = openSocket(zmq::socket_type::pull);
    zmq::socket_t secondPull = openSocket(zmq::socket_type::pull);
    firstPull.bind(firstEndpoint);
    secondPull.bind(secondEndpoint);
    zmq::socket_t firstPush = openSocket(zmq::socket_type::push);
    zmq::socket_t secondPush = openSocket(zmq::socket_type::push);
    firstPush.connect(firstEndpoint);
    secondPush.connect(secondEndpoint);

    // poller_t of the draft API: nothing is ready at first
    zmq::poller_t<int> poller;
    int firstTag = 1;
    int secondTag = 2;
    poller.add(firstPull, zmq::event_flags::pollin, &firstTag);
    poller.add(secondPull, zmq::event_flags::pollin, &secondTag);
    std::vector<zmq::poller_event<int>> events(2);
    REQUIRE(poller.wait_all(events, 20ms) == static_cast<size_t>(0));

    // a message on the second socket is the only event
    REQUIRE(secondPush.send(zmq::buffer(std::string("b")), zmq::send_flags::none).has_value());
    size_t eventCount = 0;
    REQUIRE(TestSupport::waitFor([&eventCount, &poller, &events]() {
        eventCount = poller.wait_all(events, 0ms);
        return eventCount > 0;
    }));
    REQUIRE(eventCount == static_cast<size_t>(1));
    REQUIRE(*events.at(0).user_data == 2);
    REQUIRE((events.at(0).events & zmq::event_flags::pollin) == zmq::event_flags::pollin);

    // the Poller of netcom sees the same thing on the same sockets of its Socket class
    Context::Context netcomContext;
    Socket::Socket firstNetcomPull(netcomContext, Definitions::SocketType::PULL, "first pull");
    Socket::Socket secondNetcomPull(netcomContext, Definitions::SocketType::PULL, "second pull");
    REQUIRE(firstNetcomPull.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondNetcomPull.open() == Definitions::SocketStatusType::OPENED);
    const std::string netcomFirst = TestSupport::getUniqueInprocEndpoint("draft-netcom-one");
    const std::string netcomSecond = TestSupport::getUniqueInprocEndpoint("draft-netcom-two");
    REQUIRE(firstNetcomPull.bind(netcomFirst) == Definitions::SocketStatusType::BOUND);
    REQUIRE(secondNetcomPull.bind(netcomSecond) == Definitions::SocketStatusType::BOUND);
    Socket::Socket netcomPush(netcomContext, Definitions::SocketType::PUSH, "push");
    REQUIRE(netcomPush.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(netcomPush.connect(netcomSecond) == Definitions::SocketStatusType::CONNECTED);
    Poller::Poller netcomPoller;
    const size_t firstIndex = netcomPoller.add(firstNetcomPull, Poller::PollEventType::READABLE);
    const size_t secondIndex = netcomPoller.add(secondNetcomPull, Poller::PollEventType::READABLE);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(std::string("b").data(), 1);
    REQUIRE(netcomPush.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor(
        [&netcomPoller]() { return netcomPoller.poll(10ms) == Poller::PollStatusType::READY; }));
    REQUIRE_FALSE(netcomPoller.getReadable(firstIndex));
    REQUIRE(netcomPoller.getReadable(secondIndex));

    // active_poller_t calls the handler of the socket that is ready
    zmq::active_poller_t activePoller;
    size_t firstCalls = 0;
    size_t secondCalls = 0;
    activePoller.add(firstPull, zmq::event_flags::pollin, [&firstCalls](zmq::event_flags) noexcept {
        ++firstCalls;
    });
    activePoller.add(secondPull,
                     zmq::event_flags::pollin,
                     [&secondPull, &secondCalls](zmq::event_flags) {
                         zmq::message_t message;
                         REQUIRE(secondPull.recv(message, zmq::recv_flags::dontwait).has_value());
                         ++secondCalls;
                     });
    REQUIRE(activePoller.size() == static_cast<size_t>(2));
    REQUIRE(TestSupport::waitFor([&activePoller, &secondCalls]() {
        [[maybe_unused]] const size_t count = activePoller.wait(0ms);
        return secondCalls == 1;
    }));
    REQUIRE(firstCalls == static_cast<size_t>(0));

    // a handler that was removed is not called again
    activePoller.remove(secondPull);
    REQUIRE(activePoller.size() == static_cast<size_t>(1));
    REQUIRE(firstPush.send(zmq::buffer(std::string("a")), zmq::send_flags::none).has_value());
    REQUIRE(TestSupport::waitFor([&activePoller, &firstCalls]() {
        [[maybe_unused]] const size_t count = activePoller.wait(0ms);
        return firstCalls >= 1;
    }));
    REQUIRE(secondCalls == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestDraftApi,
                 "C names of the draft sockets and message calls are the ones that cppzmq wraps",
                 "[DraftApi][testCNames]")
{
    // the header announces the poller of the draft API, cppzmq offers poller_t only then
#if defined(ZMQ_HAVE_POLLER)
    const bool pollerAnnounced = true;
#else
    const bool pollerAnnounced = false;
#endif
    REQUIRE(pollerAnnounced);

    // a socket made by the C name of a draft type reports the type that cppzmq names
    const std::vector<std::pair<int, zmq::socket_type>> socketTypes
        = {{ZMQ_SERVER, zmq::socket_type::server},
           {ZMQ_CLIENT, zmq::socket_type::client},
           {ZMQ_RADIO, zmq::socket_type::radio},
           {ZMQ_DISH, zmq::socket_type::dish},
           {ZMQ_GATHER, zmq::socket_type::gather},
           {ZMQ_SCATTER, zmq::socket_type::scatter},
           {ZMQ_PEER, zmq::socket_type::peer},
           {ZMQ_CHANNEL, zmq::socket_type::channel}};
    std::for_each(socketTypes.cbegin(),
                  socketTypes.cend(),
                  [this](const std::pair<int, zmq::socket_type> &socketType) {
                      const zmq::socket_t socket(*context, socketType.first);
                      REQUIRE(socket.get(zmq::sockopt::type) == static_cast<int>(socketType.second));
                  });

    // the SERVER reads the routing id of a request with the C call, the answer carries it back
    zmq::socket_t server(*context, ZMQ_SERVER);
    server.set(zmq::sockopt::linger, 0);
    server.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t client(*context, ZMQ_CLIENT);
    client.set(zmq::sockopt::linger, 0);
    client.connect(server.get(zmq::sockopt::last_endpoint));
    REQUIRE(
        client.send(zmq::buffer(std::string("where is room 4")), zmq::send_flags::none).has_value());
    zmq::message_t request;
    REQUIRE(receiveMessage(server, request));
    const uint32_t routingId = zmq_msg_routing_id(request.handle());
    REQUIRE_FALSE(routingId == static_cast<uint32_t>(0));
    REQUIRE(routingId == request.routing_id());

    // routing id 0 means none, so the C call refuses it
    zmq::message_t answer(std::string("node 2"));
    REQUIRE(zmq_msg_set_routing_id(answer.handle(), 0) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_msg_set_routing_id(answer.handle(), routingId) == 0);
    REQUIRE(server.send(answer, zmq::send_flags::none).has_value());
    zmq::message_t received;
    REQUIRE(receiveMessage(client, received));
    REQUIRE(received.to_string() == "node 2");

    // the group of a message is set and read with the C calls, a group longer than 255 bytes is cut without an error
    zmq::message_t snapshot(std::string("tick"));
    REQUIRE(zmq_msg_set_group(snapshot.handle(), "room.7.") == 0);
    REQUIRE(std::string(zmq_msg_group(snapshot.handle())) == "room.7.");
    REQUIRE(std::string(snapshot.group()) == "room.7.");
    const std::string tooLongGroup(ZMQ_GROUP_MAX_LENGTH + 45, 'g');
    REQUIRE(zmq_msg_set_group(snapshot.handle(), tooLongGroup.c_str()) == 0);
    REQUIRE(std::string(zmq_msg_group(snapshot.handle()))
            == tooLongGroup.substr(0, ZMQ_GROUP_MAX_LENGTH));
}
