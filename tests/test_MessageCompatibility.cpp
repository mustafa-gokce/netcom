#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageStreamReader.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

/*
 * Fields of a released envelope, the golden file of tests/test_data/protocol that tools/msgpack_reference.py wrote.
 */
struct GoldenEnvelope
{
    std::string name;         // name of the file after envelope-v1-
    uint16_t messageType = 0; // message type of the envelope
    uint64_t requestId = 0;   // request id of the envelope
    std::chrono::milliseconds sentTime
        = std::chrono::milliseconds::zero(); // sent time of the envelope
    std::vector<uint8_t> body;               // body bytes of the envelope
};

class TestMessageCompatibility
{
public:
    /*
     * Message compatibility test fixture.
     */
    TestMessageCompatibility()
        : goldenEnvelopes()
    {
        // bodies of the released envelopes as the reference tool wrote them
        const std::vector<uint8_t> emptyArrayBody = {0x90};
        const std::vector<uint8_t> requestBody = {0x82,
                                                  0xA4,
                                                  'n',
                                                  'a',
                                                  'm',
                                                  'e',
                                                  0xA4,
                                                  'p',
                                                  'i',
                                                  'n',
                                                  'g',
                                                  0xA5,
                                                  'c',
                                                  'o',
                                                  'u',
                                                  'n',
                                                  't',
                                                  0x03};
        const std::vector<uint8_t> responseBody = {0x82,
                                                   0xA6,
                                                   's',
                                                   't',
                                                   'a',
                                                   't',
                                                   'u',
                                                   's',
                                                   0x00,
                                                   0xA4,
                                                   't',
                                                   'e',
                                                   'x',
                                                   't',
                                                   0xA4,
                                                   'p',
                                                   'o',
                                                   'n',
                                                   'g'};
        const std::vector<uint8_t> errorBody = {0x92, 0x04, 0x2A};
        const std::vector<uint8_t> nilBody = {0xC0};
        static constexpr uint8_t binaryBodySize = 64;
        std::vector<uint8_t> binaryBody = {0xC4, binaryBodySize};
        for (uint8_t value = 0; value < binaryBodySize; ++value) {
            binaryBody.push_back(value);
        }

        // the released envelopes in the order of the reference tool
        this->addGoldenEnvelope("heartbeat", 0x0001, 0, 1700000000000ms, emptyArrayBody);
        this->addGoldenEnvelope("request", 0x0003, 1, 1700000000123ms, requestBody);
        this->addGoldenEnvelope("response", 0x0004, 1, 1700000000130ms, responseBody);
        this->addGoldenEnvelope("error", 0x0002, 42, 1700000000200ms, errorBody);
        this->addGoldenEnvelope("empty-body", 0x0001, 300, 1700000001000ms, std::vector<uint8_t>());
        this->addGoldenEnvelope("largest-ids",
                                0xFFFF,
                                std::numeric_limits<uint64_t>::max(),
                                std::chrono::milliseconds::max(),
                                nilBody);
        this->addGoldenEnvelope("before-1970", 0x0003, 7, -1ms, emptyArrayBody);
        this->addGoldenEnvelope("binary-body", 0x0004, 65536, 1700000002000ms, binaryBody);
    }
    ~TestMessageCompatibility() = default;

    /*
     * Add a released envelope to the table.
     */
    void addGoldenEnvelope(const std::string &name,
                           const uint16_t messageType,
                           const uint64_t requestId,
                           const std::chrono::milliseconds sentTime,
                           const std::vector<uint8_t> &body)
    {
        // fill the fields and keep them
        GoldenEnvelope goldenEnvelope;
        goldenEnvelope.name = name;
        goldenEnvelope.messageType = messageType;
        goldenEnvelope.requestId = requestId;
        goldenEnvelope.sentTime = sentTime;
        goldenEnvelope.body = body;
        this->goldenEnvelopes.push_back(goldenEnvelope);
    }

    /*
     * Read a file into bytes.
     * Get false when the file can not be opened.
     */
    [[nodiscard]] static bool readFile(const std::string &path, std::vector<uint8_t> &content)
    {
        // file must be opened
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        // read all bytes
        content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

        // file read successfully
        return true;
    }

    /*
     * Read a golden envelope file that tools/msgpack_reference.py wrote.
     * Get empty bytes when the file is in neither place.
     */
    [[nodiscard]] static std::vector<uint8_t> readGoldenFile(const std::string &name)
    {
        // try the copy that CMake put next to the test executable
        std::vector<uint8_t> content;
        const std::string fileName = "envelope-v1-" + name + ".msgpack";
        if (readFile("tests/test_data/protocol/" + fileName, content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/protocol/" + fileName, content)) {
            return content;
        }

        // golden file is missing
        return std::vector<uint8_t>();
    }

    /*
     * Get the bytes of an envelope array with extra fields behind the five of version 1.
     */
    [[nodiscard]] static std::vector<uint8_t> getBytesWithAppendedFields(
        const std::vector<uint8_t> &envelopeBytes, const std::vector<std::vector<uint8_t>> &fields)
    {
        // raise the element count of the fixarray header and append the fields
        std::vector<uint8_t> bytes = envelopeBytes;
        bytes.at(0) = static_cast<uint8_t>(bytes.at(0) + fields.size());
        std::for_each(fields.cbegin(), fields.cend(), [&bytes](const std::vector<uint8_t> &field) {
            bytes.insert(bytes.end(), field.cbegin(), field.cend());
        });
        return bytes;
    }

    /*
     * Get the size of the five fields of an envelope written as a map with the keys.
     */
    [[nodiscard]] static size_t getMapSize(const GoldenEnvelope &goldenEnvelope,
                                           const std::vector<std::string> &keys)
    {
        // write the keys and the values in turn
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeMap(5);
        messageWriter.writeString(keys.at(0));
        messageWriter.writeUint(Definitions::PROTOCOL_VERSION);
        messageWriter.writeString(keys.at(1));
        messageWriter.writeUint(goldenEnvelope.messageType);
        messageWriter.writeString(keys.at(2));
        messageWriter.writeUint(goldenEnvelope.requestId);
        messageWriter.writeString(keys.at(3));
        messageWriter.writeInt(goldenEnvelope.sentTime.count());
        messageWriter.writeString(keys.at(4));
        messageWriter.writeBinary(goldenEnvelope.body.data(), goldenEnvelope.body.size());
        return messageWriter.getValid() ? messageWriter.getSize() : 0;
    }

    /*
     * Get the bytes of an unpacked object packed again by msgpack-c.
     */
    [[nodiscard]] static std::vector<uint8_t> getPackedBytes(const msgpack::object &object)
    {
        // pack the object again
        msgpack::sbuffer buffer;
        msgpack::pack(buffer, object);
        return std::vector<uint8_t>(buffer.data(), buffer.data() + buffer.size());
    }

    // delete copy and move operators
    TestMessageCompatibility(const TestMessageCompatibility &other) = delete;
    TestMessageCompatibility &operator=(const TestMessageCompatibility &other) = delete;
    TestMessageCompatibility(TestMessageCompatibility &&other) noexcept = delete;
    TestMessageCompatibility &operator=(TestMessageCompatibility &&other) noexcept = delete;

protected:
    std::vector<GoldenEnvelope> goldenEnvelopes; // released envelopes of version 1
};

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Golden envelopes of version 1 are decoded with every field",
                 "[MessageCompatibility][testGoldenDecode]")
{
    // every released envelope is read by the current reader
    REQUIRE(goldenEnvelopes.size() == static_cast<size_t>(8));
    std::for_each(goldenEnvelopes.cbegin(),
                  goldenEnvelopes.cend(),
                  [](const GoldenEnvelope &goldenEnvelope) {
                      CAPTURE(goldenEnvelope.name);
                      const std::vector<uint8_t> bytes = readGoldenFile(goldenEnvelope.name);
                      REQUIRE_FALSE(bytes.empty());

                      // the fields are the ones that the reference tool wrote
                      const Envelope::Envelope envelope(bytes.data(), bytes.size());
                      REQUIRE(envelope.getValid());
                      REQUIRE(envelope.getVersion() == Definitions::PROTOCOL_VERSION);
                      REQUIRE(envelope.getMessageType() == goldenEnvelope.messageType);
                      REQUIRE(envelope.getRequestId() == goldenEnvelope.requestId);
                      REQUIRE(envelope.getSentTime() == goldenEnvelope.sentTime);
                      REQUIRE(envelope.getBody() == goldenEnvelope.body);

                      // the envelope keeps the bytes that it was decoded from
                      REQUIRE(envelope.getBytes() == bytes);
                  });
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Golden envelopes of version 1 are built byte for byte by the current writer",
                 "[MessageCompatibility][testGoldenBuild]")
{
    // the writer of this version must produce what the first release wrote
    std::for_each(goldenEnvelopes.cbegin(),
                  goldenEnvelopes.cend(),
                  [](const GoldenEnvelope &goldenEnvelope) {
                      CAPTURE(goldenEnvelope.name);
                      const std::vector<uint8_t> bytes = readGoldenFile(goldenEnvelope.name);
                      REQUIRE_FALSE(bytes.empty());
                      const Envelope::Envelope envelope(goldenEnvelope.messageType,
                                                        goldenEnvelope.requestId,
                                                        goldenEnvelope.sentTime,
                                                        goldenEnvelope.body);
                      REQUIRE(envelope.getValid());
                      REQUIRE(envelope.getBytes() == bytes);

                      // the layout of version 1: array of five, version 1 as the first element
                      REQUIRE(bytes.size() > static_cast<size_t>(2));
                      REQUIRE(bytes.at(0) == 0x95);
                      REQUIRE(bytes.at(1) == 0x01);
                  });
}

TEST_CASE_METHOD(
    TestMessageCompatibility,
    "Golden envelopes are packed again to the same bytes as the Python reference wrote them",
    "[MessageCompatibility][testReferenceRoundTrip]")
{
    // decode with the reader, pack the object with msgpack-c and compare with the bytes of the Python tool
    std::for_each(goldenEnvelopes.cbegin(),
                  goldenEnvelopes.cend(),
                  [](const GoldenEnvelope &goldenEnvelope) {
                      CAPTURE(goldenEnvelope.name);
                      const std::vector<uint8_t> bytes = readGoldenFile(goldenEnvelope.name);
                      REQUIRE_FALSE(bytes.empty());
                      MessageReader::MessageReader messageReader;
                      REQUIRE(messageReader.open(bytes.data(), bytes.size())
                              == Definitions::MessageStatusType::DECODED);
                      REQUIRE(getPackedBytes(messageReader.getObject()) == bytes);
                  });
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Golden envelopes are smaller as arrays than as maps",
                 "[MessageCompatibility][testSizeTable]")
{
    // the sizes of the same five fields as an array, as a map with short keys and as a map with the field names
    const std::vector<std::string> longKeys(
        {std::string("version"), "messageType", "requestId", "sentTime", "body"});
    const std::vector<std::string> shortKeys = {"v", "t", "i", "s", "b"};
    std::for_each(goldenEnvelopes.cbegin(),
                  goldenEnvelopes.cend(),
                  [&shortKeys, &longKeys](const GoldenEnvelope &goldenEnvelope) {
                      CAPTURE(goldenEnvelope.name);
                      const std::vector<uint8_t> bytes = readGoldenFile(goldenEnvelope.name);
                      REQUIRE_FALSE(bytes.empty());

                      // write the map forms
                      const size_t shortMapSize = getMapSize(goldenEnvelope, shortKeys);
                      const size_t longMapSize = getMapSize(goldenEnvelope, longKeys);
                      REQUIRE(shortMapSize > static_cast<size_t>(0));
                      REQUIRE(longMapSize > static_cast<size_t>(0));

                      // the lecture shows the numbers, the order is the point of the test
                      WARN("envelope-v1-" << goldenEnvelope.name << ": array " << bytes.size()
                                          << " bytes, map with short keys " << shortMapSize
                                          << " bytes, map with names " << longMapSize << " bytes");
                      REQUIRE(bytes.size() < shortMapSize);
                      REQUIRE(shortMapSize < longMapSize);
                  });
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "A reader of version 1 keeps the fields that a newer writer appended",
                 "[MessageCompatibility][testAppendedFields]")
{
    // fields of several kinds that a newer writer of version 1 might append
    const std::vector<std::vector<std::vector<uint8_t>>> appendedFieldLists = {
        {{0xC0}},
        {{0xA6, 'f', 'u', 't', 'u', 'r', 'e'}},
        {{0x82, 0xA1, 'a', 0x01, 0xA1, 'b', 0xC3}},
        {{0xC4, 0x02, 0x01, 0x02}, {0x92, 0x01, 0x02}},
        {{0xD6, 0xFF, 0x65, 0x53, 0xF1, 0x00}, {0xCB, 0x3F, 0xF8, 0, 0, 0, 0, 0, 0}, {0xFF}},
    };
    std::for_each(goldenEnvelopes.cbegin(),
                  goldenEnvelopes.cend(),
                  [&appendedFieldLists](const GoldenEnvelope &goldenEnvelope) {
                      const std::vector<uint8_t> bytes = readGoldenFile(goldenEnvelope.name);
                      REQUIRE_FALSE(bytes.empty());
                      std::for_each(
                          appendedFieldLists.cbegin(),
                          appendedFieldLists.cend(),
                          [&goldenEnvelope,
                           &bytes](const std::vector<std::vector<uint8_t>> &fields) {
                              CAPTURE(goldenEnvelope.name, fields.size());
                              const std::vector<uint8_t> newerBytes
                                  = getBytesWithAppendedFields(bytes, fields);
                              REQUIRE(newerBytes.size() > bytes.size());

                              // the old reader gets every field it knows
                              const Envelope::Envelope envelope(newerBytes.data(),
                                                                newerBytes.size());
                              REQUIRE(envelope.getValid());
                              REQUIRE(envelope.getVersion() == Definitions::PROTOCOL_VERSION);
                              REQUIRE(envelope.getMessageType() == goldenEnvelope.messageType);
                              REQUIRE(envelope.getRequestId() == goldenEnvelope.requestId);
                              REQUIRE(envelope.getSentTime() == goldenEnvelope.sentTime);
                              REQUIRE(envelope.getBody() == goldenEnvelope.body);

                              // the appended fields stay in the bytes, so a broker forwards them to a reader that knows them
                              REQUIRE(envelope.getBytes() == newerBytes);
                              const Envelope::Envelope forwarded(envelope.getBytes().data(),
                                                                 envelope.getBytes().size());
                              REQUIRE(forwarded.getValid());
                              REQUIRE(forwarded.getBytes() == newerBytes);
                          });
                  });
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "A reader of version 1 refuses an envelope of another version",
                 "[MessageCompatibility][testOtherVersion]")
{
    // the version is the first field of every layout, so a newer layout is recognised before it is read
    const std::vector<uint8_t> bytes = readGoldenFile("request");
    REQUIRE_FALSE(bytes.empty());
    const std::vector<uint8_t> versions = {0, 2, 127, 255};
    std::for_each(versions.cbegin(), versions.cend(), [&bytes](const uint8_t version) {
        CAPTURE(static_cast<uint32_t>(version));
        std::vector<uint8_t> newerBytes = bytes;
        newerBytes.at(1) = version;
        if (version == 255) {
            newerBytes.insert(newerBytes.begin() + 1, 0xCC);
        }
        Envelope::Envelope envelope;
        const Definitions::MessageStatusType messageStatusType
            = Envelope::readEnvelope(newerBytes.data(), newerBytes.size(), envelope);
        REQUIRE(messageStatusType == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
        REQUIRE_FALSE(envelope.getValid());
        REQUIRE(envelope.getBytes().empty());
        REQUIRE(envelope.getBody().empty());
    });

    // a newer layout may change everything after the version: the old reader does not guess
    const std::vector<uint8_t> otherLayout = {0x92, 0x02, 0xA3, 'n', 'e', 'w'};
    const Envelope::Envelope otherEnvelope(otherLayout.data(), otherLayout.size());
    REQUIRE(otherEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "A change that is not an append is not compatible",
                 "[MessageCompatibility][testBreakingChanges]")
{
    // a field inserted in the middle moves the others, the old reader finds a string where it wants an integer
    const std::vector<uint8_t> bytes = readGoldenFile("request");
    REQUIRE_FALSE(bytes.empty());
    std::vector<uint8_t> inserted = bytes;
    inserted.at(0) = 0x96;
    inserted.insert(inserted.begin() + 2, {0xA1, 'x'});
    const Envelope::Envelope insertedEnvelope(inserted.data(), inserted.size());
    REQUIRE(insertedEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a field removed leaves the array too short
    const std::vector<uint8_t> shortBytes = {0x94, 0x01, 0x03, 0x01, 0x00};
    const Envelope::Envelope shortEnvelope(shortBytes.data(), shortBytes.size());
    REQUIRE(shortEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a changed type of a known field is refused: the request id of version 1 is an unsigned integer
    const std::vector<uint8_t> stringId = {0x95, 0x01, 0x03, 0xA1, '1', 0x00, 0xC0};
    const Envelope::Envelope stringEnvelope(stringId.data(), stringId.size());
    REQUIRE(stringEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the same fields as a map are not an envelope of version 1
    const std::vector<uint8_t> mapForm = {0x82, 0xA1, 'v', 0x01, 0xA1, 't', 0x03};
    const Envelope::Envelope mapEnvelope(mapForm.data(), mapForm.size());
    REQUIRE(mapEnvelope.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(
    TestMessageCompatibility,
    "An unknown message type is a valid envelope that the receiver answers with an error",
    "[MessageCompatibility][testUnknownMessageType]")
{
    // the envelope with the largest message type is well formed, only the receiver does not implement it
    const std::vector<uint8_t> bytes = readGoldenFile("largest-ids");
    REQUIRE_FALSE(bytes.empty());
    const Envelope::Envelope envelope(bytes.data(), bytes.size());
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getMessageType() == 0xFFFF);
    REQUIRE(Definitions::toMessageType(envelope.getMessageType())
            == Definitions::MessageType::UNKNOWN);
    REQUIRE(envelope.getMessageType() > Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE);

    // the receiver answers with an error response that names the request and the reason
    const ControlMessages::ErrorResponse
        errorResponse(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE,
                      envelope.getRequestId());
    REQUIRE(errorResponse.getValid());
    const Envelope::Envelope reply(static_cast<uint16_t>(Definitions::MessageType::ERROR_RESPONSE),
                                   envelope.getRequestId(),
                                   envelope.getSentTime(),
                                   errorResponse.getBytes());
    REQUIRE(reply.getValid());

    // the sender reads the reply and finds its request id and the reason
    const Envelope::Envelope receivedReply(reply.getBytes().data(), reply.getBytes().size());
    REQUIRE(receivedReply.getValid());
    REQUIRE(Definitions::toMessageType(receivedReply.getMessageType())
            == Definitions::MessageType::ERROR_RESPONSE);
    const ControlMessages::ErrorResponse receivedError(receivedReply.getBody().data(),
                                                       receivedReply.getBody().size());
    REQUIRE(receivedError.getValid());
    REQUIRE(receivedError.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(receivedError.getRequestId() == std::numeric_limits<uint64_t>::max());

    // a broker that does not know the type forwards the envelope without a change
    const Envelope::Envelope forwarded(envelope.getBytes().data(), envelope.getBytes().size());
    REQUIRE(forwarded.getBytes() == bytes);
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Every type of the library range has a name and the numbers are stable",
                 "[MessageCompatibility][testMessageTypeNumbers]")
{
    // the numbers are on the wire since version 1
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::UNKNOWN) == 0x0000);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT) == 0x0001);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE) == 0x0002);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::CONTROL_REQUEST) == 0x0003);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::CONTROL_RESPONSE) == 0x0004);
    REQUIRE(Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE == 0x00FF);
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Message status values are the error codes on the wire",
                 "[MessageCompatibility][testErrorCodes]")
{
    // the number of a status is its error code in an error response
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::UNKNOWN) == 0);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::DECODED) == 1);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::TOO_LARGE) == 2);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::TRUNCATED) == 3);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::MALFORMED_PAYLOAD)
            == 4);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::LIMIT_EXCEEDED) == 5);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::TRAILING_BYTES) == 6);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::OUT_OF_MEMORY) == 7);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::UNSUPPORTED_VERSION)
            == 8);
    REQUIRE(
        Definitions::fromMessageStatusType(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE)
        == 9);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::BUSY) == 10);

    // every error response with one of them travels and comes back
    for (uint8_t code = 0; code <= 10; ++code) {
        const Definitions::MessageStatusType messageStatusType = Definitions::toMessageStatusType(
            code);
        const ControlMessages::ErrorResponse errorResponse(messageStatusType, code);
        REQUIRE(errorResponse.getValid());
        const ControlMessages::ErrorResponse received(errorResponse.getBytes().data(),
                                                      errorResponse.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(Definitions::fromMessageStatusType(received.getRefusedMessageStatusType()) == code);
    }

    // a code that the protocol does not have is refused by the reader
    const std::vector<uint8_t> unknownCode = {0x92, 0x0B, 0x01};
    const ControlMessages::ErrorResponse refused(unknownCode.data(), unknownCode.size());
    REQUIRE(refused.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Control messages of version 1 have the layouts of the protocol",
                 "[MessageCompatibility][testControlLayouts]")
{
    // field counts of the layouts
    REQUIRE(Definitions::ENVELOPE_FIELD_COUNT == static_cast<size_t>(5));
    REQUIRE(Definitions::HEARTBEAT_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(Definitions::ERROR_RESPONSE_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(Definitions::CONTROL_REQUEST_FIELD_COUNT == static_cast<size_t>(1));
    REQUIRE(Definitions::CONTROL_RESPONSE_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(Definitions::CONTROL_STATISTIC_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(Definitions::JOURNAL_RECORD_FIELD_COUNT == static_cast<size_t>(5));

    // heartbeat: [name, counter]
    const ControlMessages::HeartbeatMessage heartbeat("node", 7);
    REQUIRE(heartbeat.getBytes() == std::vector<uint8_t>{0x92, 0xA4, 'n', 'o', 'd', 'e', 0x07});

    // error response: [status, request id]
    const ControlMessages::ErrorResponse
        errorResponse(Definitions::MessageStatusType::MALFORMED_PAYLOAD, 42);
    REQUIRE(errorResponse.getBytes() == std::vector<uint8_t>{0x92, 0x04, 0x2A});

    // control request: [command]
    const ControlMessages::ControlRequest controlRequest(
        ControlMessages::ControlCommandType::STATISTICS);
    REQUIRE(controlRequest.getBytes() == std::vector<uint8_t>{0x91, 0x02});

    // control response: [command, status text, [[name, value], ...]]
    const std::string statusText = "ok";
    const ControlMessages::ControlResponse
        controlResponse(ControlMessages::ControlCommandType::STATISTICS,
                        statusText,
                        {{"sent", 3}, {"lost", 0}});
    REQUIRE(controlResponse.getBytes()
            == std::vector<uint8_t>{0x93, 0x02, 0xA2, 'o',  'k',  0x92, 0x92, 0xA4, 's', 'e',
                                    'n',  't',  0x03, 0x92, 0xA4, 'l',  'o',  's',  't', 0x00});
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "Control messages of version 1 keep the fields that a newer writer appended",
                 "[MessageCompatibility][testControlAppendedFields]")
{
    // a heartbeat with a third field and an error response with a third field are read by the older reader
    const std::vector<uint8_t> heartbeatBytes
        = {0x93, 0xA4, 'n', 'o', 'd', 'e', 0x07, 0xA3, 'n', 'e', 'w'};
    const ControlMessages::HeartbeatMessage heartbeat(heartbeatBytes.data(), heartbeatBytes.size());
    REQUIRE(heartbeat.getValid());
    REQUIRE(heartbeat.getName() == "node");
    REQUIRE(heartbeat.getHeartbeatCounter() == static_cast<uint64_t>(7));
    REQUIRE(heartbeat.getBytes() == heartbeatBytes);
    const std::vector<uint8_t> errorBytes = {0x93, 0x09, 0x2A, 0xC3};
    const ControlMessages::ErrorResponse errorResponse(errorBytes.data(), errorBytes.size());
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(errorResponse.getRequestId() == static_cast<uint64_t>(42));

    // a message with fewer fields than version 1 is refused
    const std::vector<uint8_t> shortBytes = {0x91, 0xA4, 'n', 'o', 'd', 'e'};
    const ControlMessages::HeartbeatMessage shortHeartbeat(shortBytes.data(), shortBytes.size());
    REQUIRE(shortHeartbeat.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(
    TestMessageCompatibility,
    "Journal records of version 1 are read from the golden bytes of the Python reference",
    "[MessageCompatibility][testJournalGolden]")
{
    // three records that tools/msgpack_reference.py wrote: smallest formats, the largest values, an empty payload
    const std::vector<uint8_t> first = {0x95, 0x01, 0xCF, 0x00, 0x00, 0x01, 0x8B, 0xCF, 0xE5, 0x68,
                                        0x00, 0x03, 0xC4, 0x01, 0xC0, 0xCE, 0x6D, 0x34, 0x3F, 0x0B};
    const std::vector<uint8_t> second
        = {0x95, 0xCD, 0x01, 0x2C, 0xFF, 0xCD, 0xFF, 0xFF, 0xC4, 0x00, 0xCE, 0x51, 0x7C, 0x04, 0x37};
    const std::vector<uint8_t> third = {0x95,
                                        0xCF,
                                        0xFF,
                                        0xFF,
                                        0xFF,
                                        0xFF,
                                        0xFF,
                                        0xFF,
                                        0xFF,
                                        0xFF,
                                        0x00,
                                        0x00,
                                        0xC4,
                                        0x00,
                                        0xCE,
                                        0x84,
                                        0x82,
                                        0x2C,
                                        0x47};
    std::vector<uint8_t> bytes = first;
    bytes.insert(bytes.end(), second.cbegin(), second.cend());
    bytes.insert(bytes.end(), third.cbegin(), third.cend());
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());

    // the first record
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(1));
    REQUIRE(journalRecord.wallTime == 1700000000000ms);
    REQUIRE(journalRecord.recordType == 3);
    REQUIRE(journalRecord.payload == std::vector<uint8_t>{0xC0});
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == first);

    // the second record
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(300));
    REQUIRE(journalRecord.wallTime == -1ms);
    REQUIRE(journalRecord.recordType == 65535);
    REQUIRE(journalRecord.payload.empty());
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == second);

    // the third record
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == std::numeric_limits<uint64_t>::max());
    REQUIRE(journalRecord.wallTime == 0ms);
    REQUIRE(journalRecord.recordType == 0);
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == third);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageCompatibility,
                 "A journal record of a newer layout is skipped, not misread",
                 "[MessageCompatibility][testJournalOtherLayout]")
{
    // a record with a sixth field before the CRC32 has a different array size, the old reader skips it
    const std::vector<uint8_t> newerRecord
        = {0x96, 0x01, 0x00, 0x03, 0xC4, 0x01, 0xC0, 0xA1, 'x', 0xCE, 0x00, 0x00, 0x00, 0x00};
    MessageJournal::JournalRecord intact;
    intact.sequence = 2;
    intact.payload = {0xC0};
    std::vector<uint8_t> bytes = newerRecord;
    const std::vector<uint8_t> intactBytes = MessageJournal::getJournalRecordBytes(intact);
    bytes.insert(bytes.end(), intactBytes.cbegin(), intactBytes.cend());
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(2));
    REQUIRE(messageStreamReader.getSkippedByteCount() == newerRecord.size());
}
