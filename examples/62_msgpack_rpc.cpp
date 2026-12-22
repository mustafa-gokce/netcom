#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <msgpack.hpp>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"
#include "../message/include/RpcMessage.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

/*
 * Print a check line with PASS or FAIL and get whether it passed.
 */
[[nodiscard]] bool printCheck(bool passed, const std::string &text);

/*
 * Get the MessagePack bytes of params of unsigned integers.
 */
[[nodiscard]] std::vector<uint8_t> getUintParams(const std::vector<uint64_t> &values);

/*
 * Get the MessagePack bytes of params of strings.
 */
[[nodiscard]] std::vector<uint8_t> getStringParams(const std::vector<std::string> &values);

/*
 * Answer a call of the service: sum adds unsigned integers and upper writes one string in upper case.
 * An unknown method gets UNSUPPORTED_MESSAGE_TYPE and params of another shape MALFORMED_PAYLOAD.
 */
[[nodiscard]] netcom::RpcMessage::RpcResponse getServiceResponse(
    const netcom::RpcMessage::RpcRequest &rpcRequest);

/*
 * Get a response as text: its error code and text, or the bytes of its result.
 */
[[nodiscard]] std::string getResponseText(const netcom::RpcMessage::RpcResponse &rpcResponse);

/*
 * Get the three calls of the self-test: a sum, an upper and a method that the service does not have.
 */
[[nodiscard]] std::vector<netcom::RpcMessage::RpcRequest> getSelfTestRequests();

/*
 * Check the responses of the self-test calls, matched to their calls by message id.
 */
[[nodiscard]] bool checkSelfTestResponses(
    const std::map<uint32_t, netcom::RpcMessage::RpcResponse> &rpcResponses);

/*
 * Run the self-test calls over DEALER and ROUTER, the server answers the last call first.
 * Get whether every response matched its call.
 */
[[nodiscard]] bool runDealerRouter(netcom::Context::Context &context,
                                   const netcom::Clock::Clock &clock);

/*
 * Body of the server thread of the STREAM self-test: a raw TCP peer that speaks msgpack-rpc as Neovim does.
 * It binds a free port of the loopback address and hands out its endpoint, empty when it can not bind.
 * It answers each request in two chunks, so the client must join the bytes of a message again.
 */
void runStreamServer(netcom::Context::Context &context,
                     std::promise<std::string> &endpointPromise,
                     const std::atomic<bool> &stopRequested);

/*
 * Connect a STREAM socket to a TCP endpoint and wait for the empty message that tells the connection.
 * Get false when no peer accepts the connection before the deadline.
 */
[[nodiscard]] bool connectStream(netcom::Socket::Socket &socket,
                                 const std::string &endpoint,
                                 const netcom::Clock::Clock &clock,
                                 std::chrono::milliseconds deadline,
                                 std::string &routingId);

/*
 * Send a request over a STREAM connection and read until its response arrives, both within the limits of the reader.
 * The notifications that arrive before the response are kept.
 * Get false when the stream breaks, a response to no call arrives or none arrives before the deadline.
 */
[[nodiscard]] bool callOverStream(netcom::Socket::Socket &socket,
                                  const std::string &routingId,
                                  const netcom::RpcMessage::RpcRequest &rpcRequest,
                                  netcom::RpcMessage::RpcStreamReader &rpcStreamReader,
                                  const netcom::MessageInspector::MessageLimits &messageLimits,
                                  const netcom::Clock::Clock &clock,
                                  std::chrono::milliseconds deadline,
                                  std::vector<uint8_t> &responseBytes,
                                  std::vector<netcom::RpcMessage::RpcNotification> &rpcNotifications);

/*
 * Run the self-test calls over STREAM against the own STREAM server, one call after another.
 * Get whether every response matched its call.
 */
[[nodiscard]] bool runStream(netcom::Context::Context &context, const netcom::Clock::Clock &clock);

/*
 * Read the channel id and the number of API functions from the result of nvim_get_api_info.
 */
[[nodiscard]] bool readApiInfo(const std::vector<uint8_t> &result,
                               const netcom::MessageInspector::MessageLimits &messageLimits,
                               uint64_t &channelId,
                               size_t &functionCount);

/*
 * Call Neovim at its --listen address: nvim_get_api_info, an rpcnotify back to this channel and a wrong command.
 * Get the exit code, skipped with 0 when no Neovim listens.
 */
[[nodiscard]] int runEditor(netcom::Context::Context &context,
                            const netcom::Clock::Clock &clock,
                            const std::string &endpoint);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_62_msgpack_rpc", "");
    commandLine
        .addTextOption("--nvim",
                       "ADDRESS:PORT",
                       "call Neovim at the address of nvim --listen instead of the self-test",
                       "");
    commandLine.addNote(
        "Without options three calls go to the own server over DEALER and ROUTER, then "
        "over STREAM.");
    commandLine.addNote(
        "--nvim 127.0.0.1:5655 needs nvim --headless --listen 127.0.0.1:5655 first.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the address of Neovim is an IPv4 address and a port
    Context::Context context;
    const HostClock::HostClock clock;
    if (commandLine.getGiven("--nvim")) {
        const std::string editorAddress = commandLine.getText("--nvim");
        const size_t separator = editorAddress.rfind(':');
        uint16_t port = 0;
        if (separator == std::string::npos
            || !Utils::parseUint16(editorAddress.substr(separator + 1), port) || port == 0) {
            return commandLine.refuse("--nvim needs ADDRESS:PORT, such as 127.0.0.1:"
                                      + std::to_string(Settings::EDITOR_RPC_PORT));
        }
        return runEditor(context,
                         clock,
                         Endpoint::getTcpEndpoint(editorAddress.substr(0, separator), port));
    }

    // the same calls over DEALER and ROUTER, then over a raw TCP byte stream
    bool passed = runDealerRouter(context, clock);
    passed &= runStream(context, clock);

    // the result of every check
    Utils::printLine(passed ? "every check passed" : "a check failed");
    return passed ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

bool printCheck(const bool passed, const std::string &text)
{
    // one line per check
    netcom::Utils::printLine(std::string(passed ? "PASS " : "FAIL ") + text);
    return passed;
}

std::vector<uint8_t> getUintParams(const std::vector<uint64_t> &values)
{
    using namespace netcom;

    // the header and every value
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(values.size()));
    std::for_each(values.cbegin(), values.cend(), [&messageWriter](const uint64_t value) {
        messageWriter.writeUint(value);
    });
    return messageWriter.getBytes();
}

std::vector<uint8_t> getStringParams(const std::vector<std::string> &values)
{
    using namespace netcom;

    // the header and every value
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(values.size()));
    std::for_each(values.cbegin(), values.cend(), [&messageWriter](const std::string &value) {
        messageWriter.writeString(value);
    });
    return messageWriter.getBytes();
}

netcom::RpcMessage::RpcResponse getServiceResponse(const netcom::RpcMessage::RpcRequest &rpcRequest)
{
    using namespace netcom;

    // the service has two methods
    const std::string method = rpcRequest.getMethod();
    if (method != "sum" && method != "upper") {
        return RpcMessage::RpcResponse(rpcRequest.getMessageId(),
                                       Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    }

    // params are an array
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> params;
    if (messageReader.open(rpcRequest.getParams().data(), rpcRequest.getParams().size())
            != Definitions::MessageStatusType::DECODED
        || !MessageReader::readArray(messageReader.getObject(), 0, params)) {
        return RpcMessage::RpcResponse(rpcRequest.getMessageId(),
                                       Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }

    // sum adds every param, which must be an unsigned integer
    MessageWriter::MessageWriter resultWriter;
    if (method == "sum") {
        uint64_t sum = 0;
        const bool added = std::all_of(params.cbegin(),
                                       params.cend(),
                                       [&sum](const msgpack::object &param) {
                                           uint64_t value = 0;
                                           const bool read = MessageReader::readUint64(param, value);
                                           sum += value;
                                           return read;
                                       });
        if (!added) {
            return RpcMessage::RpcResponse(rpcRequest.getMessageId(),
                                           Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }
        resultWriter.writeUint(sum);
        return RpcMessage::RpcResponse(rpcRequest.getMessageId(),
                                       RpcMessage::getNilBytes(),
                                       resultWriter.getBytes());
    }

    // upper takes exactly one string
    std::string text;
    if (params.size() != 1
        || !MessageReader::readString(params.front(), Settings::MaximumStringSize, text)) {
        return RpcMessage::RpcResponse(rpcRequest.getMessageId(),
                                       Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }
    std::transform(text.begin(), text.end(), text.begin(), [](const char character) {
        return static_cast<char>(std::toupper(static_cast<uint8_t>(character)));
    });
    resultWriter.writeString(text);
    return RpcMessage::RpcResponse(rpcRequest.getMessageId(),
                                   RpcMessage::getNilBytes(),
                                   resultWriter.getBytes());
}

std::string getResponseText(const netcom::RpcMessage::RpcResponse &rpcResponse)
{
    using namespace netcom;

    // a failed call shows its error
    if (rpcResponse.getFailed()) {
        return "error [" + std::to_string(rpcResponse.getErrorCode()) + ", "
               + rpcResponse.getErrorText() + "]";
    }

    // expose the bytes of the result
    return "result "
           + Utils::getHexText(rpcResponse.getResult().data(), rpcResponse.getResult().size());
}

std::vector<netcom::RpcMessage::RpcRequest> getSelfTestRequests()
{
    using namespace netcom;

    // three calls with the message ids 1, 2 and 3
    std::vector<RpcMessage::RpcRequest> rpcRequests;
    rpcRequests.emplace_back(1, "sum", getUintParams({1, 2, 3}));
    rpcRequests.emplace_back(2, "upper", getStringParams({"netcom"}));
    rpcRequests.emplace_back(3, "missing", getUintParams(std::vector<uint64_t>()));
    return rpcRequests;
}

bool checkSelfTestResponses(const std::map<uint32_t, netcom::RpcMessage::RpcResponse> &rpcResponses)
{
    using namespace netcom;

    // every call must have its response
    static constexpr uint32_t sumMessageId = 1;
    static constexpr uint32_t upperMessageId = 2;
    static constexpr uint32_t missingMessageId = 3;
    if (rpcResponses.count(sumMessageId) == 0 || rpcResponses.count(upperMessageId) == 0
        || rpcResponses.count(missingMessageId) == 0) {
        return false;
    }

    // the sum is 6, the upper text NETCOM and the missing method an error of netcom
    MessageWriter::MessageWriter sumWriter;
    sumWriter.writeUint(6);
    MessageWriter::MessageWriter upperWriter;
    upperWriter.writeString("NETCOM");
    const RpcMessage::RpcResponse &missingResponse = rpcResponses.at(missingMessageId);
    return rpcResponses.at(sumMessageId).getResult() == sumWriter.getBytes()
           && rpcResponses.at(upperMessageId).getResult() == upperWriter.getBytes()
           && missingResponse.getFailed()
           && missingResponse.getErrorCode()
                  == Definitions::fromMessageStatusType(
                      Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
}

bool runDealerRouter(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the server binds a wildcard port of the loopback address and the client connects
    static constexpr std::chrono::milliseconds callTimeout = 5 * 1000ms;
    Utils::printLine("== DEALER and ROUTER, one message per frame");
    Socket::Socket server(context, Definitions::SocketType::ROUTER, "server");
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    if (server.open() != Definitions::SocketStatusType::OPENED
        || server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND
        || client.open() != Definitions::SocketStatusType::OPENED
        || client.connect(server.getLastEndpoint()) != Definitions::SocketStatusType::CONNECTED) {
        return printCheck(false, "the DEALER client and the ROUTER server can not join");
    }

    // the client sends the three calls and a notification that gets no response
    const std::vector<RpcMessage::RpcRequest> rpcRequests = getSelfTestRequests();
    std::vector<std::vector<uint8_t>> outgoingMessages;
    std::transform(rpcRequests.cbegin(),
                   rpcRequests.cend(),
                   std::back_inserter(outgoingMessages),
                   [](const RpcMessage::RpcRequest &rpcRequest) { return rpcRequest.getBytes(); });
    outgoingMessages.push_back(
        RpcMessage::RpcNotification("log", getStringParams({"three calls sent"})).getBytes());
    const bool sent = std::all_of(outgoingMessages.cbegin(),
                                  outgoingMessages.cend(),
                                  [&client](const std::vector<uint8_t> &bytes) {
                                      std::vector<zmq::message_t> frames;
                                      frames.emplace_back(bytes.data(), bytes.size());
                                      return client.send(frames, false)
                                             == Definitions::SocketStatusType::SENT;
                                  });
    Utils::printLine("client: sent the calls 1 sum [1, 2, 3], 2 upper [\"netcom\"], 3 missing [] "
                     "and the notification log");

    // the server reads the calls and the notification, a ROUTER puts the routing id in front
    const std::chrono::milliseconds deadline = clock.getTime() + callTimeout;
    std::vector<std::string> routingIds;
    std::vector<RpcMessage::RpcRequest> receivedRequests;
    bool notified = false;
    while (sent && (receivedRequests.size() < rpcRequests.size() || !notified)
           && clock.getTime() < deadline) {
        // a message of two frames must wait
        std::vector<zmq::message_t> frames;
        if (server.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 2) {
            std::this_thread::sleep_for(1ms);
            continue;
        }

        // a notification is handled without a response
        const RpcMessage::RpcMessageType rpcMessageType
            = RpcMessage::getRpcMessageType(frames.at(1).data<uint8_t>(), frames.at(1).size());
        if (rpcMessageType == RpcMessage::RpcMessageType::NOTIFICATION) {
            const RpcMessage::RpcNotification rpcNotification(frames.at(1).data<uint8_t>(),
                                                              frames.at(1).size());
            const std::string notifiedLine = "server: notification " + rpcNotification.getMethod()
                                             + ", nothing to answer";
            Utils::printLine(notifiedLine);
            notified = true;
            continue;
        }

        // a request waits until all calls are in
        routingIds.push_back(frames.at(0).to_string());
        receivedRequests.emplace_back(frames.at(1).data<uint8_t>(), frames.at(1).size());
    }

    // the server answers the last call first, the routing id leads each response back
    for (size_t index = receivedRequests.size(); index > 0; --index) {
        const RpcMessage::RpcRequest &rpcRequest = receivedRequests.at(index - 1);
        const RpcMessage::RpcResponse rpcResponse = getServiceResponse(rpcRequest);
        const std::string answeredLine = "server: response "
                                         + std::to_string(rpcRequest.getMessageId()) + " "
                                         + getResponseText(rpcResponse);
        Utils::printLine(answeredLine);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingIds.at(index - 1).data(), routingIds.at(index - 1).size());
        frames.emplace_back(rpcResponse.getBytes().data(), rpcResponse.getBytes().size());
        if (server.send(frames, false) != Definitions::SocketStatusType::SENT) {
            Utils::logWarning("The server can not send a response");
        }
    }

    // the client matches every response to its call by the message id
    std::vector<uint32_t> arrivalOrder;
    std::map<uint32_t, RpcMessage::RpcResponse> rpcResponses;
    while (arrivalOrder.size() < rpcRequests.size() && clock.getTime() < deadline) {
        // a response must wait
        std::vector<zmq::message_t> frames;
        if (client.receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
            std::this_thread::sleep_for(1ms);
            continue;
        }

        // keep it under its message id
        const RpcMessage::RpcResponse rpcResponse(frames.at(0).data<uint8_t>(), frames.at(0).size());
        arrivalOrder.push_back(rpcResponse.getMessageId());
        rpcResponses.emplace(rpcResponse.getMessageId(), rpcResponse);
        const std::string matchedLine = "client: response "
                                        + std::to_string(rpcResponse.getMessageId())
                                        + " matched its call";
        Utils::printLine(matchedLine);
    }

    // responses arrived in the order 3, 2, 1 and each belongs to its call
    const bool reversed = arrivalOrder == std::vector<uint32_t>({3, 2, 1});
    return printCheck(
        notified && reversed && checkSelfTestResponses(rpcResponses),
        "three calls answered out of order 3, 2, 1 over DEALER and ROUTER, matched by "
        "message id");
}

void runStreamServer(netcom::Context::Context &context,
                     std::promise<std::string> &endpointPromise,
                     const std::atomic<bool> &stopRequested)
{
    using namespace netcom;

    // the server is a STREAM socket of its own thread, the client learns its endpoint after the bind
    Socket::Socket server(context, Definitions::SocketType::STREAM, "stream server");
    if (server.open() != Definitions::SocketStatusType::OPENED
        || server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND) {
        endpointPromise.set_value(std::string());
        return;
    }
    endpointPromise.set_value(server.getLastEndpoint());

    // the bytes of each connection go through a stream reader of their own
    std::map<std::string, RpcMessage::RpcStreamReader> rpcStreamReaders;
    Poller::Poller poller;
    [[maybe_unused]] const size_t serverIndex = poller.add(server, Poller::PollEventType::READABLE);
    while (!stopRequested) {
        // a message of the routing id and its bytes must wait
        std::vector<zmq::message_t> frames;
        if (poller.poll(Settings::POLL_PERIOD_MSEC) != Poller::PollStatusType::READY
            || server.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 2) {
            continue;
        }

        // an empty message tells a new connection or the close of a known one
        const std::string routingId = frames.at(0).to_string();
        const bool known = rpcStreamReaders.count(routingId) != 0;
        if (frames.at(1).empty() && known) {
            rpcStreamReaders.erase(routingId);
            continue;
        }
        RpcMessage::RpcStreamReader &rpcStreamReader = rpcStreamReaders[routingId];
        rpcStreamReader.feed(frames.at(1).data<uint8_t>(), frames.at(1).size());

        // answer every whole request in two chunks
        std::vector<uint8_t> messageBytes;
        while (rpcStreamReader.next(messageBytes) == Definitions::MessageStatusType::DECODED) {
            // a notification gets no response, only a request does
            const RpcMessage::RpcRequest rpcRequest(messageBytes.data(), messageBytes.size());
            if (!rpcRequest.getValid()) {
                continue;
            }
            const RpcMessage::RpcResponse rpcResponse = getServiceResponse(rpcRequest);
            const std::vector<uint8_t> &responseBytes = rpcResponse.getBytes();
            const size_t half = responseBytes.size() / 2;
            std::vector<zmq::message_t> firstChunk;
            firstChunk.emplace_back(routingId.data(), routingId.size());
            firstChunk.emplace_back(responseBytes.data(), half);
            std::vector<zmq::message_t> secondChunk;
            secondChunk.emplace_back(routingId.data(), routingId.size());
            secondChunk.emplace_back(responseBytes.data() + half, responseBytes.size() - half);
            if (server.send(firstChunk, false) != Definitions::SocketStatusType::SENT
                || server.send(secondChunk, false) != Definitions::SocketStatusType::SENT) {
                Utils::logWarning("The STREAM server can not send a response");
            }
        }
    }
}

bool connectStream(netcom::Socket::Socket &socket,
                   const std::string &endpoint,
                   const netcom::Clock::Clock &clock,
                   const std::chrono::milliseconds deadline,
                   std::string &routingId)
{
    using namespace netcom;

    // a STREAM socket connects without a ZeroMQ greeting, as a raw TCP peer
    if (socket.open() != Definitions::SocketStatusType::OPENED
        || socket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // the empty message of the connection names the peer by its routing id
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    while (clock.getTime() < deadline) {
        // a message must wait
        std::vector<zmq::message_t> frames;
        if (poller.poll(Settings::POLL_PERIOD_MSEC) != Poller::PollStatusType::READY
            || socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 2) {
            continue;
        }

        // the first message is the empty one of the connection
        routingId = frames.at(0).to_string();
        return frames.at(1).empty();
    }

    // nobody accepted the connection
    return false;
}

bool callOverStream(netcom::Socket::Socket &socket,
                    const std::string &routingId,
                    const netcom::RpcMessage::RpcRequest &rpcRequest,
                    netcom::RpcMessage::RpcStreamReader &rpcStreamReader,
                    const netcom::MessageInspector::MessageLimits &messageLimits,
                    const netcom::Clock::Clock &clock,
                    const std::chrono::milliseconds deadline,
                    std::vector<uint8_t> &responseBytes,
                    std::vector<netcom::RpcMessage::RpcNotification> &rpcNotifications)
{
    using namespace netcom;

    // the request goes out as bytes on the connection of the routing id
    std::vector<zmq::message_t> requestFrames;
    requestFrames.emplace_back(routingId.data(), routingId.size());
    requestFrames.emplace_back(rpcRequest.getBytes().data(), rpcRequest.getBytes().size());
    if (socket.send(requestFrames, false) != Definitions::SocketStatusType::SENT) {
        return false;
    }

    // read chunks until the response with the message id of the request is whole
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    while (clock.getTime() < deadline) {
        // take every whole message of the bytes that arrived
        std::vector<uint8_t> messageBytes;
        Definitions::MessageStatusType nextMessageStatusType = rpcStreamReader.next(messageBytes);
        while (nextMessageStatusType == Definitions::MessageStatusType::DECODED) {
            // a notification is kept, a response ends the call
            const RpcMessage::RpcMessageType rpcMessageType
                = RpcMessage::getRpcMessageType(messageBytes.data(), messageBytes.size());
            if (rpcMessageType == RpcMessage::RpcMessageType::NOTIFICATION) {
                rpcNotifications.emplace_back(messageBytes.data(),
                                              messageBytes.size(),
                                              messageLimits);
            } else {
                // one call is open, so a response with another message id answers nothing
                const RpcMessage::RpcResponse rpcResponse(messageBytes.data(),
                                                          messageBytes.size(),
                                                          messageLimits);
                responseBytes = messageBytes;
                return rpcResponse.getValid()
                       && rpcResponse.getMessageId() == rpcRequest.getMessageId();
            }
            nextMessageStatusType = rpcStreamReader.next(messageBytes);
        }

        // a broken stream ends the call
        if (nextMessageStatusType != Definitions::MessageStatusType::TRUNCATED) {
            return false;
        }

        // the next chunk must wait, an empty one closes the connection
        std::vector<zmq::message_t> frames;
        if (poller.poll(Settings::POLL_PERIOD_MSEC) != Poller::PollStatusType::READY
            || socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 2) {
            continue;
        }
        if (frames.at(1).empty()) {
            return false;
        }
        rpcStreamReader.feed(frames.at(1).data<uint8_t>(), frames.at(1).size());
    }

    // no response arrived in time
    return false;
}

bool runStream(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the server thread binds a free port of the loopback address and hands out its endpoint
    static constexpr std::chrono::milliseconds callTimeout = 5 * 1000ms;
    Utils::printLine("== STREAM, one TCP byte stream, the messages found by RpcStreamReader");
    std::promise<std::string> endpointPromise;
    std::future<std::string> endpointFuture = endpointPromise.get_future();
    std::atomic<bool> stopRequested(false);
    std::thread serverThread([&context, &endpointPromise, &stopRequested]() {
        runStreamServer(context, endpointPromise, stopRequested);
    });
    const std::string endpoint = endpointFuture.get();

    // the client connects like a client of Neovim and calls one method after another
    const std::chrono::milliseconds deadline = clock.getTime() + callTimeout;
    Socket::Socket client(context, Definitions::SocketType::STREAM, "stream client");
    std::string routingId;
    const bool connected = !endpoint.empty()
                           && connectStream(client, endpoint, clock, deadline, routingId);
    const MessageInspector::MessageLimits messageLimits;
    RpcMessage::RpcStreamReader rpcStreamReader(messageLimits);
    std::map<uint32_t, RpcMessage::RpcResponse> rpcResponses;
    std::vector<RpcMessage::RpcNotification> rpcNotifications;

    // a notification goes first, an answer to it would take the place of the first response
    const RpcMessage::RpcNotification logNotification("log",
                                                      getStringParams({"three calls follow"}));
    std::vector<zmq::message_t> notificationFrames;
    notificationFrames.emplace_back(routingId.data(), routingId.size());
    notificationFrames.emplace_back(logNotification.getBytes().data(),
                                    logNotification.getBytes().size());
    const bool notified = connected
                          && client.send(notificationFrames, false)
                                 == Definitions::SocketStatusType::SENT;
    const std::vector<RpcMessage::RpcRequest> rpcRequests = getSelfTestRequests();
    std::for_each(rpcRequests.cbegin(),
                  rpcRequests.cend(),
                  [&notified,
                   &client,
                   &routingId,
                   &rpcStreamReader,
                   &messageLimits,
                   &clock,
                   &deadline,
                   &rpcNotifications,
                   &rpcResponses](const RpcMessage::RpcRequest &rpcRequest) {
                      std::vector<uint8_t> responseBytes;
                      if (!notified
                          || !callOverStream(client,
                                             routingId,
                                             rpcRequest,
                                             rpcStreamReader,
                                             messageLimits,
                                             clock,
                                             deadline,
                                             responseBytes,
                                             rpcNotifications)) {
                          return;
                      }
                      const RpcMessage::RpcResponse rpcResponse(responseBytes.data(),
                                                                responseBytes.size());
                      const std::string answeredLine = "client: response "
                                                       + std::to_string(rpcResponse.getMessageId())
                                                       + " " + getResponseText(rpcResponse);
                      Utils::printLine(answeredLine);
                      rpcResponses.emplace(rpcResponse.getMessageId(), rpcResponse);
                  });

    // stop the server and check the answers
    client.close();
    stopRequested = true;
    serverThread.join();
    return printCheck(
        rpcNotifications.empty() && checkSelfTestResponses(rpcResponses),
        "the same three calls over STREAM, each response sent in two chunks and found whole");
}

bool readApiInfo(const std::vector<uint8_t> &result,
                 const netcom::MessageInspector::MessageLimits &messageLimits,
                 uint64_t &channelId,
                 size_t &functionCount)
{
    using namespace netcom;

    // result is [channel id, metadata map]
    MessageReader::MessageReader messageReader(messageLimits);
    std::vector<msgpack::object> elements;
    std::vector<msgpack::object_kv> pairs;
    if (messageReader.open(result.data(), result.size()) != Definitions::MessageStatusType::DECODED
        || !MessageReader::readArray(messageReader.getObject(), 2, elements)
        || !MessageReader::readUint64(elements[0], channelId)
        || !MessageReader::readMap(elements[1], pairs)) {
        return false;
    }

    // the functions key holds one map per API function
    const std::vector<msgpack::object_kv>::const_iterator functionsIterator = std::find_if(
        pairs.cbegin(), pairs.cend(), [&messageLimits](const msgpack::object_kv &pair) {
            std::string key;
            return MessageReader::readString(pair.key, messageLimits.maximumStringSize, key)
                   && key == "functions";
        });
    std::vector<msgpack::object> functions;
    if (functionsIterator == pairs.cend()
        || !MessageReader::readArray(functionsIterator->val, 0, functions)) {
        return false;
    }

    // expose the count
    functionCount = functions.size();
    return true;
}

int runEditor(netcom::Context::Context &context,
              const netcom::Clock::Clock &clock,
              const std::string &endpoint)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the API description of Neovim 0.10 takes 32 KB, a newer release grows it
    static constexpr std::chrono::milliseconds connectTimeout = 2 * 1000ms;
    static constexpr std::chrono::milliseconds callTimeout = 5 * 1000ms;
    static constexpr size_t editorMessageSize = 1048576;
    MessageInspector::MessageLimits editorLimits;
    editorLimits.maximumMessageSize = editorMessageSize;

    // a missing Neovim is skipped, the example then has nothing to check
    Socket::Socket client(context, Definitions::SocketType::STREAM, "editor client");
    std::string routingId;
    if (!connectStream(client, endpoint, clock, clock.getTime() + connectTimeout, routingId)) {
        const std::string skippedLine = "skipped: nvim not found at " + endpoint
                                        + ", start nvim --headless --listen first";
        Utils::printLine(skippedLine);
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }
    const std::string connectedLine = "connected to Neovim at " + endpoint;
    Utils::printLine(connectedLine);

    // nvim_get_api_info gives the channel id of this connection and the API description
    const std::chrono::milliseconds deadline = clock.getTime() + callTimeout;
    RpcMessage::RpcStreamReader rpcStreamReader(editorLimits);
    std::vector<RpcMessage::RpcNotification> rpcNotifications;
    std::vector<uint8_t> infoBytes;
    const RpcMessage::RpcRequest infoRequest(1,
                                             "nvim_get_api_info",
                                             getUintParams(std::vector<uint64_t>()));
    const bool infoAnswered = callOverStream(client,
                                             routingId,
                                             infoRequest,
                                             rpcStreamReader,
                                             editorLimits,
                                             clock,
                                             deadline,
                                             infoBytes,
                                             rpcNotifications);
    const RpcMessage::RpcResponse infoResponse(infoBytes.data(), infoBytes.size(), editorLimits);
    uint64_t channelId = 0;
    size_t functionCount = 0;
    const bool infoRead = infoAnswered && !infoResponse.getFailed()
                          && readApiInfo(infoResponse.getResult(),
                                         editorLimits,
                                         channelId,
                                         functionCount);
    bool passed = printCheck(infoRead,
                             "nvim_get_api_info answered in " + std::to_string(infoBytes.size())
                                 + " bytes: channel " + std::to_string(channelId) + ", "
                                 + std::to_string(functionCount) + " API functions");

    // rpcnotify sends a notification to this channel before the response of the command
    const std::string command = "call rpcnotify(" + std::to_string(channelId)
                                + ", 'netcom', 'hello from Neovim')";
    std::vector<uint8_t> commandBytes;
    const RpcMessage::RpcRequest commandRequest(2, "nvim_command", getStringParams({command}));
    const bool commandAnswered = callOverStream(client,
                                                routingId,
                                                commandRequest,
                                                rpcStreamReader,
                                                editorLimits,
                                                clock,
                                                deadline,
                                                commandBytes,
                                                rpcNotifications);
    const RpcMessage::RpcResponse commandResponse(commandBytes.data(),
                                                  commandBytes.size(),
                                                  editorLimits);
    const bool notified = !rpcNotifications.empty()
                          && rpcNotifications.front().getMethod() == "netcom"
                          && rpcNotifications.front().getParams()
                                 == getStringParams({"hello from Neovim"});
    passed &= printCheck(commandAnswered && !commandResponse.getFailed() && notified,
                         "nvim_command " + command
                             + ": the notification netcom [\"hello from "
                               "Neovim\"] came first, then the response");

    // a wrong command fails with an error of Neovim, [type, message] as the error model of netcom
    std::vector<uint8_t> errorBytes;
    const RpcMessage::RpcRequest errorRequest(3, "nvim_command", getStringParams({"netcom"}));
    const bool errorAnswered = callOverStream(client,
                                              routingId,
                                              errorRequest,
                                              rpcStreamReader,
                                              editorLimits,
                                              clock,
                                              deadline,
                                              errorBytes,
                                              rpcNotifications);
    const RpcMessage::RpcResponse errorResponse(errorBytes.data(), errorBytes.size(), editorLimits);
    passed &= printCheck(errorAnswered && errorResponse.getFailed()
                             && !errorResponse.getErrorText().empty(),
                         "nvim_command netcom failed with " + getResponseText(errorResponse));

    // the result of every check
    Utils::printLine(passed ? "every check passed" : "a check failed");
    return passed ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}
