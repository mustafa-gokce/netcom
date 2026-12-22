#ifndef NETCOM_RPC_MESSAGE_H
#define NETCOM_RPC_MESSAGE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../core/include/Definitions.h"
#include "../include/ControlMessages.h"
#include "../include/MessageInspector.h"

namespace netcom::RpcMessage {

/*
 * RPC message type.
 */
enum class RpcMessageType : uint8_t {
    REQUEST = 0,      // call that waits for its response, the numbers of msgpack-rpc
    RESPONSE = 1,     // answer to a request with an error or a result
    NOTIFICATION = 2, // call without a response
    UNKNOWN = 3,      // unknown rpc message type
};

/*
 * RPC message type to integer.
 */
uint8_t fromRpcMessageType(RpcMessageType rpcMessageType);

/*
 * Integer to RPC message type.
 */
RpcMessageType toRpcMessageType(uint8_t rpcMessageType);

/*
 * Get the type of a msgpack-rpc message from its array header and its first element, the rest stays unread.
 * Get UNKNOWN for bytes that start no array of the field count of a msgpack-rpc message.
 */
[[nodiscard]] RpcMessageType getRpcMessageType(const uint8_t *data, size_t size);

/*
 * Get the MessagePack bytes of nil, the empty error or result of a response.
 */
[[nodiscard]] std::vector<uint8_t> getNilBytes();

/*
 * Get the MessagePack bytes of an error in the error model of netcom: the status as integer and its text.
 * It has the form [type, message] that Neovim gives its errors.
 */
[[nodiscard]] std::vector<uint8_t> getErrorBytes(Definitions::MessageStatusType messageStatusType);

class RpcRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request [0, message id, method, params] of msgpack-rpc, the params are the MessagePack bytes of one array.
     * The bytes of a received request are read with the limits, the params are written again in their smallest formats.
     */
    explicit RpcRequest(uint32_t messageId,
                        std::string_view method,
                        const std::vector<uint8_t> &params);
    explicit RpcRequest(
        const uint8_t *data,
        size_t size,
        const MessageInspector::MessageLimits &messageLimits = MessageInspector::MessageLimits());
    ~RpcRequest() = default;

    // default copy constructor and copy assignment operator
    RpcRequest(const RpcRequest &) = default;
    RpcRequest &operator=(const RpcRequest &) = default;

    // default move constructor and move assignment operator
    RpcRequest(RpcRequest &&) = default;
    RpcRequest &operator=(RpcRequest &&) = default;

public:
    /*
     * Get the message id that the response repeats.
     */
    [[nodiscard]] uint32_t getMessageId() const;

    /*
     * Get the name of the called method.
     */
    [[nodiscard]] std::string getMethod() const;

    /*
     * Get the MessagePack bytes of the params array.
     */
    [[nodiscard]] const std::vector<uint8_t> &getParams() const;

private:
    uint32_t messageId;          // id that the response repeats
    std::string method;          // name of the called method
    std::vector<uint8_t> params; // MessagePack bytes of the params array
};

class RpcResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Response [1, message id, error, result] of msgpack-rpc, one of error and result is nil.
     * Error and result are the MessagePack bytes of one object each.
     * The status form of the error is the error model of netcom, [status, text] as getErrorBytes writes it.
     * The bytes of a received response are read with the limits, error and result are written again in smallest formats.
     * A received response with an error and a result, which msgpack-rpc does not allow, counts as failed.
     */
    explicit RpcResponse(uint32_t messageId,
                         const std::vector<uint8_t> &error,
                         const std::vector<uint8_t> &result);
    explicit RpcResponse(uint32_t messageId, Definitions::MessageStatusType errorMessageStatusType);
    explicit RpcResponse(
        const uint8_t *data,
        size_t size,
        const MessageInspector::MessageLimits &messageLimits = MessageInspector::MessageLimits());
    ~RpcResponse() = default;

    // default copy constructor and copy assignment operator
    RpcResponse(const RpcResponse &) = default;
    RpcResponse &operator=(const RpcResponse &) = default;

    // default move constructor and move assignment operator
    RpcResponse(RpcResponse &&) = default;
    RpcResponse &operator=(RpcResponse &&) = default;

public:
    /*
     * Get the message id of the answered request.
     */
    [[nodiscard]] uint32_t getMessageId() const;

    /*
     * Get the MessagePack bytes of the error, the bytes of nil when the call succeeded.
     */
    [[nodiscard]] const std::vector<uint8_t> &getError() const;

    /*
     * Get the MessagePack bytes of the result, the bytes of nil when the call failed.
     */
    [[nodiscard]] const std::vector<uint8_t> &getResult() const;

    /*
     * Get whether the response is valid and its error is not nil.
     */
    [[nodiscard]] bool getFailed() const;

    /*
     * Get the first element of an error of the form [code, text], such as a status of netcom or an error of Neovim.
     * Get zero for an error of another form.
     */
    [[nodiscard]] uint64_t getErrorCode() const;

    /*
     * Get the second element of an error of the form [code, text], empty for an error of another form.
     */
    [[nodiscard]] std::string getErrorText() const;

private:
    uint32_t messageId;          // id of the answered request
    std::vector<uint8_t> error;  // MessagePack bytes of the error
    std::vector<uint8_t> result; // MessagePack bytes of the result
};

class RpcNotification final : public ControlMessages::GenericMessage
{
public:
    /*
     * Notification [2, method, params] of msgpack-rpc, a call that gets no response.
     */
    explicit RpcNotification(std::string_view method, const std::vector<uint8_t> &params);
    explicit RpcNotification(
        const uint8_t *data,
        size_t size,
        const MessageInspector::MessageLimits &messageLimits = MessageInspector::MessageLimits());
    ~RpcNotification() = default;

    // default copy constructor and copy assignment operator
    RpcNotification(const RpcNotification &) = default;
    RpcNotification &operator=(const RpcNotification &) = default;

    // default move constructor and move assignment operator
    RpcNotification(RpcNotification &&) = default;
    RpcNotification &operator=(RpcNotification &&) = default;

public:
    /*
     * Get the name of the notified method.
     */
    [[nodiscard]] std::string getMethod() const;

    /*
     * Get the MessagePack bytes of the params array.
     */
    [[nodiscard]] const std::vector<uint8_t> &getParams() const;

private:
    std::string method;          // name of the notified method
    std::vector<uint8_t> params; // MessagePack bytes of the params array
};

class RpcStreamReader final
{
public:
    /*
     * Whole msgpack-rpc messages from a byte stream that arrives in chunks of any size, such as a TCP connection.
     * Each message is found by inspecting the buffered bytes with the limits, before anything is unpacked.
     * The stream has no framing to find the next message after a broken one, so a refusal ends it until clear.
     * A refused stream holds no bytes, a peer that goes on sending costs no memory.
     * Every call of next walks an incomplete message again from its start.
     * A peer that sends a large message byte by byte so costs time in the square of its size.
     * Keep the maximum message size small for an untrusted peer.
     * The reader belongs to one thread.
     */
    RpcStreamReader();
    explicit RpcStreamReader(const MessageInspector::MessageLimits &messageLimits);
    ~RpcStreamReader();

    // delete copy constructor and copy assignment operator
    RpcStreamReader(const RpcStreamReader &) = delete;
    RpcStreamReader &operator=(const RpcStreamReader &) = delete;

    // delete move constructor and move assignment operator
    RpcStreamReader(RpcStreamReader &&) = delete;
    RpcStreamReader &operator=(RpcStreamReader &&) = delete;

public:
    /*
     * Add the next chunk of bytes, a refused stream drops it.
     */
    void feed(const uint8_t *data, size_t size);

    /*
     * Get the bytes of the next whole message, DECODED with its bytes or TRUNCATED when more bytes are needed.
     * Get TOO_LARGE for a message that does not end within the maximum message size.
     * Get MALFORMED_PAYLOAD or LIMIT_EXCEEDED for bytes that are no message within the limits.
     * Get UNSUPPORTED_MESSAGE_TYPE for a MessagePack object that is no msgpack-rpc message.
     * A refusal stays the answer of every later call until clear.
     */
    [[nodiscard]] Definitions::MessageStatusType next(std::vector<uint8_t> &messageBytes);

    /*
     * Forget the buffered bytes and the refusal.
     */
    void clear();

public:
    /*
     * Get the number of bytes that wait for the rest of their message.
     */
    [[nodiscard]] size_t getBufferedSize() const;

private:
    /*
     * End the stream with a refusal and forget its bytes.
     */
    [[nodiscard]] Definitions::MessageStatusType refuse(
        Definitions::MessageStatusType messageStatusType);

private:
    const MessageInspector::MessageLimits messageLimits; // limits of a message
    MessageInspector::MessageInspector messageInspector; // inspector that finds the end of a message
    std::vector<uint8_t> buffer;                         // bytes that wait for the rest
    size_t bufferStart;                                  // index of the first unread byte
    Definitions::MessageStatusType refusedMessageStatusType; // refusal that ended the stream
};

} // namespace netcom::RpcMessage

#endif // NETCOM_RPC_MESSAGE_H
