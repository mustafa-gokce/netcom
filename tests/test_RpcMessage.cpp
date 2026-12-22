#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageWriter.h"
#include "../message/include/RpcMessage.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace netcom;

class TestRpcMessage
{
public:
    /*
     * RPC message test fixture with a DEALER client and a ROUTER server on an in-process endpoint.
     */
    TestRpcMessage()
        : context(nullptr)
        , serverSocket(nullptr)
        , clientSocket(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize server socket
        this->serverSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::ROUTER, "server"));

        // initialize client socket
        this->clientSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::DEALER, "client"));
    }
    ~TestRpcMessage()
    {
        // close client socket
        this->clientSocket.reset(nullptr);

        // close server socket
        this->serverSocket.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get the MessagePack bytes of an array of unsigned integers.
     */
    [[nodiscard]] static std::vector<uint8_t> getArrayBytes(const std::vector<uint64_t> &values)
    {
        // the header and every value
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(static_cast<uint32_t>(values.size()));
        std::for_each(values.cbegin(), values.cend(), [&messageWriter](const uint64_t value) {
            messageWriter.writeUint(value);
        });
        return messageWriter.getBytes();
    }

    /*
     * Get the MessagePack bytes of one unsigned integer.
     */
    [[nodiscard]] static std::vector<uint8_t> getUintBytes(const uint64_t value)
    {
        // the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeUint(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a message as one frame.
     */
    [[nodiscard]] static zmq::message_t getFrame(const std::vector<uint8_t> &bytes)
    {
        // copy the bytes
        return zmq::message_t(bytes.data(), bytes.size());
    }

    /*
     * Feed a stream to a stream reader in chunks of the given sizes and get every message that it finds.
     */
    [[nodiscard]] static std::vector<std::vector<uint8_t>> getStreamMessages(
        const std::vector<uint8_t> &stream, const std::function<size_t()> &getChunkSize)
    {
        // take the messages after every chunk, as a receive loop does
        RpcMessage::RpcStreamReader rpcStreamReader;
        std::vector<std::vector<uint8_t>> messages;
        size_t offset = 0;
        while (offset < stream.size()) {
            const size_t chunkSize = std::min(getChunkSize(), stream.size() - offset);
            rpcStreamReader.feed(stream.data() + offset, chunkSize);
            offset += chunkSize;
            std::vector<uint8_t> messageBytes;
            while (rpcStreamReader.next(messageBytes) == Definitions::MessageStatusType::DECODED) {
                messages.push_back(messageBytes);
            }
        }

        // nothing may stay behind
        if (rpcStreamReader.getBufferedSize() != 0) {
            return {};
        }
        return messages;
    }

    /*
     * Wait until the socket receives a message.
     */
    [[nodiscard]] static bool receiveMessage(Socket::Socket &socket,
                                             std::vector<zmq::message_t> &frames)
    {
        // poll the socket without blocking until it delivers
        return TestSupport::waitFor([&socket, &frames]() {
            return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });
    }

    // delete copy and move operators
    TestRpcMessage(const TestRpcMessage &other) = delete;
    TestRpcMessage &operator=(const TestRpcMessage &other) = delete;
    TestRpcMessage(TestRpcMessage &&other) noexcept = delete;
    TestRpcMessage &operator=(TestRpcMessage &&other) noexcept = delete;

protected:
    std::unique_ptr<Context::Context> context;    // context of the sockets
    std::unique_ptr<Socket::Socket> serverSocket; // ROUTER socket that answers the calls
    std::unique_ptr<Socket::Socket> clientSocket; // DEALER socket that calls
};

TEST_CASE_METHOD(TestRpcMessage,
                 "Request is the array of type 0, message id, method and params",
                 "[RpcMessage][testRequest]")
{
    // build a request of sum with three params
    const RpcMessage::RpcRequest request(1, "sum", getArrayBytes({1, 2, 3}));
    REQUIRE(request.getValid());
    REQUIRE(TestSupport::getHexText(request.getBytes()) == "94 00 01 A3 73 75 6D 93 01 02 03");

    // decode it again
    const RpcMessage::RpcRequest received(request.getBytes().data(), request.getBytes().size());
    REQUIRE(received.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(received.getMessageId() == static_cast<uint32_t>(1));
    REQUIRE(received.getMethod() == "sum");
    REQUIRE(received.getParams() == getArrayBytes({1, 2, 3}));

    // the largest message id of msgpack-rpc is the largest unsigned 32-bit integer
    const RpcMessage::RpcRequest largest(0xFFFFFFFF, "sum", getArrayBytes(std::vector<uint64_t>()));
    REQUIRE(TestSupport::getHexText(largest.getBytes()) == "94 00 CE FF FF FF FF A3 73 75 6D 90");
}

TEST_CASE_METHOD(TestRpcMessage,
                 "Response carries a result or an error in the error model of netcom",
                 "[RpcMessage][testResponse]")
{
    // a result with nil as error
    const RpcMessage::RpcResponse success(1, RpcMessage::getNilBytes(), getUintBytes(6));
    REQUIRE(success.getValid());
    REQUIRE(TestSupport::getHexText(success.getBytes()) == "94 01 01 C0 06");
    REQUIRE_FALSE(success.getFailed());

    // a status of netcom as error with nil as result, the form [type, message] of Neovim's errors
    const RpcMessage::RpcResponse failure(3,
                                          Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(failure.getValid());
    REQUIRE(TestSupport::getHexText(failure.getBytes()).substr(0, 23) == "94 01 03 92 09 B8 55 4E");
    const RpcMessage::RpcResponse receivedFailure(failure.getBytes().data(),
                                                  failure.getBytes().size());
    REQUIRE(receivedFailure.getFailed());
    REQUIRE(receivedFailure.getError()
            == RpcMessage::getErrorBytes(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE));
    REQUIRE(receivedFailure.getErrorCode()
            == static_cast<uint64_t>(Definitions::fromMessageStatusType(
                Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE)));
    REQUIRE(receivedFailure.getErrorText() == "UNSUPPORTED_MESSAGE_TYPE");
    REQUIRE(receivedFailure.getResult() == RpcMessage::getNilBytes());

    // an error of Neovim, [0, "Invalid method: foo"], gives its code and text as well
    const std::vector<uint8_t> editorError = {0x94, 0x01, 0x07, 0x92, 0x00, 0xB3, 'I', 'n', 'v',
                                              'a',  'l',  'i',  'd',  ' ',  'm',  'e', 't', 'h',
                                              'o',  'd',  ':',  ' ',  'f',  'o',  'o', 0xC0};
    const RpcMessage::RpcResponse editorFailure(editorError.data(), editorError.size());
    REQUIRE(editorFailure.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(editorFailure.getFailed());
    REQUIRE(editorFailure.getErrorCode() == static_cast<uint64_t>(0));
    REQUIRE(editorFailure.getErrorText() == "Invalid method: foo");

    // an error of another form is a failure without code and text
    const std::vector<uint8_t> textError = {0x94, 0x01, 0x08, 0xA3, 'b', 'a', 'd', 0xC0};
    const RpcMessage::RpcResponse textFailure(textError.data(), textError.size());
    REQUIRE(textFailure.getFailed());
    REQUIRE(textFailure.getErrorCode() == static_cast<uint64_t>(0));
    REQUIRE(textFailure.getErrorText().empty());
}

TEST_CASE_METHOD(TestRpcMessage,
                 "Notification is the array of type 2, method and params",
                 "[RpcMessage][testNotification]")
{
    // build and decode a notification
    const RpcMessage::RpcNotification notification("tick", getArrayBytes({5}));
    REQUIRE(TestSupport::getHexText(notification.getBytes()) == "93 02 A4 74 69 63 6B 91 05");
    const RpcMessage::RpcNotification received(notification.getBytes().data(),
                                               notification.getBytes().size());
    REQUIRE(received.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(received.getMethod() == "tick");
    REQUIRE(received.getParams() == getArrayBytes({5}));
}

TEST_CASE_METHOD(TestRpcMessage,
                 "Type of a message is read from its array header and first element",
                 "[RpcMessage][getRpcMessageType]")
{
    // the three forms in their smallest formats
    const RpcMessage::RpcRequest request(1, "sum", getArrayBytes(std::vector<uint64_t>()));
    const RpcMessage::RpcResponse response(1, RpcMessage::getNilBytes(), getUintBytes(0));
    const RpcMessage::RpcNotification notification("tick", getArrayBytes(std::vector<uint64_t>()));
    REQUIRE(RpcMessage::getRpcMessageType(request.getBytes().data(), request.getBytes().size())
            == RpcMessage::RpcMessageType::REQUEST);
    REQUIRE(RpcMessage::getRpcMessageType(response.getBytes().data(), response.getBytes().size())
            == RpcMessage::RpcMessageType::RESPONSE);
    REQUIRE(RpcMessage::getRpcMessageType(notification.getBytes().data(),
                                          notification.getBytes().size())
            == RpcMessage::RpcMessageType::NOTIFICATION);

    // an array 16 header and a type in a uint 8 are wider forms of the same request
    const std::vector<uint8_t> wide = {0xDC, 0x00, 0x04, 0xCC, 0x00, 0x01, 0xA1, 0x66, 0x90};
    REQUIRE(RpcMessage::getRpcMessageType(wide.data(), wide.size())
            == RpcMessage::RpcMessageType::REQUEST);
    const RpcMessage::RpcRequest wideRequest(wide.data(), wide.size());
    REQUIRE(wideRequest.getMessageStatusType() == Definitions::MessageStatusType::DECODED);

    // a wrong field count, an unknown type, a map and no bytes are no msgpack-rpc message
    const std::vector<uint8_t> shortRequest = {0x93, 0x00, 0x01, 0xA1, 0x66};
    const std::vector<uint8_t> unknownType = {0x93, 0x03, 0xA1, 0x66, 0x90};
    const std::vector<uint8_t> map = {0x81, 0x00, 0x00};
    REQUIRE(RpcMessage::getRpcMessageType(shortRequest.data(), shortRequest.size())
            == RpcMessage::RpcMessageType::UNKNOWN);
    REQUIRE(RpcMessage::getRpcMessageType(unknownType.data(), unknownType.size())
            == RpcMessage::RpcMessageType::UNKNOWN);
    REQUIRE(RpcMessage::getRpcMessageType(map.data(), map.size())
            == RpcMessage::RpcMessageType::UNKNOWN);
    REQUIRE(RpcMessage::getRpcMessageType(nullptr, 0) == RpcMessage::RpcMessageType::UNKNOWN);
}

TEST_CASE_METHOD(TestRpcMessage,
                 "Message that breaks the form of msgpack-rpc is refused",
                 "[RpcMessage][testRefusals]")
{
    // params must be one array when a request is built
    const RpcMessage::RpcRequest scalarParams(1, "sum", getUintBytes(1));
    REQUIRE(scalarParams.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(scalarParams.getBytes().empty());
    std::vector<uint8_t> twoArrays = getArrayBytes({1});
    twoArrays.push_back(0x90);
    const RpcMessage::RpcNotification trailingParams("tick", twoArrays);
    REQUIRE(trailingParams.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a response of a result that is no object is not built
    const RpcMessage::RpcResponse noResult(1, RpcMessage::getNilBytes(), std::vector<uint8_t>());
    REQUIRE(noResult.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE_FALSE(noResult.getFailed());

    // a call that succeeds and fails at once is no response
    const RpcMessage::RpcResponse bothFilled(1,
                                             RpcMessage::getErrorBytes(
                                                 Definitions::MessageStatusType::BUSY),
                                             getUintBytes(5));
    REQUIRE(bothFilled.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(bothFilled.getBytes().empty());

    // params at the depth limit are one level too deep inside a message, no receiver would read it
    std::vector<uint8_t> deepParams(Settings::MaximumNestingDepth - 1, 0x91);
    deepParams.push_back(0x90);
    const RpcMessage::RpcRequest tooDeep(1, "sum", deepParams);
    REQUIRE(tooDeep.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(tooDeep.getBytes().empty());
    deepParams.erase(deepParams.begin());
    const RpcMessage::RpcRequest deepest(1, "sum", deepParams);
    REQUIRE(deepest.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(RpcMessage::RpcRequest(deepest.getBytes().data(), deepest.getBytes().size()).getValid());

    // the bytes of one form are no message of another
    const RpcMessage::RpcResponse response(1, RpcMessage::getNilBytes(), getUintBytes(0));
    const RpcMessage::RpcRequest notRequest(response.getBytes().data(), response.getBytes().size());
    REQUIRE(notRequest.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a message id above 32 bits, params that are no array and a fifth field are refused
    const std::vector<uint8_t> wideMessageId
        = {0x94, 0x00, 0xCF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xA1, 0x66, 0x90};
    const std::vector<uint8_t> scalarParamsBytes = {0x94, 0x00, 0x01, 0xA1, 0x66, 0x01};
    const std::vector<uint8_t> fiveFields = {0x95, 0x00, 0x01, 0xA1, 0x66, 0x90, 0xC0};
    REQUIRE(RpcMessage::RpcRequest(wideMessageId.data(), wideMessageId.size()).getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(RpcMessage::RpcRequest(scalarParamsBytes.data(), scalarParamsBytes.size())
                .getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(RpcMessage::RpcRequest(fiveFields.data(), fiveFields.size()).getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a message that ends early keeps the reason of the reader
    const RpcMessage::RpcRequest request(1, "sum", getArrayBytes({1, 2}));
    const RpcMessage::RpcRequest truncated(request.getBytes().data(), request.getBytes().size() - 1);
    REQUIRE(truncated.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
}

TEST_CASE_METHOD(
    TestRpcMessage,
    "Responses that arrive out of order over DEALER and ROUTER are matched by message id",
    "[RpcMessage][testOutOfOrder]")
{
    // join the client and the server
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("rpc");
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the client sends three requests, each in one frame
    static constexpr uint32_t requestCount = 3;
    for (uint32_t messageId = 1; messageId <= requestCount; ++messageId) {
        const RpcMessage::RpcRequest request(messageId, "square", getArrayBytes({messageId}));
        std::vector<zmq::message_t> frames;
        frames.push_back(getFrame(request.getBytes()));
        REQUIRE(clientSocket->send(frames, false) == Definitions::SocketStatusType::SENT);
    }

    // the server reads all three, the ROUTER puts the routing id in front
    std::vector<std::string> routingIds;
    std::vector<RpcMessage::RpcRequest> receivedRequests;
    while (receivedRequests.size() < requestCount) {
        std::vector<zmq::message_t> frames;
        REQUIRE(receiveMessage(*serverSocket, frames));
        REQUIRE(frames.size() == static_cast<size_t>(2));
        routingIds.push_back(frames.at(0).to_string());
        receivedRequests.emplace_back(frames.at(1).data<uint8_t>(), frames.at(1).size());
    }

    // the server answers the last request first
    for (size_t index = receivedRequests.size(); index > 0; --index) {
        const RpcMessage::RpcRequest &request = receivedRequests.at(index - 1);
        REQUIRE(request.getValid());
        const uint64_t square = static_cast<uint64_t>(request.getMessageId())
                                * request.getMessageId();
        const RpcMessage::RpcResponse response(request.getMessageId(),
                                               RpcMessage::getNilBytes(),
                                               getUintBytes(square));
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingIds.at(index - 1).data(), routingIds.at(index - 1).size());
        frames.push_back(getFrame(response.getBytes()));
        REQUIRE(serverSocket->send(frames, false) == Definitions::SocketStatusType::SENT);
    }

    // the client matches each result to its call by the message id
    std::vector<uint32_t> arrivalOrder;
    std::map<uint32_t, std::vector<uint8_t>> results;
    while (results.size() < requestCount) {
        std::vector<zmq::message_t> frames;
        REQUIRE(receiveMessage(*clientSocket, frames));
        REQUIRE(frames.size() == static_cast<size_t>(1));
        const RpcMessage::RpcResponse response(frames.at(0).data<uint8_t>(), frames.at(0).size());
        REQUIRE(response.getValid());
        arrivalOrder.push_back(response.getMessageId());
        results[response.getMessageId()] = response.getResult();
    }
    REQUIRE(arrivalOrder == std::vector<uint32_t>({3, 2, 1}));
    REQUIRE(results.at(1) == getUintBytes(1));
    REQUIRE(results.at(2) == getUintBytes(4));
    REQUIRE(results.at(3) == getUintBytes(9));
}

TEST_CASE_METHOD(TestRpcMessage,
                 "Stream reader finds whole messages in chunks of any size",
                 "[RpcMessage][RpcStreamReader][testChunks]")
{
    // three messages back to back, as a TCP connection carries them
    const std::vector<uint8_t> noParams = getArrayBytes(std::vector<uint64_t>());
    const RpcMessage::RpcRequest request(7, "nvim_get_api_info", noParams);
    const RpcMessage::RpcNotification notification("netcom", getArrayBytes({1, 2}));
    const RpcMessage::RpcResponse response(7, RpcMessage::getNilBytes(), getArrayBytes({3, 4}));
    std::vector<uint8_t> stream = request.getBytes();
    stream.insert(stream.end(), notification.getBytes().cbegin(), notification.getBytes().cend());
    stream.insert(stream.end(), response.getBytes().cbegin(), response.getBytes().cend());
    const std::vector<std::vector<uint8_t>> expected = {request.getBytes(),
                                                        notification.getBytes(),
                                                        response.getBytes()};

    // one byte at a time and random chunks give the same messages
    REQUIRE(getStreamMessages(stream, []() noexcept { return static_cast<size_t>(1); }) == expected);
    std::mt19937 generator(42);
    std::uniform_int_distribution<size_t> chunkSizes(1, 9);
    REQUIRE(getStreamMessages(stream, [&generator, &chunkSizes]() { return chunkSizes(generator); })
            == expected);
}

TEST_CASE_METHOD(TestRpcMessage,
                 "Stream reader ends the stream at bytes that are no msgpack-rpc message",
                 "[RpcMessage][RpcStreamReader][testRefusals]")
{
    // the never used byte 0xC1 is malformed, and the refusal stays until clear
    RpcMessage::RpcStreamReader rpcStreamReader;
    const std::vector<uint8_t> malformed = {0xC1, 0x93, 0x02, 0xA1, 0x66, 0x90};
    rpcStreamReader.feed(malformed.data(), malformed.size());
    std::vector<uint8_t> messageBytes;
    REQUIRE(rpcStreamReader.next(messageBytes) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(rpcStreamReader.next(messageBytes) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the peer goes on sending, the refused stream keeps none of its bytes
    const std::vector<uint8_t> moreBytes(1000, 0x00);
    rpcStreamReader.feed(moreBytes.data(), moreBytes.size());
    REQUIRE(rpcStreamReader.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(rpcStreamReader.next(messageBytes) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    rpcStreamReader.clear();
    REQUIRE(rpcStreamReader.next(messageBytes) == Definitions::MessageStatusType::TRUNCATED);

    // a MessagePack object of another shape is refused
    const std::vector<uint8_t> map = {0x81, 0x00, 0x00};
    rpcStreamReader.feed(map.data(), map.size());
    REQUIRE(rpcStreamReader.next(messageBytes)
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);

    // a message that does not end within the maximum message size is refused before it is complete
    MessageInspector::MessageLimits smallLimits;
    smallLimits.maximumMessageSize = 16;
    RpcMessage::RpcStreamReader smallReader(smallLimits);
    const RpcMessage::RpcNotification large("netcom",
                                            getArrayBytes({1, 2, 3, 4, 5, 6, 7, 8, 9, 10}));
    REQUIRE(large.getBytes().size() > smallLimits.maximumMessageSize);
    smallReader.feed(large.getBytes().data(), smallLimits.maximumMessageSize - 1);
    REQUIRE(smallReader.next(messageBytes) == Definitions::MessageStatusType::TRUNCATED);
    smallReader.feed(large.getBytes().data() + smallLimits.maximumMessageSize - 1, 1);
    REQUIRE(smallReader.next(messageBytes) == Definitions::MessageStatusType::TOO_LARGE);
}
