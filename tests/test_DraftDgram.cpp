#include <cerrno>
#include <cstddef>
#include <cstdint>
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
 * Send a body to an address through a DGRAM of cppzmq without waiting, get false when libzmq refuses it.
 */
[[nodiscard]] bool sendDatagram(zmq::socket_t &socket,
                                const std::string &address,
                                const std::string &body)
{
    // the address frame comes first, the body is the payload of the datagram
    return socket.send(zmq::buffer(address), zmq::send_flags::sndmore | zmq::send_flags::dontwait)
               .has_value()
           && socket.send(zmq::buffer(body), zmq::send_flags::dontwait).has_value();
}

/*
 * Read one datagram without waiting, get false when none waits or the message is no address frame and body.
 */
[[nodiscard]] bool receiveDatagram(zmq::socket_t &socket,
                                   std::string &addressFrame,
                                   std::string &body)
{
    // the address frame announces the body
    zmq::message_t addressMessage;
    zmq::message_t bodyMessage;
    if (!socket.recv(addressMessage, zmq::recv_flags::dontwait).has_value()
        || !addressMessage.more()
        || !socket.recv(bodyMessage, zmq::recv_flags::dontwait).has_value() || bodyMessage.more()) {
        return false;
    }

    // expose the address frame with its zero byte and the body
    addressFrame = addressMessage.to_string();
    body = bodyMessage.to_string();
    return true;
}

/*
 * Read datagrams without waiting until one is no readiness probe, get false when none waits.
 */
[[nodiscard]] bool receiveSentence(zmq::socket_t &socket,
                                   const std::string_view probe,
                                   std::string &addressFrame,
                                   std::string &body)
{
    // a probe of the readiness wait that came late is skipped
    while (receiveDatagram(socket, addressFrame, body)) {
        if (body != probe) {
            return true;
        }
    }
    return false;
}

} // namespace

class TestDraftDgram
{
public:
    /*
     * Draft DGRAM test fixture.
     */
    TestDraftDgram()
        : context(nullptr)
        , gatewayAddress(std::string(Settings::LOOPBACK_ADDRESS) + ":" + std::to_string(gatewayPort))
        , deviceAddress(std::string(Settings::LOOPBACK_ADDRESS) + ":" + std::to_string(devicePort))
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestDraftDgram()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestDraftDgram(const TestDraftDgram &other) = delete;
    TestDraftDgram &operator=(const TestDraftDgram &other) = delete;
    TestDraftDgram(TestDraftDgram &&other) noexcept = delete;
    TestDraftDgram &operator=(TestDraftDgram &&other) noexcept = delete;

    /*
     * Open a DGRAM of cppzmq that drops unsent messages at close, bind it and wait until its own probe returns.
     */
    [[nodiscard]] zmq::socket_t openBoundSocket(const std::string &ownAddress,
                                                const uint16_t port) const
    {
        // the bind of udp returns before the I/O thread opens the socket
        zmq::socket_t socket(*this->context, zmq::socket_type::dgram);
        socket.set(zmq::sockopt::linger, 0);
        socket.bind(Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS, port));
        REQUIRE(TestSupport::waitFor([&socket, &ownAddress]() {
            REQUIRE(sendDatagram(socket, ownAddress, std::string(probeText)));
            std::string addressFrame;
            std::string body;
            return receiveDatagram(socket, addressFrame, body) && body == probeText;
        }));
        return socket;
    }

protected:
    static constexpr uint16_t gatewayPort = 5661; // UDP port of the gateway apart from the programs
    static constexpr uint16_t devicePort = 5662;  // UDP port of the device apart from the programs
    static constexpr std::string_view probeText = "probe"; // body of a readiness probe

    std::unique_ptr<zmq::context_t> context; // context of the sockets
    const std::string gatewayAddress;        // address of the gateway without the zero byte
    const std::string deviceAddress;         // address of the device without the zero byte
};

TEST_CASE_METHOD(TestDraftDgram,
                 "Address frame of a datagram names its sender and ends in a zero byte",
                 "[DraftDgram][testAddressFrame]")
{
    // the cppzmq name of the socket type is the value of ZMQ_DGRAM
    REQUIRE(static_cast<int>(zmq::socket_type::dgram) == ZMQ_DGRAM);
    zmq::socket_t gateway = openBoundSocket(gatewayAddress, gatewayPort);
    zmq::socket_t device = openBoundSocket(deviceAddress, devicePort);

    // the gateway reads the address of the device as a C string of libzmq
    REQUIRE(sendDatagram(device, gatewayAddress, "$GPGGA,123519"));
    std::string addressFrame;
    std::string body;
    REQUIRE(TestSupport::waitFor([&gateway, &addressFrame, &body]() {
        return receiveSentence(gateway, probeText, addressFrame, body);
    }));
    REQUIRE(addressFrame == deviceAddress + std::string(1, '\0'));
    REQUIRE(addressFrame.size() == deviceAddress.size() + 1);
    REQUIRE(body == "$GPGGA,123519");
}

TEST_CASE_METHOD(
    TestDraftDgram,
    "Reply through the address frame reaches the sender, with or without the zero byte",
    "[DraftDgram][testReply]")
{
    zmq::socket_t gateway = openBoundSocket(gatewayAddress, gatewayPort);
    zmq::socket_t device = openBoundSocket(deviceAddress, devicePort);
    REQUIRE(sendDatagram(device, gatewayAddress, "$GPGGA,123519"));
    std::string addressFrame;
    std::string body;
    REQUIRE(TestSupport::waitFor([&gateway, &addressFrame, &body]() {
        return receiveSentence(gateway, probeText, addressFrame, body);
    }));

    // the received frame goes back unchanged, the text without the zero byte reaches the same peer
    REQUIRE(sendDatagram(gateway, addressFrame, "ack"));
    REQUIRE(sendDatagram(gateway, deviceAddress, "ack again"));
    std::vector<std::string> replies;
    REQUIRE(TestSupport::waitFor([this, &device, &replies]() {
        std::string replyAddressFrame;
        std::string reply;
        while (receiveSentence(device, probeText, replyAddressFrame, reply)) {
            REQUIRE(replyAddressFrame == gatewayAddress + std::string(1, '\0'));
            replies.push_back(reply);
        }
        return replies.size() == static_cast<size_t>(2);
    }));
    REQUIRE(replies.at(0) == "ack");
    REQUIRE(replies.at(1) == "ack again");
}

TEST_CASE_METHOD(
    TestDraftDgram,
    "Send without an address frame fails with EINVAL, a wrong address is dropped in silence",
    "[DraftDgram][testSendWithoutAddress]")
{
    zmq::socket_t gateway = openBoundSocket(gatewayAddress, gatewayPort);

    // a single frame has no peer
    const std::string reply = "ack";
    REQUIRE(zmq_send(gateway.handle(), reply.data(), reply.size(), ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the I/O thread reads the address, so a frame without a port is accepted and the datagram never leaves
    const std::string withoutPort(Settings::LOOPBACK_ADDRESS);
    REQUIRE(sendDatagram(gateway, withoutPort, reply));

    // the socket still sends a well-formed datagram afterwards
    REQUIRE(TestSupport::waitFor([this, &gateway]() {
        REQUIRE(sendDatagram(gateway, gatewayAddress, std::string(probeText)));
        std::string addressFrame;
        std::string body;
        return receiveDatagram(gateway, addressFrame, body) && body == probeText;
    }));
}

TEST_CASE_METHOD(TestDraftDgram,
                 "Socket caps the body of a datagram before libzmq copies it",
                 "[DraftDgram][testReplyCap]")
{
    // a netcom DGRAM sends a body at the cap and refuses one above it without a call of libzmq
    Context::Context netcomContext;
    Socket::Socket gateway(netcomContext, Definitions::SocketType::DGRAM, "gateway");
    REQUIRE(gateway.open(SocketOptions::SocketOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(gateway.bind(Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS, gatewayPort))
            == Definitions::SocketStatusType::BOUND);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(deviceAddress.data(), deviceAddress.size());
    frames.emplace_back(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE + 1);
    REQUIRE(gateway.send(frames, true) == Definitions::SocketStatusType::SEND_FAILED);
    REQUIRE(gateway.getOutgoingMessageCounter() == static_cast<uint64_t>(0));
    REQUIRE(frames.size() == static_cast<size_t>(2));
    REQUIRE(frames.at(1).size() == Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE + 1);
    frames.clear();
    frames.emplace_back(deviceAddress.data(), deviceAddress.size());
    frames.emplace_back(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE);
    REQUIRE(gateway.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(gateway.getOutgoingMessageCounter() == static_cast<uint64_t>(1));

    // a RADIO body has the same cap
    Socket::Socket radio(netcomContext, Definitions::SocketType::RADIO, "radio");
    REQUIRE(radio.open(SocketOptions::SocketOptions()) == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> radioFrames;
    radioFrames.emplace_back(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE + 1);
    REQUIRE(radio.send(radioFrames, true) == Definitions::SocketStatusType::SEND_FAILED);
    gateway.close();
    radio.close();
}
