#ifndef NETCOM_CONTROL_MESSAGES_H
#define NETCOM_CONTROL_MESSAGES_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../core/include/Definitions.h"

namespace netcom::ControlMessages {

/*
 * Control command type.
 */
enum class ControlCommandType : uint8_t {
    UNKNOWN = 0,    // unknown control command
    STATUS = 1,     // ask whether the program runs and what it is
    STATISTICS = 2, // ask for the counters of the program
    STOP = 3,       // ask the program to stop
};

/*
 * Control command type to integer.
 */
uint8_t fromControlCommandType(ControlCommandType controlCommandType);

/*
 * Integer to control command type.
 */
ControlCommandType toControlCommandType(uint8_t controlCommandType);

/*
 * Get control command type as text.
 */
[[nodiscard]] std::string_view getControlCommandTypeText(ControlCommandType controlCommandType);

/*
 * Named counter of a control response.
 */
struct ControlStatistic
{
    std::string name;   // name of the counter
    uint64_t value = 0; // value of the counter
};

class GenericMessage
{
public:
    /*
     * Message of netcom that keeps the MessagePack bytes of its body and the result of building or decoding them.
     */
    GenericMessage();
    ~GenericMessage() = default;

    // default copy constructor and copy assignment operator
    GenericMessage(const GenericMessage &) = default;
    GenericMessage &operator=(const GenericMessage &) = default;

    // default move constructor and move assignment operator
    GenericMessage(GenericMessage &&) = default;
    GenericMessage &operator=(GenericMessage &&) = default;

public:
    /*
     * Get the MessagePack bytes of the message, the body of its envelope, empty for one that is not valid.
     */
    [[nodiscard]] const std::vector<uint8_t> &getBytes() const;

    /*
     * Get the result of building or decoding the message.
     */
    [[nodiscard]] Definitions::MessageStatusType getMessageStatusType() const;

    /*
     * Get whether the message was built or decoded without a problem.
     */
    [[nodiscard]] bool getValid() const;

protected:
    std::vector<uint8_t> bytes;                       // MessagePack bytes of the message
    Definitions::MessageStatusType messageStatusType; // result of building or decoding
};

class HeartbeatMessage final : public GenericMessage
{
public:
    /*
     * Heartbeat of a peer with its name and a counter that grows with every heartbeat.
     */
    explicit HeartbeatMessage(std::string_view name, uint64_t heartbeatCounter);
    explicit HeartbeatMessage(const uint8_t *data, size_t size);
    ~HeartbeatMessage() = default;

    // default copy constructor and copy assignment operator
    HeartbeatMessage(const HeartbeatMessage &) = default;
    HeartbeatMessage &operator=(const HeartbeatMessage &) = default;

    // default move constructor and move assignment operator
    HeartbeatMessage(HeartbeatMessage &&) = default;
    HeartbeatMessage &operator=(HeartbeatMessage &&) = default;

public:
    /*
     * Get the name of the peer.
     */
    [[nodiscard]] std::string getName() const;

    /*
     * Get the heartbeat counter.
     */
    [[nodiscard]] uint64_t getHeartbeatCounter() const;

private:
    std::string name;          // name of the peer
    uint64_t heartbeatCounter; // heartbeat counter of the peer
};

class ErrorResponse final : public GenericMessage
{
public:
    /*
     * Answer to a request that the receiver refused, with the reason and the request id of the refused request.
     */
    explicit ErrorResponse(Definitions::MessageStatusType refusedMessageStatusType,
                           uint64_t requestId);
    explicit ErrorResponse(const uint8_t *data, size_t size);
    ~ErrorResponse() = default;

    // default copy constructor and copy assignment operator
    ErrorResponse(const ErrorResponse &) = default;
    ErrorResponse &operator=(const ErrorResponse &) = default;

    // default move constructor and move assignment operator
    ErrorResponse(ErrorResponse &&) = default;
    ErrorResponse &operator=(ErrorResponse &&) = default;

public:
    /*
     * Get the reason of the refusal.
     */
    [[nodiscard]] Definitions::MessageStatusType getRefusedMessageStatusType() const;

    /*
     * Get the request id of the refused request.
     */
    [[nodiscard]] uint64_t getRequestId() const;

private:
    Definitions::MessageStatusType refusedMessageStatusType; // reason of the refusal
    uint64_t requestId;                                      // request id of the refused request
};

class ControlRequest final : public GenericMessage
{
public:
    /*
     * Request of the control endpoint of a program.
     */
    explicit ControlRequest(ControlCommandType controlCommandType);
    explicit ControlRequest(const uint8_t *data, size_t size);
    ~ControlRequest() = default;

    // default copy constructor and copy assignment operator
    ControlRequest(const ControlRequest &) = default;
    ControlRequest &operator=(const ControlRequest &) = default;

    // default move constructor and move assignment operator
    ControlRequest(ControlRequest &&) = default;
    ControlRequest &operator=(ControlRequest &&) = default;

public:
    /*
     * Get the control command.
     */
    [[nodiscard]] ControlCommandType getControlCommandType() const;

private:
    ControlCommandType controlCommandType; // control command
};

class ControlResponse final : public GenericMessage
{
public:
    /*
     * Response of the control endpoint of a program with a status text and its named counters.
     * The response without fields is empty until a handler or a received message fills it.
     */
    ControlResponse();
    explicit ControlResponse(ControlCommandType controlCommandType,
                             std::string_view statusText,
                             const std::vector<ControlStatistic> &controlStatistics);
    explicit ControlResponse(const uint8_t *data, size_t size);
    ~ControlResponse() = default;

    // default copy constructor and copy assignment operator
    ControlResponse(const ControlResponse &) = default;
    ControlResponse &operator=(const ControlResponse &) = default;

    // default move constructor and move assignment operator
    ControlResponse(ControlResponse &&) = default;
    ControlResponse &operator=(ControlResponse &&) = default;

public:
    /*
     * Get the control command that the response answers.
     */
    [[nodiscard]] ControlCommandType getControlCommandType() const;

    /*
     * Get the status text of the program.
     */
    [[nodiscard]] std::string getStatusText() const;

    /*
     * Get the named counters of the program, a response to a command other than STATISTICS has none.
     */
    [[nodiscard]] const std::vector<ControlStatistic> &getControlStatistics() const;

private:
    ControlCommandType controlCommandType;           // answered control command
    std::string statusText;                          // status text of the program
    std::vector<ControlStatistic> controlStatistics; // named counters of the program
};

} // namespace netcom::ControlMessages

#endif // NETCOM_CONTROL_MESSAGES_H
