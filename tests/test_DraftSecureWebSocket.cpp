#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <sstream>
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

namespace {

/*
 * Get the text of a certificate or a key that tools/make_test_certs.sh wrote into the build directory.
 */
[[nodiscard]] std::string getCertificateText(const std::string &fileName)
{
    // the TLS test build writes the files at configure time
    std::ifstream file(std::string(NETCOM_TEST_CERT_DIRECTORY) + "/" + fileName);
    REQUIRE(file.is_open());
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

/*
 * Set a text option of the WSS draft names through the handle, cppzmq has no wrapper for them.
 */
void setTextOption(zmq::socket_t &socket, const int option, const std::string &text)
{
    REQUIRE(zmq_setsockopt(socket.handle(), option, text.data(), text.size()) == 0);
}

/*
 * Bind a REP with the key and the certificate of the server on the wildcard port of an address and get the port.
 */
[[nodiscard]] uint16_t bindServer(
    zmq::socket_t &server, const std::string_view address = netcom::Settings::LOOPBACK_ADDRESS)
{
    // the listener reads both PEM texts on bind
    setTextOption(server, ZMQ_WSS_KEY_PEM, getCertificateText("server.key"));
    setTextOption(server, ZMQ_WSS_CERT_PEM, getCertificateText("server.pem"));
    server.set(zmq::sockopt::linger, 0);
    server.bind(std::string(netcom::Definitions::WSS_ENDPOINT_PREFIX) + std::string(address) + ":"
                + std::string(netcom::Definitions::WILDCARD_PORT)
                + std::string(netcom::Settings::WEBSOCKET_PATH));

    // the port stands between the last colon and the path
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    REQUIRE(netcom::Endpoint::isWebSocketEndpoint(endpoint));
    const size_t portIndex = endpoint.rfind(':') + 1;
    const size_t pathIndex = endpoint.find(netcom::Definitions::PATH_SEPARATOR, portIndex);
    return static_cast<uint16_t>(std::stoul(endpoint.substr(portIndex, pathIndex - portIndex)));
}

/*
 * Get true when a request of the client reaches the server and its reply comes back.
 */
[[nodiscard]] bool isRoundTripDone(zmq::socket_t &client, zmq::socket_t &server)
{
    // a failed TLS handshake leaves the request queued, the server never sees it
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(1000);
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    REQUIRE(client.send(zmq::str_buffer("ping")).has_value());
    zmq::message_t message;
    if (!server.recv(message).has_value()) {
        return false;
    }
    REQUIRE(std::string(message.gets(netcom::Definitions::PEER_ADDRESS_PROPERTY.data()))
            == netcom::Settings::LOOPBACK_ADDRESS);
    REQUIRE(server.send(zmq::str_buffer("pong")).has_value());
    return client.recv(message).has_value() && message.to_string() == "pong";
}

} // namespace

class TestDraftSecureWebSocket
{
public:
    /*
     * Secure WebSocket transport test fixture.
     */
    TestDraftSecureWebSocket()
        : context(netcom::Settings::IO_THREAD_COUNT)
        , server(context, zmq::socket_type::rep)
        , client(context, zmq::socket_type::req)
        , monitorSocket(context, zmq::socket_type::pair)
    {}
    ~TestDraftSecureWebSocket() = default;

    // delete copy and move operators
    TestDraftSecureWebSocket(const TestDraftSecureWebSocket &other) = delete;
    TestDraftSecureWebSocket &operator=(const TestDraftSecureWebSocket &other) = delete;
    TestDraftSecureWebSocket(TestDraftSecureWebSocket &&other) noexcept = delete;
    TestDraftSecureWebSocket &operator=(TestDraftSecureWebSocket &&other) noexcept = delete;

    /*
     * Connect the client to the server by a host name, by default one of the certificate, and monitor the client.
     */
    void connectClient(const uint16_t port, const std::string_view hostName = "localhost")
    {
        // the client monitor shows a failed TLS handshake
        const std::string monitorEndpoint = netcom::TestSupport::getUniqueInprocEndpoint(
            "wss.monitor");
        REQUIRE(zmq_socket_monitor(client.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ALL) == 0);
        monitorSocket.set(zmq::sockopt::linger, 0);
        monitorSocket.connect(monitorEndpoint);
        client.set(zmq::sockopt::linger, 0);
        client.connect(
            netcom::Endpoint::getSecureWebSocketEndpoint(hostName,
                                                         port,
                                                         netcom::Settings::WEBSOCKET_PATH));
    }

    zmq::context_t context;      // context of the sockets
    zmq::socket_t server;        // server with the key and the certificate
    zmq::socket_t client;        // client with its trust choices
    zmq::socket_t monitorSocket; // PAIR of the client monitor
};

TEST_CASE_METHOD(TestDraftSecureWebSocket,
                 "Linked libzmq has the secure WebSocket transport when GnuTLS is found",
                 "[DraftSecureWebSocket][testCapability]")
{
    // check the transport of the build, libzmq builds it only with GnuTLS
    REQUIRE(zmq_has("WSS") == NETCOM_TEST_EXPECTED_WSS);
    REQUIRE(zmq_has("wss") == 0);
}

TEST_CASE_METHOD(TestDraftSecureWebSocket,
                 "Client that trusts the authority and names the host gets its reply over wss",
                 "[DraftSecureWebSocket][testRoundTrip]")
{
    // a build without GnuTLS has no wss
    if (NETCOM_TEST_EXPECTED_WSS == 0) {
        SKIP("libzmq found no GnuTLS, the build has no wss");
    }

    // the client trusts the authority of the server certificate and checks the name localhost
    const uint16_t port = bindServer(server);
    setTextOption(client, ZMQ_WSS_TRUST_PEM, getCertificateText("ca.pem"));
    setTextOption(client, ZMQ_WSS_HOSTNAME, "localhost");
    connectClient(port);
    REQUIRE(isRoundTripDone(client, server));
}

TEST_CASE_METHOD(TestDraftSecureWebSocket,
                 "Client that trusts another authority fails the TLS handshake and tries again",
                 "[DraftSecureWebSocket][testUntrusted]")
{
    // a build without GnuTLS has no wss
    if (NETCOM_TEST_EXPECTED_WSS == 0) {
        SKIP("libzmq found no GnuTLS, the build has no wss");
    }

    // the certificate of the server comes from an authority that the client does not trust
    const uint16_t port = bindServer(server);
    setTextOption(client, ZMQ_WSS_TRUST_PEM, getCertificateText("other-ca.pem"));
    setTextOption(client, ZMQ_WSS_HOSTNAME, "localhost");
    connectClient(port);
    REQUIRE_FALSE(isRoundTripDone(client, server));

    // the client reports a handshake failure without detail and connects again after it
    REQUIRE(netcom::TestSupport::waitForEvent(
        monitorSocket, netcom::Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL));
    REQUIRE(
        netcom::TestSupport::waitForEvent(monitorSocket,
                                          netcom::Definitions::SocketEventType::CONNECT_RETRIED));
    REQUIRE(zmq_socket_monitor(client.handle(), nullptr, 0) == 0);
}

TEST_CASE_METHOD(TestDraftSecureWebSocket,
                 "Client that names a host the certificate does not name fails the TLS handshake",
                 "[DraftSecureWebSocket][testWrongHostName]")
{
    // a build without GnuTLS has no wss
    if (NETCOM_TEST_EXPECTED_WSS == 0) {
        SKIP("libzmq found no GnuTLS, the build has no wss");
    }

    // the certificate names localhost and 127.0.0.1, the client asks for another host
    const uint16_t port = bindServer(server);
    setTextOption(client, ZMQ_WSS_TRUST_PEM, getCertificateText("ca.pem"));
    setTextOption(client, ZMQ_WSS_HOSTNAME, "example.org");
    connectClient(port);
    REQUIRE_FALSE(isRoundTripDone(client, server));
    REQUIRE(netcom::TestSupport::waitForEvent(
        monitorSocket, netcom::Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL));
    REQUIRE(zmq_socket_monitor(client.handle(), nullptr, 0) == 0);
}

TEST_CASE_METHOD(TestDraftSecureWebSocket,
                 "Client without a host name checks the chain of the certificate but not its name",
                 "[DraftSecureWebSocket][testNoHostName]")
{
    // a build without GnuTLS has no wss
    if (NETCOM_TEST_EXPECTED_WSS == 0) {
        SKIP("libzmq found no GnuTLS, the build has no wss");
    }

    // the certificate does not name the address 127.0.0.2, a client that asks for it fails
    static constexpr std::string_view otherAddress = "127.0.0.2";
    const uint16_t port = bindServer(server, otherAddress);
    setTextOption(client, ZMQ_WSS_TRUST_PEM, getCertificateText("ca.pem"));
    setTextOption(client, ZMQ_WSS_HOSTNAME, std::string(otherAddress));
    connectClient(port, otherAddress);
    REQUIRE_FALSE(isRoundTripDone(client, server));

    // without ZMQ_WSS_HOSTNAME libzmq hands no name to GnuTLS, so any name of a trusted certificate passes
    zmq::socket_t namelessClient(context, zmq::socket_type::req);
    namelessClient.set(zmq::sockopt::linger, 0);
    setTextOption(namelessClient, ZMQ_WSS_TRUST_PEM, getCertificateText("ca.pem"));
    namelessClient.connect(
        netcom::Endpoint::getSecureWebSocketEndpoint(otherAddress,
                                                     port,
                                                     netcom::Settings::WEBSOCKET_PATH));
    REQUIRE(isRoundTripDone(namelessClient, server));
}

TEST_CASE_METHOD(
    TestDraftSecureWebSocket,
    "Trust of the system does not hold the throw-away authority, the WSS options are write-only",
    "[DraftSecureWebSocket][testTrustSystem]")
{
    // a build without GnuTLS has no wss
    if (NETCOM_TEST_EXPECTED_WSS == 0) {
        SKIP("libzmq found no GnuTLS, the build has no wss");
    }

    // the trust option takes 0 or 1 only
    int trustSystem = 2;
    REQUIRE(zmq_setsockopt(client.handle(), ZMQ_WSS_TRUST_SYSTEM, &trustSystem, sizeof(trustSystem))
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    trustSystem = 1;
    REQUIRE(zmq_setsockopt(client.handle(), ZMQ_WSS_TRUST_SYSTEM, &trustSystem, sizeof(trustSystem))
            == 0);

    // none of the five options can be read back
    static constexpr size_t optionTextSize = 256;
    const std::vector<int> options = {ZMQ_WSS_KEY_PEM,
                                      ZMQ_WSS_CERT_PEM,
                                      ZMQ_WSS_TRUST_PEM,
                                      ZMQ_WSS_HOSTNAME,
                                      ZMQ_WSS_TRUST_SYSTEM};
    REQUIRE(std::all_of(options.begin(), options.end(), [this](const int option) {
        std::vector<char> optionText(optionTextSize);
        size_t optionTextLength = optionText.size();
        return zmq_getsockopt(client.handle(), option, optionText.data(), &optionTextLength) == -1
               && zmq_errno() == EINVAL;
    }));

    // the authorities of the system do not know the throw-away one
    const uint16_t port = bindServer(server);
    setTextOption(client, ZMQ_WSS_HOSTNAME, "localhost");
    connectClient(port);
    REQUIRE_FALSE(isRoundTripDone(client, server));
    REQUIRE(netcom::TestSupport::waitForEvent(
        monitorSocket, netcom::Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL));
    REQUIRE(zmq_socket_monitor(client.handle(), nullptr, 0) == 0);
}
