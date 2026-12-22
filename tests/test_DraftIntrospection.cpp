#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../tests/TestSupport.h"

using namespace netcom;

class TestDraftIntrospection
{
public:
    /*
     * Draft introspection test fixture: the versioned monitor, pipe statistics, peer state, metadata and ZAP domains.
     */
    TestDraftIntrospection() = default;
    ~TestDraftIntrospection() = default;

    /*
     * Open a socket that closes without waiting and gives up a receive after the receive timeout.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // linger and receive timeout
        zmq::socket_t socket(context, socketType);
        socket.set(zmq::sockopt::linger, 0);
        socket.set(zmq::sockopt::rcvtimeo, ReceiveTimeout);
        return socket;
    }

    /*
     * Read one event of a version 2 monitor: its number, its values and both endpoints, false after the timeout.
     */
    [[nodiscard]] static bool readEvent(zmq::socket_t &monitor,
                                        uint64_t &event,
                                        std::vector<uint64_t> &values,
                                        std::string &localEndpoint,
                                        std::string &remoteEndpoint)
    {
        // the event and the count of its values come first, each as eight bytes
        zmq::message_t frame;
        if (!monitor.recv(frame).has_value() || frame.size() != sizeof(uint64_t)) {
            return false;
        }
        std::memcpy(&event, frame.data(), sizeof(event));
        uint64_t valueCount = 0;
        REQUIRE(monitor.recv(frame).has_value());
        REQUIRE(frame.size() == sizeof(uint64_t));
        std::memcpy(&valueCount, frame.data(), sizeof(valueCount));

        // one frame per value, then the local and the remote endpoint
        values.clear();
        for (uint64_t index = 0; index < valueCount; ++index) {
            uint64_t value = 0;
            REQUIRE(monitor.recv(frame).has_value());
            REQUIRE(frame.size() == sizeof(uint64_t));
            std::memcpy(&value, frame.data(), sizeof(value));
            values.push_back(value);
        }
        REQUIRE(monitor.recv(frame).has_value());
        localEndpoint = frame.to_string();
        REQUIRE(frame.more());
        REQUIRE(monitor.recv(frame).has_value());
        remoteEndpoint = frame.to_string();
        REQUIRE_FALSE(frame.more());
        return true;
    }

    /*
     * Read events of a monitor until one of the wanted event arrives, false after the timeout.
     */
    [[nodiscard]] static bool waitForEvent(zmq::socket_t &monitor,
                                           const uint64_t wantedEvent,
                                           std::vector<uint64_t> &values,
                                           std::string &remoteEndpoint)
    {
        // other events are skipped
        uint64_t event = 0;
        std::string localEndpoint;
        while (readEvent(monitor, event, values, localEndpoint, remoteEndpoint)) {
            if (event == wantedEvent) {
                return true;
            }
        }
        return false;
    }

    // delete copy and move operators
    TestDraftIntrospection(const TestDraftIntrospection &other) = delete;
    TestDraftIntrospection &operator=(const TestDraftIntrospection &other) = delete;
    TestDraftIntrospection(TestDraftIntrospection &&other) noexcept = delete;
    TestDraftIntrospection &operator=(TestDraftIntrospection &&other) noexcept = delete;

protected:
    static constexpr int ReceiveTimeout = 2000; // milliseconds of a receive
    static constexpr int SilenceTimeout = 300;  // milliseconds of a receive that expects nothing
    static constexpr int PollPeriod
        = 50; // milliseconds of a monitor receive between two uses of the socket
    static constexpr int Rounds = 40; // uses of the socket until the statistics arrive

    zmq::context_t context; // context of the sockets
};

TEST_CASE_METHOD(TestDraftIntrospection,
                 "Versioned monitor refuses a wrong version, socket type and transport",
                 "[DraftIntrospection][testMonitorRefusals]")
{
    // ZMQ_EVENT_ALL_V2 has no parentheses, so an operator next to it binds to only one of its two halves
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wparentheses"
    REQUIRE((0 & ZMQ_EVENT_ALL_V2) == ZMQ_EVENT_PIPES_STATS);
    REQUIRE((ZMQ_EVENT_ALL_V2 & ~ZMQ_EVENT_ALL_V1) == (ZMQ_EVENT_ALL_V1 | ZMQ_EVENT_PIPES_STATS));
#pragma GCC diagnostic pop
    REQUIRE(((ZMQ_EVENT_ALL_V2) & ~ZMQ_EVENT_ALL_V1) == ZMQ_EVENT_PIPES_STATS);
    REQUIRE(ZMQ_EVENT_ALL_V1 == ZMQ_EVENT_ALL);

    // zmq.h names version 1 the current one and version 2 the one of the draft API
    REQUIRE(ZMQ_CURRENT_EVENT_VERSION == 1);
    REQUIRE(ZMQ_CURRENT_EVENT_VERSION_DRAFT == 2);

    // version 1 knows no pipe statistics, a SUB can not send events, a monitor endpoint is inproc
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("introspection-monitor");
    REQUIRE(zmq_socket_monitor_versioned(router.handle(),
                                         endpoint.c_str(),
                                         ZMQ_EVENT_ALL_V2,
                                         ZMQ_CURRENT_EVENT_VERSION,
                                         ZMQ_PAIR)
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(
        zmq_socket_monitor_versioned(router.handle(), endpoint.c_str(), ZMQ_EVENT_ALL_V2, 2, ZMQ_SUB)
        == -1);
    REQUIRE(zmq_errno() == EINVAL);
    const std::string tcpEndpoint = "tcp://127.0.0.1:0";
    REQUIRE(zmq_socket_monitor_versioned(router.handle(),
                                         tcpEndpoint.c_str(),
                                         ZMQ_EVENT_ALL_V2,
                                         2,
                                         ZMQ_PAIR)
            == -1);
    REQUIRE(zmq_errno() == EPROTONOSUPPORT);

    // PUB and PUSH monitor sockets are accepted
    REQUIRE(
        zmq_socket_monitor_versioned(router.handle(), endpoint.c_str(), ZMQ_EVENT_ALL_V2, 2, ZMQ_PUB)
        == 0);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    const std::string otherEndpoint = TestSupport::getUniqueInprocEndpoint("introspection-push");
    REQUIRE(zmq_socket_monitor_versioned(dealer.handle(),
                                         otherEndpoint.c_str(),
                                         ZMQ_EVENT_ALL_V2,
                                         2,
                                         ZMQ_PUSH)
            == 0);

    // pipe statistics need the event in the mask and at least one pipe
    zmq::socket_t plain = openSocket(zmq::socket_type::router);
    const std::string plainEndpoint = TestSupport::getUniqueInprocEndpoint("introspection-plain");
    REQUIRE(zmq_socket_monitor_versioned(plain.handle(),
                                         plainEndpoint.c_str(),
                                         ZMQ_EVENT_ALL_V1,
                                         2,
                                         ZMQ_PAIR)
            == 0);
    REQUIRE(zmq_socket_monitor_pipes_stats(plain.handle()) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_socket_monitor_pipes_stats(router.handle()) == -1);
    REQUIRE(zmq_errno() == EAGAIN);
}

TEST_CASE_METHOD(TestDraftIntrospection,
                 "Pipe statistics of a version 2 monitor give the outbound and the inbound count",
                 "[DraftIntrospection][testPipeStatistics]")
{
    // a ROUTER with a monitor of every event and a DEALER that does not read
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.bind("tcp://127.0.0.1:*");
    const std::string monitorEndpoint = TestSupport::getUniqueInprocEndpoint("introspection-stats");
    REQUIRE(zmq_socket_monitor_versioned(router.handle(),
                                         monitorEndpoint.c_str(),
                                         ZMQ_EVENT_ALL_V2,
                                         2,
                                         ZMQ_PAIR)
            == 0);
    zmq::socket_t monitor = openSocket(zmq::socket_type::pair);
    monitor.connect(monitorEndpoint);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::routing_id, "W1");
    dealer.connect(router.get(zmq::sockopt::last_endpoint));

    // the accepted connection names both endpoints
    std::vector<uint64_t> values;
    std::string remoteEndpoint;
    REQUIRE(waitForEvent(monitor, ZMQ_EVENT_HANDSHAKE_SUCCEEDED, values, remoteEndpoint));
    REQUIRE(remoteEndpoint.rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));

    // a request for the statistics answers with one event per pipe: the outbound and the inbound count
    REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());
    zmq::message_t frame;
    REQUIRE(router.recv(frame).has_value());
    REQUIRE(router.recv(frame).has_value());
    REQUIRE(zmq_socket_monitor_pipes_stats(router.handle()) == 0);
    monitor.set(zmq::sockopt::rcvtimeo, PollPeriod);
    bool statisticsArrived = false;
    for (int round = 0; round < Rounds && !statisticsArrived; ++round) {
        // the answers of the pipes are commands that the ROUTER handles only when it is used
        [[maybe_unused]] const int events = router.get(zmq::sockopt::events);
        statisticsArrived = waitForEvent(monitor, ZMQ_EVENT_PIPES_STATS, values, remoteEndpoint);
    }
    REQUIRE(statisticsArrived);
    REQUIRE(values.size() == static_cast<size_t>(2));
    REQUIRE(remoteEndpoint.rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestDraftIntrospection,
                 "Peer state of a ROUTER peer loses POLLOUT at its high water mark",
                 "[DraftIntrospection][testPeerState]")
{
    // a ROUTER that may queue two messages per peer and a DEALER that does not read and queues one
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::sndhwm, 2);
    router.set(zmq::sockopt::router_mandatory, 1);
    router.bind(TestSupport::getUniqueInprocEndpoint("introspection-peer"));
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::rcvhwm, 1);
    dealer.set(zmq::sockopt::routing_id, "W1");
    dealer.connect(router.get(zmq::sockopt::last_endpoint));
    REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());
    zmq::message_t frame;
    REQUIRE(router.recv(frame).has_value());
    REQUIRE(router.recv(frame).has_value());

    // an inproc pipe holds the SNDHWM of the ROUTER and the RCVHWM of the DEALER, 2 + 1 messages
    REQUIRE(zmq_socket_get_peer_state(router.handle(), "W1", 2) == ZMQ_POLLOUT);
    int sentCount = 0;
    while (sentCount < 10 && zmq_socket_get_peer_state(router.handle(), "W1", 2) == ZMQ_POLLOUT) {
        REQUIRE(router.send(zmq::str_buffer("W1"), zmq::send_flags::sndmore).has_value());
        REQUIRE(router.send(zmq::str_buffer("job"), zmq::send_flags::none).has_value());
        ++sentCount;
    }
    REQUIRE(zmq_socket_get_peer_state(router.handle(), "W1", 2) == 0);
    REQUIRE(sentCount == 3);

    // an unknown peer and a socket type without peers
    REQUIRE(zmq_socket_get_peer_state(router.handle(), "W9", 2) == -1);
    REQUIRE(zmq_errno() == EHOSTUNREACH);
    zmq::socket_t publisher = openSocket(zmq::socket_type::pub);
    REQUIRE(zmq_socket_get_peer_state(publisher.handle(), "W1", 2) == -1);
    REQUIRE(zmq_errno() == ENOTSUP);
}

TEST_CASE_METHOD(TestDraftIntrospection,
                 "Handshake metadata travels as a property of every message of the peer",
                 "[DraftIntrospection][testMetadata]")
{
    // a worker announces its capacity in its handshake
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.bind("tcp://127.0.0.1:*");
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::metadata, zmq::str_buffer("X-Capacity:8"));
    const std::string option = "X-Region:eu";
    REQUIRE(zmq_setsockopt(dealer.handle(), ZMQ_METADATA, option.data(), option.size()) == 0);
    dealer.connect(router.get(zmq::sockopt::last_endpoint));
    REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());

    // the ROUTER reads it from the message, a name without the X- prefix is refused
    zmq::message_t frame;
    REQUIRE(router.recv(frame).has_value());
    REQUIRE(router.recv(frame).has_value());
    REQUIRE(std::string(frame.gets("X-Capacity")) == "8");
    REQUIRE(std::string(frame.gets("X-Region")) == "eu");
    const std::string wrongOption = "Capacity:8";
    REQUIRE(zmq_setsockopt(dealer.handle(), ZMQ_METADATA, wrongOption.data(), wrongOption.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestDraftIntrospection,
                 "Enforced ZAP domain refuses a peer when no handler answers",
                 "[DraftIntrospection][testZapEnforceDomain]")
{
    for (int enforced = 0; enforced <= 1; ++enforced) {
        // a ROUTER with a ZAP domain and no handler on the context
        zmq::socket_t router = openSocket(zmq::socket_type::router);
        router.set(zmq::sockopt::zap_domain, "jobq");
        router.set(zmq::sockopt::zap_enforce_domain, enforced == 1);
        router.set(zmq::sockopt::rcvtimeo, SilenceTimeout);
        int enforcedValue = -1;
        size_t enforcedValueSize = sizeof(enforcedValue);
        REQUIRE(zmq_getsockopt(router.handle(),
                               ZMQ_ZAP_ENFORCE_DOMAIN,
                               &enforcedValue,
                               &enforcedValueSize)
                == 0);
        REQUIRE(enforcedValue == enforced);
        router.bind("tcp://127.0.0.1:*");
        zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
        dealer.connect(router.get(zmq::sockopt::last_endpoint));
        REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());

        // without the option NULL passes without a handler, with it the handshake fails
        zmq::message_t frame;
        const bool received = router.recv(frame).has_value();
        REQUIRE(received == (enforced == 0));
    }
}
