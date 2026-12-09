#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * One monitor event: the event id and its value.
 */
struct SocketEvent
{
    uint16_t id = 0;    // event id, one of the ZMQ_EVENT_ constants
    uint32_t value = 0; // errno, descriptor, status code or protocol error of the event
};

/*
 * Public and secret key of one peer as strings of 40 characters in the Z85 encoding.
 */
struct KeyPair
{
    std::string publicKey; // public key
    std::string secretKey; // secret key
};

/*
 * One ZAP request as the handler received it, without the envelope.
 */
struct ZapRequest
{
    size_t frameCount = 0;                // frames of the request
    std::string version;                  // ZAP version, 1.0
    std::string requestId;                // id that the reply has to repeat
    std::string domain;                   // ZAP domain of the server socket
    std::string address;                  // IP address of the client
    std::string routingId;                // routing id of the client, mostly empty
    std::string mechanism;                // NULL, PLAIN or CURVE
    std::vector<std::string> credentials; // PLAIN: user and password, CURVE: key
};

/*
 * Rules of the ZAP handler thread.
 * A REP handler gets and sends the bare ZAP frames, a ROUTER handler reads and writes the envelope itself.
 */
struct ZapPolicy
{
    int socketType = ZMQ_REP;       // REP or ROUTER
    std::string delimiter;          // delimiter that a ROUTER handler writes, must be empty
    std::string version = "1.0";    // version in the reply
    std::string requestId;          // request id in the reply, empty to repeat it
    std::string forcedStatus;       // status for every request, empty to decide
    std::string statusText = "OK";  // status text in the reply
    std::string userId = "user-1";  // user id in the reply
    std::string metadata;           // metadata frame of the reply, ZMTP properties
    size_t replyFrameCount = 6;     // frames of the reply that the handler sends
    std::string knownDomain;        // the one domain served, empty for every domain
    std::string allowedKey;         // binary public key that CURVE accepts
    std::string plainUsername;      // user name that PLAIN accepts
    std::string plainPassword;      // password that PLAIN accepts
    std::string nullStatus = "200"; // status for the NULL mechanism
};

/*
 * A ZAP reply that a handler breaks on purpose and the protocol error that the server reports for it.
 */
struct BrokenReply
{
    std::string description;    // what the handler does wrong
    ZapPolicy zapPolicy;        // rules that break the reply
    uint32_t protocolError = 0; // value of the handshake failed protocol event of the server
};

class ZapHandler final
{
public:
    /*
     * ZAP handler that runs in a thread of its own, the thread opens, binds and closes the handler socket.
     * The socket is bound to the ZAP endpoint when the start function returns true.
     */
    explicit ZapHandler(zmq::context_t &context, const ZapPolicy &zapPolicy)
        : context(context)
        , zapPolicy(zapPolicy)
        , handlerThread()
        , mutex()
        , requests()
        , bound(false)
        , stopRequested(false)
    {}
    ~ZapHandler()
    {
        // invoke clean up procedure
        this->cleanUp();
    }

    // delete copy and move operators
    ZapHandler(const ZapHandler &other) = delete;
    ZapHandler &operator=(const ZapHandler &other) = delete;
    ZapHandler(ZapHandler &&other) noexcept = delete;
    ZapHandler &operator=(ZapHandler &&other) noexcept = delete;

public:
    /*
     * Start the thread and wait until its socket is bound to the ZAP endpoint.
     * Get false when the socket is not bound in time.
     */
    [[nodiscard]] bool start()
    {
        // NOTE: an exception that leaves a std::thread ends the process, std::async keeps it in the future
        this->handlerThread = std::async(std::launch::async, [this]() { this->run(); });

        // wait until the socket is bound or the thread ended early
        const bool settled = TestSupport::waitFor([this]() {
            return this->bound.load()
                   || this->handlerThread.wait_for(0ms) == std::future_status::ready;
        });
        return settled && this->bound.load();
    }

    /*
     * Get a copy of the requests that the handler saw.
     */
    [[nodiscard]] std::vector<ZapRequest> getRequests()
    {
        // copy under the lock
        const std::lock_guard<std::mutex> lock(this->mutex);
        return this->requests;
    }

private:
    /*
     * Stop the thread and wait for it.
     */
    void cleanUp()
    {
        // nothing to stop when the thread never started
        if (!this->handlerThread.valid()) {
            return;
        }

        // ask the thread to end, it looks at the flag once per poll period
        this->stopRequested.store(true);

        // wait with a bound, a thread that is still running holds the destruction of the future
        if (this->handlerThread.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC)
            != std::future_status::ready) {
            WARN("The ZAP handler thread did not end in time");
        }
    }

    /*
     * Body of the thread: bind the endpoint, answer requests until the stop flag goes up and close.
     */
    void run()
    {
        // open the socket of the handler
        zmq::socket_t socket(this->context, this->zapPolicy.socketType);
        socket.set(zmq::sockopt::linger, 0);

        // bind the ZAP endpoint, a handler that closed just before gives it free a moment later
        const std::string zapEndpoint = "inproc://zeromq.zap.01";
        const bool endpointBound = TestSupport::waitFor([&socket, &zapEndpoint]() {
            return zmq_bind(socket.handle(), zapEndpoint.c_str()) == 0;
        });

        // give up when the endpoint stays in use
        if (!endpointBound) {
            return;
        }
        this->bound.store(true);

        // answer requests, the poll wakes up once per period to look at the stop flag
        std::vector<zmq::pollitem_t> items = {{socket.handle(), 0, ZMQ_POLLIN, 0}};
        while (!this->stopRequested.load()) {
            if (zmq::poll(items, Settings::POLL_PERIOD_MSEC) > 0) {
                this->answer(socket);
            }
        }

        // close the socket in the thread that opened it
        socket.close();
    }

    /*
     * Read one request and send the reply that the policy asks for.
     */
    void answer(zmq::socket_t &socket)
    {
        // read all frames of the request, they arrive together
        std::vector<std::string> frames;
        zmq::message_t frame;
        bool more = true;
        while (more) {
            // give up on a request that is cut short
            if (!socket.recv(frame, zmq::recv_flags::dontwait).has_value()) {
                return;
            }
            frames.push_back(frame.to_string());
            more = frame.more();
        }

        // a ROUTER handler gets the envelope in front: the routing id of the session and the empty delimiter
        std::string routingId;
        if (this->zapPolicy.socketType == ZMQ_ROUTER) {
            // ignore a request without the envelope
            static constexpr std::ptrdiff_t envelopeSize = 2;
            if (frames.size() < static_cast<size_t>(envelopeSize)) {
                return;
            }
            routingId = frames.front();
            frames.erase(frames.begin(), frames.begin() + envelopeSize);
        }

        // keep the request
        const ZapRequest zapRequest = getZapRequest(frames);
        {
            const std::lock_guard<std::mutex> lock(this->mutex);
            this->requests.push_back(zapRequest);
        }

        // build the reply: version, request id, status, status text, user id and metadata
        std::vector<std::string> reply = {this->zapPolicy.version,
                                          this->zapPolicy.requestId.empty()
                                              ? zapRequest.requestId
                                              : this->zapPolicy.requestId,
                                          this->getStatus(zapRequest),
                                          this->zapPolicy.statusText,
                                          this->zapPolicy.userId,
                                          this->zapPolicy.metadata};
        reply.resize(std::min(reply.size(), this->zapPolicy.replyFrameCount));

        // a ROUTER handler writes the envelope itself, with the delimiter of the policy
        if (this->zapPolicy.socketType == ZMQ_ROUTER) {
            reply.insert(reply.begin(), this->zapPolicy.delimiter);
            reply.insert(reply.begin(), routingId);
        }

        // send the frames without waiting, a session that went away loses the reply
        for (size_t index = 0; index < reply.size(); ++index) {
            const zmq::send_flags flags = index + 1 < reply.size()
                                              ? zmq::send_flags::sndmore | zmq::send_flags::dontwait
                                              : zmq::send_flags::dontwait;
            if (!socket.send(zmq::buffer(reply.at(index)), flags).has_value()) {
                return;
            }
        }
    }

    /*
     * Get the fields of a request of ZAP version 1.0 out of its frames.
     */
    [[nodiscard]] static ZapRequest getZapRequest(const std::vector<std::string> &frames)
    {
        // name the frames, the credentials follow the mechanism
        static constexpr size_t versionIndex = 0;
        static constexpr size_t requestIdIndex = 1;
        static constexpr size_t domainIndex = 2;
        static constexpr size_t addressIndex = 3;
        static constexpr size_t routingIdIndex = 4;
        static constexpr size_t mechanismIndex = 5;
        ZapRequest zapRequest;
        zapRequest.frameCount = frames.size();

        // a request without a mechanism has nothing more to read
        if (frames.size() <= mechanismIndex) {
            return zapRequest;
        }

        // take the fields and the credentials
        zapRequest.version = frames.at(versionIndex);
        zapRequest.requestId = frames.at(requestIdIndex);
        zapRequest.domain = frames.at(domainIndex);
        zapRequest.address = frames.at(addressIndex);
        zapRequest.routingId = frames.at(routingIdIndex);
        zapRequest.mechanism = frames.at(mechanismIndex);
        zapRequest.credentials.assign(frames.cbegin()
                                          + static_cast<std::ptrdiff_t>(mechanismIndex + 1),
                                      frames.cend());
        return zapRequest;
    }

    /*
     * Get the status code for a request.
     */
    [[nodiscard]] std::string getStatus(const ZapRequest &zapRequest) const
    {
        // a forced status wins
        if (!this->zapPolicy.forcedStatus.empty()) {
            return this->zapPolicy.forcedStatus;
        }

        // a domain that the handler does not serve is denied
        if (!this->zapPolicy.knownDomain.empty()
            && zapRequest.domain != this->zapPolicy.knownDomain) {
            return "400";
        }

        // CURVE gets in with the allowed key
        if (zapRequest.mechanism == "CURVE") {
            const std::vector<std::string> allowedCredentials = {this->zapPolicy.allowedKey};
            return zapRequest.credentials == allowedCredentials ? "200" : "400";
        }

        // PLAIN gets in with the user name and the password
        if (zapRequest.mechanism == "PLAIN") {
            const std::vector<std::string> allowedCredentials = {this->zapPolicy.plainUsername,
                                                                 this->zapPolicy.plainPassword};
            return zapRequest.credentials == allowedCredentials ? "200" : "400";
        }

        // NULL gets the status of the policy
        return this->zapPolicy.nullStatus;
    }

private:
    zmq::context_t &context;          // context of the test
    ZapPolicy zapPolicy;              // rules of the handler
    std::future<void> handlerThread;  // thread that owns the socket
    std::mutex mutex;                 // lock of the request list
    std::vector<ZapRequest> requests; // requests that the handler saw
    std::atomic<bool> bound;          // the socket is bound
    std::atomic<bool> stopRequested;  // the test asks the thread to end
};

} // namespace

class TestApiZap
{
public:
    /*
     * ZeroMQ ZAP API test fixture.
     */
    TestApiZap()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiZap()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get the position of the first event of one id in a list, the size of the list when there is none.
     */
    [[nodiscard]] static size_t getEventIndex(const std::vector<SocketEvent> &events,
                                              const int eventId)
    {
        // look for the first event with the id
        const std::vector<SocketEvent>::const_iterator found
            = std::find_if(events.cbegin(),
                           events.cend(),
                           [eventId](const SocketEvent &socketEvent) {
                               return socketEvent.id == eventId;
                           });
        return static_cast<size_t>(std::distance(events.cbegin(), found));
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const int socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);

        // never wait for unsent messages on close
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Generate a new pair of keys.
     */
    [[nodiscard]] static bool generateKeyPair(KeyPair &keyPair)
    {
        // let libzmq generate the keys into buffers of 40 characters and the terminating zero
        static constexpr size_t keyLength = 40;
        std::vector<char> publicKey(keyLength + 1);
        std::vector<char> secretKey(keyLength + 1);
        if (zmq_curve_keypair(publicKey.data(), secretKey.data()) != 0) {
            return false;
        }

        // keep the characters
        keyPair.publicKey = std::string(publicKey.data(), keyLength);
        keyPair.secretKey = std::string(secretKey.data(), keyLength);
        return true;
    }

    /*
     * Get the 32 bytes of a key in the Z85 form, which is how the ZAP request carries a CURVE key.
     */
    [[nodiscard]] static std::string getBinaryKey(const std::string &z85Key)
    {
        // convert the key
        static constexpr size_t binaryKeyLength = 32;
        std::vector<uint8_t> binary(binaryKeyLength);
        if (zmq_z85_decode(binary.data(), z85Key.c_str()) == nullptr) {
            return "";
        }
        return std::string(reinterpret_cast<const char *>(binary.data()), binary.size());
    }

    /*
     * Make a socket a CURVE server in a ZAP domain.
     */
    static void configureCurveServer(zmq::socket_t &socket,
                                     const KeyPair &serverKeys,
                                     const std::string &domain)
    {
        // the server needs its secret key and the domain
        socket.set(zmq::sockopt::curve_server, true);
        socket.set(zmq::sockopt::curve_secretkey, serverKeys.secretKey);
        socket.set(zmq::sockopt::zap_domain, domain);
    }

    /*
     * Make a socket a CURVE client of a server.
     */
    static void configureCurveClient(zmq::socket_t &socket,
                                     const KeyPair &clientKeys,
                                     const std::string &serverPublicKey)
    {
        // the client needs its own keys and the public key of the server
        socket.set(zmq::sockopt::curve_serverkey, serverPublicKey);
        socket.set(zmq::sockopt::curve_publickey, clientKeys.publicKey);
        socket.set(zmq::sockopt::curve_secretkey, clientKeys.secretKey);
    }

    /*
     * Get a metadata frame with one property in the ZMTP encoding: name length, name, value length, value.
     * The value must be shorter than 256 bytes.
     */
    [[nodiscard]] static std::string getMetadata(const std::string &name, const std::string &value)
    {
        // the name has a one byte length and the value a four byte length in network byte order
        static constexpr size_t highLengthByteCount = 3;
        std::string metadata;
        metadata.push_back(static_cast<char>(name.size()));
        metadata += name;
        metadata.append(highLengthByteCount, '\0');
        metadata.push_back(static_cast<char>(value.size()));
        metadata += value;

        // expose the bytes
        return metadata;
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
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("zap-monitor");
        if (zmq_socket_monitor(socket.handle(), endpoint.c_str(), ZMQ_EVENT_ALL) != 0) {
            return false;
        }

        // connect the socket that reads the events
        monitorSocket = this->openSocket(ZMQ_PAIR);
        monitorSocket.connect(endpoint);
        return true;
    }

    /*
     * Stop the monitor of a socket while the socket that reads its events is still open.
     * A monitored socket that sends events to a reader that does not read blocks its I/O thread.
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
            events.push_back(socketEvent);
        }
    }

    /*
     * Wait until the monitor shows an event of one id.
     * Get false when it does not show in time.
     */
    [[nodiscard]] static bool waitForEvent(zmq::socket_t &monitorSocket,
                                           std::vector<SocketEvent> &events,
                                           const int eventId)
    {
        // collect events until the id arrived
        return TestSupport::waitFor([&monitorSocket, &events, eventId]() {
            collectEvents(monitorSocket, events);
            return getEventIndex(events, eventId) < events.size();
        });
    }

    /*
     * Get the value of the first event of one id, which the caller waited for before.
     */
    [[nodiscard]] static uint32_t getEventValue(const std::vector<SocketEvent> &events,
                                                const int eventId)
    {
        // a missing event has no value
        const size_t eventIndex = getEventIndex(events, eventId);
        if (eventIndex == events.size()) {
            return 0;
        }

        // expose the value
        return events.at(eventIndex).value;
    }

    /*
     * Wait for one message.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveMessage(zmq::socket_t &socket, zmq::message_t &message)
    {
        // wait for the frame
        return TestSupport::waitFor([&socket, &message]() {
            return socket.recv(message, zmq::recv_flags::dontwait).has_value();
        });
    }

    /*
     * Read a property of a received message, which the security mechanism and the ZAP handler fill.
     * Get false when the message has no such property.
     */
    [[nodiscard]] static bool getProperty(zmq::message_t &message,
                                          const std::string &name,
                                          std::string &value)
    {
        // ask for the property
        const char *text = zmq_msg_gets(message.handle(), name.c_str());
        if (text == nullptr) {
            return false;
        }

        // keep the text
        value = text;
        return true;
    }

    /*
     * Send a single text, a PUSH socket without a finished connection keeps it until the handshake is over.
     */
    [[nodiscard]] static bool sendText(zmq::socket_t &socket, const std::string &text)
    {
        // send the frame
        return socket.send(zmq::buffer(text), zmq::send_flags::none).has_value();
    }

    // delete copy and move operators
    TestApiZap(const TestApiZap &other) = delete;
    TestApiZap &operator=(const TestApiZap &other) = delete;
    TestApiZap(TestApiZap &&other) noexcept = delete;
    TestApiZap &operator=(TestApiZap &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiZap,
                 "The ZAP errors of a failed handshake share the top byte 0x20",
                 "[ApiZap][testZapErrorValues]")
{
    // list the errors that a broken ZAP reply causes
    const std::vector<uint32_t> zapErrors = {ZMQ_PROTOCOL_ERROR_ZAP_UNSPECIFIED,
                                             ZMQ_PROTOCOL_ERROR_ZAP_MALFORMED_REPLY,
                                             ZMQ_PROTOCOL_ERROR_ZAP_BAD_REQUEST_ID,
                                             ZMQ_PROTOCOL_ERROR_ZAP_BAD_VERSION,
                                             ZMQ_PROTOCOL_ERROR_ZAP_INVALID_STATUS_CODE,
                                             ZMQ_PROTOCOL_ERROR_ZAP_INVALID_METADATA};

    // every error names the ZAP layer in the top byte
    static constexpr uint32_t layerShift = 24;
    static constexpr uint32_t zapLayer = 0x20;
    std::for_each(zapErrors.cbegin(), zapErrors.cend(), [](const uint32_t protocolError) {
        CAPTURE(protocolError);
        REQUIRE(protocolError >> layerShift == zapLayer);
    });

    // no two errors share a value
    const std::set<uint32_t> values(zapErrors.cbegin(), zapErrors.cend());
    REQUIRE(values.size() == zapErrors.size());
}

TEST_CASE_METHOD(TestApiZap,
                 "The handler sees seven frames for a CURVE connection and lets a known key in",
                 "[ApiZap][testCurveAllowed]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // start a handler that accepts the key of the client, before the secured socket binds
    KeyPair serverKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(clientKeys));
    ZapPolicy zapPolicy;
    zapPolicy.allowedKey = getBinaryKey(clientKeys.publicKey);
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // bind a CURVE server in the domain global and connect the client
    zmq::socket_t server = openSocket(ZMQ_PULL);
    configureCurveServer(server, serverKeys, "global");
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    configureCurveClient(client, clientKeys, serverKeys.publicKey);
    client.connect(endpoint);

    // the message arrives
    REQUIRE(sendText(client, "hello"));
    zmq::message_t message;
    REQUIRE(receiveMessage(server, message));
    REQUIRE(message.to_string() == "hello");

    // the handler got one request with the seven frames of the ZAP version 1.0, the key is the binary one
    const std::vector<ZapRequest> requests = handler.getRequests();
    REQUIRE(requests.size() == static_cast<size_t>(1));
    const ZapRequest &request = requests.front();
    REQUIRE(request.frameCount == static_cast<size_t>(7));
    REQUIRE(request.version == "1.0");
    REQUIRE_FALSE(request.requestId.empty());
    REQUIRE(request.domain == "global");
    REQUIRE(request.address == "127.0.0.1");
    REQUIRE(request.routingId.empty());
    REQUIRE(request.mechanism == "CURVE");
    REQUIRE(request.credentials == std::vector<std::string>({getBinaryKey(clientKeys.publicKey)}));
}

TEST_CASE_METHOD(TestApiZap,
                 "The properties of a message carry the user id and the socket type",
                 "[ApiZap][testMessageProperties]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // start a handler that accepts the client and names the user
    KeyPair serverKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(clientKeys));
    ZapPolicy zapPolicy;
    zapPolicy.allowedKey = getBinaryKey(clientKeys.publicKey);
    zapPolicy.userId = "operator-7";
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // connect a client to a CURVE server
    zmq::socket_t server = openSocket(ZMQ_PULL);
    configureCurveServer(server, serverKeys, "global");
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    configureCurveClient(client, clientKeys, serverKeys.publicKey);
    client.connect(endpoint);
    REQUIRE(sendText(client, "who am i"));
    zmq::message_t message;
    REQUIRE(receiveMessage(server, message));

    // the user id of the reply is a property of the message
    std::string value;
    REQUIRE(getProperty(message, "User-Id", value));
    REQUIRE(value == "operator-7");

    // so are the socket type of the peer and its address
    REQUIRE(getProperty(message, "Socket-Type", value));
    REQUIRE(value == "PUSH");
    REQUIRE(getProperty(message, "Peer-Address", value));
    REQUIRE(value == "127.0.0.1");

    // an unknown property is missing with the invalid argument error
    REQUIRE_FALSE(getProperty(message, "No-Such-Property", value));
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiZap,
                 "The metadata frame of the reply becomes properties of the message",
                 "[ApiZap][testReplyMetadata]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // start a handler that sends a property of its own
    KeyPair serverKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(clientKeys));
    ZapPolicy zapPolicy;
    zapPolicy.allowedKey = getBinaryKey(clientKeys.publicKey);
    zapPolicy.metadata = getMetadata("X-Role", "admin");
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // connect a client to a CURVE server
    zmq::socket_t server = openSocket(ZMQ_PULL);
    configureCurveServer(server, serverKeys, "global");
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    configureCurveClient(client, clientKeys, serverKeys.publicKey);
    client.connect(endpoint);
    REQUIRE(sendText(client, "with role"));
    zmq::message_t message;
    REQUIRE(receiveMessage(server, message));

    // the property is there
    std::string value;
    REQUIRE(getProperty(message, "X-Role", value));
    REQUIRE(value == "admin");
}

TEST_CASE_METHOD(TestApiZap,
                 "A denied CURVE client fails with an authentication event on both sides",
                 "[ApiZap][testCurveDenied]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // start a handler that accepts the key of nobody
    KeyPair serverKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(clientKeys));
    ZapPolicy zapPolicy;
    zapPolicy.allowedKey = "not a key of a client";
    zapPolicy.statusText = "Denied";
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // bind a CURVE server and connect the client, both with a monitor
    zmq::socket_t server = openSocket(ZMQ_PULL);
    configureCurveServer(server, serverKeys, "global");
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    configureCurveClient(client, clientKeys, serverKeys.publicKey);
    zmq::socket_t clientMonitor;
    REQUIRE(startMonitor(client, clientMonitor));
    client.connect(endpoint);
    REQUIRE(sendText(client, "let me in"));

    // both sides report the failed authentication with the status code of the reply
    std::vector<SocketEvent> serverEvents;
    std::vector<SocketEvent> clientEvents;
    REQUIRE(waitForEvent(serverMonitor, serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(waitForEvent(clientMonitor, clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(getEventValue(serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
            == static_cast<uint32_t>(400));
    REQUIRE(getEventValue(clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
            == static_cast<uint32_t>(400));
    REQUIRE(getEventIndex(serverEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == serverEvents.size());

    // the message is not delivered
    zmq::message_t message;
    REQUIRE_FALSE(server.recv(message, zmq::recv_flags::dontwait).has_value());

    // stop the monitors before their readers close
    REQUIRE(stopMonitor(client));
    REQUIRE(stopMonitor(server));
}

TEST_CASE_METHOD(TestApiZap,
                 "The status codes 300 and 500 fail the handshake with their own code in the event",
                 "[ApiZap][testStatusCodes]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // try the temporary error and the internal error
    const std::vector<std::pair<std::string, uint32_t>> statuses = {{"300", 300}, {"500", 500}};
    std::for_each(statuses.cbegin(),
                  statuses.cend(),
                  [this](const std::pair<std::string, uint32_t> &status) {
                      // start a handler with the status, it binds once the one before freed the endpoint
                      CAPTURE(status.first);
                      KeyPair serverKeys;
                      KeyPair clientKeys;
                      REQUIRE(generateKeyPair(serverKeys));
                      REQUIRE(generateKeyPair(clientKeys));
                      ZapPolicy zapPolicy;
                      zapPolicy.forcedStatus = status.first;
                      ZapHandler handler(*context, zapPolicy);
                      REQUIRE(handler.start());

                      // connect a client to a CURVE server
                      zmq::socket_t server = openSocket(ZMQ_PULL);
                      configureCurveServer(server, serverKeys, "global");
                      zmq::socket_t serverMonitor;
                      REQUIRE(startMonitor(server, serverMonitor));
                      const std::string endpoint = bindWildcard(server);
                      zmq::socket_t client = openSocket(ZMQ_PUSH);
                      configureCurveClient(client, clientKeys, serverKeys.publicKey);
                      client.connect(endpoint);

                      // the server reports the code
                      std::vector<SocketEvent> events;
                      REQUIRE(waitForEvent(serverMonitor, events, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
                      REQUIRE(getEventValue(events, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
                              == status.second);

                      // stop the monitor before its reader closes
                      REQUIRE(stopMonitor(server));
                  });
}

TEST_CASE_METHOD(TestApiZap,
                 "A handler denies a domain that it does not serve",
                 "[ApiZap][testUnknownDomain]")
{
    // start a handler that serves the domain chat only
    ZapPolicy zapPolicy;
    zapPolicy.knownDomain = "chat";
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // a server of the domain lets the client in
    zmq::socket_t chatServer = openSocket(ZMQ_PULL);
    chatServer.set(zmq::sockopt::zap_domain, "chat");
    const std::string chatEndpoint = bindWildcard(chatServer);
    zmq::socket_t chatClient = openSocket(ZMQ_PUSH);
    chatClient.connect(chatEndpoint);
    REQUIRE(sendText(chatClient, "known domain"));
    zmq::message_t message;
    REQUIRE(receiveMessage(chatServer, message));

    // a server of another domain refuses a client with the status 400
    zmq::socket_t otherServer = openSocket(ZMQ_PULL);
    otherServer.set(zmq::sockopt::zap_domain, "billing");
    zmq::socket_t otherMonitor;
    REQUIRE(startMonitor(otherServer, otherMonitor));
    const std::string otherEndpoint = bindWildcard(otherServer);
    zmq::socket_t otherClient = openSocket(ZMQ_PUSH);
    otherClient.connect(otherEndpoint);
    REQUIRE(sendText(otherClient, "unknown domain"));
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvent(otherMonitor, events, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(getEventValue(events, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH) == static_cast<uint32_t>(400));
    REQUIRE_FALSE(otherServer.recv(message, zmq::recv_flags::dontwait).has_value());

    // the handler saw both domains
    const std::vector<ZapRequest> requests = handler.getRequests();
    REQUIRE(requests.size() >= static_cast<size_t>(2));
    REQUIRE(requests.front().domain == "chat");
    REQUIRE(requests.back().domain == "billing");

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(otherServer));
}

TEST_CASE_METHOD(TestApiZap,
                 "A broken ZAP reply fails the handshake with the protocol error of its fault",
                 "[ApiZap][testBrokenReplies]")
{
    // break the version, the request id, the status code, the metadata and the frame count of a reply
    ZapPolicy badVersion;
    badVersion.version = "2.0";
    ZapPolicy badRequestId;
    badRequestId.requestId = "not the id of the request";
    ZapPolicy invalidStatusCode;
    invalidStatusCode.forcedStatus = "600";
    ZapPolicy invalidMetadata;
    static constexpr char tooLongName = 5;
    invalidMetadata.metadata = std::string(1, tooLongName) + "abc";
    ZapPolicy malformedReply;
    malformedReply.replyFrameCount = 5;

    // a handler that writes the envelope itself can send a delimiter that is not empty
    ZapPolicy unspecified;
    unspecified.socketType = ZMQ_ROUTER;
    unspecified.delimiter = "not empty";

    // list the replies with the error that each one causes
    const std::vector<BrokenReply> brokenReplies
        = {{"another ZAP version", badVersion, ZMQ_PROTOCOL_ERROR_ZAP_BAD_VERSION},
           {"another request id", badRequestId, ZMQ_PROTOCOL_ERROR_ZAP_BAD_REQUEST_ID},
           {"a status code that ZAP does not know",
            invalidStatusCode,
            ZMQ_PROTOCOL_ERROR_ZAP_INVALID_STATUS_CODE},
           {"a property name longer than the metadata",
            invalidMetadata,
            ZMQ_PROTOCOL_ERROR_ZAP_INVALID_METADATA},
           {"a reply without the metadata frame",
            malformedReply,
            ZMQ_PROTOCOL_ERROR_ZAP_MALFORMED_REPLY},
           {"a delimiter that is not empty", unspecified, ZMQ_PROTOCOL_ERROR_ZAP_UNSPECIFIED}};

    // a NULL server with a domain asks the handler too, so every reply is tried without CURVE
    std::for_each(brokenReplies.cbegin(),
                  brokenReplies.cend(),
                  [this](const BrokenReply &brokenReply) {
                      // start the handler, it binds once the one before freed the endpoint
                      CAPTURE(brokenReply.description);
                      ZapHandler handler(*context, brokenReply.zapPolicy);
                      REQUIRE(handler.start());

                      // connect a client to a server with a domain
                      zmq::socket_t server = openSocket(ZMQ_PULL);
                      server.set(zmq::sockopt::zap_domain, "chat");
                      zmq::socket_t serverMonitor;
                      REQUIRE(startMonitor(server, serverMonitor));
                      const std::string endpoint = bindWildcard(server);
                      zmq::socket_t client = openSocket(ZMQ_PUSH);
                      client.connect(endpoint);
                      REQUIRE(sendText(client, "never delivered"));

                      // the server reports the fault of the reply and delivers nothing
                      std::vector<SocketEvent> events;
                      REQUIRE(
                          waitForEvent(serverMonitor, events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL));
                      REQUIRE(getEventValue(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL)
                              == brokenReply.protocolError);
                      REQUIRE(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == events.size());
                      zmq::message_t message;
                      REQUIRE_FALSE(server.recv(message, zmq::recv_flags::dontwait).has_value());

                      // stop the monitor before its reader closes
                      REQUIRE(stopMonitor(server));
                  });
}

TEST_CASE_METHOD(TestApiZap,
                 "The handler sees eight frames for PLAIN and checks the password",
                 "[ApiZap][testPlain]")
{
    // start a handler that accepts one user
    ZapPolicy zapPolicy;
    zapPolicy.plainUsername = "admin";
    zapPolicy.plainPassword = "secret";
    zapPolicy.userId = "admin-id";
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // bind a PLAIN server in the domain global
    zmq::socket_t server = openSocket(ZMQ_PULL);
    server.set(zmq::sockopt::plain_server, true);
    server.set(zmq::sockopt::zap_domain, "global");
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);

    // a client with the right password gets in and the message carries the user id of the reply
    zmq::socket_t goodClient = openSocket(ZMQ_PUSH);
    goodClient.set(zmq::sockopt::plain_username, "admin");
    goodClient.set(zmq::sockopt::plain_password, "secret");
    goodClient.connect(endpoint);
    REQUIRE(sendText(goodClient, "plain hello"));
    zmq::message_t message;
    REQUIRE(receiveMessage(server, message));
    REQUIRE(message.to_string() == "plain hello");
    std::string value;
    REQUIRE(getProperty(message, "User-Id", value));
    REQUIRE(value == "admin-id");

    // the request had the user name and the password in the last two of its eight frames
    const std::vector<ZapRequest> requests = handler.getRequests();
    REQUIRE(requests.size() == static_cast<size_t>(1));
    REQUIRE(requests.front().frameCount == static_cast<size_t>(8));
    REQUIRE(requests.front().mechanism == "PLAIN");
    REQUIRE(requests.front().credentials == std::vector<std::string>({"admin", "secret"}));

    // a client with a wrong password is refused with the status 400, which both sides report
    zmq::socket_t badClient = openSocket(ZMQ_PUSH);
    badClient.set(zmq::sockopt::plain_username, "admin");
    badClient.set(zmq::sockopt::plain_password, "wrong");
    zmq::socket_t badClientMonitor;
    REQUIRE(startMonitor(badClient, badClientMonitor));
    badClient.connect(endpoint);
    std::vector<SocketEvent> serverEvents;
    std::vector<SocketEvent> clientEvents;
    REQUIRE(waitForEvent(serverMonitor, serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(waitForEvent(badClientMonitor, clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(getEventValue(serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
            == static_cast<uint32_t>(400));
    REQUIRE(getEventValue(clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
            == static_cast<uint32_t>(400));

    // stop the monitors before their readers close
    REQUIRE(stopMonitor(badClient));
    REQUIRE(stopMonitor(server));
}

TEST_CASE_METHOD(TestApiZap,
                 "A NULL connection is checked when the server has a domain and not without one",
                 "[ApiZap][testNullMechanism]")
{
    // start a handler that lets the NULL mechanism in
    ZapPolicy zapPolicy;
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // a server without a domain does not ask the handler
    zmq::socket_t openServer = openSocket(ZMQ_PULL);
    const std::string openEndpoint = bindWildcard(openServer);
    zmq::socket_t openClient = openSocket(ZMQ_PUSH);
    openClient.connect(openEndpoint);
    REQUIRE(sendText(openClient, "no domain"));
    zmq::message_t message;
    REQUIRE(receiveMessage(openServer, message));
    REQUIRE(handler.getRequests().empty());

    // a server with a domain asks with six frames, the last one is the mechanism
    zmq::socket_t domainServer = openSocket(ZMQ_PULL);
    domainServer.set(zmq::sockopt::zap_domain, "chat");
    const std::string domainEndpoint = bindWildcard(domainServer);
    zmq::socket_t domainClient = openSocket(ZMQ_PUSH);
    domainClient.connect(domainEndpoint);
    REQUIRE(sendText(domainClient, "with domain"));
    REQUIRE(receiveMessage(domainServer, message));
    const std::vector<ZapRequest> requests = handler.getRequests();
    REQUIRE(requests.size() == static_cast<size_t>(1));
    REQUIRE(requests.front().frameCount == static_cast<size_t>(6));
    REQUIRE(requests.front().domain == "chat");
    REQUIRE(requests.front().mechanism == "NULL");
    REQUIRE(requests.front().credentials.empty());
}

TEST_CASE_METHOD(TestApiZap, "A handler can deny a NULL connection", "[ApiZap][testNullDenied]")
{
    // start a handler that denies the NULL mechanism
    ZapPolicy zapPolicy;
    zapPolicy.nullStatus = "400";
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // connect a client to a server with a domain, both with a monitor
    zmq::socket_t server = openSocket(ZMQ_PULL);
    server.set(zmq::sockopt::zap_domain, "chat");
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    zmq::socket_t clientMonitor;
    REQUIRE(startMonitor(client, clientMonitor));
    client.connect(endpoint);
    REQUIRE(sendText(client, "denied"));

    // the server reports the failed authentication and the client learns the status from the error command
    std::vector<SocketEvent> serverEvents;
    std::vector<SocketEvent> clientEvents;
    REQUIRE(waitForEvent(serverMonitor, serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(waitForEvent(clientMonitor, clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(getEventValue(serverEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
            == static_cast<uint32_t>(400));
    REQUIRE(getEventValue(clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH)
            == static_cast<uint32_t>(400));

    // nothing is delivered
    zmq::message_t message;
    REQUIRE_FALSE(server.recv(message, zmq::recv_flags::dontwait).has_value());

    // stop the monitors before their readers close
    REQUIRE(stopMonitor(client));
    REQUIRE(stopMonitor(server));
}

TEST_CASE_METHOD(
    TestApiZap,
    "Without a handler a server with a domain lets every client in and sets no user id",
    "[ApiZap][testNoHandler]")
{
    // NOTE: libzmq 4.3.5 accepts the connection when nobody listens on the ZAP endpoint
    zmq::socket_t server = openSocket(ZMQ_PULL);
    server.set(zmq::sockopt::zap_domain, "global");
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    client.connect(endpoint);
    REQUIRE(sendText(client, "open door"));
    zmq::message_t message;
    REQUIRE(receiveMessage(server, message));
    REQUIRE(message.to_string() == "open door");

    // no handler gave a user id
    std::string value;
    REQUIRE_FALSE(getProperty(message, "User-Id", value));
}

TEST_CASE_METHOD(TestApiZap,
                 "A second socket cannot bind the ZAP endpoint while a handler holds it",
                 "[ApiZap][testEndpointInUse]")
{
    // start a handler
    ZapPolicy zapPolicy;
    ZapHandler handler(*context, zapPolicy);
    REQUIRE(handler.start());

    // a second REP socket cannot take the endpoint
    const std::string zapEndpoint = "inproc://zeromq.zap.01";
    zmq::socket_t second = openSocket(ZMQ_REP);
    REQUIRE(zmq_bind(second.handle(), zapEndpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);
}
