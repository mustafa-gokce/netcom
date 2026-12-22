#include <cerrno>
#include <cstddef>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

class TestDraftOptions
{
public:
    /*
     * Draft socket options of the TCP path test fixture.
     */
    TestDraftOptions()
        : context(Settings::IO_THREAD_COUNT)
        , socket(context, zmq::socket_type::push)
    {
        // close without waiting for queued messages
        socket.set(zmq::sockopt::linger, 0);
    }
    ~TestDraftOptions() = default;

    // delete copy and move operators
    TestDraftOptions(const TestDraftOptions &other) = delete;
    TestDraftOptions &operator=(const TestDraftOptions &other) = delete;
    TestDraftOptions(TestDraftOptions &&other) noexcept = delete;
    TestDraftOptions &operator=(TestDraftOptions &&other) noexcept = delete;

    zmq::context_t context; // context of the socket
    zmq::socket_t socket;   // socket whose options are set
};

TEST_CASE_METHOD(TestDraftOptions,
                 "Priority is set and read back, a negative one fails with EINVAL",
                 "[DraftOptions][testPriority]")
{
    // the default is 0, the C API and cppzmq name the same option
    int priority = -1;
    size_t prioritySize = sizeof(priority);
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_PRIORITY, &priority, &prioritySize) == 0);
    REQUIRE(priority == Settings::SOCKET_PRIORITY);
    socket.set(zmq::sockopt::priority, Settings::MAXIMUM_UNPRIVILEGED_PRIORITY);
    REQUIRE(socket.get(zmq::sockopt::priority) == Settings::MAXIMUM_UNPRIVILEGED_PRIORITY);

    // libzmq takes any value from 0 and checks nothing else, the kernel decides on the first connection
    const int negativePriority = -1;
    REQUIRE(
        zmq_setsockopt(socket.handle(), ZMQ_PRIORITY, &negativePriority, sizeof(negativePriority))
        == -1);
    REQUIRE(zmq_errno() == EINVAL);
    const int privilegedPriority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY + 1;
    REQUIRE(zmq_setsockopt(socket.handle(),
                           ZMQ_PRIORITY,
                           &privilegedPriority,
                           sizeof(privilegedPriority))
            == 0);
}

TEST_CASE_METHOD(
    TestDraftOptions,
    "Socket of netcom applies a priority up to 6 and refuses 7 before libzmq aborts on it",
    "[DraftOptions][testSocketPriority]")
{
    // a priority of 6 reaches libzmq and a connection carries it
    Context::Context netcomContext;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.priority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY;
    Socket::Socket server(netcomContext, Definitions::SocketType::PULL, "server");
    Socket::Socket client(netcomContext, Definitions::SocketType::PUSH, "client");
    REQUIRE(server.open(SocketOptions::SocketOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(client.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    int priority = 0;
    size_t prioritySize = sizeof(priority);
    REQUIRE(zmq_getsockopt(client.getHandle(), ZMQ_PRIORITY, &priority, &prioritySize) == 0);
    REQUIRE(priority == Settings::MAXIMUM_UNPRIVILEGED_PRIORITY);
    REQUIRE(server.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(client.connect(server.getLastEndpoint()) == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(std::string("marked"));
    REQUIRE(client.send(frames, false) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&server, &frames]() {
        return server.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(0).to_string() == "marked");
    client.close();
    server.close();

    // 7 needs CAP_NET_ADMIN, so netcom refuses it on open instead of letting the I/O thread abort
    socketOptions.priority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY + 1;
    Socket::Socket refusedClient(netcomContext, Definitions::SocketType::PUSH, "refused");
    REQUIRE(refusedClient.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
}

TEST_CASE_METHOD(
    TestDraftOptions,
    "Client with a SOCKS5 login offers only the method 02 and sends the login of RFC 1929",
    "[DraftOptions][testSocksLogin]")
{
    // the user name and the password are read back, the C API and cppzmq name the same options
    socket.set(zmq::sockopt::socks_username, "alice");
    socket.set(zmq::sockopt::socks_password, "secret");
    REQUIRE(socket.get(zmq::sockopt::socks_username) == "alice");
    std::vector<char> text(Settings::MaximumStringSize);
    size_t textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_SOCKS_USERNAME, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == "alice");
    textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_SOCKS_PASSWORD, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == "secret");

    // a STREAM plays the proxy and reads the raw bytes of the client
    zmq::socket_t proxy(context, zmq::socket_type::stream);
    proxy.set(zmq::sockopt::linger, 0);
    proxy.bind(TestSupport::getWildcardEndpoint());
    const std::string proxyAddress = proxy.get(zmq::sockopt::last_endpoint)
                                         .substr(std::string("tcp://").size());
    Context::Context netcomContext;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.socksProxy = proxyAddress;
    socketOptions.socksUserName = "alice";
    socketOptions.socksPassword = "secret";
    Socket::Socket client(netcomContext, Definitions::SocketType::REQ, "login");
    REQUIRE(client.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(client.connect("tcp://127.0.0.1:5553") == Definitions::SocketStatusType::CONNECTED);

    // the greeting offers only the method 02, the login carries the sizes before the texts
    std::string routingId;
    std::string bytes;
    REQUIRE(TestSupport::waitFor([&proxy, &routingId, &bytes]() {
        zmq::message_t identity;
        zmq::message_t data;
        while (proxy.recv(identity, zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(proxy.recv(data).has_value());
            routingId = identity.to_string();
            bytes += data.to_string();
        }
        return bytes.size() >= static_cast<size_t>(3);
    }));
    REQUIRE(bytes == std::string("\x05\x01\x02", 3));
    REQUIRE(proxy.send(zmq::buffer(routingId), zmq::send_flags::sndmore).has_value());
    REQUIRE(proxy.send(zmq::buffer(std::string("\x05\x02", 2))).has_value());
    bytes.clear();
    REQUIRE(TestSupport::waitFor([&proxy, &bytes]() {
        zmq::message_t identity;
        zmq::message_t data;
        while (proxy.recv(identity, zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(proxy.recv(data).has_value());
            bytes += data.to_string();
        }
        return bytes.size() >= static_cast<size_t>(14);
    }));
    const std::string login = std::string("\x01\x05", 2) + "alice" + std::string("\x06", 1)
                              + "secret";
    REQUIRE(bytes == login);
}
