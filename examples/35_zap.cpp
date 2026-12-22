#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/ZapHandler.h"
#include "../transport/include/Context.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;

class MockMonitorHandler final : public netcom::MonitorHandler::MonitorHandler
{
public:
    /*
     * Monitor handler of the example that counts the authentication failures of the server.
     */
    MockMonitorHandler()
        : netcom::MonitorHandler::MonitorHandler()
        , failedAuthenticationCount(0)
    {}
    ~MockMonitorHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockMonitorHandler(const MockMonitorHandler &) = delete;
    MockMonitorHandler &operator=(const MockMonitorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockMonitorHandler(MockMonitorHandler &&) = delete;
    MockMonitorHandler &operator=(MockMonitorHandler &&) = delete;

public:
    /*
     * Count and print a handshake that the ZAP handler refused.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final
    {
        // only the authentication failures matter here
        if (socketEvent.socketEventType
            != netcom::Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH) {
            return;
        }

        // the value is the status code that the handler sent
        ++this->failedAuthenticationCount;
        netcom::Utils::printLine(
            "event "
            + std::string(netcom::Definitions::getSocketEventTypeText(socketEvent.socketEventType))
            + " status " + std::to_string(socketEvent.value));
    }

public:
    /*
     * Get the number of refused handshakes.
     */
    [[nodiscard]] size_t getFailedAuthenticationCount() const
    {
        // expose the counter
        return this->failedAuthenticationCount;
    }

private:
    size_t failedAuthenticationCount; // handshakes that failed the authentication
};

/*
 * Get the options of the CURVE server socket that asks the ZAP handler in a domain.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getServerOptions(
    const netcom::CurveKeyPair::CurveKeyPair &serverKeys, const std::string &domain);

/*
 * Get the options of a CURVE client socket that pins the public key of its server.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getClientOptions(
    const netcom::CurveKeyPair::CurveKeyPair &clientKeys, const std::string &serverPublicKey);

/*
 * Open a client, connect it and queue a message of one frame, the message leaves when the handshake passed.
 * Get false when the client can not open, connect or queue.
 */
[[nodiscard]] bool connectAndSend(netcom::Socket::Socket &clientSocket,
                                  const netcom::SocketOptions::SocketOptions &clientOptions,
                                  const std::string &endpoint,
                                  const std::string &text);

/*
 * Wait up to a time for a message of the server and get its text and its user id, both empty when none arrives.
 */
void receiveText(netcom::Socket::Socket &serverSocket,
                 std::chrono::milliseconds waitTime,
                 std::string &receivedText,
                 std::string &userId);

/*
 * Wait until the monitor has read a number of refused handshakes.
 * Get false when they do not come in time.
 */
[[nodiscard]] bool waitForRefusals(netcom::Monitor::Monitor &monitor,
                                   const MockMonitorHandler &monitorHandler,
                                   size_t expectedCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_35_zap", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // three key pairs: the server, a client that the policy allows and a client that it does not know
    if (!Crypto::initialize()) {
        Utils::logWarning("libsodium does not start");
        return 1;
    }
    CurveKeyPair::CurveKeyPair serverKeys;
    CurveKeyPair::CurveKeyPair aliceKeys;
    CurveKeyPair::CurveKeyPair malloryKeys;
    if (CurveKeys::generate(serverKeys) != CurveKeys::KeyStatusType::VALID
        || CurveKeys::generate(aliceKeys) != CurveKeys::KeyStatusType::VALID
        || CurveKeys::generate(malloryKeys) != CurveKeys::KeyStatusType::VALID) {
        Utils::logWarning("This libzmq has no CURVE");
        return 1;
    }

    // the policy knows one domain, it allows the key of alice under her name and the user bob with a password
    static constexpr size_t passwordSize = 8;
    const std::string domain = "example";
    const std::vector<uint8_t> passwordBytes = Crypto::getRandomBytes(passwordSize);
    const std::string password = Utils::getHexText(passwordBytes.data(), passwordBytes.size());
    std::string passwordHash;
    if (passwordBytes.size() != passwordSize || !Crypto::hashPassword(password, passwordHash)) {
        Utils::logWarning("The password of bob can not be made");
        return 1;
    }
    AccessPolicy::AccessPolicy accessPolicy;
    accessPolicy.addDomain(domain);
    accessPolicy.allowCurveKey(domain, "alice", aliceKeys.publicKey);
    accessPolicy.allowPlainUser(domain, "bob", passwordHash);

    // the ZAP handler starts before any secured bind, without it a CURVE server lets in every client that knows its key
    Utils::printLine("== the ZAP handler starts first");
    Context::Context context;
    HostClock::HostClock clock;
    ZapHandler::ZapHandler zapHandler(context, clock, accessPolicy);
    if (!zapHandler.start()) {
        Utils::logWarning("The ZAP handler can not start");
        return 1;
    }
    Utils::printLine("ZAP handler listens on "
                     + Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME));

    // the secured server binds after the handler
    Socket::Socket serverSocket(context, Definitions::SocketType::PULL, "secured server");
    if (serverSocket.open(getServerOptions(serverKeys, domain))
            != Definitions::SocketStatusType::OPENED
        || serverSocket.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND) {
        Utils::logWarning("The secured server can not be bound");
        return 1;
    }
    const std::string endpoint = serverSocket.getLastEndpoint();
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(context, monitorHandler, "zap monitor");
    if (!monitor.open(serverSocket)) {
        Utils::logWarning("The monitor of the secured server can not be opened");
        return 1;
    }

    // alice is on the allow list, her messages carry her name as the User-Id property
    Utils::printLine("== an allowed key");
    static constexpr std::chrono::milliseconds deliveryTime = 10000ms;
    const std::string aliceText = "hello from alice";
    std::string text;
    std::string userId;
    Socket::Socket aliceSocket(context, Definitions::SocketType::PUSH, "alice");
    bool succeeded = connectAndSend(aliceSocket,
                                    getClientOptions(aliceKeys, serverKeys.publicKey),
                                    endpoint,
                                    aliceText);
    receiveText(serverSocket, deliveryTime, text, userId);
    Utils::printLine("server received: " + text + " (User-Id " + userId + ")");
    succeeded = text == aliceText && userId == "alice" && succeeded;

    // mallory knows the key of the server and is not on the list, her handshake fails
    Utils::printLine("== a key that the policy does not know");
    Socket::Socket mallorySocket(context, Definitions::SocketType::PUSH, "mallory");
    succeeded = connectAndSend(mallorySocket,
                               getClientOptions(malloryKeys, serverKeys.publicKey),
                               endpoint,
                               "hello from mallory")
                && succeeded;
    succeeded = waitForRefusals(monitor, monitorHandler, 1) && succeeded;
    receiveText(serverSocket, std::chrono::milliseconds::zero(), text, userId);
    Utils::printLine("message of mallory arrived: " + std::string(text.empty() ? "no" : "yes"));
    succeeded = text.empty() && succeeded;

    // the allow list changes while the handler runs, alice is revoked and her next connection is refused
    Utils::printLine("== a revoked key");
    AccessPolicy::AccessPolicy revokedPolicy = accessPolicy;
    revokedPolicy.removeCurveKey(domain, aliceKeys.publicKey);
    zapHandler.reloadAccessPolicy(revokedPolicy);
    Socket::Socket secondAliceSocket(context, Definitions::SocketType::PUSH, "alice again");
    succeeded = connectAndSend(secondAliceSocket,
                               getClientOptions(aliceKeys, serverKeys.publicKey),
                               endpoint,
                               "hello again")
                && succeeded;
    succeeded = waitForRefusals(monitor, monitorHandler, 2) && succeeded;
    receiveText(serverSocket, std::chrono::milliseconds::zero(), text, userId);
    Utils::printLine("message of the revoked alice arrived: "
                     + std::string(text.empty() ? "no" : "yes"));
    succeeded = text.empty() && succeeded;

    // PLAIN is served by the same handler, the password is checked against its hash
    Utils::printLine("== PLAIN with the same handler");
    SocketOptions::SocketOptions plainServerOptions;
    plainServerOptions.mechanismType = Definitions::MechanismType::PLAIN;
    plainServerOptions.plainServer = true;
    plainServerOptions.zapDomain = domain;
    Socket::Socket plainServerSocket(context, Definitions::SocketType::PULL, "plain server");
    if (plainServerSocket.open(plainServerOptions) != Definitions::SocketStatusType::OPENED
        || plainServerSocket.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND) {
        Utils::logWarning("The PLAIN server can not be bound");
        return 1;
    }
    SocketOptions::SocketOptions plainClientOptions;
    plainClientOptions.mechanismType = Definitions::MechanismType::PLAIN;
    plainClientOptions.plainUserName = "bob";
    plainClientOptions.plainPassword = password;
    const std::string bobText = "hello from bob";
    Socket::Socket bobSocket(context, Definitions::SocketType::PUSH, "bob");
    succeeded = connectAndSend(bobSocket,
                               plainClientOptions,
                               plainServerSocket.getLastEndpoint(),
                               bobText)
                && succeeded;
    receiveText(plainServerSocket, deliveryTime, text, userId);
    Utils::printLine("server received: " + text + " (User-Id " + userId + ")");
    succeeded = text == bobText && userId == "bob" && succeeded;

    // the handler counted what it decided: alice and bob were allowed, mallory and the revoked alice denied
    static constexpr uint64_t expectedAllowedCount = 2;
    static constexpr uint64_t expectedDeniedCount = 2;
    Utils::printLine("== counters of the handler");
    Utils::printLine("allowed " + std::to_string(zapHandler.getAllowedCount()) + ", denied "
                     + std::to_string(zapHandler.getDeniedCount()));
    succeeded = zapHandler.getAllowedCount() == expectedAllowedCount
                && zapHandler.getDeniedCount() == expectedDeniedCount && succeeded;

    // example finished successfully
    return succeeded ? 0 : 1;
}

netcom::SocketOptions::SocketOptions getServerOptions(
    const netcom::CurveKeyPair::CurveKeyPair &serverKeys, const std::string &domain)
{
    // the server holds its secret key and asks ZAP in its domain
    netcom::SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = netcom::Definitions::MechanismType::CURVE;
    socketOptions.curveServer = true;
    socketOptions.curvePublicKey = serverKeys.publicKey;
    socketOptions.curveSecretKey = serverKeys.secretKey;
    socketOptions.zapDomain = domain;
    return socketOptions;
}

netcom::SocketOptions::SocketOptions getClientOptions(
    const netcom::CurveKeyPair::CurveKeyPair &clientKeys, const std::string &serverPublicKey)
{
    // the client needs its own pair and the public key of the server
    netcom::SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = netcom::Definitions::MechanismType::CURVE;
    socketOptions.curvePublicKey = clientKeys.publicKey;
    socketOptions.curveSecretKey = clientKeys.secretKey;
    socketOptions.curveServerKey = serverPublicKey;

    // a refused client does not need to retry fast
    socketOptions.reconnectPeriod = 5000ms;
    socketOptions.reconnectMaximumPeriod = 5000ms;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    return socketOptions;
}

bool connectAndSend(netcom::Socket::Socket &clientSocket,
                    const netcom::SocketOptions::SocketOptions &clientOptions,
                    const std::string &endpoint,
                    const std::string &text)
{
    using namespace netcom;

    // connect and queue the message, it leaves when the handshake is done
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());
    return clientSocket.open(clientOptions) == Definitions::SocketStatusType::OPENED
           && clientSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED
           && clientSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

void receiveText(netcom::Socket::Socket &serverSocket,
                 const std::chrono::milliseconds waitTime,
                 std::string &receivedText,
                 std::string &userId)
{
    using namespace netcom;

    // start with nothing
    receivedText.clear();
    userId.clear();

    // wait for the message
    Poller::Poller poller;
    const size_t socketIndex = poller.add(serverSocket, Poller::PollEventType::READABLE);
    [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(waitTime);
    std::vector<zmq::message_t> receivedFrames;
    if (!poller.getReadable(socketIndex)
        || serverSocket.receive(receivedFrames, true) != Definitions::SocketStatusType::RECEIVED
        || receivedFrames.empty()) {
        return;
    }

    // expose the text of the first frame and the user id that the handler gave the connection
    receivedText = std::string(receivedFrames.at(0).data<char>(), receivedFrames.at(0).size());
    userId = Socket::getMessageProperty(receivedFrames.at(0), Definitions::USER_ID_PROPERTY);
}

bool waitForRefusals(netcom::Monitor::Monitor &monitor,
                     const MockMonitorHandler &monitorHandler,
                     const size_t expectedCount)
{
    using namespace netcom;

    // read the events of the monitor until the handler counted the refusals
    static constexpr std::chrono::milliseconds waitTime = 10000ms;
    const HostClock::HostClock hostClock;
    const std::chrono::milliseconds deadline = hostClock.getTime() + waitTime;
    Poller::Poller poller;
    const size_t eventIndex = poller.add(monitor.getSocket(), Poller::PollEventType::READABLE);
    while (monitorHandler.getFailedAuthenticationCount() < expectedCount
           && hostClock.getTime() < deadline) {
        // wait for the next event
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);

        // hand the events to the monitor, which notifies its handler
        std::vector<zmq::message_t> frames;
        while (poller.getReadable(eventIndex)
               && monitor.getSocket().receive(frames, true)
                      == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const bool eventRead = monitor.onReceivedMessage(frames);
        }
    }

    // expose whether the refusals came
    return monitorHandler.getFailedAuthenticationCount() >= expectedCount;
}
