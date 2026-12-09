#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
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
     * Monitor handler of the example that counts the events of every type and prints the handshake events.
     */
    MockMonitorHandler()
        : netcom::MonitorHandler::MonitorHandler()
        , succeededCount(0)
        , failedProtocolCount(0)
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
     * Count a handshake event and print it with its name.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final
    {
        // count the handshakes
        if (socketEvent.socketEventType
            == netcom::Definitions::SocketEventType::HANDSHAKE_SUCCEEDED) {
            ++this->succeededCount;
        } else if (socketEvent.socketEventType
                   == netcom::Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL) {
            ++this->failedProtocolCount;
        } else {
            return;
        }

        // print the event, the value is an error number or a status code
        netcom::Utils::printLine("event "
                                 + std::string(netcom::Definitions::getSocketEventTypeText(
                                     socketEvent.socketEventType)));
    }

public:
    /*
     * Get the number of events of a type, the handler counts the two handshake events only.
     */
    [[nodiscard]] size_t getEventCount(
        const netcom::Definitions::SocketEventType socketEventType) const
    {
        // expose the counter of the type
        if (socketEventType == netcom::Definitions::SocketEventType::HANDSHAKE_SUCCEEDED) {
            return this->succeededCount;
        }
        if (socketEventType == netcom::Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL) {
            return this->failedProtocolCount;
        }
        return 0;
    }

private:
    size_t succeededCount;      // handshakes that succeeded
    size_t failedProtocolCount; // handshakes that failed with a protocol error
};

/*
 * Print what the key functions give for a generated pair and check the derivation and the Z85 text.
 */
[[nodiscard]] bool printKeys(const netcom::CurveKeyPair::CurveKeyPair &curveKeyPair);

/*
 * Get the name of the key files of the server, a name of its own so that no file of the user is replaced.
 */
[[nodiscard]] std::string getServerKeyName();

/*
 * Get the name of the key files of the client.
 */
[[nodiscard]] std::string getClientKeyName();

/*
 * Write the key pairs into the working directory, read them back and check that nothing changed.
 */
[[nodiscard]] bool runKeyFiles(const netcom::KeyStore::KeyStore &keyStore,
                               const netcom::CurveKeyPair::CurveKeyPair &serverKeys,
                               const netcom::CurveKeyPair::CurveKeyPair &clientKeys);

/*
 * Get the options of a CURVE client socket that pins the public key of its server.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getClientOptions(
    const netcom::CurveKeyPair::CurveKeyPair &clientKeys, const std::string &serverPublicKey);

/*
 * Wait until the monitor has read a number of events of a type, the handler counts them.
 * Get false when they do not come in time.
 */
[[nodiscard]] bool waitForEvents(netcom::Monitor::Monitor &monitor,
                                 const MockMonitorHandler &monitorHandler,
                                 netcom::Definitions::SocketEventType socketEventType,
                                 size_t expectedCount);

/*
 * Wait for a message of one frame and get its text, empty when none arrives in time.
 */
[[nodiscard]] std::string receiveText(netcom::Socket::Socket &socket);

/*
 * Send a message of one frame.
 */
[[nodiscard]] bool sendText(netcom::Socket::Socket &socket, const std::string &text);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_34_curve", "");
    commandLine.addFlag("--keep", "keep the key files of the run");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the flag --keep leaves the key files in the working directory
    const bool keepFiles = commandLine.getFlag("--keep");

    // generate the key pairs of the server and of the client
    Utils::printLine("== key pairs");
    CurveKeyPair::CurveKeyPair serverKeys;
    CurveKeyPair::CurveKeyPair clientKeys;
    if (CurveKeys::generate(serverKeys) != CurveKeys::KeyStatusType::VALID
        || CurveKeys::generate(clientKeys) != CurveKeys::KeyStatusType::VALID) {
        Utils::logWarning("This libzmq has no CURVE");
        return 1;
    }
    bool succeeded = printKeys(serverKeys);

    // keep the pairs in key files of the working directory, the umask decides who can read them
    Utils::printLine("== key files");
    const KeyStore::KeyStore keyStore(".");
    succeeded = runKeyFiles(keyStore, serverKeys, clientKeys) && succeeded;

    // the server holds the pair that it read from its file, the client holds the public key of the server only
    Utils::printLine("== handshake with the pinned key");
    CurveKeyPair::CurveKeyPair loadedServerKeys;
    CurveKeyPair::CurveKeyPair loadedClientKeys;
    std::string loadedServerPublicKey;
    if (keyStore.loadKeyPair(getServerKeyName(), loadedServerKeys) != CurveKeys::KeyStatusType::VALID
        || keyStore.loadKeyPair(getClientKeyName(), loadedClientKeys)
               != CurveKeys::KeyStatusType::VALID
        || keyStore.loadPublicKey(getServerKeyName(), loadedServerPublicKey)
               != CurveKeys::KeyStatusType::VALID) {
        Utils::logWarning("The key files can not be read");
        return 1;
    }

    // the context is declared before the sockets, so it is destroyed after them
    Context::Context context;
    SocketOptions::SocketOptions serverOptions;
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curvePublicKey = loadedServerKeys.publicKey;
    serverOptions.curveSecretKey = loadedServerKeys.secretKey;
    Socket::Socket serverSocket(context, Definitions::SocketType::PULL, "curve server");
    if (serverSocket.open(serverOptions) != Definitions::SocketStatusType::OPENED
        || serverSocket.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND) {
        Utils::logWarning("The CURVE server can not be bound");
        return 1;
    }
    const std::string endpoint = serverSocket.getLastEndpoint();
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(context, monitorHandler, "curve monitor");
    if (!monitor.open(serverSocket)) {
        Utils::logWarning("The monitor of the CURVE server can not be opened");
        return 1;
    }

    // the client pins the key of the server and sends a message, the payload travels encrypted
    const std::string helloText = "hello over CURVE";
    Socket::Socket clientSocket(context, Definitions::SocketType::PUSH, "curve client");
    if (clientSocket.open(getClientOptions(loadedClientKeys, loadedServerPublicKey))
            != Definitions::SocketStatusType::OPENED
        || clientSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED
        || !sendText(clientSocket, helloText)) {
        Utils::logWarning("The CURVE client can not send");
        return 1;
    }
    const std::string text = receiveText(serverSocket);
    Utils::printLine("server received: " + text);
    succeeded = text == helloText
                && waitForEvents(monitor,
                                 monitorHandler,
                                 Definitions::SocketEventType::HANDSHAKE_SUCCEEDED,
                                 1)
                && succeeded;

    // a client that pins another key than the key of the server fails its handshake and delivers nothing
    Utils::printLine("== handshake with a wrong key");
    Socket::Socket wrongSocket(context, Definitions::SocketType::PUSH, "wrong client");
    if (wrongSocket.open(getClientOptions(loadedClientKeys, loadedClientKeys.publicKey))
            != Definitions::SocketStatusType::OPENED
        || wrongSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED
        || !sendText(wrongSocket, "never arrives")) {
        Utils::logWarning("The wrong client can not send");
        return 1;
    }
    succeeded = waitForEvents(monitor,
                              monitorHandler,
                              Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL,
                              1)
                && succeeded;
    std::vector<zmq::message_t> frames;
    const bool nothingArrived = serverSocket.receive(frames, true)
                                == Definitions::SocketStatusType::WOULD_BLOCK;
    Utils::printLine(std::string("message of the wrong client arrived: ")
                     + (nothingArrived ? "no" : "yes"));
    succeeded = nothingArrived && succeeded;

    // a key with the newline of its file has 41 characters and a binary key 32, neither is a key text
    Utils::printLine("== key text");
    const CurveKeys::KeyStatusType newlineStatusType = CurveKeys::getKeyStatusType(
        loadedServerPublicKey + "\n");
    Utils::printLine("key with a trailing newline: "
                     + std::string(CurveKeys::fromKeyStatusType(newlineStatusType)));
    succeeded = newlineStatusType == CurveKeys::KeyStatusType::WRONG_SIZE && succeeded;

    // remove the key files unless the user wants to look at them
    if (!keepFiles) {
        const std::vector<std::string> paths = {keyStore.getPublicKeyPath(getServerKeyName()),
                                                keyStore.getSecretKeyPath(getServerKeyName()),
                                                keyStore.getPublicKeyPath(getClientKeyName()),
                                                keyStore.getSecretKeyPath(getClientKeyName())};
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            // a file that is already gone is no error
            [[maybe_unused]] const int removeResult = std::remove(path.c_str());
        });
        Utils::printLine("key files removed, run with --keep to keep them");
    }

    // example finished successfully
    return succeeded ? 0 : 1;
}

bool printKeys(const netcom::CurveKeyPair::CurveKeyPair &curveKeyPair)
{
    using namespace netcom;

    // a key pair is two texts of 40 characters
    Utils::printLine("public key:  " + curveKeyPair.publicKey);
    Utils::printLine("secret key:  " + std::to_string(curveKeyPair.secretKey.size())
                     + " characters, never printed");
    bool succeeded = curveKeyPair.publicKey.size() == Definitions::CURVE_KEY_TEXT_SIZE
                     && curveKeyPair.secretKey.size() == Definitions::CURVE_KEY_TEXT_SIZE;

    // the public key follows from the secret key
    std::string derivedPublicKey;
    const CurveKeys::KeyStatusType deriveStatusType = CurveKeys::getPublicKey(curveKeyPair.secretKey,
                                                                              derivedPublicKey);
    const bool derived = deriveStatusType == CurveKeys::KeyStatusType::VALID
                         && derivedPublicKey == curveKeyPair.publicKey;
    Utils::printLine(std::string("public key derived from the secret key: ")
                     + (derived ? "equal" : "different"));
    succeeded = derived && succeeded;

    // Z85 writes 32 bytes as 40 characters, this is the test vector of its specification
    const std::vector<uint8_t> bytes = {0x86, 0x4F, 0xD2, 0x6F, 0xB5, 0x59, 0xF7, 0x5B};
    std::string text;
    const bool encoded = CurveKeys::getZ85Text(bytes, text) == CurveKeys::KeyStatusType::VALID
                         && text == "HelloWorld";
    Utils::printLine("8 bytes as Z85 text: " + text);
    std::vector<uint8_t> decodedBytes;
    const bool decoded = CurveKeys::getZ85Bytes(text, decodedBytes)
                             == CurveKeys::KeyStatusType::VALID
                         && decodedBytes == bytes;
    Utils::printLine(std::string("Z85 text back to the bytes: ")
                     + (decoded ? "equal" : "different"));
    return encoded && decoded && succeeded;
}

std::string getServerKeyName()
{
    // expose the name
    return "example34-server";
}

std::string getClientKeyName()
{
    // expose the name
    return "example34-client";
}

bool runKeyFiles(const netcom::KeyStore::KeyStore &keyStore,
                 const netcom::CurveKeyPair::CurveKeyPair &serverKeys,
                 const netcom::CurveKeyPair::CurveKeyPair &clientKeys)
{
    using namespace netcom;

    // write the files, a name is letters, digits, minus and underscore
    if (keyStore.saveKeyPair(getServerKeyName(), serverKeys) != CurveKeys::KeyStatusType::VALID
        || keyStore.saveKeyPair(getClientKeyName(), clientKeys) != CurveKeys::KeyStatusType::VALID) {
        Utils::logWarning("The key files can not be written");
        return false;
    }
    Utils::printLine("written: " + keyStore.getPublicKeyPath(getServerKeyName()) + " and "
                     + keyStore.getSecretKeyPath(getServerKeyName()));

    // read them back, the key pair is checked: the secret key must give the public key
    CurveKeyPair::CurveKeyPair loadedKeys;
    const bool pairEqual = keyStore.loadKeyPair(getServerKeyName(), loadedKeys)
                               == CurveKeys::KeyStatusType::VALID
                           && loadedKeys.publicKey == serverKeys.publicKey
                           && loadedKeys.secretKey == serverKeys.secretKey;
    std::string publicKey;
    const bool publicEqual = keyStore.loadPublicKey(getServerKeyName(), publicKey)
                                 == CurveKeys::KeyStatusType::VALID
                             && publicKey == serverKeys.publicKey;
    Utils::printLine(std::string("key pair read back: ") + (pairEqual ? "equal" : "different"));
    Utils::printLine(std::string("public key read back: ") + (publicEqual ? "equal" : "different"));

    // a name that leaves the directory is refused
    const std::string escapingName = "../" + getServerKeyName();
    const CurveKeys::KeyStatusType nameStatusType = keyStore.loadPublicKey(escapingName, publicKey);
    Utils::printLine("name " + escapingName + ": "
                     + std::string(CurveKeys::fromKeyStatusType(nameStatusType)));
    return pairEqual && publicEqual && nameStatusType == CurveKeys::KeyStatusType::WRONG_NAME;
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

    // a client with a wrong key does not need to retry fast
    socketOptions.reconnectPeriod = 5000ms;
    socketOptions.reconnectMaximumPeriod = 5000ms;
    return socketOptions;
}

bool waitForEvents(netcom::Monitor::Monitor &monitor,
                   const MockMonitorHandler &monitorHandler,
                   const netcom::Definitions::SocketEventType socketEventType,
                   const size_t expectedCount)
{
    using namespace netcom;

    // read the events of the monitor until the counter of the handler reaches the number
    static constexpr std::chrono::milliseconds waitTime = 10000ms;
    const HostClock::HostClock hostClock;
    const std::chrono::milliseconds deadline = hostClock.getTime() + waitTime;
    Poller::Poller poller;
    const size_t eventIndex = poller.add(monitor.getSocket(), Poller::PollEventType::READABLE);
    while (monitorHandler.getEventCount(socketEventType) < expectedCount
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

    // expose whether the events came
    return monitorHandler.getEventCount(socketEventType) >= expectedCount;
}

std::string receiveText(netcom::Socket::Socket &socket)
{
    using namespace netcom;

    // wait for the message
    static constexpr std::chrono::milliseconds waitTime = 10000ms;
    Poller::Poller poller;
    const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(waitTime);
    std::vector<zmq::message_t> frames;
    if (!poller.getReadable(socketIndex)
        || socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
        || frames.empty()) {
        return std::string();
    }

    // expose the text of the first frame
    return std::string(frames.at(0).data<char>(), frames.at(0).size());
}

bool sendText(netcom::Socket::Socket &socket, const std::string &text)
{
    // the message waits in the queue of the socket until the handshake is done
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());
    return socket.send(frames, true) == netcom::Definitions::SocketStatusType::SENT;
}
