#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

/*
 * Get a NORM endpoint of the tests on lo with a group and a port apart from the programs.
 */
[[nodiscard]] std::string getTestEndpoint(const uint32_t nodeId, const uint16_t port)
{
    // one group for every case, each case has its own port
    static constexpr std::string_view testGroup = "239.192.20.252";
    return Endpoint::getNormEndpoint(nodeId, "lo", testGroup, port);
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

class TestDraftNorm
{
public:
    /*
     * NORM transport test fixture.
     */
    TestDraftNorm() = default;
    ~TestDraftNorm() = default;

    // delete copy and move operators
    TestDraftNorm(const TestDraftNorm &other) = delete;
    TestDraftNorm &operator=(const TestDraftNorm &other) = delete;
    TestDraftNorm(TestDraftNorm &&other) noexcept = delete;
    TestDraftNorm &operator=(TestDraftNorm &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestDraftNorm,
                 "Linked libzmq has the NORM transport in the NORM test build",
                 "[DraftNorm][testCapability]")
{
    // check the transport of the build
    REQUIRE(zmq_has("norm") == NETCOM_TEST_EXPECTED_NORM);
}

TEST_CASE_METHOD(TestDraftNorm,
                 "NORM carries a publication from PUB to SUB on lo, with and without a node id",
                 "[DraftNorm][testRoundTrip]")
{
    // the SUB binds and the PUB connects, a bind of norm is a connect
    static constexpr uint16_t firstPort = 5668;
    static constexpr uint16_t secondPort = 5669;
    static constexpr uint32_t nodeId = 7;
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t publisher = openSocket(context, zmq::socket_type::pub);
    zmq::socket_t subscriber = openSocket(context, zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "");
    const std::string endpoint = getTestEndpoint(0, firstPort);
    REQUIRE(endpoint.rfind("norm://lo;", 0) == static_cast<size_t>(0));
    REQUIRE(zmq_bind(subscriber.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_connect(publisher.handle(), endpoint.c_str()) == 0);
    REQUIRE(TestSupport::sendUntilReceived(publisher, subscriber, "sample 1"));

    // the node id names the sender in its NORM packets
    const std::string nodeEndpoint = getTestEndpoint(nodeId, secondPort);
    REQUIRE(nodeEndpoint.rfind("norm://7,lo;", 0) == static_cast<size_t>(0));
    zmq::socket_t nodePublisher = openSocket(context, zmq::socket_type::pub);
    zmq::socket_t nodeSubscriber = openSocket(context, zmq::socket_type::sub);
    nodeSubscriber.set(zmq::sockopt::subscribe, "");
    REQUIRE(zmq_bind(nodeSubscriber.handle(), nodeEndpoint.c_str()) == 0);
    REQUIRE(zmq_connect(nodePublisher.handle(), nodeEndpoint.c_str()) == 0);
    REQUIRE(TestSupport::sendUntilReceived(nodePublisher, nodeSubscriber, "sample 2"));
}

TEST_CASE_METHOD(
    TestDraftNorm,
    "Every NORM option has its default, takes a value in range and refuses one outside",
    "[DraftNorm][testOptions]")
{
    // the defaults of libzmq 4.3.5
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t publisher = openSocket(context, zmq::socket_type::pub);
    void *handle = publisher.handle();
    int value = -1;
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_MODE, value));
    REQUIRE(value == ZMQ_NORM_CC);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_UNICAST_NACK, value));
    REQUIRE(value == 0);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_BUFFER_SIZE, value));
    REQUIRE(value == 2048);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_SEGMENT_SIZE, value));
    REQUIRE(value == 1400);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_BLOCK_SIZE, value));
    REQUIRE(value == 16);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_NUM_PARITY, value));
    REQUIRE(value == 4);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_NUM_AUTOPARITY, value));
    REQUIRE(value == 0);
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_PUSH, value));
    REQUIRE(value == 0);

    // the five modes have the values 0 to 4
    REQUIRE(ZMQ_NORM_FIXED == 0);
    REQUIRE(ZMQ_NORM_CC == 1);
    REQUIRE(ZMQ_NORM_CCL == 2);
    REQUIRE(ZMQ_NORM_CCE == 3);
    REQUIRE(ZMQ_NORM_CCE_ECNONLY == 4);
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_MODE, ZMQ_NORM_FIXED));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_MODE, value));
    REQUIRE(value == ZMQ_NORM_FIXED);
    REQUIRE_FALSE(TestSupport::setIntegerOption(handle, ZMQ_NORM_MODE, ZMQ_NORM_CCE_ECNONLY + 1));

    // a value in range is read back, one outside is refused
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_UNICAST_NACK, 1));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_UNICAST_NACK, value));
    REQUIRE(value == 1);
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_BUFFER_SIZE, 4096));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_BUFFER_SIZE, value));
    REQUIRE(value == 4096);
    REQUIRE_FALSE(TestSupport::setIntegerOption(handle, ZMQ_NORM_BUFFER_SIZE, 0));
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_SEGMENT_SIZE, 1200));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_SEGMENT_SIZE, value));
    REQUIRE(value == 1200);
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_BLOCK_SIZE, 255));
    REQUIRE_FALSE(TestSupport::setIntegerOption(handle, ZMQ_NORM_BLOCK_SIZE, 256));
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_NUM_PARITY, 8));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_NUM_PARITY, value));
    REQUIRE(value == 8);
    REQUIRE_FALSE(TestSupport::setIntegerOption(handle, ZMQ_NORM_NUM_PARITY, 255));
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_NUM_AUTOPARITY, 2));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_NUM_AUTOPARITY, value));
    REQUIRE(value == 2);
    REQUIRE(TestSupport::setIntegerOption(handle, ZMQ_NORM_PUSH, 1));
    REQUIRE(TestSupport::getIntegerOption(handle, ZMQ_NORM_PUSH, value));
    REQUIRE(value == 1);
}
