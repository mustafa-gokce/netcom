#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/Publisher.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

/*
 * Wait up to the timeout for the condition and get false when it still fails.
 */
[[nodiscard]] bool waitUntil(std::chrono::milliseconds timeout,
                             const std::function<bool()> &condition);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Send a body to the address of a peer as a datagram: the address frame first, then the body.
 * Socket refuses a body above the cap before zmq_send, the UDP engine of libzmq 4.3.5 copies it without a check.
 * Get false when the body is refused or the socket can not send.
 */
[[nodiscard]] bool sendDatagram(netcom::Socket::Socket &socket,
                                const std::string &address,
                                const std::string &body);

/*
 * Read one datagram that waits in the socket without blocking, its address and its body.
 * The address frame of libzmq 4.3.5 ends in the zero byte of a C string, the address leaves it out.
 * Get false when no datagram waits or the message is no address frame and body.
 */
[[nodiscard]] bool receiveDatagram(netcom::Socket::Socket &socket,
                                   std::string &address,
                                   std::string &body,
                                   size_t &addressFrameSize);

/*
 * Read datagrams that wait without blocking until one is no readiness probe, a probe that came late is dropped.
 * Get false when no other datagram waits.
 */
[[nodiscard]] bool receiveSentence(netcom::Socket::Socket &socket,
                                   std::string &address,
                                   std::string &body,
                                   size_t &addressFrameSize);

/*
 * Send probes to the own address of a socket until one comes back, so the socket of the I/O thread exists.
 * Every other datagram that arrives meanwhile is kept as its address and its body in the order of arrival.
 * Get false when no probe came back within one second.
 */
[[nodiscard]] bool waitForOwnProbe(netcom::Socket::Socket &socket,
                                   const std::string &ownAddress,
                                   std::vector<std::pair<std::string, std::string>> &otherDatagrams);

/*
 * Publish probes until the subscriber reads one, its subscription reaches the publisher after the connect.
 * Get false when no probe arrived within one second.
 */
[[nodiscard]] bool waitForSubscriber(netcom::Publisher::Publisher &publisher,
                                     zmq::socket_t &subscriber);

/*
 * Bridge one sentence: publish it in an envelope and reply to its sender through the address frame.
 * Get false when the publication or the reply fails.
 */
[[nodiscard]] bool bridgeSentence(netcom::Socket::Socket &gateway,
                                  netcom::Publisher::Publisher &publisher,
                                  const std::string &address,
                                  const std::string &sentence);

/*
 * Read the publication of a sentence from the subscriber and get its body, empty when none arrived in time.
 */
[[nodiscard]] std::string readPublishedSentence(zmq::socket_t &subscriber);

/*
 * Check that a send without the address frame fails with EINVAL and that the cap refuses a large reply.
 */
void checkSendRules(netcom::Socket::Socket &gateway,
                    const std::string &peerAddress,
                    size_t &mismatchCount);

/*
 * The gateway and a GPS receiver of this process, which sends its sentences from a DGRAM socket of its own.
 */
[[nodiscard]] size_t runInProcess(netcom::Context::Context &context,
                                  netcom::Socket::Socket &gateway,
                                  netcom::Publisher::Publisher &publisher,
                                  zmq::socket_t &subscriber,
                                  uint16_t port);

/*
 * The gateway alone, for the sentences of an external sender such as tools/udp_sender.py.
 */
[[nodiscard]] size_t runExternal(netcom::Socket::Socket &gateway,
                                 netcom::Publisher::Publisher &publisher,
                                 zmq::socket_t &subscriber,
                                 uint16_t port,
                                 uint64_t sentenceCount,
                                 std::chrono::milliseconds timeout);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockGatewayPlan
{
    // texts and numbers that the gateway and the GPS receiver of the example share
    static constexpr std::string_view probeText = "probe";     // body of a readiness probe
    static constexpr std::string_view replyText = "ack";       // reply of the gateway to a sentence
    static constexpr std::string_view sentenceTopic = "nmea."; // topic of the published sentences
    static constexpr std::string_view publisherEndpoint
        = "inproc://nmea"; // endpoint of the gateway's PUB
    static constexpr uint16_t sentenceMessageType
        = 0x0101; // message type of a sentence, above the library range
    static constexpr uint16_t devicePort = 5845; // UDP port of the GPS receiver of the example
    static constexpr std::string_view gpsSentence
        = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"; // fix data of a GPS receiver
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t maximumSentenceCount = 1000;
    static constexpr uint64_t maximumSeconds = 600;
    static constexpr uint64_t defaultSeconds = 10;
    CommandLine::CommandLine commandLine("netcom_example_44_dgram_gateway", "");
    commandLine.addNumberOption("--port",
                                "PORT",
                                "UDP port of the gateway on the loopback address",
                                Settings::DATAGRAM_GATEWAY_PORT,
                                1024,
                                65535);
    commandLine
        .addFlag("--external",
                 "bridge the sentences of an external sender, tools/udp_sender.py, instead of the "
                 "GPS receiver of this process");
    commandLine.addNumberOption("--sentences",
                                "N",
                                "sentences that the external mode bridges before it ends",
                                1,
                                1,
                                maximumSentenceCount);
    commandLine.addNumberOption("--seconds",
                                "N",
                                "longest wait of the external mode for its sentences",
                                defaultSeconds,
                                1,
                                maximumSeconds);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));

    // the gateway binds a UDP port and publishes what it receives on a PUB of this process
    HostClock::HostClock hostClock;
    Context::Context context;
    Socket::Socket gateway(context, Definitions::SocketType::DGRAM, "gateway");
    Publisher::Publisher publisher(context,
                                   hostClock,
                                   "sentences",
                                   Definitions::SocketType::PUB,
                                   false);
    zmq::socket_t subscriber(context.getContext(), zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::linger, 0);
    subscriber.set(zmq::sockopt::subscribe, std::string(MockGatewayPlan::sentenceTopic));
    const std::string publisherEndpoint(MockGatewayPlan::publisherEndpoint);
    if (publisher.open(publisherEndpoint) != Definitions::SocketStatusType::BOUND
        || gateway.open(SocketOptions::SocketOptions()) != Definitions::SocketStatusType::OPENED) {
        Utils::printLine("the publisher or the gateway did not open");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    subscriber.connect(publisherEndpoint);
    Utils::printLine("the gateway is a DGRAM on "
                     + Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS, port) + ", its PUB is "
                     + publisherEndpoint);

    // run the mode
    size_t mismatchCount = 0;
    if (commandLine.getFlag("--external")) {
        const std::chrono::milliseconds timeout = std::chrono::seconds(
            commandLine.getNumber("--seconds"));
        mismatchCount = runExternal(gateway,
                                    publisher,
                                    subscriber,
                                    port,
                                    commandLine.getNumber("--sentences"),
                                    timeout);
    } else {
        mismatchCount = runInProcess(context, gateway, publisher, subscriber, port);
    }
    gateway.close();
    publisher.close();

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

bool waitUntil(const std::chrono::milliseconds timeout, const std::function<bool()> &condition)
{
    // check the condition until the deadline
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + timeout;
    while (!condition()) {
        // do not wait beyond the deadline
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }

        // wait for the next check
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
    return true;
}

void printCheck(const std::string &text, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + text);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}

bool sendDatagram(netcom::Socket::Socket &socket,
                  const std::string &address,
                  const std::string &body)
{
    using namespace netcom;

    // the address frame names the peer, the body is the payload of the datagram
    std::vector<zmq::message_t> frames;
    frames.emplace_back(address.data(), address.size());
    frames.emplace_back(body.data(), body.size());
    return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

bool receiveDatagram(netcom::Socket::Socket &socket,
                     std::string &address,
                     std::string &body,
                     size_t &addressFrameSize)
{
    using namespace netcom;

    // a datagram is an address frame and a body
    std::vector<zmq::message_t> frames;
    if (socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
        || frames.size() != 2) {
        return false;
    }

    // the address is the text before the zero byte, a send takes it with or without that byte
    addressFrameSize = frames.at(0).size();
    address = frames.at(0).to_string();
    const size_t zeroPosition = address.find('\0');
    if (zeroPosition != std::string::npos) {
        address.resize(zeroPosition);
    }
    body = frames.at(1).to_string();
    return true;
}

bool receiveSentence(netcom::Socket::Socket &socket,
                     std::string &address,
                     std::string &body,
                     size_t &addressFrameSize)
{
    // skip the probes until another datagram comes
    while (receiveDatagram(socket, address, body, addressFrameSize)) {
        if (body != MockGatewayPlan::probeText) {
            return true;
        }
    }
    return false;
}

bool waitForOwnProbe(netcom::Socket::Socket &socket,
                     const std::string &ownAddress,
                     std::vector<std::pair<std::string, std::string>> &otherDatagrams)
{
    // one probe every ten milliseconds for one second at most
    static constexpr std::chrono::milliseconds probeTimeout = std::chrono::milliseconds(1000);
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(10);
    const std::string probe(MockGatewayPlan::probeText);
    std::chrono::steady_clock::time_point nextProbe = std::chrono::steady_clock::now();
    return waitUntil(probeTimeout, [&socket, &ownAddress, &otherDatagrams, &probe, &nextProbe]() {
        if (std::chrono::steady_clock::now() >= nextProbe) {
            nextProbe += probePeriod;
            if (!sendDatagram(socket, ownAddress, probe)) {
                return false;
            }
        }
        std::string address;
        std::string body;
        size_t addressFrameSize = 0;
        bool probeReturned = false;
        while (receiveDatagram(socket, address, body, addressFrameSize)) {
            if (address == ownAddress && body == probe) {
                probeReturned = true;
            } else {
                otherDatagrams.emplace_back(address, body);
            }
        }
        return probeReturned;
    });
}

bool waitForSubscriber(netcom::Publisher::Publisher &publisher, zmq::socket_t &subscriber)
{
    using namespace netcom;

    // one probe every ten milliseconds for one second at most
    static constexpr std::chrono::milliseconds probeTimeout = std::chrono::milliseconds(1000);
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(10);
    const std::string topic = std::string(MockGatewayPlan::sentenceTopic)
                              + std::string(MockGatewayPlan::probeText);
    std::chrono::steady_clock::time_point nextProbe = std::chrono::steady_clock::now();
    return waitUntil(probeTimeout, [&publisher, &subscriber, &topic, &nextProbe]() {
        if (std::chrono::steady_clock::now() >= nextProbe) {
            nextProbe += probePeriod;
            [[maybe_unused]] const Definitions::SocketStatusType publishStatusType
                = publisher.publish(topic,
                                    MockGatewayPlan::sentenceMessageType,
                                    std::vector<uint8_t>());
        }
        bool probeArrived = false;
        zmq::message_t frame;
        while (subscriber.recv(frame, zmq::recv_flags::dontwait).has_value()) {
            probeArrived = probeArrived || frame.to_string() == topic;
        }
        return probeArrived;
    });
}

bool bridgeSentence(netcom::Socket::Socket &gateway,
                    netcom::Publisher::Publisher &publisher,
                    const std::string &address,
                    const std::string &sentence)
{
    using namespace netcom;

    // the sentence travels on in an envelope, the topic names its sender
    const std::vector<uint8_t> body(sentence.cbegin(), sentence.cend());
    if (publisher.publish(std::string(MockGatewayPlan::sentenceTopic) + address,
                          MockGatewayPlan::sentenceMessageType,
                          body)
        != Definitions::SocketStatusType::SENT) {
        return false;
    }

    // the sender gets its reply through its address frame
    return sendDatagram(gateway, address, std::string(MockGatewayPlan::replyText));
}

std::string readPublishedSentence(zmq::socket_t &subscriber)
{
    using namespace netcom;

    // read the topic frame and the envelope frame of one publication
    static constexpr std::chrono::milliseconds readTimeout = std::chrono::milliseconds(1000);
    std::string sentence;
    [[maybe_unused]] const bool published = waitUntil(readTimeout, [&subscriber, &sentence]() {
        zmq::message_t topicFrame;
        zmq::message_t envelopeFrame;
        if (!subscriber.recv(topicFrame, zmq::recv_flags::dontwait).has_value()
            || !subscriber.recv(envelopeFrame, zmq::recv_flags::dontwait).has_value()) {
            return false;
        }
        Envelope::Envelope envelope;
        if (topicFrame.to_string().find(MockGatewayPlan::probeText) != std::string::npos
            || Envelope::readEnvelope(static_cast<const uint8_t *>(envelopeFrame.data()),
                                      envelopeFrame.size(),
                                      envelope)
                   != Definitions::MessageStatusType::DECODED) {
            return false;
        }
        const std::vector<uint8_t> &body = envelope.getBody();
        sentence.assign(body.cbegin(), body.cend());
        return true;
    });
    return sentence;
}

void checkSendRules(netcom::Socket::Socket &gateway,
                    const std::string &peerAddress,
                    size_t &mismatchCount)
{
    using namespace netcom;

    // a DGRAM must get the address frame first, a single frame has no peer
    const std::string reply(MockGatewayPlan::replyText);
    const int sendResult = zmq_send(gateway.getHandle(), reply.data(), reply.size(), ZMQ_DONTWAIT);
    const int sendError = zmq_errno();
    Utils::printLine(
        "a send without the address frame: " + std::to_string(sendResult) + " "
        + std::string(sendResult == -1 && sendError == EINVAL ? "EINVAL" : "no EINVAL"));
    printCheck("libzmq refused the send without an address frame with EINVAL",
               sendResult == -1 && sendError == EINVAL,
               mismatchCount);

    // a reply above the cap stays in the gateway, a reply at the cap goes out
    const uint64_t sentBefore = gateway.getOutgoingMessageCounter();
    const bool largeSent = sendDatagram(gateway,
                                        peerAddress,
                                        std::string(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE + 1,
                                                    'x'));
    const bool cappedSent = sendDatagram(gateway,
                                         peerAddress,
                                         std::string(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE, 'x'));
    printCheck("Socket refused a reply of "
                   + std::to_string(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE + 1)
                   + " bytes before zmq_send and sent one of "
                   + std::to_string(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE),
               !largeSent && cappedSent && gateway.getOutgoingMessageCounter() == sentBefore + 1,
               mismatchCount);
}

size_t runInProcess(netcom::Context::Context &context,
                    netcom::Socket::Socket &gateway,
                    netcom::Publisher::Publisher &publisher,
                    zmq::socket_t &subscriber,
                    const uint16_t port)
{
    using namespace netcom;

    // the GPS receiver binds its own port first and knows that its socket exists
    size_t mismatchCount = 0;
    const std::string deviceAddress = std::string(Settings::LOOPBACK_ADDRESS) + ":"
                                      + std::to_string(MockGatewayPlan::devicePort);
    const std::string gatewayAddress = std::string(Settings::LOOPBACK_ADDRESS) + ":"
                                       + std::to_string(port);
    Socket::Socket device(context, Definitions::SocketType::DGRAM, "device");
    std::vector<std::pair<std::string, std::string>> deviceDatagrams;
    const bool deviceOpened = device.open(SocketOptions::SocketOptions())
                                  == Definitions::SocketStatusType::OPENED
                              && device.bind(Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                      MockGatewayPlan::devicePort))
                                     == Definitions::SocketStatusType::BOUND
                              && waitForOwnProbe(device, deviceAddress, deviceDatagrams);

    // the gateway binds and the receiver sends at once, before the I/O thread has opened the socket
    const std::string sentence(MockGatewayPlan::gpsSentence);
    const bool gatewayBound = gateway.bind(
                                  Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS, port))
                              == Definitions::SocketStatusType::BOUND;
    const bool earlySent = sendDatagram(device, gatewayAddress, sentence);
    std::vector<std::pair<std::string, std::string>> gatewayDatagrams;
    const bool gatewayReady = waitForOwnProbe(gateway, gatewayAddress, gatewayDatagrams);
    printCheck("the GPS receiver and the gateway bound their ports and got their own probes",
               deviceOpened && gatewayBound && earlySent && gatewayReady,
               mismatchCount);
    Utils::printLine(std::string("the sentence sent at once after the bind of the gateway: ")
                     + (gatewayDatagrams.empty() ? "lost" : "received"));

    // a sentence after the gateway is ready arrives with the address of its sender
    static constexpr std::chrono::milliseconds readTimeout = std::chrono::milliseconds(1000);
    std::string address;
    std::string body;
    size_t addressFrameSize = 0;
    const bool sentenceSent = sendDatagram(device, gatewayAddress, sentence);
    const bool sentenceReceived
        = waitUntil(readTimeout, [&gateway, &address, &body, &addressFrameSize]() {
              return receiveSentence(gateway, address, body, addressFrameSize);
          });
    Utils::printLine("the gateway received the address frame \"" + address + "\" of "
                     + std::to_string(addressFrameSize)
                     + " bytes with its zero byte and the body \"" + body + "\"");
    printCheck("the address frame names the GPS receiver and the body is its sentence",
               sentenceSent && sentenceReceived && address == deviceAddress && body == sentence,
               mismatchCount);

    // the gateway publishes the sentence and replies to its sender
    const bool subscribed = waitForSubscriber(publisher, subscriber);
    const bool bridged = subscribed && bridgeSentence(gateway, publisher, address, body);
    const std::string publishedSentence = readPublishedSentence(subscriber);
    printCheck("the subscriber of the PUB got the sentence in an envelope",
               bridged && publishedSentence == sentence,
               mismatchCount);
    std::string replyAddress;
    std::string reply;
    size_t replyAddressFrameSize = 0;
    const bool replyReceived
        = waitUntil(readTimeout, [&device, &replyAddress, &reply, &replyAddressFrameSize]() {
              return receiveSentence(device, replyAddress, reply, replyAddressFrameSize);
          });
    Utils::printLine("the GPS receiver got \"" + reply + "\" from \"" + replyAddress + "\"");
    printCheck("the reply went back through the address frame to the GPS receiver",
               replyReceived && replyAddress == gatewayAddress
                   && reply == MockGatewayPlan::replyText,
               mismatchCount);

    // the rules of a send
    checkSendRules(gateway, deviceAddress, mismatchCount);
    device.close();
    return mismatchCount;
}

size_t runExternal(netcom::Socket::Socket &gateway,
                   netcom::Publisher::Publisher &publisher,
                   zmq::socket_t &subscriber,
                   const uint16_t port,
                   const uint64_t sentenceCount,
                   const std::chrono::milliseconds timeout)
{
    using namespace netcom;

    // the gateway is ready once its socket returned its own probe, the sender waits for this line
    size_t mismatchCount = 0;
    const std::string gatewayEndpoint = Endpoint::getUdpEndpoint(Settings::LOOPBACK_ADDRESS, port);
    const std::string gatewayAddress = std::string(Settings::LOOPBACK_ADDRESS) + ":"
                                       + std::to_string(port);
    std::vector<std::pair<std::string, std::string>> datagrams;
    const bool ready = gateway.bind(gatewayEndpoint) == Definitions::SocketStatusType::BOUND
                       && waitForOwnProbe(gateway, gatewayAddress, datagrams)
                       && waitForSubscriber(publisher, subscriber);
    if (!ready) {
        printCheck("the gateway bound " + gatewayEndpoint + " and got its own probe",
                   false,
                   mismatchCount);
        return mismatchCount;
    }
    Utils::printLine("ready on " + gatewayEndpoint);

    // bridge every sentence, the ones that came during the probes first, until the count or the timeout
    uint64_t bridgedCount = 0;
    std::string lastAddress;
    [[maybe_unused]] const bool allBridged = waitUntil(
        timeout,
        [&gateway, &publisher, &subscriber, &datagrams, &bridgedCount, &lastAddress, sentenceCount]() {
            std::string address;
            std::string body;
            size_t addressFrameSize = 0;
            while (receiveSentence(gateway, address, body, addressFrameSize)) {
                datagrams.emplace_back(address, body);
            }
            for (size_t index = 0; index < datagrams.size() && bridgedCount < sentenceCount;
                 ++index) {
                const std::pair<std::string, std::string> &datagram = datagrams.at(index);
                Utils::printLine("address frame \"" + datagram.first + "\", body \""
                                 + datagram.second + "\"");
                if (bridgeSentence(gateway, publisher, datagram.first, datagram.second)
                    && readPublishedSentence(subscriber) == datagram.second) {
                    ++bridgedCount;
                    lastAddress = datagram.first;
                }
            }
            datagrams.clear();
            return bridgedCount == sentenceCount;
        });
    printCheck(std::to_string(bridgedCount) + " of " + std::to_string(sentenceCount)
                   + " sentences were published and answered",
               bridgedCount == sentenceCount,
               mismatchCount);

    // the rules of a send, the reply of the cap goes to the last sender
    if (!lastAddress.empty()) {
        checkSendRules(gateway, lastAddress, mismatchCount);
    }
    return mismatchCount;
}
