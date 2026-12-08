#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiDealerRouter
{
public:
    /*
     * ZeroMQ dealer-router API test fixture.
     */
    TestApiDealerRouter()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiDealerRouter()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // open the socket with a linger of zero
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Build a message from texts, one frame for each.
     */
    [[nodiscard]] static std::vector<zmq::message_t> getParts(const std::vector<std::string> &texts)
    {
        // one frame for each text
        std::vector<zmq::message_t> parts;
        std::for_each(texts.cbegin(), texts.cend(), [&parts](const std::string &text) {
            parts.emplace_back(text);
        });

        // expose the frames
        return parts;
    }

    /*
     * Get the frames of a message as texts.
     */
    [[nodiscard]] static std::vector<std::string> getTexts(const std::vector<zmq::message_t> &parts)
    {
        // convert each frame
        std::vector<std::string> texts;
        std::for_each(parts.cbegin(), parts.cend(), [&texts](const zmq::message_t &part) {
            texts.push_back(part.to_string());
        });

        // expose the texts
        return texts;
    }

    /*
     * Send a message of texts without waiting.
     * Get false when the send would block.
     */
    [[nodiscard]] static bool sendTexts(zmq::socket_t &socket, const std::vector<std::string> &texts)
    {
        // send the frames
        std::vector<zmq::message_t> parts = getParts(texts);
        return zmq::send_multipart(socket, parts, zmq::send_flags::dontwait).has_value();
    }

    /*
     * Receive a whole message with a bounded wait for its first frame.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveTexts(zmq::socket_t &socket, std::vector<std::string> &texts)
    {
        // the frames of a message arrive together
        std::vector<zmq::message_t> parts;
        const bool arrived = TestSupport::waitFor([&socket, &parts]() {
            return zmq::recv_multipart(socket, std::back_inserter(parts), zmq::recv_flags::dontwait)
                .has_value();
        });
        texts = getTexts(parts);
        return arrived;
    }

    /*
     * Check that nothing waits on a socket right now.
     */
    [[nodiscard]] static bool isIdle(zmq::socket_t &socket)
    {
        // a receive without waiting gives nothing
        zmq::message_t frame;
        return !socket.recv(frame, zmq::recv_flags::dontwait).has_value();
    }

    /*
     * Send a message with the C API, which reports an error instead of throwing.
     * Get the error number, zero for success.
     */
    [[nodiscard]] static int sendRaw(zmq::socket_t &socket,
                                     const std::string &routingId,
                                     const std::string &body)
    {
        // the routing id frame first, then the body
        const int first = zmq_send(socket.handle(),
                                   routingId.data(),
                                   routingId.size(),
                                   ZMQ_DONTWAIT | ZMQ_SNDMORE);
        if (first == -1) {
            return zmq_errno();
        }
        const int second = zmq_send(socket.handle(), body.data(), body.size(), ZMQ_DONTWAIT);
        return second == -1 ? zmq_errno() : 0;
    }

    // delete copy and move operators
    TestApiDealerRouter(const TestApiDealerRouter &other) = delete;
    TestApiDealerRouter &operator=(const TestApiDealerRouter &other) = delete;
    TestApiDealerRouter(TestApiDealerRouter &&other) noexcept = delete;
    TestApiDealerRouter &operator=(TestApiDealerRouter &&other) noexcept = delete;

protected:
    static constexpr size_t RequestCount = 20; // requests that a dealer keeps in flight
    static constexpr size_t RoundsPerPeer = 2; // messages that each peer of a spreading dealer gets

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Dealer keeps many requests in flight and the router answers in any order",
                 "[ApiDealerRouter][testRequestsInFlight]")
{
    // a dealer with an id sends all requests without waiting for a reply
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("in-flight");
    router.bind(endpoint);
    dealer.set(zmq::sockopt::routing_id, "client");
    dealer.connect(endpoint);
    for (size_t index = 0; index < RequestCount; ++index) {
        REQUIRE(sendTexts(dealer, {"request " + std::to_string(index)}));
    }

    // the router receives them in order with the id in front
    for (size_t index = 0; index < RequestCount; ++index) {
        std::vector<std::string> texts;
        REQUIRE(receiveTexts(router, texts));
        REQUIRE(texts == std::vector<std::string>({"client", "request " + std::to_string(index)}));
    }

    // it answers in the reverse order and the dealer gets the answers in that order
    for (size_t index = RequestCount; index > 0; --index) {
        REQUIRE(sendTexts(router, {"client", "answer " + std::to_string(index - 1)}));
    }
    for (size_t index = RequestCount; index > 0; --index) {
        std::vector<std::string> texts;
        REQUIRE(receiveTexts(dealer, texts));
        REQUIRE(texts == std::vector<std::string>({"answer " + std::to_string(index - 1)}));
    }
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router tells each of several dealers apart by routing id",
                 "[ApiDealerRouter][testRouting]")
{
    // three dealers with their own ids
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("routing");
    router.bind(endpoint);
    const std::vector<std::string> names = {"alpha", "beta", "gamma"};
    std::vector<zmq::socket_t> dealers;
    std::for_each(names.cbegin(),
                  names.cend(),
                  [this, &dealers, &endpoint](const std::string &name) {
                      dealers.push_back(openSocket(zmq::socket_type::dealer));
                      dealers.back().set(zmq::sockopt::routing_id, name);
                      dealers.back().connect(endpoint);
                  });

    // each dealer greets, the router sees the id of the sender
    for (size_t index = 0; index < names.size(); ++index) {
        REQUIRE(sendTexts(dealers.at(index), {"hello from " + names.at(index)}));
        std::vector<std::string> texts;
        REQUIRE(receiveTexts(router, texts));
        REQUIRE(texts
                == std::vector<std::string>({names.at(index), "hello from " + names.at(index)}));
    }

    // a message to one id reaches that dealer only
    REQUIRE(sendTexts(router, {"beta", "for beta"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(dealers.at(1), texts));
    REQUIRE(texts == std::vector<std::string>({"for beta"}));
    REQUIRE(isIdle(dealers.at(0)));
    REQUIRE(isIdle(dealers.at(2)));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router drops a message to an unknown id unless it is mandatory",
                 "[ApiDealerRouter][testMandatory]")
{
    // by default the router drops without a sign
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.bind(TestSupport::getUniqueInprocEndpoint("mandatory"));
    REQUIRE(sendRaw(router, "nobody", "dropped") == 0);

    // in mandatory mode the send fails with EHOSTUNREACH and nothing is queued
    router.set(zmq::sockopt::router_mandatory, true);
    REQUIRE(sendRaw(router, "nobody", "refused") == EHOSTUNREACH);
    REQUIRE(sendRaw(router, "", "refused") == EHOSTUNREACH);

    // a known id still works
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::routing_id, "known");
    dealer.connect(router.get(zmq::sockopt::last_endpoint));
    REQUIRE(sendTexts(dealer, {"hello"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(sendRaw(router, "known", "welcome") == 0);
    REQUIRE(receiveTexts(dealer, texts));
    REQUIRE(texts == std::vector<std::string>({"welcome"}));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Mandatory router reports a full queue of a peer as EAGAIN",
                 "[ApiDealerRouter][testMandatoryFull]")
{
    // a peer that never reads, with a send limit of two messages
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::router_mandatory, true);
    router.set(zmq::sockopt::sndhwm, 2);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("mandatory-full");
    router.bind(endpoint);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::routing_id, "slow");
    dealer.set(zmq::sockopt::rcvhwm, 1);
    dealer.connect(endpoint);
    REQUIRE(sendTexts(dealer, {"here"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));

    // the queue fills and the send then reports EAGAIN, instead of dropping like a plain router
    size_t accepted = 0;
    int lastError = sendRaw(router, "slow", "fill");
    while (lastError == 0 && accepted < RequestCount) {
        ++accepted;
        lastError = sendRaw(router, "slow", "fill");
    }
    REQUIRE(lastError == EAGAIN);
    REQUIRE(accepted > static_cast<size_t>(0));
    REQUIRE(accepted < RequestCount);
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router keeps the first peer of an id unless it takes over",
                 "[ApiDealerRouter][testHandover]")
{
    // a first dealer owns the id
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("handover-off");
    router.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::dealer);
    first.set(zmq::sockopt::routing_id, "same");
    first.connect(endpoint);
    REQUIRE(sendTexts(first, {"first"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(texts == std::vector<std::string>({"same", "first"}));

    // a second one with the same id is ignored, the router still talks to the first
    zmq::socket_t second = openSocket(zmq::socket_type::dealer);
    second.set(zmq::sockopt::routing_id, "same");
    second.connect(endpoint);
    REQUIRE(sendTexts(second, {"second"}));
    REQUIRE(sendTexts(router, {"same", "to the owner"}));
    REQUIRE(receiveTexts(first, texts));
    REQUIRE(texts == std::vector<std::string>({"to the owner"}));
    REQUIRE(isIdle(second));
    REQUIRE(isIdle(router));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router with handover gives the id to the newest peer",
                 "[ApiDealerRouter][testHandoverOn]")
{
    // a first dealer owns the id
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::router_handover, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("handover-on");
    router.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::dealer);
    first.set(zmq::sockopt::routing_id, "same");
    first.connect(endpoint);
    REQUIRE(sendTexts(first, {"first"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));

    // the second one with the same id takes over
    zmq::socket_t second = openSocket(zmq::socket_type::dealer);
    second.set(zmq::sockopt::routing_id, "same");
    second.connect(endpoint);
    REQUIRE(sendTexts(second, {"second"}));
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(texts == std::vector<std::string>({"same", "second"}));

    // the router answers the newest one only
    REQUIRE(sendTexts(router, {"same", "to the newest"}));
    REQUIRE(receiveTexts(second, texts));
    REQUIRE(texts == std::vector<std::string>({"to the newest"}));
    REQUIRE(isIdle(first));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router probe makes the router see an empty message at connect",
                 "[ApiDealerRouter][testProbeRouter]")
{
    // a dealer with the probe option and an id connects to a router
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("probe");
    router.bind(endpoint);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::routing_id, "prober");
    dealer.set(zmq::sockopt::probe_router, true);
    dealer.connect(endpoint);

    // the router receives id and an empty frame, without the dealer sending anything
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(texts == std::vector<std::string>({"prober", ""}));

    // the router knows the id at once and answers before the dealer sent anything
    REQUIRE(sendTexts(router, {"prober", "welcome"}));
    REQUIRE(receiveTexts(dealer, texts));
    REQUIRE(texts == std::vector<std::string>({"welcome"}));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router that connects names its peer with the connect routing id",
                 "[ApiDealerRouter][testConnectRoutingId]")
{
    // a dealer binds and a router connects to it with a name for it
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("connect-routing-id");
    dealer.bind(endpoint);
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::connect_routing_id, "peer-A");
    router.connect(endpoint);

    // the router can send to the name right away
    REQUIRE(sendTexts(router, {"peer-A", "hello"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(dealer, texts));
    REQUIRE(texts == std::vector<std::string>({"hello"}));

    // the dealer answers and the router sees the name
    REQUIRE(sendTexts(dealer, {"hi"}));
    REQUIRE(receiveTexts(router, texts));
    REQUIRE(texts == std::vector<std::string>({"peer-A", "hi"}));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Router talks to a router when the connecting one names its peer",
                 "[ApiDealerRouter][testRouterToRouter]")
{
    // a server router with an id of its own binds, a client router connects under a name for it
    zmq::socket_t server = openSocket(zmq::socket_type::router);
    server.set(zmq::sockopt::routing_id, "server");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("router-to-router");
    server.bind(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::router);
    client.set(zmq::sockopt::routing_id, "client");
    client.set(zmq::sockopt::router_mandatory, true);
    client.set(zmq::sockopt::connect_routing_id, "server");
    client.connect(endpoint);

    // the client sends to the name it gave, the mandatory option would report a peer that is not there yet
    REQUIRE(TestSupport::waitFor([&client]() { return sendRaw(client, "server", "request") == 0; }));

    // the server sees the id that the client chose and answers it
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(server, texts));
    REQUIRE(texts == std::vector<std::string>({"client", "request"}));
    REQUIRE(sendTexts(server, {"client", "reply"}));
    REQUIRE(receiveTexts(client, texts));
    REQUIRE(texts == std::vector<std::string>({"server", "reply"}));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Raw router exchanges bytes with a stream socket under generated ids",
                 "[ApiDealerRouter][testRouterRaw]")
{
    // a raw router binds and a stream socket connects
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::router_raw, 1);
    router.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t stream = openSocket(zmq::socket_type::stream);
    stream.connect(router.get(zmq::sockopt::last_endpoint));

    // both sides see the new connection as an id and an empty frame
    std::vector<std::string> routerTexts;
    std::vector<std::string> streamTexts;
    REQUIRE(receiveTexts(router, routerTexts));
    REQUIRE(routerTexts.size() == static_cast<size_t>(2));
    REQUIRE(routerTexts.at(1).empty());
    REQUIRE(receiveTexts(stream, streamTexts));
    REQUIRE(streamTexts.size() == static_cast<size_t>(2));
    REQUIRE(streamTexts.at(1).empty());
    const std::string routerSideId = routerTexts.at(0);
    const std::string streamSideId = streamTexts.at(0);

    // plain bytes cross in both directions, with no ZeroMQ frame on the wire
    REQUIRE(sendTexts(stream, {streamSideId, "raw bytes"}));
    REQUIRE(receiveTexts(router, routerTexts));
    REQUIRE(routerTexts == std::vector<std::string>({routerSideId, "raw bytes"}));
    REQUIRE(sendTexts(router, {routerSideId, "raw answer"}));
    REQUIRE(receiveTexts(stream, streamTexts));
    REQUIRE(streamTexts == std::vector<std::string>({streamSideId, "raw answer"}));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Raw router that connects uses the connect routing id as the name",
                 "[ApiDealerRouter][testRouterRawNamed]")
{
    // a stream socket binds and a raw router connects with a name
    zmq::socket_t stream = openSocket(zmq::socket_type::stream);
    stream.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::router_raw, 1);
    router.set(zmq::sockopt::connect_routing_id, "web-1");
    router.connect(stream.get(zmq::sockopt::last_endpoint));

    // the stream side learns the connection, and the router sends to the name
    std::vector<std::string> streamTexts;
    REQUIRE(receiveTexts(stream, streamTexts));
    REQUIRE(streamTexts.size() == static_cast<size_t>(2));
    const std::string streamSideId = streamTexts.at(0);
    REQUIRE(TestSupport::waitFor([&router]() { return sendRaw(router, "web-1", "GET /") == 0; }));
    REQUIRE(receiveTexts(stream, streamTexts));
    REQUIRE(streamTexts == std::vector<std::string>({streamSideId, "GET /"}));

    // and the answer comes in under the name, after the notice of the connection
    REQUIRE(sendTexts(stream, {streamSideId, "200 OK"}));
    std::vector<std::string> routerTexts;
    REQUIRE(receiveTexts(router, routerTexts));
    REQUIRE(routerTexts == std::vector<std::string>({"web-1", ""}));
    REQUIRE(receiveTexts(router, routerTexts));
    REQUIRE(routerTexts == std::vector<std::string>({"web-1", "200 OK"}));
}

TEST_CASE_METHOD(TestApiDealerRouter,
                 "Dealer to dealer has no envelope and spreads sends over its peers",
                 "[ApiDealerRouter][testDealerPeers]")
{
    // a dealer connected to two dealers
    zmq::socket_t first = openSocket(zmq::socket_type::dealer);
    zmq::socket_t second = openSocket(zmq::socket_type::dealer);
    zmq::socket_t sender = openSocket(zmq::socket_type::dealer);
    const std::string firstEndpoint = TestSupport::getUniqueInprocEndpoint("peers-first");
    const std::string secondEndpoint = TestSupport::getUniqueInprocEndpoint("peers-second");
    first.bind(firstEndpoint);
    second.bind(secondEndpoint);
    sender.connect(firstEndpoint);
    sender.connect(secondEndpoint);

    // four sends reach each peer twice
    for (size_t index = 0; index < RoundsPerPeer * 2; ++index) {
        REQUIRE(sendTexts(sender, {"message"}));
    }
    std::vector<std::string> texts;
    for (size_t index = 0; index < RoundsPerPeer; ++index) {
        REQUIRE(receiveTexts(first, texts));
        REQUIRE(texts == std::vector<std::string>({"message"}));
        REQUIRE(receiveTexts(second, texts));
        REQUIRE(texts == std::vector<std::string>({"message"}));
    }
    REQUIRE(isIdle(first));
    REQUIRE(isIdle(second));
}
