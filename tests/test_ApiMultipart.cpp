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

class TestApiMultipart
{
public:
    /*
     * ZeroMQ multipart message API test fixture.
     */
    TestApiMultipart()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiMultipart()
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
     * Connect two sockets over an in-process endpoint, the first one binds.
     */
    static void connectPair(zmq::socket_t &server, zmq::socket_t &client, const std::string &feature)
    {
        // bind the server and connect the client
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint(feature);
        server.bind(endpoint);
        client.connect(endpoint);
    }

    /*
     * Receive a whole message with a bounded wait for its first frame.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveParts(zmq::socket_t &socket, std::vector<zmq::message_t> &parts)
    {
        // the frames of a message arrive together, so the first one is the one to wait for
        parts.clear();
        return TestSupport::waitFor([&socket, &parts]() {
            const zmq::recv_result_t result = zmq::recv_multipart(socket,
                                                                  std::back_inserter(parts),
                                                                  zmq::recv_flags::dontwait);
            return result.has_value();
        });
    }

    /*
     * Get the frames as text, to compare them in one line.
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
     * Get frames with the texts.
     */
    [[nodiscard]] static std::vector<zmq::message_t> getParts(const std::vector<std::string> &texts)
    {
        // build one frame for each text
        std::vector<zmq::message_t> parts;
        std::for_each(texts.cbegin(), texts.cend(), [&parts](const std::string &text) {
            parts.emplace_back(text);
        });

        // expose the frames
        return parts;
    }

    // delete copy and move operators
    TestApiMultipart(const TestApiMultipart &other) = delete;
    TestApiMultipart &operator=(const TestApiMultipart &other) = delete;
    TestApiMultipart(TestApiMultipart &&other) noexcept = delete;
    TestApiMultipart &operator=(TestApiMultipart &&other) noexcept = delete;

protected:
    static constexpr size_t GeneratedIdSize = 5;  // bytes of a routing id that ZeroMQ makes up
    static constexpr size_t LongFrameSize = 300;  // bytes of a frame that needs the long size form
    static constexpr size_t ManyFrameCount = 100; // frames of the large message

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiMultipart,
                 "Frames sent with the more flag arrive in order with their more flags",
                 "[ApiMultipart][testSendMore]")
{
    // connect two sockets and send three frames, all but the last with the more flag
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "send-more");
    REQUIRE(sender.send(zmq::message_t(std::string("first")), zmq::send_flags::sndmore).has_value());
    REQUIRE(
        sender.send(zmq::message_t(std::string("second")), zmq::send_flags::sndmore).has_value());
    REQUIRE(sender.send(zmq::message_t(std::string("third")), zmq::send_flags::none).has_value());

    // the first frame has the more flag and the receive state says so
    zmq::message_t frame;
    REQUIRE(TestSupport::waitFor([&receiver, &frame]() {
        return receiver.recv(frame, zmq::recv_flags::dontwait).has_value();
    }));
    REQUIRE(frame.to_string() == "first");
    REQUIRE(frame.more());
    REQUIRE(receiver.get(zmq::sockopt::rcvmore) == 1);

    // the second frame has the flag as well
    REQUIRE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());
    REQUIRE(frame.to_string() == "second");
    REQUIRE(frame.more());
    int receiveMore = 0;
    size_t receiveMoreSize = sizeof(receiveMore);
    REQUIRE(zmq_getsockopt(receiver.handle(), ZMQ_RCVMORE, &receiveMore, &receiveMoreSize) == 0);
    REQUIRE(receiveMore == 1);

    // the last frame ends the message
    REQUIRE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());
    REQUIRE(frame.to_string() == "third");
    REQUIRE_FALSE(frame.more());
    REQUIRE(receiver.get(zmq::sockopt::rcvmore) == 0);

    // nothing else waits
    REQUIRE_FALSE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Frames of a message are delivered together or not at all",
                 "[ApiMultipart][testAtomicDelivery]")
{
    // send two frames of a message of three
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "atomic");
    REQUIRE(sender.send(zmq::message_t(std::string("one")), zmq::send_flags::sndmore).has_value());
    REQUIRE(sender.send(zmq::message_t(std::string("two")), zmq::send_flags::sndmore).has_value());

    // the pipe is written but not flushed before the last frame, so the receiver sees nothing yet
    zmq::message_t frame;
    REQUIRE_FALSE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());

    // the last frame completes the message
    REQUIRE(sender.send(zmq::message_t(std::string("three")), zmq::send_flags::none).has_value());
    REQUIRE(TestSupport::waitFor([&receiver, &frame]() {
        return receiver.recv(frame, zmq::recv_flags::dontwait).has_value();
    }));
    REQUIRE(frame.to_string() == "one");

    // the other frames are there already, no wait is needed
    REQUIRE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());
    REQUIRE(frame.to_string() == "two");
    REQUIRE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());
    REQUIRE(frame.to_string() == "three");
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Message that its sender abandons halfway never reaches the receiver",
                 "[ApiMultipart][testAbandonedMessage]")
{
    // the receiver binds and a first sender writes the start of a message
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("abandoned");
    receiver.bind(endpoint);
    {
        // the sender closes with the message unfinished
        zmq::socket_t abandoningSender = openSocket(zmq::socket_type::push);
        abandoningSender.connect(endpoint);
        REQUIRE(abandoningSender.send(zmq::message_t(std::string("half")), zmq::send_flags::sndmore)
                    .has_value());
    }

    // a second sender sends a complete message
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    sender.connect(endpoint);
    REQUIRE(sender.send(zmq::message_t(std::string("whole")), zmq::send_flags::none).has_value());

    // the first message that arrives is the complete one, without a trace of the half message
    std::vector<zmq::message_t> parts;
    REQUIRE(receiveParts(receiver, parts));
    REQUIRE(getTexts(parts) == std::vector<std::string>({"whole"}));
    zmq::message_t frame;
    REQUIRE_FALSE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Receive of a multipart message gets all frames into a container and counts them",
                 "[ApiMultipart][testRecvMultipart]")
{
    // an empty socket gives an empty result
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "recv-multipart");
    std::vector<zmq::message_t> parts;
    const zmq::recv_result_t emptyResult = zmq::recv_multipart(receiver,
                                                               std::back_inserter(parts),
                                                               zmq::recv_flags::dontwait);
    REQUIRE_FALSE(emptyResult.has_value());
    REQUIRE(parts.empty());

    // send three frames and receive them through an inserter
    const std::vector<std::string> texts = {"alpha", "beta", "gamma"};
    std::vector<zmq::message_t> toSend = getParts(texts);
    const zmq::send_result_t sendResult = zmq::send_multipart(sender, toSend);
    REQUIRE(sendResult.has_value());
    REQUIRE(sendResult.value() == texts.size());
    zmq::recv_result_t result;
    REQUIRE(TestSupport::waitFor([&receiver, &parts, &result]() {
        result = zmq::recv_multipart(receiver, std::back_inserter(parts), zmq::recv_flags::dontwait);
        return result.has_value();
    }));
    REQUIRE(result.value() == texts.size());
    REQUIRE(getTexts(parts) == texts);

    // the variant with a limit counts the same when the message fits
    std::vector<zmq::message_t> otherToSend = getParts(texts);
    REQUIRE(zmq::send_multipart(sender, otherToSend).has_value());
    std::vector<zmq::message_t> limitedParts;
    zmq::recv_result_t limitedResult;
    REQUIRE(TestSupport::waitFor([&receiver, &limitedParts, &limitedResult]() {
        limitedResult = zmq::recv_multipart_n(receiver,
                                              std::back_inserter(limitedParts),
                                              Settings::MaximumFrameCount,
                                              zmq::recv_flags::dontwait);
        return limitedResult.has_value();
    }));
    REQUIRE(limitedResult.value() == texts.size());
    REQUIRE(getTexts(limitedParts) == texts);
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Send of a multipart message takes frames or buffers and empties the frames",
                 "[ApiMultipart][testSendMultipart]")
{
    // connect two sockets
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "send-multipart");

    // send frames, which a send consumes
    std::vector<zmq::message_t> parts = getParts({"head", "body"});
    REQUIRE(zmq::send_multipart(sender, parts).value() == parts.size());
    REQUIRE(std::all_of(parts.cbegin(), parts.cend(), [](const zmq::message_t &part) {
        return part.empty();
    }));
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"head", "body"}));

    // send buffers, which a send copies
    const std::string first = "buffer one";
    const std::string second = "buffer two";
    const std::array<zmq::const_buffer, 2> buffers = {zmq::buffer(first), zmq::buffer(second)};
    REQUIRE(zmq::send_multipart(sender, buffers).value() == buffers.size());
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({first, second}));

    // the flags of the call go with every frame, sndmore leaves the last one open, so a message can be sent in pieces
    std::vector<zmq::message_t> firstPiece = getParts({"piece one"});
    std::vector<zmq::message_t> lastPiece = getParts({"piece two"});
    REQUIRE(zmq::send_multipart(sender, firstPiece, zmq::send_flags::sndmore).has_value());
    REQUIRE(zmq::send_multipart(sender, lastPiece).has_value());
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"piece one", "piece two"}));

    // an empty range sends nothing
    std::vector<zmq::message_t> nothing;
    REQUIRE(zmq::send_multipart(sender, nothing).value() == static_cast<size_t>(0));
    zmq::message_t frame;
    REQUIRE_FALSE(receiver.recv(frame, zmq::recv_flags::dontwait).has_value());

    // a send that would block gives an empty result and keeps the frames: a push socket without a peer
    zmq::socket_t lonelySender = openSocket(zmq::socket_type::push);
    std::vector<zmq::message_t> keptParts = getParts({"kept", "frames"});
    REQUIRE_FALSE(
        zmq::send_multipart(lonelySender, keptParts, zmq::send_flags::dontwait).has_value());
    REQUIRE(getTexts(keptParts) == std::vector<std::string>({"kept", "frames"}));
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Multipart class of cppzmq builds, sends, receives and takes frames apart",
                 "[ApiMultipart][testMultipartClass]")
{
    // an empty message
    zmq::multipart_t empty;
    REQUIRE(empty.empty());
    REQUIRE(empty.size() == static_cast<size_t>(0));

    // add frames at the end and in front
    zmq::multipart_t message;
    message.addstr("body");
    message.pushstr("head");
    const std::string memoryText = "raw";
    message.addmem(memoryText.data(), memoryText.size());
    message.pushmem(memoryText.data(), 0);
    const uint32_t number = 7;
    message.addtyp(number);
    message.add(zmq::message_t(std::string("added")));
    message.push(zmq::message_t(std::string("pushed")));
    REQUIRE(message.size() == static_cast<size_t>(7));

    // read frames without taking them
    REQUIRE(message.peekstr(0) == "pushed");
    REQUIRE(message.peektyp<uint32_t>(5) == number);
    REQUIRE(message.at(1).empty());
    REQUIRE(message[2].to_string() == "head");
    REQUIRE(message.front().to_string() == "pushed");
    REQUIRE(message.back().to_string() == "added");
    const zmq::message_t *peeked = message.peek(3);
    REQUIRE_FALSE(peeked == nullptr);
    REQUIRE(peeked->to_string() == "body");

    // take frames from the front and from the back
    REQUIRE(message.popstr() == "pushed");
    REQUIRE(message.pop().empty());
    REQUIRE(message.remove().to_string() == "added");
    REQUIRE(message.remove().size() == sizeof(number));
    REQUIRE(message.size() == static_cast<size_t>(3));
    zmq::multipart_t typed = zmq::multipart_t::create(number);
    REQUIRE(typed.poptyp<uint32_t>() == number);
    REQUIRE(typed.empty());

    // frames from a string and from memory, and a clone that compares equal
    zmq::multipart_t clone = message.clone();
    REQUIRE(clone == message);
    clone.addstr("more");
    const bool differs = clone != message;
    REQUIRE(differs);
    REQUIRE(zmq::multipart_t(std::string("text")).size() == static_cast<size_t>(1));
    REQUIRE(zmq::multipart_t(memoryText.data(), memoryText.size()).peekstr(0) == memoryText);
    REQUIRE(zmq::multipart_t(zmq::message_t(std::string("moved"))).peekstr(0) == "moved");
    REQUIRE(zmq::multipart_t::create(number).peektyp<uint32_t>(0) == number);

    // the text form shows each frame
    REQUIRE_FALSE(message.str().find("head") == std::string::npos);

    // prepend and append take the frames of whole messages
    message.prepend(zmq::multipart_t(std::string("front")));
    message.append(zmq::multipart_t(std::string("back")));
    REQUIRE(message.size() == static_cast<size_t>(5));
    REQUIRE(message.peekstr(0) == "front");
    REQUIRE(message.peekstr(4) == "back");

    // clear drops the frames
    message.clear();
    REQUIRE(message.empty());
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Multipart class sends its frames in one message and receives one message",
                 "[ApiMultipart][testMultipartSocket]")
{
    // connect two sockets
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "multipart-socket");

    // a send gives the frames away
    zmq::multipart_t message;
    message.addstr("one");
    message.addstr("");
    message.addstr("three");
    REQUIRE(message.send(sender));
    REQUIRE(message.empty());

    // a receive clears the object and fills it with the frames
    zmq::multipart_t received;
    received.addstr("old content");
    REQUIRE(TestSupport::waitFor(
        [&received, &receiver]() { return received.recv(receiver, ZMQ_DONTWAIT); }));
    REQUIRE(received.size() == static_cast<size_t>(3));
    REQUIRE(received.popstr() == "one");
    REQUIRE(received.popstr().empty());
    REQUIRE(received.popstr() == "three");

    // a receive that would block returns false
    REQUIRE_FALSE(received.recv(receiver, ZMQ_DONTWAIT));

    // a send that would block returns false and loses the frame that it took (send_multipart keeps it)
    zmq::socket_t lonelySender = openSocket(zmq::socket_type::push);
    zmq::multipart_t lost;
    lost.addstr("lost");
    REQUIRE_FALSE(lost.send(lonelySender, ZMQ_DONTWAIT));
    REQUIRE(lost.empty());

    // the constructor from a socket receives with a blocking call, so the receive timeout bounds it
    REQUIRE(sender.send(zmq::message_t(std::string("direct")), zmq::send_flags::none).has_value());
    receiver.set(zmq::sockopt::rcvtimeo, static_cast<int>(Settings::TEST_WAIT_TIMEOUT_MSEC.count()));
    const zmq::multipart_t constructed(receiver);
    REQUIRE(constructed.size() == static_cast<size_t>(1));
    REQUIRE(constructed.peekstr(0) == "direct");
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Encoded multipart message packs the frames into one frame and unpacks them",
                 "[ApiMultipart][testEncodeDecode]")
{
    // a short frame costs one byte of size, a long one a marker and four bytes, an empty one a single zero byte
    static constexpr size_t shortSizeLength = 1;
    static constexpr size_t longSizeLength = 5;
    static constexpr uint8_t longSizeMarker = 0xFF;
    const std::string longText(LongFrameSize, 'x');
    const std::vector<zmq::message_t> parts = getParts({"a", "", longText});
    const zmq::message_t packed = zmq::encode(parts);
    REQUIRE(packed.size()
            == (shortSizeLength + 1) + shortSizeLength + (longSizeLength + LongFrameSize));
    REQUIRE(packed.data<uint8_t>()[0] == static_cast<uint8_t>(1));
    REQUIRE(packed.data<uint8_t>()[1] == static_cast<uint8_t>('a'));
    REQUIRE(packed.data<uint8_t>()[2] == static_cast<uint8_t>(0));
    REQUIRE(packed.data<uint8_t>()[3] == longSizeMarker);

    // the sizes are in network order
    REQUIRE(packed.data<uint8_t>()[6] == static_cast<uint8_t>((LongFrameSize >> 8) & 0xFF));
    REQUIRE(packed.data<uint8_t>()[7] == static_cast<uint8_t>(LongFrameSize & 0xFF));

    // unpacking returns the frames
    std::vector<zmq::message_t> unpacked;
    zmq::decode(packed, std::back_inserter(unpacked));
    REQUIRE(unpacked.size() == parts.size());
    REQUIRE(getTexts(unpacked) == getTexts(parts));

    // the multipart class packs and unpacks the same way
    zmq::multipart_t message;
    message.addstr("a");
    message.addstr("");
    message.addstr(longText);
    const zmq::message_t packedMessage = message.encode();
    REQUIRE(packedMessage == packed);
    zmq::multipart_t unpackedMessage = zmq::multipart_t::decode(packedMessage);
    REQUIRE(unpackedMessage == message);
    unpackedMessage.decode_append(packedMessage);
    REQUIRE(unpackedMessage.size() == 2 * message.size());

    // a packed message crosses a socket as one frame
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "encode-decode");
    REQUIRE(sender.send(zmq::message_t(packed.data(), packed.size()), zmq::send_flags::none)
                .has_value());
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(received.size() == static_cast<size_t>(1));
    REQUIRE(received.at(0) == packed);
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Message of many frames, empty frames and one empty frame cross a socket intact",
                 "[ApiMultipart][testFrameCounts]")
{
    // connect two sockets
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    connectPair(receiver, sender, "frame-counts");

    // the frame count that netcom allows
    std::vector<std::string> texts;
    for (size_t frameIndex = 0; frameIndex < Settings::MaximumFrameCount; ++frameIndex) {
        texts.push_back("frame " + std::to_string(frameIndex));
    }
    std::vector<zmq::message_t> parts = getParts(texts);
    REQUIRE(zmq::send_multipart(sender, parts).value() == Settings::MaximumFrameCount);
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(getTexts(received) == texts);

    // ZeroMQ itself puts no such limit on a message
    std::vector<std::string> manyTexts(ManyFrameCount, "many");
    std::vector<zmq::message_t> manyParts = getParts(manyTexts);
    REQUIRE(zmq::send_multipart(sender, manyParts).value() == ManyFrameCount);
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(received.size() == ManyFrameCount);

    // empty frames at the start, in the middle and at the end
    std::vector<zmq::message_t> emptyParts = getParts({"", "middle", "", "end", ""});
    REQUIRE(zmq::send_multipart(sender, emptyParts).has_value());
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"", "middle", "", "end", ""}));

    // a message of one empty frame is a message
    std::vector<zmq::message_t> singleEmpty = getParts({""});
    REQUIRE(zmq::send_multipart(sender, singleEmpty).has_value());
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(received.size() == static_cast<size_t>(1));
    REQUIRE(received.at(0).empty());
    REQUIRE_FALSE(received.at(0).more());
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Multipart message crosses TCP with an empty, a short and a long frame",
                 "[ApiMultipart][testOverTcp]")
{
    // connect over TCP
    zmq::socket_t receiver = openSocket(zmq::socket_type::pull);
    zmq::socket_t sender = openSocket(zmq::socket_type::push);
    receiver.bind(TestSupport::getWildcardEndpoint());
    sender.connect(receiver.get(zmq::sockopt::last_endpoint));

    // frames of zero, one and many bytes
    const std::string longText(Settings::MaximumMessageSize, 'z');
    std::vector<zmq::message_t> parts = getParts({"", "x", longText});
    REQUIRE(zmq::send_multipart(sender, parts).has_value());
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(receiver, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"", "x", longText}));
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Request through a router carries the routing id and the empty delimiter",
                 "[ApiMultipart][testRequestEnvelope]")
{
    // a request socket without its own routing id talks to a router
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    connectPair(router, requester, "request-envelope");
    REQUIRE(
        requester.send(zmq::message_t(std::string("question")), zmq::send_flags::none).has_value());

    // the router sees routing id, empty delimiter and body
    std::vector<zmq::message_t> request;
    REQUIRE(receiveParts(router, request));
    REQUIRE(request.size() == static_cast<size_t>(3));
    REQUIRE(request.at(1).empty());
    REQUIRE(request.at(2).to_string() == "question");

    // the id that ZeroMQ made up is five bytes: a zero byte and a number of four bytes
    REQUIRE(request.at(0).size() == GeneratedIdSize);
    REQUIRE(request.at(0).data<uint8_t>()[0] == static_cast<uint8_t>(0));

    // the router answers with the same envelope, the request socket gives only the body to its caller
    std::vector<zmq::message_t> reply;
    reply.emplace_back(request.at(0).data(), request.at(0).size());
    reply.emplace_back();
    reply.emplace_back(std::string("answer"));
    REQUIRE(zmq::send_multipart(router, reply).has_value());
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(requester, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"answer"}));

    // a second request socket has another generated id
    zmq::socket_t otherRequester = openSocket(zmq::socket_type::req);
    otherRequester.connect(router.get(zmq::sockopt::last_endpoint));
    REQUIRE(otherRequester.send(zmq::message_t(std::string("question")), zmq::send_flags::none)
                .has_value());
    std::vector<zmq::message_t> otherRequest;
    REQUIRE(receiveParts(router, otherRequest));
    REQUIRE(otherRequest.at(0).size() == GeneratedIdSize);
    REQUIRE_FALSE(otherRequest.at(0) == request.at(0));
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Routing id that a socket chooses replaces the generated one",
                 "[ApiMultipart][testChosenRoutingId]")
{
    // a request socket with a chosen id
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    requester.set(zmq::sockopt::routing_id, "client-A");
    connectPair(router, requester, "chosen-routing-id");
    REQUIRE(requester.send(zmq::message_t(std::string("hello")), zmq::send_flags::none).has_value());

    // the router sees the chosen id
    std::vector<zmq::message_t> request;
    REQUIRE(receiveParts(router, request));
    REQUIRE(request.at(0).to_string() == "client-A");

    // a dealer with a binary id works the same way and sends its own delimiter
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    const std::string binaryId("\x01\x02\x03", 3);
    dealer.set(zmq::sockopt::routing_id, binaryId);
    dealer.connect(router.get(zmq::sockopt::last_endpoint));
    std::vector<zmq::message_t> dealerParts = getParts({"", "from a dealer"});
    REQUIRE(zmq::send_multipart(dealer, dealerParts).has_value());
    REQUIRE(receiveParts(router, request));
    REQUIRE(request.size() == static_cast<size_t>(3));
    REQUIRE(request.at(0).to_string() == binaryId);
    REQUIRE(request.at(1).empty());
    REQUIRE(request.at(2).to_string() == "from a dealer");
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Reply socket strips the envelope and puts it back on the reply",
                 "[ApiMultipart][testReplyEnvelope]")
{
    // a dealer sends the delimiter that a request socket would add
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    connectPair(replier, dealer, "reply-envelope");
    std::vector<zmq::message_t> request = getParts({"", "request"});
    REQUIRE(zmq::send_multipart(dealer, request).has_value());

    // the reply socket hands over the body only
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(replier, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"request"}));

    // its reply goes back with the delimiter
    REQUIRE(
        replier.send(zmq::message_t(std::string("response")), zmq::send_flags::none).has_value());
    REQUIRE(receiveParts(dealer, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"", "response"}));
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Reply socket drops a request without the empty delimiter",
                 "[ApiMultipart][testMissingDelimiter]")
{
    // a dealer sends a message with no delimiter, then one with a delimiter
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    connectPair(replier, dealer, "missing-delimiter");
    std::vector<zmq::message_t> bodyOnly = getParts({"no delimiter"});
    REQUIRE(zmq::send_multipart(dealer, bodyOnly).has_value());
    std::vector<zmq::message_t> twoFrames = getParts({"first", "second"});
    REQUIRE(zmq::send_multipart(dealer, twoFrames).has_value());
    std::vector<zmq::message_t> valid = getParts({"", "valid"});
    REQUIRE(zmq::send_multipart(dealer, valid).has_value());

    // only the valid request arrives, the others are lost without a message to anyone
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(replier, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"valid"}));
}

TEST_CASE_METHOD(TestApiMultipart,
                 "Router gives a dealer the frames after the routing id",
                 "[ApiMultipart][testRouterDealer]")
{
    // a dealer with a known id
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::routing_id, "worker-1");
    connectPair(router, dealer, "router-dealer");
    REQUIRE(dealer.send(zmq::message_t(std::string("ready")), zmq::send_flags::none).has_value());

    // the router sees two frames: id and body
    std::vector<zmq::message_t> received;
    REQUIRE(receiveParts(router, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"worker-1", "ready"}));

    // the router sends three frames to the id, the dealer gets the last two
    std::vector<zmq::message_t> reply = getParts({"worker-1", "task", "payload"});
    REQUIRE(zmq::send_multipart(router, reply).has_value());
    REQUIRE(receiveParts(dealer, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"task", "payload"}));
}
