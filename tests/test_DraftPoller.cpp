#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../apps/common/include/ListeningSocket.h"
#include "../apps/common/include/PendingSignal.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestDraftPoller
{
public:
    /*
     * Draft poller test fixture: a CLIENT and a SERVER on TCP and a listening TCP socket as a raw descriptor.
     */
    TestDraftPoller()
        : context()
        , server(context, zmq::socket_type::server)
        , client(context, zmq::socket_type::client)
    {
        // connect the pair
        server.set(zmq::sockopt::linger, 0);
        client.set(zmq::sockopt::linger, 0);
        server.bind(TestSupport::getWildcardEndpoint());
        client.connect(server.get(zmq::sockopt::last_endpoint));
    }
    ~TestDraftPoller() = default;

    /*
     * Send a text from the client to the server.
     */
    void sendToServer(const std::string &text)
    {
        // a CLIENT sends one frame
        REQUIRE(client.send(zmq::buffer(text), zmq::send_flags::none).has_value());
    }

    /*
     * Wait on the descriptor of a poller with zmq_poll as an outer event loop would, get the count of ready items.
     */
    [[nodiscard]] static int waitOnDescriptor(const zmq_fd_t descriptor, const int timeout)
    {
        // a raw descriptor is an item without a socket
        zmq_pollitem_t item = {nullptr, descriptor, ZMQ_POLLIN, 0};
        return zmq_poll(&item, 1, timeout);
    }

    /*
     * Open a DEALER that connects to the listening socket, so its descriptor becomes readable.
     */
    [[nodiscard]] zmq::socket_t connectTo(const ListeningSocket::ListeningSocket &listeningSocket)
    {
        // the kernel accepts the connection into the backlog
        zmq::socket_t dealer(context, zmq::socket_type::dealer);
        dealer.set(zmq::sockopt::linger, 0);
        dealer.connect("tcp://127.0.0.1:" + std::to_string(listeningSocket.getPort()));
        return dealer;
    }

    // delete copy and move operators
    TestDraftPoller(const TestDraftPoller &other) = delete;
    TestDraftPoller &operator=(const TestDraftPoller &other) = delete;
    TestDraftPoller(TestDraftPoller &&other) noexcept = delete;
    TestDraftPoller &operator=(TestDraftPoller &&other) noexcept = delete;

protected:
    static constexpr int WaitTimeout = 2000;   // milliseconds of a wait that expects an event
    static constexpr int SilenceTimeout = 100; // milliseconds of a wait that expects none
    static constexpr int Backlog = 4;          // backlog of the listening socket

    zmq::context_t context; // context of the sockets
    zmq::socket_t server;   // thread-safe SERVER that the pollers watch
    zmq::socket_t client;   // thread-safe CLIENT that sends to the server
};

TEST_CASE_METHOD(TestDraftPoller,
                 "Poller of the C API adds, modifies, waits for and removes sockets",
                 "[DraftPoller][testPollerCalls]")
{
    // a new poller is empty, a wait on it gives up at once
    void *poller = zmq_poller_new();
    REQUIRE_FALSE(poller == nullptr);
    REQUIRE(zmq_poller_size(poller) == 0);
    zmq_poller_event_t event = {};
    REQUIRE(zmq_poller_wait(poller, &event, 0) == -1);
    REQUIRE(zmq_errno() == EAGAIN);

    // the server with its user data, a second add of it is refused
    int userData = 7;
    REQUIRE(zmq_poller_add(poller, server.handle(), &userData, ZMQ_POLLIN) == 0);
    REQUIRE(zmq_poller_add(poller, server.handle(), nullptr, ZMQ_POLLIN) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_poller_size(poller) == 1);

    // a message wakes the wait with the socket and its user data
    sendToServer("job");
    REQUIRE(zmq_poller_wait(poller, &event, WaitTimeout) == 0);
    REQUIRE(event.socket == server.handle());
    REQUIRE(event.user_data == &userData);
    REQUIRE(event.events == ZMQ_POLLIN);

    // the client can always send, wait_all fills one event per ready socket
    REQUIRE(zmq_poller_add(poller, client.handle(), nullptr, ZMQ_POLLOUT) == 0);
    std::vector<zmq_poller_event_t> events(2);
    REQUIRE(zmq_poller_wait_all(poller, events.data(), 2, WaitTimeout) == 2);

    // without POLLIN the server is no longer ready, a removed socket is unknown
    REQUIRE(zmq_poller_modify(poller, server.handle(), 0) == 0);
    REQUIRE(zmq_poller_wait_all(poller, events.data(), 2, WaitTimeout) == 1);
    REQUIRE(events.at(0).socket == client.handle());
    REQUIRE(zmq_poller_remove(poller, client.handle()) == 0);
    REQUIRE(zmq_poller_remove(poller, client.handle()) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_poller_wait(poller, &event, SilenceTimeout) == -1);
    REQUIRE(zmq_errno() == EAGAIN);

    // destroy sets the pointer to null
    REQUIRE(zmq_poller_destroy(&poller) == 0);
    REQUIRE(poller == nullptr);
}

TEST_CASE_METHOD(TestDraftPoller,
                 "Poller of the C API watches a raw descriptor beside the sockets",
                 "[DraftPoller][testRawDescriptors]")
{
    // a listening TCP socket is readable when a connection waits in its backlog
    ListeningSocket::ListeningSocket listeningSocket;
    REQUIRE(listeningSocket.open(Settings::LOOPBACK_ADDRESS, 0, Backlog));
    const zmq_fd_t descriptor = static_cast<zmq_fd_t>(listeningSocket.getDescriptor());
    void *poller = zmq_poller_new();
    int userData = 3;
    REQUIRE(zmq_poller_add_fd(poller, descriptor, &userData, ZMQ_POLLIN) == 0);
    REQUIRE(zmq_poller_add_fd(poller, descriptor, nullptr, ZMQ_POLLIN) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    zmq_poller_event_t event = {};
    REQUIRE(zmq_poller_wait(poller, &event, SilenceTimeout) == -1);
    REQUIRE(zmq_errno() == EAGAIN);

    // a connection makes it ready, the event names the descriptor and no socket
    zmq::socket_t dealer = connectTo(listeningSocket);
    REQUIRE(zmq_poller_wait(poller, &event, WaitTimeout) == 0);
    REQUIRE(event.socket == nullptr);
    REQUIRE(event.fd == descriptor);
    REQUIRE(event.user_data == &userData);

    // modify and remove work on the descriptor as on a socket
    REQUIRE(zmq_poller_modify_fd(poller, descriptor, 0) == 0);
    REQUIRE(zmq_poller_wait(poller, &event, SilenceTimeout) == -1);
    REQUIRE(zmq_poller_remove_fd(poller, descriptor) == 0);
    REQUIRE(zmq_poller_remove_fd(poller, descriptor) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_poller_destroy(&poller) == 0);
}

TEST_CASE_METHOD(TestDraftPoller,
                 "Descriptor of a poller is a wake-up hint that a drain with a zero wait completes",
                 "[DraftPoller][testPollerDescriptor]")
{
    // a poller of classic sockets only has no descriptor
    void *poller = zmq_poller_new();
    zmq::socket_t dealer(context, zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::linger, 0);
    REQUIRE(zmq_poller_add(poller, dealer.handle(), nullptr, ZMQ_POLLIN) == 0);
    zmq_fd_t descriptor = 0;
    REQUIRE(zmq_poller_fd(poller, &descriptor) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_poller_remove(poller, dealer.handle()) == 0);

    // a thread-safe socket gives the poller a descriptor
    REQUIRE(zmq_poller_add(poller, server.handle(), nullptr, ZMQ_POLLIN) == 0);
    REQUIRE(zmq_poller_fd(poller, &descriptor) == 0);

    // the first message of a new pipe signals nothing on the descriptor, a wait of the poller finds it
    sendToServer("first");
    const int firstReady = waitOnDescriptor(descriptor, SilenceTimeout);
    zmq_poller_event_t event = {};
    REQUIRE(zmq_poller_wait(poller, &event, 0) == 0);
    zmq::message_t message;
    REQUIRE(server.recv(message).has_value());

    // after a drain with a zero wait the next message wakes the outer wait
    REQUIRE(zmq_poller_wait(poller, &event, 0) == -1);
    REQUIRE(zmq_errno() == EAGAIN);
    sendToServer("second");
    REQUIRE(waitOnDescriptor(descriptor, WaitTimeout) == 1);
    REQUIRE(zmq_poller_wait(poller, &event, 0) == 0);
    REQUIRE(server.recv(message).has_value());
    REQUIRE(message.to_string() == "second");
    REQUIRE(zmq_poller_destroy(&poller) == 0);

    // the first wake-up is a hint only: 0 with libzmq 4.3.5 on Linux, a loop never relies on it
    REQUIRE((firstReady == 0 || firstReady == 1));
}

TEST_CASE_METHOD(TestDraftPoller,
                 "Signal poll ends with EINTR when its mask unblocks a pending signal",
                 "[DraftPoller][testSignalPoll]")
{
    // a classic socket without a message
    zmq::socket_t dealer(context, zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::linger, 0);
    zmq_pollitem_t item = {dealer.handle(), 0, ZMQ_POLLIN, 0};

    // a Windows build has no signal mask, zmq_ppoll refuses there
    PendingSignal::PendingSignal pendingSignal;
    if (!pendingSignal.open()) {
        REQUIRE(pendingSignal.wait(&item, 1, SilenceTimeout) == -1);
        REQUIRE(zmq_errno() == ENOTSUP);
        SKIP("this platform has no zmq_ppoll");
    }

    // without a mask the signal stays blocked and the wait times out
    REQUIRE(zmq_ppoll(&item, 1, SilenceTimeout, nullptr) == 0);
    REQUIRE_FALSE(pendingSignal.getDelivered());

    // the empty mask unblocks it during the wait: the handler runs and the wait ends
    REQUIRE(pendingSignal.wait(&item, 1, WaitTimeout) == -1);
    REQUIRE(zmq_errno() == EINTR);
    REQUIRE(pendingSignal.getDelivered());
    pendingSignal.close();
}

TEST_CASE_METHOD(TestDraftPoller,
                 "Poller of cppzmq modifies sockets and descriptors with its event flags",
                 "[DraftPoller][testCppzmqPoller]")
{
    // the flags combine with their operators
    const zmq::event_flags both = zmq::event_flags::pollin | zmq::event_flags::pollout;
    REQUIRE((both & zmq::event_flags::pollin) == zmq::event_flags::pollin);
    REQUIRE((both ^ zmq::event_flags::pollin) == zmq::event_flags::pollout);
    REQUIRE((~zmq::event_flags::none & zmq::event_flags::pollerr) == zmq::event_flags::pollerr);
    REQUIRE(static_cast<int>(zmq::event_flags::pollpri) == ZMQ_POLLPRI);

    // the poller watches the server and the listening socket
    ListeningSocket::ListeningSocket listeningSocket;
    REQUIRE(listeningSocket.open(Settings::LOOPBACK_ADDRESS, 0, Backlog));
    const zmq::fd_t descriptor = static_cast<zmq::fd_t>(listeningSocket.getDescriptor());
    zmq::poller_t<> poller;
    poller.add(server, zmq::event_flags::none);
    poller.add(descriptor, zmq::event_flags::pollin);
    REQUIRE(poller.size() == static_cast<size_t>(2));

    // a message to a server without flags wakes nothing, modify turns POLLIN on
    sendToServer("job");
    std::vector<zmq::poller_event<>> events(2);
    REQUIRE(poller.wait_all(events, std::chrono::milliseconds(SilenceTimeout))
            == static_cast<size_t>(0));
    poller.modify(server, zmq::event_flags::pollin);
    REQUIRE(poller.wait_all(events, std::chrono::milliseconds(WaitTimeout))
            == static_cast<size_t>(1));
    REQUIRE(events.at(0).socket == server);

    // the descriptor wakes after a connection until its flags are taken away
    zmq::socket_t dealer = connectTo(listeningSocket);
    poller.modify(server, zmq::event_flags::none);
    REQUIRE(poller.wait_all(events, std::chrono::milliseconds(WaitTimeout))
            == static_cast<size_t>(1));
    REQUIRE(events.at(0).fd == descriptor);
    poller.modify(descriptor, zmq::event_flags::none);
    REQUIRE(poller.wait_all(events, std::chrono::milliseconds(SilenceTimeout))
            == static_cast<size_t>(0));
    poller.remove(descriptor);
    poller.remove(server);
    REQUIRE(poller.size() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestDraftPoller,
                 "Active poller of cppzmq calls the handler of each ready socket",
                 "[DraftPoller][testActivePoller]")
{
    // an empty active poller
    zmq::active_poller_t poller;
    REQUIRE(poller.empty());
    size_t handledCount = 0;
    zmq::event_flags handledFlags = zmq::event_flags::none;
    poller.add(server,
               zmq::event_flags::none,
               [&handledCount, &handledFlags](zmq::event_flags flags) noexcept {
                   ++handledCount;
                   handledFlags = flags;
               });
    REQUIRE_FALSE(poller.empty());
    REQUIRE(poller.size() == static_cast<size_t>(1));

    // modify turns POLLIN on, wait calls the handler with the flags
    sendToServer("job");
    REQUIRE(poller.wait(std::chrono::milliseconds(SilenceTimeout)) == static_cast<size_t>(0));
    poller.modify(server, zmq::event_flags::pollin);
    REQUIRE(poller.wait(std::chrono::milliseconds(WaitTimeout)) == static_cast<size_t>(1));
    REQUIRE(handledCount == static_cast<size_t>(1));
    REQUIRE(handledFlags == zmq::event_flags::pollin);
    poller.remove(server);
    REQUIRE(poller.empty());
}

TEST_CASE_METHOD(TestDraftPoller,
                 "Message from a buffer copies the bytes",
                 "[DraftPoller][testMessageFromBuffer]")
{
    // the message keeps its copy when the buffer changes
    std::string buffer = "abc";
    zmq_msg_t message;
    REQUIRE(zmq_msg_init_buffer(&message, buffer.data(), buffer.size()) == 0);
    buffer[0] = 'x';
    REQUIRE(zmq_msg_size(&message) == static_cast<size_t>(3));
    REQUIRE(std::memcmp(zmq_msg_data(&message), "abc", 3) == 0);
    REQUIRE(zmq_msg_close(&message) == 0);

    // an empty buffer gives an empty message
    REQUIRE(zmq_msg_init_buffer(&message, nullptr, 0) == 0);
    REQUIRE(zmq_msg_size(&message) == static_cast<size_t>(0));
    REQUIRE(zmq_msg_close(&message) == 0);
}
