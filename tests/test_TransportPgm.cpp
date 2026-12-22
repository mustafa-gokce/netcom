#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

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
 * Get an epgm endpoint of the tests with a group and a port apart from the programs.
 */
[[nodiscard]] std::string getTestEndpoint(const std::string_view interface, const uint16_t port)
{
    // one group for every case, each case has its own ports
    static constexpr std::string_view testGroup = "239.192.20.251";
    return netcom::Endpoint::getMulticastEndpoint(netcom::Definitions::TransportType::EPGM,
                                                  interface,
                                                  testGroup,
                                                  port);
}

/*
 * Open a socket that drops unsent messages at close.
 */
[[nodiscard]] zmq::socket_t openSocket(zmq::context_t &context, const zmq::socket_type socketType)
{
    // open the socket
    zmq::socket_t socket(context, socketType);
    socket.set(zmq::sockopt::linger, 0);
    return socket;
}

} // namespace

class TestTransportPgm
{
public:
    /*
     * PGM transport test fixture.
     */
    TestTransportPgm() = default;
    ~TestTransportPgm() = default;

    // delete copy and move operators
    TestTransportPgm(const TestTransportPgm &other) = delete;
    TestTransportPgm &operator=(const TestTransportPgm &other) = delete;
    TestTransportPgm(TestTransportPgm &&other) noexcept = delete;
    TestTransportPgm &operator=(TestTransportPgm &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestTransportPgm,
                 "Linked libzmq has the PGM transports in the PGM test build",
                 "[TransportPgm][testCapability]")
{
    // check the transport of the build, pgm stands for pgm and epgm
    REQUIRE(zmq_has("pgm") == NETCOM_TEST_EXPECTED_PGM);
}

TEST_CASE_METHOD(TestTransportPgm,
                 "Epgm carries a publication from PUB to SUB on 127.0.0.1, a bind is a connect",
                 "[TransportPgm][testEpgmRoundTrip]")
{
    // one endpoint per direction
    static constexpr uint16_t firstPort = 5665;
    static constexpr uint16_t secondPort = 5666;
    const std::string firstEndpoint = getTestEndpoint(Settings::LOOPBACK_ADDRESS, firstPort);
    const std::string secondEndpoint = getTestEndpoint(Settings::LOOPBACK_ADDRESS, secondPort);
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t publisher = openSocket(context, zmq::socket_type::pub);
    zmq::socket_t subscriber = openSocket(context, zmq::socket_type::sub);

    // the SUB binds and the PUB connects, both join the group
    subscriber.set(zmq::sockopt::subscribe, "");
    REQUIRE(zmq_bind(subscriber.handle(), firstEndpoint.c_str()) == 0);
    REQUIRE(zmq_connect(publisher.handle(), firstEndpoint.c_str()) == 0);
    REQUIRE(TestSupport::sendUntilReceived(publisher, subscriber, "quote 1"));

    // the roles turn: the PUB binds and a second SUB connects
    zmq::socket_t secondPublisher = openSocket(context, zmq::socket_type::pub);
    zmq::socket_t secondSubscriber = openSocket(context, zmq::socket_type::sub);
    secondSubscriber.set(zmq::sockopt::subscribe, "");
    REQUIRE(zmq_bind(secondPublisher.handle(), secondEndpoint.c_str()) == 0);
    REQUIRE(zmq_connect(secondSubscriber.handle(), secondEndpoint.c_str()) == 0);
    REQUIRE(TestSupport::sendUntilReceived(secondPublisher, secondSubscriber, "quote 2"));
}

TEST_CASE_METHOD(TestTransportPgm,
                 "Epgm takes the publish-subscribe family only and an interface by address",
                 "[TransportPgm][testSocketTypes]")
{
    // REP and PULL are refused for the protocol
    static constexpr uint16_t testPort = 5667;
    const std::string endpoint = getTestEndpoint(Settings::LOOPBACK_ADDRESS, testPort);
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t replier = openSocket(context, zmq::socket_type::rep);
    REQUIRE(zmq_connect(replier.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);
    zmq::socket_t puller = openSocket(context, zmq::socket_type::pull);
    REQUIRE(zmq_bind(puller.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);

    // lo by name is refused by libzmq too, which never frees the refused address (103 bytes for AddressSanitizer)
    REQUIRE(getTestEndpoint("lo", testPort).empty());
    const std::string byName = "epgm://lo;239.192.20.251:" + std::to_string(testPort);
    zmq::socket_t subscriber = openSocket(context, zmq::socket_type::sub);
    REQUIRE(zmq_connect(subscriber.handle(), byName.c_str()) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(
    TestTransportPgm,
    "Rate, recovery window and maximum TPDU apply only when they differ from the defaults",
    "[TransportPgm][testOptions]")
{
    // the defaults of SocketOptions are the defaults of libzmq
    Context::Context context;
    Socket::Socket defaultSocket(context, Definitions::SocketType::PUB, "default");
    REQUIRE(defaultSocket.open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    int value = 0;
    REQUIRE(TestSupport::getIntegerOption(defaultSocket.getHandle(), ZMQ_RATE, value));
    REQUIRE(value == Settings::MULTICAST_RATE);
    REQUIRE(TestSupport::getIntegerOption(defaultSocket.getHandle(), ZMQ_RECOVERY_IVL, value));
    REQUIRE(value == Settings::MULTICAST_RECOVERY_INTERVAL_MSEC);
    REQUIRE(TestSupport::getIntegerOption(defaultSocket.getHandle(), ZMQ_MULTICAST_MAXTPDU, value));
    REQUIRE(value == Settings::MULTICAST_MAXIMUM_TPDU);

    // other values reach libzmq
    static constexpr int rate = 1000;
    static constexpr int recoveryInterval = 2000;
    static constexpr int maximumTpdu = 1400;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.rate = rate;
    socketOptions.recoveryInterval = recoveryInterval;
    socketOptions.multicastMaximumTpdu = maximumTpdu;
    Socket::Socket feedSocket(context, Definitions::SocketType::PUB, "feed");
    REQUIRE(feedSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::getIntegerOption(feedSocket.getHandle(), ZMQ_RATE, value));
    REQUIRE(value == rate);
    REQUIRE(TestSupport::getIntegerOption(feedSocket.getHandle(), ZMQ_RECOVERY_IVL, value));
    REQUIRE(value == recoveryInterval);
    REQUIRE(TestSupport::getIntegerOption(feedSocket.getHandle(), ZMQ_MULTICAST_MAXTPDU, value));
    REQUIRE(value == maximumTpdu);

    // a rate of 0 is refused by libzmq
    socketOptions.rate = 0;
    Socket::Socket zeroSocket(context, Definitions::SocketType::PUB, "zero");
    REQUIRE(zeroSocket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    defaultSocket.close();
    feedSocket.close();
}
