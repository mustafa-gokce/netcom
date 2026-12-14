#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "core/include/Clock.h"
#include "core/include/Definitions.h"
#include "core/include/Endpoint.h"
#include "core/include/HostClock.h"
#include "core/include/Settings.h"
#include "core/include/Utils.h"
#include "message/include/ControlMessages.h"
#include "message/include/Envelope.h"
#include "transport/include/Capability.h"
#include "transport/include/Context.h"
#include "transport/include/Poller.h"
#include "transport/include/Socket.h"

/*
 * Send a heartbeat of the consumer in an envelope with the request id and the wall time of sending.
 * Get false when the heartbeat or its envelope can not be built or sent.
 */
[[nodiscard]] bool sendHeartbeat(netcom::Socket::Socket &socket,
                                 const netcom::Clock::Clock &clock,
                                 uint64_t requestId);

/*
 * Wait for a message within the request timeout and read its one frame as an envelope.
 * Get false when no message arrives or its frame holds no valid envelope.
 */
[[nodiscard]] bool receiveEnvelope(netcom::Socket::Socket &socket,
                                   netcom::Envelope::Envelope &envelope);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the usage names the one option, --help prints it on the standard output
    static constexpr int invalidCommandLineExitCode = 64;
    const std::string programName = "consume_installed_package";
    const std::string usageText = "usage: " + programName
                                  + " [options]\n  --help  print this usage text and exit";
    if (argc == 2 && std::string(argv[1]) == "--help") {
        Utils::printLine(usageText);
        return 0;
    }

    // any other argument is refused with the usage on the standard error
    if (argc != 1) {
        Utils::printErrorLine(programName + ": unexpected argument " + std::string(argv[1]));
        Utils::printErrorLine(usageText);
        return invalidCommandLineExitCode;
    }

    // the installed libzmq must have CURVE, the other capabilities follow the platform
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine("Installed netcom links " + Capability::getCapabilityText(capabilityReport));
    if (!capabilityReport.curveAvailable) {
        Utils::logWarning("The installed libzmq has no CURVE");
        return 1;
    }

    // the context is declared first, so it is destroyed after both sockets
    Context::Context context;
    HostClock::HostClock clock;

    // the server binds a wildcard port of the loopback interface and the client connects to it
    Socket::Socket serverSocket(context, Definitions::SocketType::PULL, "server");
    Socket::Socket clientSocket(context, Definitions::SocketType::PUSH, "client");
    if (serverSocket.open() != Definitions::SocketStatusType::OPENED
        || serverSocket.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND
        || clientSocket.open() != Definitions::SocketStatusType::OPENED
        || clientSocket.connect(serverSocket.getLastEndpoint())
               != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("The client can not connect to the server");
        return 1;
    }

    // the client sends the heartbeat
    static constexpr uint64_t requestId = 1;
    Utils::printLine("Consumer sends a heartbeat in an envelope to the server on "
                     + std::string(Settings::LOOPBACK_ADDRESS));
    if (!sendHeartbeat(clientSocket, clock, requestId)) {
        Utils::logWarning("The heartbeat can not be sent");
        return 1;
    }

    // the server receives the envelope
    Envelope::Envelope envelope;
    if (!receiveEnvelope(serverSocket, envelope)) {
        Utils::logWarning("No envelope arrived within the request timeout");
        return 1;
    }

    // envelope must carry the heartbeat with its request id
    const Definitions::MessageType messageType = Definitions::toMessageType(
        envelope.getMessageType());
    const ControlMessages::HeartbeatMessage heartbeatMessage(envelope.getBody().data(),
                                                             envelope.getBody().size());
    if (messageType != Definitions::MessageType::HEARTBEAT || envelope.getRequestId() != requestId
        || !heartbeatMessage.getValid()) {
        Utils::logWarning("The envelope does not carry the heartbeat");
        return 1;
    }

    // print the envelope and the heartbeat in it
    Utils::printLine("Received " + std::string(Definitions::getMessageTypeText(messageType))
                     + " request " + std::to_string(envelope.getRequestId()) + " in "
                     + std::to_string(envelope.getBytes().size()) + " bytes: heartbeat "
                     + std::to_string(heartbeatMessage.getHeartbeatCounter()) + " of "
                     + heartbeatMessage.getName());

    // example finished successfully
    return 0;
}

bool sendHeartbeat(netcom::Socket::Socket &socket,
                   const netcom::Clock::Clock &clock,
                   const uint64_t requestId)
{
    using namespace netcom;

    // heartbeat must fit its message
    static constexpr uint64_t heartbeatCounter = 1;
    const ControlMessages::HeartbeatMessage heartbeatMessage("consumer", heartbeatCounter);
    if (!heartbeatMessage.getValid()) {
        return false;
    }

    // envelope must fit the heartbeat
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::HEARTBEAT),
                                      requestId,
                                      clock.getWallTime(),
                                      heartbeatMessage.getBytes());
    if (!envelope.getValid()) {
        return false;
    }

    // send the envelope as one frame without waiting
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

bool receiveEnvelope(netcom::Socket::Socket &socket, netcom::Envelope::Envelope &envelope)
{
    using namespace netcom;

    // message must arrive within the request timeout
    Poller::Poller poller;
    const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    if (poller.poll(Settings::REQUEST_TIMEOUT_MSEC) != Poller::PollStatusType::READY
        || !poller.getReadable(socketIndex)) {
        return false;
    }

    // message must be one frame
    std::vector<zmq::message_t> frames;
    if (socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
        || frames.size() != 1) {
        return false;
    }

    // frame must hold a valid envelope
    envelope = Envelope::Envelope(frames.at(0).data<uint8_t>(), frames.at(0).size());
    return envelope.getValid();
}
