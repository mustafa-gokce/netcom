#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

namespace {

/*
 * Send one datagram of a group through a RADIO without waiting, get false when libzmq refuses it.
 */
[[nodiscard]] bool sendDatagram(zmq::socket_t &radio,
                                const std::string &group,
                                const std::string &payload)
{
    // the group is a property of the message
    zmq_msg_t message;
    if (zmq_msg_init_size(&message, payload.size()) != 0) {
        return false;
    }
    std::memcpy(zmq_msg_data(&message), payload.data(), payload.size());
    if (zmq_msg_set_group(&message, group.c_str()) != 0) {
        [[maybe_unused]] const int closeResult = zmq_msg_close(&message);
        return false;
    }
    if (zmq_msg_send(&message, radio.handle(), ZMQ_DONTWAIT) < 0) {
        [[maybe_unused]] const int closeResult = zmq_msg_close(&message);
        return false;
    }
    return true;
}

/*
 * Read every datagram that waits in a DISH, count those of the group with the payload and those of other groups.
 */
void readDatagrams(zmq::socket_t &dish,
                   const std::string &group,
                   const std::string &payload,
                   size_t &matchingCount,
                   size_t &otherGroupCount)
{
    // read until the DISH is empty
    zmq::message_t message;
    while (dish.recv(message, zmq::recv_flags::dontwait).has_value()) {
        const std::string messageGroup = message.group();
        if (messageGroup != group) {
            ++otherGroupCount;
        } else if (message.to_string() == payload) {
            ++matchingCount;
        }
    }
}

} // namespace

class TestDraftMulticast
{
public:
    /*
     * Draft multicast test fixture.
     */
    TestDraftMulticast()
        : context(nullptr)
        , endpoint(Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                                  Settings::LOOPBACK_ADDRESS,
                                                  testGroup,
                                                  testPort))
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestDraftMulticast()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestDraftMulticast(const TestDraftMulticast &other) = delete;
    TestDraftMulticast &operator=(const TestDraftMulticast &other) = delete;
    TestDraftMulticast(TestDraftMulticast &&other) noexcept = delete;
    TestDraftMulticast &operator=(TestDraftMulticast &&other) noexcept = delete;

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
     * Send the payload until every DISH has it, the bind of udp returns before the socket exists.
     */
    [[nodiscard]] static bool sendUntilReceived(zmq::socket_t &radio,
                                                const std::vector<zmq::socket_t *> &dishes,
                                                const std::string &group,
                                                const std::string &payload)
    {
        // every round sends once and reads every DISH
        std::vector<size_t> matchingCounts(dishes.size(), 0);
        return TestSupport::waitFor([&radio, &dishes, &group, &payload, &matchingCounts]() {
            REQUIRE(sendDatagram(radio, group, payload));
            bool everyDishReceived = true;
            for (size_t index = 0; index < dishes.size(); ++index) {
                size_t otherGroupCount = 0;
                readDatagrams(*dishes[index], group, payload, matchingCounts[index], otherGroupCount);
                everyDishReceived = everyDishReceived && matchingCounts[index] > 0;
            }
            return everyDishReceived;
        });
    }

protected:
    static constexpr std::string_view testGroup = "239.192.20.250"; // group apart from the programs
    static constexpr uint16_t testPort = 5660; // UDP port apart from the programs

    std::unique_ptr<zmq::context_t> context; // context of the sockets
    const std::string endpoint;              // multicast endpoint on the loopback interface
};

TEST_CASE_METHOD(TestDraftMulticast,
                 "RADIO reaches two DISH sockets of one multicast group on the loopback interface",
                 "[DraftMulticast][testTwoDishes]")
{
    // two DISH sockets bind the same group and port, the second bind shares the port
    zmq::socket_t firstDish = openSocket(zmq::socket_type::dish);
    zmq::socket_t secondDish = openSocket(zmq::socket_type::dish);
    firstDish.bind(endpoint);
    secondDish.bind(endpoint);
    firstDish.join("room7");
    secondDish.join("room7");
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.connect(endpoint);

    // one send reaches both once they are open
    const std::vector<zmq::socket_t *> dishes({&firstDish, &secondDish});
    REQUIRE(sendUntilReceived(radio, dishes, "room7", "ready"));

    // twenty snapshots reach each DISH, a group that no DISH joined reaches none
    static constexpr size_t snapshotCount = 20;
    for (size_t index = 0; index < snapshotCount; ++index) {
        REQUIRE(sendDatagram(radio, "room8", "other"));
        REQUIRE(sendDatagram(radio, "room7", "snapshot"));
    }
    size_t firstCount = 0;
    size_t secondCount = 0;
    size_t otherGroupCount = 0;
    REQUIRE(TestSupport::waitFor(
        [&firstDish, &secondDish, &firstCount, &secondCount, &otherGroupCount]() {
            readDatagrams(firstDish, "room7", "snapshot", firstCount, otherGroupCount);
            readDatagrams(secondDish, "room7", "snapshot", secondCount, otherGroupCount);
            return firstCount == snapshotCount && secondCount == snapshotCount;
        }));
    REQUIRE(otherGroupCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestDraftMulticast,
                 "DISH gets nothing more of a multicast group that it left",
                 "[DraftMulticast][testJoinLeave]")
{
    // a DISH of two groups and a RADIO
    zmq::socket_t dish = openSocket(zmq::socket_type::dish);
    dish.bind(endpoint);
    dish.join("room7");
    dish.join("room8");
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.connect(endpoint);
    const std::vector<zmq::socket_t *> dishes({&dish});
    REQUIRE(sendUntilReceived(radio, dishes, "room7", "joined"));

    // after the leave a marker of room7 stays out while room8 still arrives
    dish.leave("room7");
    REQUIRE(sendDatagram(radio, "room7", "marker"));
    size_t markerCount = 0;
    size_t room8Count = 0;
    size_t otherGroupCount = 0;
    REQUIRE(TestSupport::waitFor([&radio, &dish, &markerCount, &room8Count, &otherGroupCount]() {
        REQUIRE(sendDatagram(radio, "room8", "after"));
        zmq::message_t message;
        while (dish.recv(message, zmq::recv_flags::dontwait).has_value()) {
            const std::string messageGroup = message.group();
            if (messageGroup == "room7" && message.to_string() == "marker") {
                ++markerCount;
            } else if (messageGroup == "room8") {
                ++room8Count;
            } else if (messageGroup != "room7") {
                ++otherGroupCount;
            }
        }
        return room8Count > 0;
    }));
    REQUIRE(markerCount == static_cast<size_t>(0));
    REQUIRE(otherGroupCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestDraftMulticast,
                 "Multicast hops and loop are set from the socket options and read back",
                 "[DraftMulticast][testMulticastOptions]")
{
    // the defaults of the options are the defaults of libzmq
    Context::Context netcomContext;
    Socket::Socket defaultSocket(netcomContext, Definitions::SocketType::PUB, "multicast-default");
    REQUIRE(defaultSocket.open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    int hops = 0;
    int loop = 0;
    size_t optionSize = sizeof(hops);
    REQUIRE(zmq_getsockopt(defaultSocket.getHandle(), ZMQ_MULTICAST_HOPS, &hops, &optionSize) == 0);
    optionSize = sizeof(loop);
    REQUIRE(zmq_getsockopt(defaultSocket.getHandle(), ZMQ_MULTICAST_LOOP, &loop, &optionSize) == 0);
    REQUIRE(hops == Settings::MULTICAST_HOPS);
    REQUIRE(loop == 1);

    // three hops and no loop reach libzmq
    SocketOptions::SocketOptions socketOptions;
    socketOptions.multicastHops = 3;
    socketOptions.multicastLoop = false;
    Socket::Socket changedSocket(netcomContext, Definitions::SocketType::PUB, "multicast-changed");
    REQUIRE(changedSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    optionSize = sizeof(hops);
    REQUIRE(zmq_getsockopt(changedSocket.getHandle(), ZMQ_MULTICAST_HOPS, &hops, &optionSize) == 0);
    optionSize = sizeof(loop);
    REQUIRE(zmq_getsockopt(changedSocket.getHandle(), ZMQ_MULTICAST_LOOP, &loop, &optionSize) == 0);
    REQUIRE(hops == 3);
    REQUIRE(loop == 0);

    // libzmq refuses a TTL of zero, so the socket does not open
    socketOptions.multicastHops = 0;
    Socket::Socket refusedSocket(netcomContext, Definitions::SocketType::PUB, "multicast-refused");
    REQUIRE(refusedSocket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
}

TEST_CASE_METHOD(TestDraftMulticast,
                 "Loopback interface delivers to a DISH of the sending host with the loop off",
                 "[DraftMulticast][testLoopOnLoopback]")
{
    // a RADIO without the loop and a DISH of the same host on lo
    zmq::socket_t dish = openSocket(zmq::socket_type::dish);
    dish.bind(endpoint);
    dish.join("room7");
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    radio.set(zmq::sockopt::multicast_loop, 0);
    REQUIRE(radio.get(zmq::sockopt::multicast_loop) == 0);
    radio.connect(endpoint);

    // lo itself carries the datagram back, the loop option matters on a real NIC only
    const std::vector<zmq::socket_t *> dishes({&dish});
    REQUIRE(sendUntilReceived(radio, dishes, "room7", "looped"));
}

TEST_CASE_METHOD(
    TestDraftMulticast,
    "Endpoints of udp take RADIO, DISH and DGRAM only, a DISH binds and a RADIO connects",
    "[DraftMulticast][testSocketTypes]")
{
    // PUB and PULL know no udp at all
    zmq::socket_t publisher = openSocket(zmq::socket_type::pub);
    REQUIRE(zmq_bind(publisher.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);
    REQUIRE(zmq_connect(publisher.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_bind(puller.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);

    // a DISH that connects and a RADIO that binds are refused too
    zmq::socket_t dish = openSocket(zmq::socket_type::dish);
    REQUIRE(zmq_connect(dish.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);
    zmq::socket_t radio = openSocket(zmq::socket_type::radio);
    REQUIRE(zmq_bind(radio.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);

    // the right direction of each works
    REQUIRE(zmq_bind(dish.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_connect(radio.handle(), endpoint.c_str()) == 0);
}

TEST_CASE_METHOD(TestDraftMulticast,
                 "Endpoint builders write the udp forms that libzmq binds",
                 "[DraftMulticast][testEndpointBuilders]")
{
    // the interface by address, no interface and the unicast form bind, the route decides later where a join goes
    const std::string withoutInterface
        = Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                         "",
                                         testGroup,
                                         testPort + 1);
    const std::string unicast = Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS, testPort + 2);
    REQUIRE(withoutInterface == "udp://239.192.20.250:5661");
    zmq::socket_t first = openSocket(zmq::socket_type::dish);
    zmq::socket_t second = openSocket(zmq::socket_type::dish);
    zmq::socket_t third = openSocket(zmq::socket_type::dish);
    REQUIRE(zmq_bind(first.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_bind(second.handle(), withoutInterface.c_str()) == 0);
    REQUIRE(zmq_bind(third.handle(), unicast.c_str()) == 0);

    // the checks of the endpoint agree with the forms
    REQUIRE(Endpoint::isMulticastEndpoint(endpoint));
    REQUIRE(Endpoint::isMulticastEndpoint(withoutInterface));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint(unicast));
    REQUIRE(Endpoint::getTransportType(withoutInterface) == Definitions::TransportType::UDP);

    // a draft API build without OpenPGM and NORM does not know their schemes
    const std::string epgm = Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM,
                                                            Settings::LOOPBACK_ADDRESS,
                                                            testGroup,
                                                            testPort);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    if (zmq_has("pgm") == 0) {
        REQUIRE(zmq_connect(subscriber.handle(), epgm.c_str()) == -1);
        REQUIRE(zmq_errno() == EPROTONOSUPPORT);
    }
}
