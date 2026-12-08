#include <algorithm>
#include <chrono>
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
#include "../message/include/Envelope.h"
#include "../message/include/MessageInspector.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestEnvelope
{
public:
    /*
     * Envelope test fixture.
     */
    TestEnvelope()
        : versionField({0x01})
        , messageTypeField({0xCD, 0x01, 0x02})
        , requestIdField({0x05})
        , sentTimeField({0xCF, 0x00, 0x00, 0x01, 0x8B, 0xCF, 0xE5, 0x68, 0x7B})
        , bodyField({0xC4, 0x01, 0xC0})
        , runningText("running")
        , goldenBytes({0x95,
                       0x01,
                       0xCD,
                       0x01,
                       0x02,
                       0x05,
                       0xCF,
                       0x00,
                       0x00,
                       0x01,
                       0x8B,
                       0xCF,
                       0xE5,
                       0x68,
                       0x7B,
                       0xC4,
                       0x01,
                       0xC0})
    {}
    ~TestEnvelope() = default;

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

    /*
     * Get the bytes of a binary of the size.
     */
    [[nodiscard]] static std::vector<uint8_t> getBinaryBytes(const uint32_t size)
    {
        // write the header and the bytes
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_bin(size);
        std::vector<uint8_t> bytes(buffer.data(), buffer.data() + buffer.size());
        bytes.insert(bytes.end(), size, 0x42);
        return bytes;
    }

    /*
     * Get the bytes of an envelope array with the fields of the fixture and one field replaced.
     */
    [[nodiscard]] std::vector<uint8_t> getReplacedBytes(const size_t index,
                                                        const std::vector<uint8_t> &field) const
    {
        // replace the field
        std::vector<std::vector<uint8_t>> fields = {this->versionField,
                                                    this->messageTypeField,
                                                    this->requestIdField,
                                                    this->sentTimeField,
                                                    this->bodyField};
        fields.at(index) = field;
        return getArrayBytes(fields);
    }

    // delete copy and move operators
    TestEnvelope(const TestEnvelope &other) = delete;
    TestEnvelope &operator=(const TestEnvelope &other) = delete;
    TestEnvelope(TestEnvelope &&other) noexcept = delete;
    TestEnvelope &operator=(TestEnvelope &&other) noexcept = delete;

protected:
    const std::vector<uint8_t> versionField;     // version 1
    const std::vector<uint8_t> messageTypeField; // message type 0x0102
    const std::vector<uint8_t> requestIdField;   // request id 5
    const std::vector<uint8_t> sentTimeField;    // sent time 1700000000123 ms
    const std::vector<uint8_t> bodyField;        // body of one nil byte
    const std::string runningText;               // status text of a response
    const std::vector<uint8_t> goldenBytes;      // bytes of the envelope with these fields
};

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope without fields is not valid",
                 "[Envelope][testDefaultEnvelope]")
{
    // check the empty envelope
    const Envelope::Envelope envelope;
    REQUIRE_FALSE(envelope.getValid());
    REQUIRE(envelope.getMessageStatusType() == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(envelope.getBytes().empty());
    REQUIRE(envelope.getBody().empty());
    REQUIRE(envelope.getVersion() == 0);
    REQUIRE(envelope.getMessageType() == 0);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(0));
    REQUIRE(envelope.getSentTime() == 0ms);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope built from fields has the golden bytes",
                 "[Envelope][testBuild]")
{
    // build the envelope of the fixture
    const std::vector<uint8_t> body = {0xC0};
    const Envelope::Envelope envelope(0x0102, 5, 1700000000123ms, body);

    // check the fields and the bytes
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getVersion() == Definitions::PROTOCOL_VERSION);
    REQUIRE(envelope.getMessageType() == 0x0102);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(5));
    REQUIRE(envelope.getSentTime() == 1700000000123ms);
    REQUIRE(envelope.getBody() == body);
    REQUIRE(envelope.getBytes() == goldenBytes);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope is built with the extremes of every field",
                 "[Envelope][testBuild]")
{
    // build envelopes with the smallest and the largest values
    const std::vector<uint8_t> body = {0x01, 0x02};
    const Envelope::Envelope smallest(0, 0, 0ms, std::vector<uint8_t>());
    REQUIRE(smallest.getValid());
    REQUIRE(smallest.getBytes() == std::vector<uint8_t>({0x95, 0x01, 0x00, 0x00, 0x00, 0xC4, 0x00}));
    const Envelope::Envelope largest(std::numeric_limits<uint16_t>::max(),
                                     std::numeric_limits<uint64_t>::max(),
                                     std::chrono::milliseconds::max(),
                                     body);
    REQUIRE(largest.getValid());
    const Envelope::Envelope negative(7, 1, -86400000ms, body);
    REQUIRE(negative.getValid());

    // read each one back from its bytes
    const std::vector<const Envelope::Envelope *> envelopes = {&smallest, &largest, &negative};
    std::for_each(envelopes.cbegin(), envelopes.cend(), [](const Envelope::Envelope *envelope) {
        const Envelope::Envelope readBack(envelope->getBytes().data(), envelope->getBytes().size());
        REQUIRE(readBack.getValid());
        REQUIRE(readBack.getMessageType() == envelope->getMessageType());
        REQUIRE(readBack.getRequestId() == envelope->getRequestId());
        REQUIRE(readBack.getSentTime() == envelope->getSentTime());
        REQUIRE(readBack.getBody() == envelope->getBody());
        REQUIRE(readBack.getBytes() == envelope->getBytes());
    });
}

TEST_CASE_METHOD(TestEnvelope,
                 "Body is allowed up to the maximum binary size",
                 "[Envelope][testBodyLimit]")
{
    // build an envelope with the largest body (it fits into a message)
    const std::vector<uint8_t> largestBody(Settings::MaximumBinarySize, 0x5A);
    const Envelope::Envelope atLimit(1, 2, 3ms, largestBody);
    REQUIRE(atLimit.getValid());
    REQUIRE(atLimit.getBody().size() == Settings::MaximumBinarySize);
    REQUIRE(atLimit.getBytes().size() <= Settings::MaximumMessageSize);

    // decode it again
    const Envelope::Envelope readBack(atLimit.getBytes().data(), atLimit.getBytes().size());
    REQUIRE(readBack.getValid());
    REQUIRE(readBack.getBody() == largestBody);

    // build an envelope with one byte more
    const std::vector<uint8_t> tooLargeBody(Settings::MaximumBinarySize + 1, 0x5A);
    const Envelope::Envelope aboveLimit(1, 2, 3ms, tooLargeBody);
    REQUIRE_FALSE(aboveLimit.getValid());
    REQUIRE(aboveLimit.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(aboveLimit.getBytes().empty());
    REQUIRE(aboveLimit.getBody().empty());
}

TEST_CASE_METHOD(TestEnvelope, "Envelope is decoded from the golden bytes", "[Envelope][testDecode]")
{
    // decode the bytes
    const Envelope::Envelope envelope(goldenBytes.data(), goldenBytes.size());

    // check the fields
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getVersion() == 1);
    REQUIRE(envelope.getMessageType() == 0x0102);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(5));
    REQUIRE(envelope.getSentTime() == 1700000000123ms);
    REQUIRE(envelope.getBody() == std::vector<uint8_t>({0xC0}));
    REQUIRE(envelope.getBytes() == goldenBytes);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope keeps the bytes that it was decoded from",
                 "[Envelope][testKeepBytes]")
{
    // decode an envelope with a request id in a wider format than the smallest
    const std::vector<uint8_t> wideBytes = getReplacedBytes(2, {0xCE, 0x00, 0x00, 0x00, 0x05});
    REQUIRE_FALSE(wideBytes == goldenBytes);
    const Envelope::Envelope envelope(wideBytes.data(), wideBytes.size());
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(5));

    // check that the bytes are the received ones and not the smallest format
    REQUIRE(envelope.getBytes() == wideBytes);
    const Envelope::Envelope rebuilt(envelope.getMessageType(),
                                     envelope.getRequestId(),
                                     envelope.getSentTime(),
                                     envelope.getBody());
    REQUIRE(rebuilt.getBytes() == goldenBytes);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope of a newer version may append fields",
                 "[Envelope][testNewerFields]")
{
    // append a string and a map to the fields of version 1
    std::vector<std::vector<uint8_t>> fields = {versionField,
                                                messageTypeField,
                                                requestIdField,
                                                sentTimeField,
                                                bodyField,
                                                {0xA2, 0x68, 0x69},
                                                {0x81, 0xA1, 0x6B, 0xC0}};
    const std::vector<uint8_t> bytes = getArrayBytes(fields);
    const Envelope::Envelope envelope(bytes.data(), bytes.size());

    // check that the first five fields are read and the bytes keep all of them
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getMessageType() == 0x0102);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(5));
    REQUIRE(envelope.getBody() == std::vector<uint8_t>({0xC0}));
    REQUIRE(envelope.getBytes() == bytes);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope of another version is refused with its version",
                 "[Envelope][testUnsupportedVersion]")
{
    // decode envelopes of the versions before and after this one
    const std::vector<std::vector<uint8_t>> versions = {{0x00}, {0x02}, {0x7F}, {0xCC, 0xFF}};
    std::for_each(versions.cbegin(), versions.cend(), [this](const std::vector<uint8_t> &version) {
        const std::vector<uint8_t> bytes = getReplacedBytes(0, version);
        const Envelope::Envelope envelope(bytes.data(), bytes.size());
        REQUIRE_FALSE(envelope.getValid());
        REQUIRE(envelope.getMessageStatusType()
                == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
        REQUIRE(envelope.getBytes().empty());
        REQUIRE(envelope.getBody().empty());
        REQUIRE(envelope.getVersion() == version.back());
    });

    // decode envelopes of a version with another layout (only the version is certain)
    const std::vector<uint8_t> shortBytes = {0x91, 0x02};
    const Envelope::Envelope shortEnvelope(shortBytes.data(), shortBytes.size());
    REQUIRE(shortEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
    const std::vector<uint8_t> otherBytes = {0x93, 0x02, 0xA1, 0x61, 0xC0};
    const Envelope::Envelope otherEnvelope(otherBytes.data(), otherBytes.size());
    REQUIRE(otherEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope with a version that is not a byte is malformed",
                 "[Envelope][testMalformedVersion]")
{
    // decode envelopes whose version is a number above a byte, negative, text or nil
    const std::vector<std::vector<uint8_t>> versions = {{0xCD, 0x01, 0x00},
                                                        {0xFF},
                                                        {0xA1, 0x31},
                                                        {0xC0},
                                                        {0xCB, 0x3F, 0xF0, 0, 0, 0, 0, 0, 0}};
    std::for_each(versions.cbegin(), versions.cend(), [this](const std::vector<uint8_t> &version) {
        const std::vector<uint8_t> bytes = getReplacedBytes(0, version);
        const Envelope::Envelope envelope(bytes.data(), bytes.size());
        REQUIRE_FALSE(envelope.getValid());
        REQUIRE(envelope.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(envelope.getVersion() == 0);
    });
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope with a wrong field is malformed",
                 "[Envelope][testMalformedFields]")
{
    // replace each field after the version by values of another type or range
    const std::vector<std::pair<size_t, std::vector<uint8_t>>> cases = {
        {1, {0xCE, 0x00, 0x01, 0x00, 0x00}},
        {1, {0xFF}},
        {1, {0xA1, 0x31}},
        {1, {0xC0}},
        {2, {0xFF}},
        {2, {0xA1, 0x31}},
        {2, {0xCA, 0x00, 0x00, 0x00, 0x00}},
        {3, {0xA1, 0x31}},
        {3, {0xCF, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
        {3, {0xCB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
        {3, {0xC0}},
        {4, {0xA1, 0x61}},
        {4, {0x91, 0x01}},
        {4, {0xC0}},
        {4, {0x01}},
    };
    std::for_each(cases.cbegin(),
                  cases.cend(),
                  [this](const std::pair<size_t, std::vector<uint8_t>> &testCase) {
                      const std::vector<uint8_t> bytes = getReplacedBytes(testCase.first,
                                                                          testCase.second);
                      const Envelope::Envelope envelope(bytes.data(), bytes.size());
                      REQUIRE_FALSE(envelope.getValid());
                      REQUIRE(envelope.getMessageStatusType()
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                      REQUIRE(envelope.getBytes().empty());
                      REQUIRE(envelope.getBody().empty());
                      REQUIRE(envelope.getMessageType() == 0);
                      REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(0));
                  });
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope that is not an array of five fields is malformed",
                 "[Envelope][testMalformedShape]")
{
    // decode other types of object
    const std::vector<std::vector<uint8_t>> objects = {
        {0x80},
        {0x81, 0x01, 0x02},
        {0x01},
        {0xC0},
        {0xA1, 0x61},
        {0xC4, 0x01, 0x01},
        {0xC3},
    };
    std::for_each(objects.cbegin(), objects.cend(), [](const std::vector<uint8_t> &bytes) {
        const Envelope::Envelope envelope(bytes.data(), bytes.size());
        REQUIRE(envelope.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    });

    // decode arrays with too few fields
    const std::vector<std::vector<uint8_t>> shortArrays = {
        {0x90},
        getArrayBytes({versionField}),
        getArrayBytes({versionField, messageTypeField}),
        getArrayBytes({versionField, messageTypeField, requestIdField}),
        getArrayBytes({versionField, messageTypeField, requestIdField, sentTimeField}),
    };
    std::for_each(shortArrays.cbegin(), shortArrays.cend(), [](const std::vector<uint8_t> &bytes) {
        const Envelope::Envelope envelope(bytes.data(), bytes.size());
        REQUIRE_FALSE(envelope.getValid());
        REQUIRE(envelope.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(envelope.getVersion() == 0);
    });
}

TEST_CASE_METHOD(TestEnvelope,
                 "Envelope bytes are refused with the reason of the reader",
                 "[Envelope][testBoundaryMapping]")
{
    // decode no bytes and a size without bytes
    const Envelope::Envelope empty(nullptr, 0);
    REQUIRE(empty.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
    const Envelope::Envelope missing(nullptr, 1);
    REQUIRE(missing.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // decode a size above the maximum message size
    const Envelope::Envelope tooLarge(nullptr, Settings::MaximumMessageSize + 1);
    REQUIRE(tooLarge.getMessageStatusType() == Definitions::MessageStatusType::TOO_LARGE);

    // decode bytes after the envelope
    std::vector<uint8_t> trailing = goldenBytes;
    trailing.push_back(0x00);
    const Envelope::Envelope trailingEnvelope(trailing.data(), trailing.size());
    REQUIRE(trailingEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::TRAILING_BYTES);

    // decode a byte that MessagePack never uses
    const std::vector<uint8_t> unused = getReplacedBytes(2, {0xC1});
    const Envelope::Envelope unusedEnvelope(unused.data(), unused.size());
    REQUIRE(unusedEnvelope.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // decode a body above the maximum binary size
    const std::vector<uint8_t> largeBody = getReplacedBytes(4,
                                                            getBinaryBytes(static_cast<uint32_t>(
                                                                Settings::MaximumBinarySize + 1)));
    const Envelope::Envelope largeEnvelope(largeBody.data(), largeBody.size());
    REQUIRE(largeEnvelope.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // decode the bomb that declares four billion elements
    const std::vector<uint8_t> bomb = {0xDD, 0xFF, 0xFF, 0xFF, 0xFF};
    const Envelope::Envelope bombEnvelope(bomb.data(), bomb.size());
    REQUIRE(bombEnvelope.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE_FALSE(bombEnvelope.getValid());

    // decode an envelope that holds a bomb as its body field
    const std::vector<uint8_t> insideBomb = getReplacedBytes(4, bomb);
    const Envelope::Envelope insideEnvelope(insideBomb.data(), insideBomb.size());
    REQUIRE(insideEnvelope.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestEnvelope, "Envelope is truncated at every offset", "[Envelope][testTruncation]")
{
    // decode every shorter prefix of an envelope with a body
    const std::vector<uint8_t> body(40, 0x33);
    const Envelope::Envelope built(0x0102, 300, 1700000000123ms, body);
    const std::vector<uint8_t> &bytes = built.getBytes();
    REQUIRE(built.getValid());
    for (size_t size = 0; size < bytes.size(); ++size) {
        CAPTURE(size);
        const Envelope::Envelope envelope(bytes.data(), size);
        REQUIRE_FALSE(envelope.getValid());
        REQUIRE(envelope.getMessageStatusType() == Definitions::MessageStatusType::TRUNCATED);
    }
}

TEST_CASE_METHOD(TestEnvelope,
                 "Read function replaces the envelope and gives its status",
                 "[Envelope][readEnvelope]")
{
    // read a good envelope
    Envelope::Envelope envelope;
    REQUIRE(Envelope::readEnvelope(goldenBytes.data(), goldenBytes.size(), envelope)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(5));

    // read a refused one into the same envelope (nothing of the first stays)
    const std::vector<uint8_t> trailing = {0x01, 0x02};
    REQUIRE(Envelope::readEnvelope(trailing.data(), trailing.size(), envelope)
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE_FALSE(envelope.getValid());
    REQUIRE(envelope.getBytes().empty());
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(0));
    REQUIRE(envelope.getMessageStatusType() == Definitions::MessageStatusType::TRAILING_BYTES);

    // read an envelope of another version
    const std::vector<uint8_t> otherVersion = getReplacedBytes(0, {0x09});
    REQUIRE(Envelope::readEnvelope(otherVersion.data(), otherVersion.size(), envelope)
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
}

TEST_CASE_METHOD(TestEnvelope, "Envelope is copied with its bytes", "[Envelope][testCopy]")
{
    // copy a valid envelope
    const Envelope::Envelope original(goldenBytes.data(), goldenBytes.size());
    const Envelope::Envelope copy(original);
    REQUIRE(copy.getBytes() == goldenBytes);
    Envelope::Envelope assigned;
    assigned = original;
    REQUIRE(assigned.getValid());
    REQUIRE(assigned.getBody() == original.getBody());
}

TEST_CASE_METHOD(TestEnvelope,
                 "Inspector and text dump read an envelope as an array of five",
                 "[Envelope][testInspectorView]")
{
    // peek the type and dump the text
    msgpack::type::object_type objectType = msgpack::type::object_type::NIL;
    REQUIRE(MessageInspector::peekType(goldenBytes.data(), goldenBytes.size(), objectType));
    REQUIRE(objectType == msgpack::type::object_type::ARRAY);
    std::string text;
    REQUIRE(MessageInspector::getMessageText(goldenBytes.data(), goldenBytes.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text
            == "array 5\n"
               "  uint 1\n"
               "  uint 258\n"
               "  uint 5\n"
               "  uint 1700000000123\n"
               "  bin 1 C0\n");
}

TEST_CASE_METHOD(TestEnvelope,
                 "Broker forwards the body without decoding it",
                 "[Envelope][testForward]")
{
    // a sender wraps a heartbeat into an envelope
    const ControlMessages::HeartbeatMessage heartbeat("alpha", 42);
    REQUIRE(heartbeat.getValid());
    const uint16_t heartbeatType = Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT);
    const Envelope::Envelope sent(heartbeatType, 9, 1700000000000ms, heartbeat.getBytes());
    REQUIRE(sent.getValid());

    // the broker reads the header only and builds the next envelope around the same body
    Envelope::Envelope received;
    REQUIRE(Envelope::readEnvelope(sent.getBytes().data(), sent.getBytes().size(), received)
            == Definitions::MessageStatusType::DECODED);
    const Envelope::Envelope forwarded(received.getMessageType(),
                                       received.getRequestId(),
                                       received.getSentTime(),
                                       received.getBody());
    REQUIRE(forwarded.getBytes() == sent.getBytes());

    // the receiver decodes the body
    Envelope::Envelope arrived;
    REQUIRE(Envelope::readEnvelope(forwarded.getBytes().data(), forwarded.getBytes().size(), arrived)
            == Definitions::MessageStatusType::DECODED);
    const ControlMessages::HeartbeatMessage readBack(arrived.getBody().data(),
                                                     arrived.getBody().size());
    REQUIRE(readBack.getValid());
    REQUIRE(readBack.getName() == "alpha");
    REQUIRE(readBack.getHeartbeatCounter() == static_cast<uint64_t>(42));
}

TEST_CASE_METHOD(TestEnvelope,
                 "Server answers a request with the request id of the client",
                 "[Envelope][testRequestResponse]")
{
    // the client sends a statistics request
    const ControlMessages::ControlRequest controlRequest(
        ControlMessages::ControlCommandType::STATISTICS);
    const uint16_t requestType = Definitions::fromMessageType(
        Definitions::MessageType::CONTROL_REQUEST);
    const Envelope::Envelope request(requestType, 77, 1700000000000ms, controlRequest.getBytes());
    REQUIRE(request.getValid());

    // the server decodes it and answers with the same request id
    Envelope::Envelope receivedRequest;
    REQUIRE(
        Envelope::readEnvelope(request.getBytes().data(), request.getBytes().size(), receivedRequest)
        == Definitions::MessageStatusType::DECODED);
    const ControlMessages::ControlRequest receivedControlRequest(receivedRequest.getBody().data(),
                                                                 receivedRequest.getBody().size());
    REQUIRE(receivedControlRequest.getControlCommandType()
            == ControlMessages::ControlCommandType::STATISTICS);
    const std::vector<ControlMessages::ControlStatistic> statistics = {{"requests", 12}};
    const ControlMessages::ControlResponse
        controlResponse(receivedControlRequest.getControlCommandType(), runningText, statistics);
    const uint16_t responseType = Definitions::fromMessageType(
        Definitions::MessageType::CONTROL_RESPONSE);
    const Envelope::Envelope response(responseType,
                                      receivedRequest.getRequestId(),
                                      1700000000050ms,
                                      controlResponse.getBytes());

    // the client pairs the response with its request
    Envelope::Envelope receivedResponse;
    REQUIRE(Envelope::readEnvelope(response.getBytes().data(),
                                   response.getBytes().size(),
                                   receivedResponse)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(receivedResponse.getRequestId() == request.getRequestId());
    const ControlMessages::ControlResponse receivedControlResponse(receivedResponse.getBody().data(),
                                                                   receivedResponse.getBody().size());
    REQUIRE(receivedControlResponse.getValid());
    REQUIRE(receivedControlResponse.getStatusText() == "running");
    REQUIRE(receivedControlResponse.getControlStatistics().size() == static_cast<size_t>(1));
    REQUIRE(receivedControlResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(12));
}

TEST_CASE_METHOD(TestEnvelope,
                 "Server answers a bad request with an error response",
                 "[Envelope][testErrorReply]")
{
    // the server receives bytes that are not an envelope
    const std::vector<uint8_t> garbage = {0x92, 0x01, 0xC1};
    Envelope::Envelope received;
    const Definitions::MessageStatusType messageStatusType = Envelope::readEnvelope(garbage.data(),
                                                                                    garbage.size(),
                                                                                    received);
    REQUIRE(messageStatusType == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the server answers with the reason (the request id is unknown)
    const ControlMessages::ErrorResponse errorResponse(messageStatusType, received.getRequestId());
    const uint16_t errorType = Definitions::fromMessageType(
        Definitions::MessageType::ERROR_RESPONSE);
    const Envelope::Envelope reply(errorType,
                                   received.getRequestId(),
                                   1700000000000ms,
                                   errorResponse.getBytes());
    REQUIRE(reply.getValid());

    // the client reads the reason
    Envelope::Envelope receivedReply;
    REQUIRE(Envelope::readEnvelope(reply.getBytes().data(), reply.getBytes().size(), receivedReply)
            == Definitions::MessageStatusType::DECODED);
    const ControlMessages::ErrorResponse readBack(receivedReply.getBody().data(),
                                                  receivedReply.getBody().size());
    REQUIRE(readBack.getValid());
    REQUIRE(readBack.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the server refuses another version in the same way
    const std::vector<uint8_t> otherVersion = getReplacedBytes(0, {0x02});
    REQUIRE(Envelope::readEnvelope(otherVersion.data(), otherVersion.size(), received)
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
}

TEST_CASE_METHOD(TestEnvelope,
                 "Mutated envelope never crashes and a valid one rebuilds",
                 "[Envelope][testRandomBytes]")
{
    // change bytes of the golden envelope with a fixed seed
    std::mt19937 generator(12072026);
    static constexpr size_t roundCount = 4000;
    static constexpr size_t maximumChangeCount = 3;
    size_t validCount = 0;
    for (size_t round = 0; round < roundCount; ++round) {
        // change one to three bytes
        CAPTURE(round);
        std::vector<uint8_t> bytes = goldenBytes;
        const size_t changeCount = 1 + generator() % maximumChangeCount;
        for (size_t change = 0; change < changeCount; ++change) {
            bytes.at(generator() % bytes.size()) = static_cast<uint8_t>(generator() % 256);
        }

        // decode the changed bytes
        const Envelope::Envelope envelope(bytes.data(), bytes.size());

        // envelope must be valid to be rebuilt
        if (!envelope.getValid()) {
            REQUIRE(envelope.getBytes().empty());
            continue;
        }

        // rebuild the envelope and decode it again
        ++validCount;
        REQUIRE(envelope.getBytes() == bytes);
        const Envelope::Envelope rebuilt(envelope.getMessageType(),
                                         envelope.getRequestId(),
                                         envelope.getSentTime(),
                                         envelope.getBody());
        REQUIRE(rebuilt.getValid());
        const Envelope::Envelope second(rebuilt.getBytes().data(), rebuilt.getBytes().size());
        REQUIRE(second.getValid());
        REQUIRE(second.getMessageType() == envelope.getMessageType());
        REQUIRE(second.getRequestId() == envelope.getRequestId());
        REQUIRE(second.getSentTime() == envelope.getSentTime());
        REQUIRE(second.getBody() == envelope.getBody());
    }

    // check that mutations kept envelopes that decode
    REQUIRE(validCount > static_cast<size_t>(100));
}
