#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/MessageWriter.h"

using namespace netcom;

class TestControlMessages
{
public:
    /*
     * Control messages test fixture.
     */
    TestControlMessages()
        : readyText("ready")
        , okText("ok")
        , runningText("running")
        , plainText("text")
    {}
    ~TestControlMessages() = default;

    /*
     * Get the bytes of an array that holds the encoded fields.
     */
    [[nodiscard]] static std::vector<uint8_t> getArrayBytes(
        const std::vector<std::vector<uint8_t>> &fields)
    {
        // write the header and the fields in turn
        std::vector<uint8_t> bytes = {static_cast<uint8_t>(0x90 + fields.size())};
        std::for_each(fields.cbegin(), fields.cend(), [&bytes](const std::vector<uint8_t> &field) {
            bytes.insert(bytes.end(), field.cbegin(), field.cend());
        });
        return bytes;
    }

    // delete copy and move operators
    TestControlMessages(const TestControlMessages &other) = delete;
    TestControlMessages &operator=(const TestControlMessages &other) = delete;
    TestControlMessages(TestControlMessages &&other) noexcept = delete;
    TestControlMessages &operator=(TestControlMessages &&other) noexcept = delete;

protected:
    const std::string readyText;   // status text of a response
    const std::string okText;      // short status text
    const std::string runningText; // status text of a running program
    const std::string plainText;   // plain status text
};

TEST_CASE_METHOD(TestControlMessages,
                 "Control command type can be converted to integer",
                 "[ControlMessages][fromControlCommandType]")
{
    // check every value
    REQUIRE(ControlMessages::fromControlCommandType(ControlMessages::ControlCommandType::UNKNOWN)
            == 0);
    REQUIRE(ControlMessages::fromControlCommandType(ControlMessages::ControlCommandType::STATUS)
            == 1);
    REQUIRE(ControlMessages::fromControlCommandType(ControlMessages::ControlCommandType::STATISTICS)
            == 2);
    REQUIRE(ControlMessages::fromControlCommandType(ControlMessages::ControlCommandType::STOP) == 3);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control command type can be converted from integer",
                 "[ControlMessages][toControlCommandType]")
{
    // check every value
    REQUIRE(ControlMessages::toControlCommandType(0)
            == ControlMessages::ControlCommandType::UNKNOWN);
    REQUIRE(ControlMessages::toControlCommandType(1) == ControlMessages::ControlCommandType::STATUS);
    REQUIRE(ControlMessages::toControlCommandType(2)
            == ControlMessages::ControlCommandType::STATISTICS);
    REQUIRE(ControlMessages::toControlCommandType(3) == ControlMessages::ControlCommandType::STOP);

    // check the values that no command has
    REQUIRE(ControlMessages::toControlCommandType(4)
            == ControlMessages::ControlCommandType::UNKNOWN);
    REQUIRE(ControlMessages::toControlCommandType(0x7F)
            == ControlMessages::ControlCommandType::UNKNOWN);
    REQUIRE(ControlMessages::toControlCommandType(0xFF)
            == ControlMessages::ControlCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control command type can be converted to text",
                 "[ControlMessages][getControlCommandTypeText]")
{
    // check every value
    REQUIRE(ControlMessages::getControlCommandTypeText(ControlMessages::ControlCommandType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ControlMessages::getControlCommandTypeText(ControlMessages::ControlCommandType::STATUS)
            == "STATUS");
    REQUIRE(
        ControlMessages::getControlCommandTypeText(ControlMessages::ControlCommandType::STATISTICS)
        == "STATISTICS");
    REQUIRE(ControlMessages::getControlCommandTypeText(ControlMessages::ControlCommandType::STOP)
            == "STOP");

    // check a value outside the enum
    REQUIRE(ControlMessages::getControlCommandTypeText(
                static_cast<ControlMessages::ControlCommandType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control command type survives the integer and the text",
                 "[ControlMessages][testCommandRoundTrip]")
{
    // convert every command to the integer and back
    const uint8_t lastCommand = ControlMessages::fromControlCommandType(
        ControlMessages::ControlCommandType::STOP);
    for (uint8_t command = 0; command <= lastCommand; ++command) {
        CAPTURE(command);
        const ControlMessages::ControlCommandType controlCommandType
            = ControlMessages::toControlCommandType(command);
        REQUIRE(ControlMessages::fromControlCommandType(controlCommandType) == command);
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Generic message without bytes is not valid",
                 "[ControlMessages][testGenericMessage]")
{
    // check the empty message
    const ControlMessages::GenericMessage genericMessage;
    REQUIRE_FALSE(genericMessage.getValid());
    REQUIRE(genericMessage.getBytes().empty());
    REQUIRE(genericMessage.getMessageStatusType() == Definitions::MessageStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat built from fields has the golden bytes",
                 "[ControlMessages][HeartbeatMessage]")
{
    // build a heartbeat
    const ControlMessages::HeartbeatMessage heartbeat("node-1", 300);

    // check the fields and the bytes
    REQUIRE(heartbeat.getValid());
    REQUIRE(heartbeat.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(heartbeat.getName() == "node-1");
    REQUIRE(heartbeat.getHeartbeatCounter() == static_cast<uint64_t>(300));
    REQUIRE(heartbeat.getBytes()
            == std::vector<uint8_t>(
                {0x92, 0xA6, 0x6E, 0x6F, 0x64, 0x65, 0x2D, 0x31, 0xCD, 0x01, 0x2C}));
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat is decoded from its bytes",
                 "[ControlMessages][HeartbeatMessage]")
{
    // decode the bytes of a heartbeat
    const std::vector<uint8_t> bytes
        = {0x92, 0xA6, 0x6E, 0x6F, 0x64, 0x65, 0x2D, 0x31, 0xCD, 0x01, 0x2C};
    const ControlMessages::HeartbeatMessage heartbeat(bytes.data(), bytes.size());
    REQUIRE(heartbeat.getValid());
    REQUIRE(heartbeat.getName() == "node-1");
    REQUIRE(heartbeat.getHeartbeatCounter() == static_cast<uint64_t>(300));
    REQUIRE(heartbeat.getBytes() == bytes);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat is built with the extremes",
                 "[ControlMessages][HeartbeatMessage]")
{
    // build heartbeats with an empty name, the largest counter and the longest name
    const ControlMessages::HeartbeatMessage empty("", 0);
    REQUIRE(empty.getValid());
    REQUIRE(empty.getBytes() == std::vector<uint8_t>({0x92, 0xA0, 0x00}));
    const ControlMessages::HeartbeatMessage largest("x", std::numeric_limits<uint64_t>::max());
    REQUIRE(largest.getValid());
    const std::string longestName(Settings::MaximumStringSize, 'n');
    const ControlMessages::HeartbeatMessage longest(longestName, 1);
    REQUIRE(longest.getValid());

    // decode each one again
    const ControlMessages::HeartbeatMessage readLargest(largest.getBytes().data(),
                                                        largest.getBytes().size());
    REQUIRE(readLargest.getHeartbeatCounter() == std::numeric_limits<uint64_t>::max());
    const ControlMessages::HeartbeatMessage readLongest(longest.getBytes().data(),
                                                        longest.getBytes().size());
    REQUIRE(readLongest.getValid());
    REQUIRE(readLongest.getName() == longestName);
    const ControlMessages::HeartbeatMessage readEmpty(empty.getBytes().data(),
                                                      empty.getBytes().size());
    REQUIRE(readEmpty.getValid());
    REQUIRE(readEmpty.getName().empty());
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat with a name above the maximum size is not built",
                 "[ControlMessages][HeartbeatMessage][testNameLimit]")
{
    // build a heartbeat with one byte more than the longest name
    const std::string tooLongName(Settings::MaximumStringSize + 1, 'n');
    const ControlMessages::HeartbeatMessage heartbeat(tooLongName, 1);
    REQUIRE_FALSE(heartbeat.getValid());
    REQUIRE(heartbeat.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(heartbeat.getBytes().empty());
    REQUIRE(heartbeat.getName().empty());
    REQUIRE(heartbeat.getHeartbeatCounter() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat with a wrong field is malformed",
                 "[ControlMessages][HeartbeatMessage][testMalformed]")
{
    // decode heartbeats whose fields have another type, text that is not UTF-8 and a negative counter
    const std::vector<std::vector<uint8_t>> messages = {
        getArrayBytes({{0x01}, {0x01}}),
        getArrayBytes({{0xC4, 0x01, 0x61}, {0x01}}),
        getArrayBytes({{0xC0}, {0x01}}),
        getArrayBytes({{0xA1, 0x61}, {0xA1, 0x31}}),
        getArrayBytes({{0xA1, 0x61}, {0xFF}}),
        getArrayBytes({{0xA1, 0x61}, {0xCB, 0, 0, 0, 0, 0, 0, 0, 0}}),
        getArrayBytes({{0xA1, 0x61}, {0xC0}}),
        getArrayBytes({{0xA2, 0xC3, 0x28}, {0x01}}),
        getArrayBytes({{0xA1, 0xFF}, {0x01}}),
        getArrayBytes({{0xA1, 0x61}}),
        getArrayBytes(std::vector<std::vector<uint8_t>>()),
        {0x01},
        {0xA1, 0x61},
        {0x81, 0xA1, 0x61, 0x01},
    };
    std::for_each(messages.cbegin(), messages.cend(), [](const std::vector<uint8_t> &bytes) {
        const ControlMessages::HeartbeatMessage heartbeat(bytes.data(), bytes.size());
        REQUIRE_FALSE(heartbeat.getValid());
        REQUIRE(heartbeat.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(heartbeat.getBytes().empty());
        REQUIRE(heartbeat.getName().empty());
        REQUIRE(heartbeat.getHeartbeatCounter() == static_cast<uint64_t>(0));
    });
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat of a newer protocol keeps its extra fields in the bytes",
                 "[ControlMessages][HeartbeatMessage][testNewerFields]")
{
    // decode a heartbeat with a third field
    const std::vector<uint8_t> bytes = getArrayBytes({{0xA1, 0x61}, {0x07}, {0xC3}});
    const ControlMessages::HeartbeatMessage heartbeat(bytes.data(), bytes.size());
    REQUIRE(heartbeat.getValid());
    REQUIRE(heartbeat.getName() == "a");
    REQUIRE(heartbeat.getHeartbeatCounter() == static_cast<uint64_t>(7));
    REQUIRE(heartbeat.getBytes() == bytes);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat is refused with the reason of the reader",
                 "[ControlMessages][HeartbeatMessage][testBoundaryMapping]")
{
    // decode a size above the limit and no bytes
    const ControlMessages::HeartbeatMessage tooLarge(nullptr, Settings::MaximumMessageSize + 1);
    REQUIRE(tooLarge.getMessageStatusType() == Definitions::MessageStatusType::TOO_LARGE);
    const ControlMessages::HeartbeatMessage empty(nullptr, 0);
    REQUIRE(empty.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);

    // decode bytes after the message and the unused byte
    const std::vector<uint8_t> trailing = {0x92, 0xA0, 0x00, 0x00};
    const ControlMessages::HeartbeatMessage trailingMessage(trailing.data(), trailing.size());
    REQUIRE(trailingMessage.getMessageStatusType()
            == Definitions::MessageStatusType::TRAILING_BYTES);
    const std::vector<uint8_t> unused = {0x92, 0xC1, 0x00};
    const ControlMessages::HeartbeatMessage unusedMessage(unused.data(), unused.size());
    REQUIRE(unusedMessage.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // decode a name above the maximum string size
    std::vector<uint8_t> longName = {0x92,
                                     0xDA,
                                     static_cast<uint8_t>((Settings::MaximumStringSize + 1) >> 8),
                                     static_cast<uint8_t>((Settings::MaximumStringSize + 1) & 0xFF)};
    longName.insert(longName.end(), Settings::MaximumStringSize + 1, 0x61);
    longName.push_back(0x01);
    const ControlMessages::HeartbeatMessage longMessage(longName.data(), longName.size());
    REQUIRE(longMessage.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // decode every prefix of a heartbeat
    const ControlMessages::HeartbeatMessage heartbeat("node-1", 300);
    for (size_t size = 0; size < heartbeat.getBytes().size(); ++size) {
        const ControlMessages::HeartbeatMessage prefix(heartbeat.getBytes().data(), size);
        REQUIRE(prefix.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Heartbeat counter grows from sender to receiver",
                 "[ControlMessages][HeartbeatMessage][testPeers]")
{
    // a sender sends heartbeats and a receiver decodes them in order
    static constexpr uint64_t largestCounter = 300;
    static constexpr uint64_t counterStep = 7;
    uint64_t lastCounter = 0;
    for (uint64_t counter = 1; counter <= largestCounter; counter += counterStep) {
        CAPTURE(counter);
        const ControlMessages::HeartbeatMessage sent("sender", counter);
        const ControlMessages::HeartbeatMessage received(sent.getBytes().data(),
                                                         sent.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getName() == "sender");
        REQUIRE(received.getHeartbeatCounter() > lastCounter);
        lastCounter = received.getHeartbeatCounter();
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Error response built from fields has the golden bytes",
                 "[ControlMessages][ErrorResponse]")
{
    // build a response to a request that was malformed
    const ControlMessages::ErrorResponse
        errorResponse(Definitions::MessageStatusType::MALFORMED_PAYLOAD, 77);
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(errorResponse.getRequestId() == static_cast<uint64_t>(77));
    REQUIRE(errorResponse.getBytes() == std::vector<uint8_t>({0x92, 0x04, 0x4D}));
}

TEST_CASE_METHOD(TestControlMessages,
                 "Error response carries every status",
                 "[ControlMessages][ErrorResponse][testEveryStatus]")
{
    // send every status of the protocol with the largest request id
    const uint8_t lastValue = Definitions::fromMessageStatusType(
        Definitions::MessageStatusType::BUSY);
    for (uint8_t value = 0; value <= lastValue; ++value) {
        CAPTURE(value);
        const Definitions::MessageStatusType messageStatusType = Definitions::toMessageStatusType(
            value);
        const ControlMessages::ErrorResponse sent(messageStatusType,
                                                  std::numeric_limits<uint64_t>::max());
        REQUIRE(sent.getValid());
        const ControlMessages::ErrorResponse received(sent.getBytes().data(),
                                                      sent.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getRefusedMessageStatusType() == messageStatusType);
        REQUIRE(received.getRequestId() == std::numeric_limits<uint64_t>::max());
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Error response with a status that is not defined is malformed",
                 "[ControlMessages][ErrorResponse][testEnumRange]")
{
    // decode statuses above the defined ones
    const uint8_t firstUndefinedValue = static_cast<uint8_t>(
        Definitions::fromMessageStatusType(Definitions::MessageStatusType::BUSY) + 1);
    const std::vector<std::vector<uint8_t>> statuses = {{firstUndefinedValue},
                                                        {0x7F},
                                                        {0xCC, 0xFF},
                                                        {0xCC, 0x80}};
    std::for_each(statuses.cbegin(), statuses.cend(), [](const std::vector<uint8_t> &status) {
        const std::vector<uint8_t> bytes = getArrayBytes({status, {0x01}});
        const ControlMessages::ErrorResponse errorResponse(bytes.data(), bytes.size());
        REQUIRE_FALSE(errorResponse.getValid());
        REQUIRE(errorResponse.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(errorResponse.getRefusedMessageStatusType()
                == Definitions::MessageStatusType::UNKNOWN);
    });

    // decode the status that is zero (it is the defined unknown reason)
    const std::vector<uint8_t> unknown = {0x92, 0x00, 0x01};
    const ControlMessages::ErrorResponse errorResponse(unknown.data(), unknown.size());
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRefusedMessageStatusType() == Definitions::MessageStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Error response with a wrong field is malformed",
                 "[ControlMessages][ErrorResponse][testMalformed]")
{
    // decode responses whose fields have another type or are missing
    const std::vector<std::vector<uint8_t>> messages = {
        getArrayBytes({{0xA1, 0x31}, {0x01}}),
        getArrayBytes({{0xFF}, {0x01}}),
        getArrayBytes({{0x04}, {0xA1, 0x31}}),
        getArrayBytes({{0x04}, {0xFF}}),
        getArrayBytes({{0x04}, {0xC0}}),
        getArrayBytes({{0x04}}),
        getArrayBytes(std::vector<std::vector<uint8_t>>()),
        {0x04},
        {0xC0},
    };
    std::for_each(messages.cbegin(), messages.cend(), [](const std::vector<uint8_t> &bytes) {
        const ControlMessages::ErrorResponse errorResponse(bytes.data(), bytes.size());
        REQUIRE_FALSE(errorResponse.getValid());
        REQUIRE(errorResponse.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(errorResponse.getBytes().empty());
        REQUIRE(errorResponse.getRequestId() == static_cast<uint64_t>(0));
    });
}

TEST_CASE_METHOD(TestControlMessages,
                 "Error response is refused with the reason of the reader",
                 "[ControlMessages][ErrorResponse][testBoundaryMapping]")
{
    // decode a prefix of every length
    const ControlMessages::ErrorResponse errorResponse(Definitions::MessageStatusType::BUSY, 300);
    for (size_t size = 0; size < errorResponse.getBytes().size(); ++size) {
        const ControlMessages::ErrorResponse prefix(errorResponse.getBytes().data(), size);
        REQUIRE(prefix.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
    }

    // decode bytes after the message
    std::vector<uint8_t> trailing = errorResponse.getBytes();
    trailing.push_back(0x00);
    const ControlMessages::ErrorResponse trailingMessage(trailing.data(), trailing.size());
    REQUIRE(trailingMessage.getMessageStatusType()
            == Definitions::MessageStatusType::TRAILING_BYTES);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control request built from fields has the golden bytes",
                 "[ControlMessages][ControlRequest]")
{
    // build a request for each command
    const ControlMessages::ControlRequest status(ControlMessages::ControlCommandType::STATUS);
    REQUIRE(status.getValid());
    REQUIRE(status.getControlCommandType() == ControlMessages::ControlCommandType::STATUS);
    REQUIRE(status.getBytes() == std::vector<uint8_t>({0x91, 0x01}));
    const ControlMessages::ControlRequest statistics(
        ControlMessages::ControlCommandType::STATISTICS);
    REQUIRE(statistics.getBytes() == std::vector<uint8_t>({0x91, 0x02}));
    const ControlMessages::ControlRequest stop(ControlMessages::ControlCommandType::STOP);
    REQUIRE(stop.getBytes() == std::vector<uint8_t>({0x91, 0x03}));
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control request is decoded for every command",
                 "[ControlMessages][ControlRequest]")
{
    // send each command and decode it
    const uint8_t lastCommand = ControlMessages::fromControlCommandType(
        ControlMessages::ControlCommandType::STOP);
    for (uint8_t command = 0; command <= lastCommand; ++command) {
        CAPTURE(command);
        const ControlMessages::ControlCommandType controlCommandType
            = ControlMessages::toControlCommandType(command);
        const ControlMessages::ControlRequest sent(controlCommandType);
        REQUIRE(sent.getValid());
        const ControlMessages::ControlRequest received(sent.getBytes().data(),
                                                       sent.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getControlCommandType() == controlCommandType);
        REQUIRE(received.getBytes() == sent.getBytes());
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control request with a command that is not defined is malformed",
                 "[ControlMessages][ControlRequest][testEnumRange]")
{
    // decode commands above the defined ones and fields of another type
    const uint8_t firstUndefinedCommand = static_cast<uint8_t>(
        ControlMessages::fromControlCommandType(ControlMessages::ControlCommandType::STOP) + 1);
    const std::vector<std::vector<uint8_t>> messages = {
        getArrayBytes({{firstUndefinedCommand}}),
        getArrayBytes({{0x7F}}),
        getArrayBytes({{0xCC, 0xFF}}),
        getArrayBytes({{0xCD, 0x01, 0x01}}),
        getArrayBytes({{0xFF}}),
        getArrayBytes({{0xA1, 0x31}}),
        getArrayBytes({{0xC0}}),
        getArrayBytes(std::vector<std::vector<uint8_t>>()),
        {0x01},
    };
    std::for_each(messages.cbegin(), messages.cend(), [](const std::vector<uint8_t> &bytes) {
        const ControlMessages::ControlRequest request(bytes.data(), bytes.size());
        REQUIRE_FALSE(request.getValid());
        REQUIRE(request.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(request.getControlCommandType() == ControlMessages::ControlCommandType::UNKNOWN);
        REQUIRE(request.getBytes().empty());
    });
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control request is refused with the reason of the reader",
                 "[ControlMessages][ControlRequest][testBoundaryMapping]")
{
    // decode no bytes, a large size and bytes after the message
    const ControlMessages::ControlRequest empty(nullptr, 0);
    REQUIRE(empty.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
    const ControlMessages::ControlRequest tooLarge(nullptr, Settings::MaximumMessageSize + 1);
    REQUIRE(tooLarge.getMessageStatusType() == Definitions::MessageStatusType::TOO_LARGE);
    const std::vector<uint8_t> trailing = {0x91, 0x01, 0x01};
    const ControlMessages::ControlRequest trailingMessage(trailing.data(), trailing.size());
    REQUIRE(trailingMessage.getMessageStatusType()
            == Definitions::MessageStatusType::TRAILING_BYTES);

    // decode the bomb that declares four billion elements
    const std::vector<uint8_t> bomb = {0xDD, 0xFF, 0xFF, 0xFF, 0xFF};
    const ControlMessages::ControlRequest bombMessage(bomb.data(), bomb.size());
    REQUIRE(bombMessage.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response without fields is empty",
                 "[ControlMessages][ControlResponse][testEmpty]")
{
    // check the response that a handler fills later
    const ControlMessages::ControlResponse controlResponse;
    REQUIRE_FALSE(controlResponse.getValid());
    REQUIRE(controlResponse.getMessageStatusType() == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(controlResponse.getBytes().empty());
    REQUIRE(controlResponse.getControlCommandType() == ControlMessages::ControlCommandType::UNKNOWN);
    REQUIRE(controlResponse.getStatusText().empty());
    REQUIRE(controlResponse.getControlStatistics().empty());
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response built from fields has the golden bytes",
                 "[ControlMessages][ControlResponse]")
{
    // build a response with two counters
    const std::vector<ControlMessages::ControlStatistic> statistics = {{"sent", 7},
                                                                       {"received", 300}};
    const ControlMessages::ControlResponse
        controlResponse(ControlMessages::ControlCommandType::STATISTICS, "running", statistics);

    // check the fields and the bytes
    REQUIRE(controlResponse.getValid());
    REQUIRE(controlResponse.getControlCommandType()
            == ControlMessages::ControlCommandType::STATISTICS);
    REQUIRE(controlResponse.getStatusText() == "running");
    REQUIRE(controlResponse.getControlStatistics().size() == static_cast<size_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(1).name == "received");
    REQUIRE(
        controlResponse.getBytes()
        == std::vector<uint8_t>({0x93, 0x02, 0xA7, 0x72, 0x75, 0x6E, 0x6E, 0x69, 0x6E, 0x67, 0x92,
                                 0x92, 0xA4, 0x73, 0x65, 0x6E, 0x74, 0x07, 0x92, 0xA8, 0x72, 0x65,
                                 0x63, 0x65, 0x69, 0x76, 0x65, 0x64, 0xCD, 0x01, 0x2C}));
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response is decoded from its bytes",
                 "[ControlMessages][ControlResponse]")
{
    // send a response and decode it on the other side
    const std::vector<ControlMessages::ControlStatistic> statistics
        = {{"sent", 7}, {"", 0}, {"largest", std::numeric_limits<uint64_t>::max()}};
    const ControlMessages::ControlResponse sent(ControlMessages::ControlCommandType::STATISTICS,
                                                readyText,
                                                statistics);
    const ControlMessages::ControlResponse received(sent.getBytes().data(), sent.getBytes().size());

    // check that every field equals what was sent
    REQUIRE(received.getValid());
    REQUIRE(received.getControlCommandType() == ControlMessages::ControlCommandType::STATISTICS);
    REQUIRE(received.getStatusText() == "ready");
    REQUIRE(received.getControlStatistics().size() == statistics.size());
    for (size_t index = 0; index < statistics.size(); ++index) {
        REQUIRE(received.getControlStatistics().at(index).name == statistics.at(index).name);
        REQUIRE(received.getControlStatistics().at(index).value == statistics.at(index).value);
    }
    REQUIRE(received.getBytes() == sent.getBytes());
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response of a status command has no counters",
                 "[ControlMessages][ControlResponse]")
{
    // build a response of every command without counters
    const uint8_t lastCommand = ControlMessages::fromControlCommandType(
        ControlMessages::ControlCommandType::STOP);
    for (uint8_t command = 0; command <= lastCommand; ++command) {
        CAPTURE(command);
        const ControlMessages::ControlCommandType controlCommandType
            = ControlMessages::toControlCommandType(command);
        const ControlMessages::ControlResponse
            sent(controlCommandType, "text", std::vector<ControlMessages::ControlStatistic>());
        REQUIRE(sent.getValid());
        const ControlMessages::ControlResponse received(sent.getBytes().data(),
                                                        sent.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getControlCommandType() == controlCommandType);
        REQUIRE(received.getControlStatistics().empty());
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response holds the most counters and the longest texts",
                 "[ControlMessages][ControlResponse][testLimits]")
{
    // build a response with the largest array of counters
    const std::vector<ControlMessages::ControlStatistic>
        statistics(Settings::MaximumArraySize, ControlMessages::ControlStatistic{"c", 1});
    const ControlMessages::ControlResponse atLimit(ControlMessages::ControlCommandType::STATISTICS,
                                                   okText,
                                                   statistics);
    REQUIRE(atLimit.getValid());
    const ControlMessages::ControlResponse received(atLimit.getBytes().data(),
                                                    atLimit.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getControlStatistics().size() == Settings::MaximumArraySize);

    // build a response with one counter more
    const std::vector<ControlMessages::ControlStatistic>
        tooMany(Settings::MaximumArraySize + 1, ControlMessages::ControlStatistic{"c", 1});
    const ControlMessages::ControlResponse
        aboveLimit(ControlMessages::ControlCommandType::STATISTICS, "ok", tooMany);
    REQUIRE_FALSE(aboveLimit.getValid());
    REQUIRE(aboveLimit.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(aboveLimit.getBytes().empty());
    REQUIRE(aboveLimit.getControlStatistics().empty());
    REQUIRE(aboveLimit.getStatusText().empty());

    // build responses with a status text and a counter name above the maximum string size
    const std::string longText(Settings::MaximumStringSize, 't');
    const ControlMessages::ControlResponse
        longResponse(ControlMessages::ControlCommandType::STATUS,
                     longText,
                     std::vector<ControlMessages::ControlStatistic>());
    REQUIRE(longResponse.getValid());
    const std::string tooLongText(Settings::MaximumStringSize + 1, 't');
    const ControlMessages::ControlResponse
        tooLongResponse(ControlMessages::ControlCommandType::STATUS,
                        tooLongText,
                        std::vector<ControlMessages::ControlStatistic>());
    REQUIRE_FALSE(tooLongResponse.getValid());
    const std::vector<ControlMessages::ControlStatistic> longName = {{tooLongText, 1}};
    const ControlMessages::ControlResponse
        longNameResponse(ControlMessages::ControlCommandType::STATISTICS, "ok", longName);
    REQUIRE_FALSE(longNameResponse.getValid());
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response with a wrong field is malformed",
                 "[ControlMessages][ControlResponse][testMalformed]")
{
    // decode responses with fields of another type, a bad counter and a command that is not defined
    const std::vector<uint8_t> goodCommand = {0x02};
    const std::vector<uint8_t> goodText = {0xA1, 0x61};
    const std::vector<uint8_t> noCounters = {0x90};
    const std::vector<std::vector<uint8_t>> messages = {
        getArrayBytes({{0xA1, 0x31}, goodText, noCounters}),
        getArrayBytes({{0x09}, goodText, noCounters}),
        getArrayBytes({{0xFF}, goodText, noCounters}),
        getArrayBytes({goodCommand, {0x01}, noCounters}),
        getArrayBytes({goodCommand, {0xA2, 0xC3, 0x28}, noCounters}),
        getArrayBytes({goodCommand, goodText, {0x01}}),
        getArrayBytes({goodCommand, goodText, {0x80}}),
        getArrayBytes({goodCommand, goodText, {0x91, 0x01}}),
        getArrayBytes({goodCommand, goodText, {0x91, 0x91, 0xA1, 0x61}}),
        getArrayBytes({goodCommand, goodText, {0x91, 0x92, 0x01, 0x01}}),
        getArrayBytes({goodCommand, goodText, {0x91, 0x92, 0xA1, 0x61, 0xA1, 0x31}}),
        getArrayBytes({goodCommand, goodText, {0x91, 0x92, 0xA1, 0x61, 0xFF}}),
        getArrayBytes({goodCommand, goodText, {0x91, 0x92, 0xA2, 0xC3, 0x28, 0x01}}),
        getArrayBytes({goodCommand, goodText}),
        getArrayBytes({goodCommand}),
        getArrayBytes(std::vector<std::vector<uint8_t>>()),
        {0x02},
    };
    std::for_each(messages.cbegin(), messages.cend(), [](const std::vector<uint8_t> &bytes) {
        const ControlMessages::ControlResponse controlResponse(bytes.data(), bytes.size());
        REQUIRE_FALSE(controlResponse.getValid());
        REQUIRE(controlResponse.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(controlResponse.getBytes().empty());
        REQUIRE(controlResponse.getStatusText().empty());
        REQUIRE(controlResponse.getControlStatistics().empty());
    });
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response of a newer protocol keeps its extra fields",
                 "[ControlMessages][ControlResponse][testNewerFields]")
{
    // decode a response with a fourth field and a counter with a third element
    const std::vector<uint8_t> bytes = getArrayBytes(
        {{0x02}, {0xA1, 0x61}, {0x91, 0x93, 0xA1, 0x62, 0x05, 0xC3}, {0xC0}});
    const ControlMessages::ControlResponse controlResponse(bytes.data(), bytes.size());
    REQUIRE(controlResponse.getValid());
    REQUIRE(controlResponse.getControlStatistics().size() == static_cast<size_t>(1));
    REQUIRE(controlResponse.getControlStatistics().at(0).name == "b");
    REQUIRE(controlResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(5));
    REQUIRE(controlResponse.getBytes() == bytes);
}

TEST_CASE_METHOD(TestControlMessages,
                 "Control response is truncated at every offset",
                 "[ControlMessages][ControlResponse][testTruncation]")
{
    // decode every prefix of a response with a counter
    const std::vector<ControlMessages::ControlStatistic> statistics = {{"sent", 7}};
    const ControlMessages::ControlResponse sent(ControlMessages::ControlCommandType::STATISTICS,
                                                runningText,
                                                statistics);
    for (size_t size = 0; size < sent.getBytes().size(); ++size) {
        const ControlMessages::ControlResponse prefix(sent.getBytes().data(), size);
        REQUIRE_FALSE(prefix.getValid());
        REQUIRE(prefix.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
    }
}

TEST_CASE_METHOD(TestControlMessages,
                 "Messages are copied with their bytes",
                 "[ControlMessages][testCopy]")
{
    // copy a heartbeat
    const ControlMessages::HeartbeatMessage heartbeat("node", 3);
    const ControlMessages::HeartbeatMessage copy(heartbeat);
    REQUIRE(copy.getBytes() == heartbeat.getBytes());
    REQUIRE(copy.getName() == "node");

    // assign a response over another one
    const std::vector<ControlMessages::ControlStatistic> statistics = {{"a", 1}};
    const ControlMessages::ControlResponse filled(ControlMessages::ControlCommandType::STATISTICS,
                                                  plainText,
                                                  statistics);
    ControlMessages::ControlResponse assigned;
    assigned = filled;
    REQUIRE(assigned.getValid());
    REQUIRE(assigned.getControlStatistics().size() == static_cast<size_t>(1));
    REQUIRE(assigned.getBytes() == filled.getBytes());
}

TEST_CASE_METHOD(TestControlMessages,
                 "Mutated control messages never crash and valid ones read back the same",
                 "[ControlMessages][testRandomBytes]")
{
    // change bytes of a response with counters with a fixed seed
    const std::vector<ControlMessages::ControlStatistic> statistics = {{"sent", 7},
                                                                       {"received", 300}};
    const ControlMessages::ControlResponse seed(ControlMessages::ControlCommandType::STATISTICS,
                                                runningText,
                                                statistics);
    std::mt19937 generator(2026120701);
    static constexpr size_t roundCount = 4000;
    static constexpr size_t maximumChangeCount = 3;
    size_t validCount = 0;
    for (size_t round = 0; round < roundCount; ++round) {
        // change one to three bytes
        CAPTURE(round);
        std::vector<uint8_t> bytes = seed.getBytes();
        const size_t changeCount = 1 + generator() % maximumChangeCount;
        for (size_t change = 0; change < changeCount; ++change) {
            bytes.at(generator() % bytes.size()) = static_cast<uint8_t>(generator() % 256);
        }

        // decode the bytes as every control message (none may crash)
        const ControlMessages::HeartbeatMessage heartbeat(bytes.data(), bytes.size());
        const ControlMessages::ErrorResponse errorResponse(bytes.data(), bytes.size());
        const ControlMessages::ControlRequest controlRequest(bytes.data(), bytes.size());
        const ControlMessages::ControlResponse controlResponse(bytes.data(), bytes.size());
        REQUIRE(heartbeat.getValid() == !heartbeat.getBytes().empty());
        REQUIRE(errorResponse.getValid() == !errorResponse.getBytes().empty());
        REQUIRE(controlRequest.getValid() == !controlRequest.getBytes().empty());

        // response must be valid to be built again
        if (!controlResponse.getValid()) {
            REQUIRE(controlResponse.getBytes().empty());
            continue;
        }

        // build the response again from its fields
        ++validCount;
        const ControlMessages::ControlResponse rebuilt(controlResponse.getControlCommandType(),
                                                       controlResponse.getStatusText(),
                                                       controlResponse.getControlStatistics());
        REQUIRE(rebuilt.getValid());
        const ControlMessages::ControlResponse second(rebuilt.getBytes().data(),
                                                      rebuilt.getBytes().size());
        REQUIRE(second.getValid());
        REQUIRE(second.getStatusText() == controlResponse.getStatusText());
        REQUIRE(second.getControlStatistics().size()
                == controlResponse.getControlStatistics().size());
    }

    // check that mutations kept responses that decode
    REQUIRE(validCount > static_cast<size_t>(100));
}
