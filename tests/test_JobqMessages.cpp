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

#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestJobqMessages
{
public:
    /*
     * Jobq messages test fixture.
     */
    TestJobqMessages()
        : messageNames(getNames("submit accepted rejected "
                                "ready job result "
                                "failed disconnect chunk "
                                "credit statistics trace "
                                "peer_state dead_letters "))
        , validGoldenNames(
              getNames("submit submit_minimal submit_limits submit_named submit_named_limit "
                       "submit_v1 submit_extra_key submit_unread_values job "
                       "job_v1 accepted rejected "
                       "ready result_inline result_chunked "
                       "failed disconnect chunk "
                       "credit statistics trace "
                       "trace_finished peer_state dead_letters "
                       "dead_letters_empty "))
        , invalidGoldenNames(getNames(
              "invalid_submit_missing_service invalid_submit_empty_header "
              "invalid_submit_duplicate_key "
              "invalid_submit_duplicate_unknown_key invalid_submit_nine_keys "
              "invalid_submit_priority_zero "
              "invalid_submit_priority_four invalid_submit_priority_text "
              "invalid_submit_service_empty "
              "invalid_submit_service_long invalid_submit_service_binary "
              "invalid_submit_service_not_utf8 "
              "invalid_submit_deadline_integer "
              "invalid_submit_deadline_nanoseconds invalid_submit_trace_text "
              "invalid_submit_header_array "
              "invalid_submit_header_key_integer invalid_submit_client_name_long "
              "invalid_submit_client_name_binary invalid_job_attempt_text "
              "invalid_job_attempt_large "
              "invalid_ready_credit_zero invalid_ready_credit_65 invalid_ready_worker_name_long "
              "invalid_ready_service_empty invalid_ready_version_text invalid_rejected_status_zero "
              "invalid_rejected_status_17 invalid_result_status_zero invalid_result_checksum_large "
              "invalid_failed_text_binary invalid_disconnect_status_zero invalid_credit_zero "
              "invalid_credit_65 invalid_trace_event_zero invalid_trace_status_17 "
              "invalid_peer_state_zero invalid_peer_state_five invalid_statistics_pair_state_zero "
              "invalid_statistics_draining_integer invalid_statistics_row_short "
              "invalid_statistics_wait_negative "
              "invalid_dead_letters_101 invalid_dead_letters_status_zero "
              "invalid_dead_letters_not_array "
              "invalid_accepted_negative invalid_accepted_short "))
    {}
    ~TestJobqMessages() = default;

    /*
     * Get the names that a text holds, separated by spaces.
     */
    [[nodiscard]] static std::vector<std::string> getNames(const std::string &text)
    {
        // cut the text at every space
        std::vector<std::string> names;
        size_t start = 0;
        while (start < text.size()) {
            size_t end = text.find(' ', start);
            if (end == std::string::npos) {
                end = text.size();
            }
            if (end > start) {
                names.push_back(text.substr(start, end - start));
            }
            start = end + 1;
        }
        return names;
    }

    /*
     * Skip a test of the golden files in a build with other message limits, such as the small-limit build.
     */
    static void skipWithoutDefaultLimits()
    {
        // the reference tool writes the files for the limits of the default build
        if (Settings::MaximumMessageSize != 65536 || Settings::MaximumArraySize != 4096
            || Settings::MaximumMapSize != 64 || Settings::MaximumStringSize != 4096
            || Settings::MaximumBinarySize != 61440) {
            SKIP("The golden files need the message limits of the default build");
        }
    }

    /*
     * Read a file into bytes, get false when it does not exist.
     */
    [[nodiscard]] static bool readFile(const std::string &path, std::vector<uint8_t> &content)
    {
        // open the file in binary mode
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        // read all bytes
        const std::vector<char> characters((std::istreambuf_iterator<char>(file)),
                                           std::istreambuf_iterator<char>());
        content.assign(characters.cbegin(), characters.cend());
        return true;
    }

    /*
     * Read a golden file that tools/jobq_reference.py wrote, empty when the file is in neither place.
     */
    [[nodiscard]] static std::vector<uint8_t> getGoldenBytesWithName(const std::string &name)
    {
        // try the copy next to the test executable
        std::vector<uint8_t> content;
        const std::string fileName = name + ".msgpack";
        if (readFile("tests/test_data/jobq/" + fileName, content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/jobq/" + fileName, content)) {
            return content;
        }

        // the file is missing
        return std::vector<uint8_t>();
    }

    /*
     * Get whether two byte vectors are equal, a big one is not printed by the test report.
     */
    [[nodiscard]] static bool getBytesEqual(const std::vector<uint8_t> &first,
                                            const std::vector<uint8_t> &second)
    {
        // compare without printing the bytes
        return first == second;
    }

    /*
     * Get the bytes of an unsigned integer in its smallest format.
     */
    [[nodiscard]] static std::vector<uint8_t> getUintBytes(const uint64_t value)
    {
        // write the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeUint(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a signed integer in its smallest format.
     */
    [[nodiscard]] static std::vector<uint8_t> getIntBytes(const int64_t value)
    {
        // write the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeInt(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a string.
     */
    [[nodiscard]] static std::vector<uint8_t> getStringBytes(const std::string &value)
    {
        // write the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeString(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a binary.
     */
    [[nodiscard]] static std::vector<uint8_t> getBinaryBytes(const std::vector<uint8_t> &value)
    {
        // write the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeBinary(value.data(), value.size());
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a boolean.
     */
    [[nodiscard]] static std::vector<uint8_t> getBoolBytes(const bool value)
    {
        // write the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeBool(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a timestamp extension.
     */
    [[nodiscard]] static std::vector<uint8_t> getTimestampBytes(const std::chrono::milliseconds value)
    {
        // write the value alone
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeTimestamp(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a fixarray or array 16 that holds the encoded elements.
     */
    [[nodiscard]] static std::vector<uint8_t> getArrayBytes(
        const std::vector<std::vector<uint8_t>> &elements)
    {
        // write the header and the elements in turn
        std::vector<uint8_t> bytes;
        if (elements.size() <= static_cast<uint64_t>(15)) {
            bytes.push_back(static_cast<uint8_t>(0x90 + elements.size()));
        } else {
            bytes.push_back(0xDC);
            bytes.push_back(static_cast<uint8_t>(elements.size() >> static_cast<uint64_t>(8)));
            bytes.push_back(static_cast<uint8_t>(elements.size() & 0xFF));
        }
        std::for_each(elements.cbegin(),
                      elements.cend(),
                      [&bytes](const std::vector<uint8_t> &element) {
                          // append one element
                          bytes.insert(bytes.end(), element.cbegin(), element.cend());
                      });
        return bytes;
    }

    /*
     * Get the bytes of a map from the encoded keys and values in turn, up to 15 pairs.
     */
    [[nodiscard]] static std::vector<uint8_t> getMapBytes(
        const std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> &pairs)
    {
        // write the fixmap header and every key with its value
        std::vector<uint8_t> bytes(1, static_cast<uint8_t>(0x80 + pairs.size()));
        std::for_each(pairs.cbegin(),
                      pairs.cend(),
                      [&bytes](const std::pair<std::vector<uint8_t>, std::vector<uint8_t>> &pair) {
                          // append one key and its value
                          bytes.insert(bytes.end(), pair.first.cbegin(), pair.first.cend());
                          bytes.insert(bytes.end(), pair.second.cbegin(), pair.second.cend());
                      });
        return bytes;
    }

    /*
     * Get the bytes of a header map whose keys are text, from the key and the encoded value of every pair.
     */
    [[nodiscard]] static std::vector<uint8_t> getHeaderBytes(
        const std::vector<std::pair<std::string, std::vector<uint8_t>>> &pairs)
    {
        // encode every key as text
        std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> keyedPairs;
        std::for_each(pairs.cbegin(),
                      pairs.cend(),
                      [&keyedPairs](const std::pair<std::string, std::vector<uint8_t>> &pair) {
                          // keep one encoded key with its value
                          keyedPairs.push_back(
                              std::make_pair(getStringBytes(pair.first), pair.second));
                      });
        return getMapBytes(keyedPairs);
    }

    /*
     * Get the bytes of a SUBMIT or JOB body with the header bytes as they are.
     */
    [[nodiscard]] static std::vector<uint8_t> getJobBodyBytes(
        const std::vector<uint8_t> &headerBytes, const std::vector<uint8_t> &payload)
    {
        // job id 1, the header and the payload
        return getArrayBytes({getUintBytes(1), headerBytes, getBinaryBytes(payload)});
    }

    /*
     * Get the valid header pair of the service render.
     */
    [[nodiscard]] static std::pair<std::string, std::vector<uint8_t>> getServicePair()
    {
        // the one required key
        return std::make_pair(std::string("service"), getStringBytes("render"));
    }

    /*
     * Get a header with every key set.
     */
    [[nodiscard]] static JobqMessages::JobHeader getFullHeader()
    {
        // a value other than the default for every key
        JobqMessages::JobHeader jobHeader;
        jobHeader.service = "render";
        jobHeader.priorityType = JobqDefinitions::PriorityType::HIGH;
        jobHeader.deadline = std::chrono::milliseconds(1767225600123);
        jobHeader.traceId = 7;
        jobHeader.attempt = 2;
        return jobHeader;
    }

    /*
     * Get a header of a service with the defaults of every other key.
     */
    [[nodiscard]] static JobqMessages::JobHeader getServiceHeader(const std::string &service)
    {
        // the service and the defaults
        JobqMessages::JobHeader jobHeader;
        jobHeader.service = service;
        return jobHeader;
    }

    /*
     * Get the valid fields of a message as encoded bytes, in wire order.
     */
    [[nodiscard]] static std::vector<std::vector<uint8_t>> getFieldBytes(const std::string &message)
    {
        // the nested values of the bodies
        const std::vector<uint8_t> header = getHeaderBytes({getServicePair()});
        const std::vector<uint8_t> letter = getArrayBytes({getUintBytes(1),
                                                           getStringBytes("client"),
                                                           getStringBytes("render"),
                                                           getUintBytes(6),
                                                           getUintBytes(3),
                                                           getUintBytes(1000)});
        const std::vector<uint8_t> row = getArrayBytes({getStringBytes("render"),
                                                        getUintBytes(1),
                                                        getUintBytes(2),
                                                        getUintBytes(3),
                                                        getUintBytes(4),
                                                        getUintBytes(5),
                                                        getUintBytes(6)});
        const std::vector<uint8_t> counter = getArrayBytes(
            {getStringBytes("count"), getUintBytes(9)});

        // the fields of the named message, a dead letter list for any other name
        if (message == "submit") {
            return {getUintBytes(7), header, getBinaryBytes({1, 2}), getStringBytes("client")};
        }
        if (message == "job") {
            return {getUintBytes(7), header, getBinaryBytes({1, 2})};
        }
        if (message == "accepted") {
            return {getUintBytes(7), getUintBytes(3)};
        }
        if (message == "rejected") {
            return {getUintBytes(7), getUintBytes(2), getUintBytes(100)};
        }
        if (message == "ready") {
            return {getUintBytes(2),
                    getStringBytes("worker"),
                    getStringBytes("render"),
                    getUintBytes(4)};
        }
        if (message == "result") {
            return {getUintBytes(7),
                    getUintBytes(1),
                    getUintBytes(1),
                    getBinaryBytes({3}),
                    getUintBytes(0),
                    getUintBytes(1),
                    getUintBytes(5)};
        }
        if (message == "failed") {
            return {getUintBytes(7), getUintBytes(6), getUintBytes(3), getStringBytes("lost")};
        }
        if (message == "disconnect") {
            return {getUintBytes(9), getStringBytes("draining")};
        }
        if (message == "chunk") {
            return {getUintBytes(7), getUintBytes(1), getUintBytes(0), getUintBytes(2)};
        }
        if (message == "credit") {
            return {getUintBytes(7), getUintBytes(1), getUintBytes(4)};
        }
        if (message == "statistics") {
            return {getStringBytes("broker"),
                    getUintBytes(3),
                    getBoolBytes(true),
                    getArrayBytes({counter}),
                    getArrayBytes({row})};
        }
        if (message == "trace") {
            return {getUintBytes(7),
                    getUintBytes(8),
                    getUintBytes(4),
                    getStringBytes("render"),
                    getStringBytes("worker"),
                    getUintBytes(1),
                    getUintBytes(0)};
        }
        if (message == "peer_state") {
            return {getUintBytes(3), getStringBytes("broker")};
        }
        return {letter};
    }

    /*
     * Get the result of decoding bytes as the named message and whether the message is consistent:
     * a valid one keeps the bytes it came from and an invalid one keeps none.
     */
    [[nodiscard]] static Definitions::MessageStatusType getDecodedStatusType(
        const std::string &message, const std::vector<uint8_t> &bytes, bool &consistent)
    {
        // decode with the class of the named message, a dead letter list for any other name
        const uint8_t *data = bytes.data();
        const size_t size = bytes.size();
        if (message == "submit") {
            const JobqMessages::SubmitRequest received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "accepted") {
            const JobqMessages::AcceptedResponse received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "rejected") {
            const JobqMessages::RejectedResponse received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "ready") {
            const JobqMessages::ReadyMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "job") {
            const JobqMessages::JobMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "result") {
            const JobqMessages::ResultMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "failed") {
            const JobqMessages::FailedMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "disconnect") {
            const JobqMessages::DisconnectMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "chunk") {
            const JobqMessages::ChunkMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "credit") {
            const JobqMessages::CreditMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "statistics") {
            const JobqMessages::StatisticsMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "trace") {
            const JobqMessages::TraceMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        if (message == "peer_state") {
            const JobqMessages::PeerStateMessage received(data, size);
            consistent = getConsistent(received, bytes);
            return received.getMessageStatusType();
        }
        const JobqMessages::DeadLetterList received(data, size);
        consistent = getConsistent(received, bytes);
        return received.getMessageStatusType();
    }

    /*
     * Get whether a received message keeps the bytes it came from when it is valid and none when it is not.
     */
    [[nodiscard]] static bool getConsistent(const ControlMessages::GenericMessage &genericMessage,
                                            const std::vector<uint8_t> &bytes)
    {
        // a valid message keeps its bytes, a refused one keeps none
        if (genericMessage.getValid()) {
            return genericMessage.getBytes() == bytes
                   && genericMessage.getMessageStatusType()
                          == Definitions::MessageStatusType::DECODED;
        }
        return genericMessage.getBytes().empty();
    }

    /*
     * Get the status of decoding bytes as the named message.
     */
    [[nodiscard]] static Definitions::MessageStatusType getStatusType(
        const std::string &message, const std::vector<uint8_t> &bytes)
    {
        // decode and require a consistent message
        bool consistent = false;
        const Definitions::MessageStatusType messageStatusType = getDecodedStatusType(message,
                                                                                      bytes,
                                                                                      consistent);
        REQUIRE(consistent);
        return messageStatusType;
    }

    /*
     * Get the message that a golden file belongs to from its name.
     */
    [[nodiscard]] std::string getMessageWithGoldenName(const std::string &name) const
    {
        // an invalid file names the message after its prefix
        const std::string stem = name.compare(0, 8, "invalid_") == 0 ? name.substr(8) : name;
        std::string found;
        std::for_each(this->messageNames.cbegin(),
                      this->messageNames.cend(),
                      [&stem, &found](const std::string &message) {
                          // the longest message name that starts the stem wins
                          const bool prefixed = stem == message
                                                || stem.compare(0, message.size() + 1, message + "_")
                                                       == 0;
                          if (prefixed && message.size() > found.size()) {
                              found = message;
                          }
                      });
        return found;
    }

    // delete copy and move operators
    TestJobqMessages(const TestJobqMessages &other) = delete;
    TestJobqMessages &operator=(const TestJobqMessages &other) = delete;
    TestJobqMessages(TestJobqMessages &&other) noexcept = delete;
    TestJobqMessages &operator=(TestJobqMessages &&other) noexcept = delete;

protected:
    const std::vector<std::string> messageNames;       // message names of the golden files
    const std::vector<std::string> validGoldenNames;   // golden files that decode
    const std::vector<std::string> invalidGoldenNames; // golden files that every reader refuses
};

TEST_CASE_METHOD(TestJobqMessages,
                 "Submit request can be built and received",
                 "[JobqMessages][SubmitRequest]")
{
    // build a submission with every header key, a payload and a client name
    const std::vector<uint8_t> payload = {0, 1, 2, 255};
    const JobqMessages::SubmitRequest request(42, getFullHeader(), payload, "client-1");
    REQUIRE(request.getValid());
    REQUIRE(request.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(request.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(getBytesEqual(request.getPayload(), payload));
    REQUIRE(request.getClientName() == "client-1");

    // decode the bytes of the message
    const JobqMessages::SubmitRequest received(request.getBytes().data(), request.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(getBytesEqual(received.getBytes(), request.getBytes()));
    REQUIRE(received.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(getBytesEqual(received.getPayload(), payload));
    REQUIRE(received.getJobHeader().service == "render");
    REQUIRE(received.getJobHeader().priorityType == JobqDefinitions::PriorityType::HIGH);
    REQUIRE(received.getJobHeader().deadline == std::chrono::milliseconds(1767225600123));
    REQUIRE(received.getJobHeader().traceId == static_cast<uint64_t>(7));
    REQUIRE(received.getClientName() == "client-1");

    // the attempt belongs to the broker, a submission never carries it and a reader does not trust it
    REQUIRE(received.getJobHeader().attempt == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Submit request appends the client name to the older layout",
                 "[JobqMessages][SubmitRequest][testClientName]")
{
    // a name is the fourth field, a submission without one writes the older layout of three fields
    const JobqMessages::SubmitRequest named(1, getServiceHeader("a"), std::vector<uint8_t>(), "c");
    REQUIRE(named.getBytes().at(0) == 0x90 + JobqDefinitions::SUBMIT_FIELD_COUNT);
    REQUIRE(named.getBytes().back() == 'c');
    REQUIRE(named.getBytes().at(named.getBytes().size() - 2) == static_cast<uint8_t>(0xA1));
    const JobqMessages::SubmitRequest unnamed(1, getServiceHeader("a"), std::vector<uint8_t>(), "");
    REQUIRE(unnamed.getBytes().at(0) == 0x90 + JobqDefinitions::UNNAMED_SUBMIT_FIELD_COUNT);
    REQUIRE(unnamed.getBytes().size() + 2 == named.getBytes().size());

    // the older layout names no client, an empty name of the fourth field names none either
    const JobqMessages::SubmitRequest receivedUnnamed(unnamed.getBytes().data(),
                                                      unnamed.getBytes().size());
    REQUIRE(receivedUnnamed.getValid());
    REQUIRE(receivedUnnamed.getClientName().empty());
    const std::vector<uint8_t> emptyName = getArrayBytes({getUintBytes(1),
                                                          getHeaderBytes({getServicePair()}),
                                                          getBinaryBytes(std::vector<uint8_t>()),
                                                          getStringBytes("")});
    const JobqMessages::SubmitRequest receivedEmpty(emptyName.data(), emptyName.size());
    REQUIRE(receivedEmpty.getValid());
    REQUIRE(receivedEmpty.getClientName().empty());

    // a name of 32 bytes is read, one of 33 bytes and a binary one are refused
    const std::string longest(JobqSettings::MAXIMUM_PEER_NAME_SIZE, 'c');
    const JobqMessages::SubmitRequest longestName(1,
                                                  getServiceHeader("a"),
                                                  std::vector<uint8_t>(),
                                                  longest);
    const JobqMessages::SubmitRequest receivedLongest(longestName.getBytes().data(),
                                                      longestName.getBytes().size());
    REQUIRE(receivedLongest.getValid());
    REQUIRE(receivedLongest.getClientName() == longest);
    const JobqMessages::SubmitRequest tooLong(1,
                                              getServiceHeader("a"),
                                              std::vector<uint8_t>(),
                                              longest + "c");
    REQUIRE(getStatusType("submit", tooLong.getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> binaryName = getArrayBytes({getUintBytes(1),
                                                           getHeaderBytes({getServicePair()}),
                                                           getBinaryBytes(std::vector<uint8_t>()),
                                                           getBinaryBytes({'c'})});
    REQUIRE(getStatusType("submit", binaryName)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Submit request writes its fields in the documented bytes",
                 "[JobqMessages][SubmitRequest]")
{
    // the smallest submission: job id 1, service a, normal priority, empty payload
    const JobqMessages::SubmitRequest request(1, getServiceHeader("a"), std::vector<uint8_t>(), "");
    const std::vector<uint8_t> expected = {0x93, 0x01, 0x82, 0xA7, 's',  'e',  'r', 'v', 'i',
                                           'c',  'e',  0xA1, 'a',  0xA8, 'p',  'r', 'i', 'o',
                                           'r',  'i',  't',  'y',  0x02, 0xC4, 0x00};
    REQUIRE(getBytesEqual(request.getBytes(), expected));

    // a deadline and a trace id add their keys, in the smallest format
    JobqMessages::JobHeader jobHeader = getServiceHeader("a");
    jobHeader.deadline = 1000ms;
    jobHeader.traceId = 300;
    const JobqMessages::SubmitRequest traced(1, jobHeader, std::vector<uint8_t>(), "");
    const std::vector<uint8_t> expectedTail = {0xA8, 'd',  'e',  'a',  'd',  'l',  'i',  'n', 'e',
                                               0xD6, 0xFF, 0x00, 0x00, 0x00, 0x01, 0xA5, 't', 'r',
                                               'a',  'c',  'e',  0xCD, 0x01, 0x2C, 0xC4, 0x00};
    REQUIRE(traced.getBytes().at(2) == static_cast<uint64_t>(0x84));
    REQUIRE(std::search(traced.getBytes().cbegin(),
                        traced.getBytes().cend(),
                        expectedTail.cbegin(),
                        expectedTail.cend())
            != traced.getBytes().cend());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Header of a version 1 submission holds the service only",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // the header map of version 1 has one key
    const std::vector<uint8_t> bytes = getJobBodyBytes(getHeaderBytes({getServicePair()}), {9});
    const JobqMessages::SubmitRequest request(bytes.data(), bytes.size());
    REQUIRE(request.getValid());
    REQUIRE(request.getJobHeader().service == "render");

    // the other keys have the defaults of the struct
    REQUIRE(request.getJobHeader().priorityType == JobqDefinitions::PriorityType::NORMAL);
    REQUIRE(request.getJobHeader().deadline == std::chrono::milliseconds::zero());
    REQUIRE(request.getJobHeader().traceId == static_cast<uint64_t>(0));
    REQUIRE(request.getJobHeader().attempt == static_cast<uint64_t>(1));
    REQUIRE(getBytesEqual(request.getPayload(), std::vector<uint8_t>({9})));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Header keys that this build does not know are skipped",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // a newer writer adds keys of every value type, nested ones included
    const std::vector<uint8_t> nested = getArrayBytes(
        {getUintBytes(1), getMapBytes({{getStringBytes("k"), getBoolBytes(true)}})});
    const std::vector<uint8_t> headerBytes = getHeaderBytes({getServicePair(),
                                                             {"x-new", nested},
                                                             {"priority", getUintBytes(3)},
                                                             {"x-text", getStringBytes("note")},
                                                             {"x-time", getTimestampBytes(5000ms)}});
    const std::vector<uint8_t> bytes = getJobBodyBytes(headerBytes, std::vector<uint8_t>());
    const JobqMessages::SubmitRequest request(bytes.data(), bytes.size());
    REQUIRE(request.getValid());
    REQUIRE(request.getJobHeader().service == "render");
    REQUIRE(request.getJobHeader().priorityType == JobqDefinitions::PriorityType::HIGH);

    // the bytes are kept as they came, so a broker may forward what a newer writer wrote
    REQUIRE(getBytesEqual(request.getBytes(), bytes));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Attempt key of a submission is ignored",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // a client sends an attempt of 9, and one of the wrong type, the broker trusts neither
    const std::vector<uint8_t> headerBytes = getHeaderBytes(
        {getServicePair(), {"attempt", getUintBytes(9)}});
    const std::vector<uint8_t> bytes = getJobBodyBytes(headerBytes, std::vector<uint8_t>());
    const JobqMessages::SubmitRequest request(bytes.data(), bytes.size());
    REQUIRE(request.getValid());
    REQUIRE(request.getJobHeader().attempt == static_cast<uint64_t>(1));
    const std::vector<uint8_t> textBytes
        = getJobBodyBytes(getHeaderBytes({getServicePair(), {"attempt", getStringBytes("nine")}}),
                          std::vector<uint8_t>());
    const JobqMessages::SubmitRequest textRequest(textBytes.data(), textBytes.size());
    REQUIRE(textRequest.getValid());
    REQUIRE(textRequest.getJobHeader().attempt == static_cast<uint64_t>(1));

    // building a submission never writes the attempt, whatever the header holds
    JobqMessages::JobHeader jobHeader = getServiceHeader("render");
    jobHeader.attempt = 5;
    const JobqMessages::SubmitRequest built(1, jobHeader, std::vector<uint8_t>(), "");
    const std::string text(built.getBytes().cbegin(), built.getBytes().cend());
    REQUIRE(text.find("attempt") == std::string::npos);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Job message carries the attempt of the broker",
                 "[JobqMessages][JobMessage]")
{
    // build the job of the second attempt under its dispatch id
    const uint64_t dispatchId = (static_cast<uint64_t>(1767225600123) << static_cast<uint64_t>(20))
                                + 5;
    const JobqMessages::JobMessage job(dispatchId, getFullHeader(), {1, 2, 3});
    REQUIRE(job.getValid());
    const JobqMessages::JobMessage received(job.getBytes().data(), job.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getJobId() == dispatchId);
    REQUIRE(received.getJobHeader().service == "render");
    REQUIRE(received.getJobHeader().priorityType == JobqDefinitions::PriorityType::HIGH);
    REQUIRE(received.getJobHeader().deadline == std::chrono::milliseconds(1767225600123));
    REQUIRE(received.getJobHeader().traceId == static_cast<uint64_t>(7));
    REQUIRE(received.getJobHeader().attempt == static_cast<uint64_t>(2));
    REQUIRE(getBytesEqual(received.getPayload(), std::vector<uint8_t>({1, 2, 3})));

    // the attempt is written even for the first one, and at its largest
    JobqMessages::JobHeader first = getServiceHeader("render");
    const JobqMessages::JobMessage firstJob(1, first, std::vector<uint8_t>());
    const std::string text(firstJob.getBytes().cbegin(), firstJob.getBytes().cend());
    REQUIRE_FALSE(text.find("attempt") == std::string::npos);
    first.attempt = std::numeric_limits<uint32_t>::max();
    const JobqMessages::JobMessage lastJob(1, first, std::vector<uint8_t>());
    const JobqMessages::JobMessage receivedLast(lastJob.getBytes().data(),
                                                lastJob.getBytes().size());
    REQUIRE(receivedLast.getJobHeader().attempt == std::numeric_limits<uint32_t>::max());

    // a job of version 1 has the first attempt
    const std::vector<uint8_t> bytes = getJobBodyBytes(getHeaderBytes({getServicePair()}),
                                                       std::vector<uint8_t>());
    const JobqMessages::JobMessage version1(bytes.data(), bytes.size());
    REQUIRE(version1.getValid());
    REQUIRE(version1.getJobHeader().attempt == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Job id of a message may be zero or the largest value",
                 "[JobqMessages][SubmitRequest][JobMessage]")
{
    // both ends of the 64-bit range round-trip in a submission and a job
    const std::vector<uint64_t> jobIds = {0,
                                          1,
                                          127,
                                          128,
                                          255,
                                          256,
                                          65535,
                                          65536,
                                          0xFFFFFFFF,
                                          0x100000000,
                                          std::numeric_limits<uint64_t>::max()};
    for (size_t index = 0; index < jobIds.size(); ++index) {
        const JobqMessages::SubmitRequest request(jobIds.at(index),
                                                  getServiceHeader("a"),
                                                  std::vector<uint8_t>(),
                                                  "");
        const JobqMessages::SubmitRequest receivedRequest(request.getBytes().data(),
                                                          request.getBytes().size());
        REQUIRE(receivedRequest.getValid());
        REQUIRE(receivedRequest.getJobId() == jobIds.at(index));
        const JobqMessages::JobMessage job(jobIds.at(index),
                                           getServiceHeader("a"),
                                           std::vector<uint8_t>());
        const JobqMessages::JobMessage receivedJob(job.getBytes().data(), job.getBytes().size());
        REQUIRE(receivedJob.getValid());
        REQUIRE(receivedJob.getJobId() == jobIds.at(index));
    }

    // every integer takes its smallest format
    REQUIRE(getBytesEqual(JobqMessages::AcceptedResponse(127, 0).getBytes(),
                          std::vector<uint8_t>({0x92, 0x7F, 0x00})));
    REQUIRE(getBytesEqual(JobqMessages::AcceptedResponse(128, 0).getBytes(),
                          std::vector<uint8_t>({0x92, 0xCC, 0x80, 0x00})));
    REQUIRE(getBytesEqual(JobqMessages::AcceptedResponse(256, 0).getBytes(),
                          std::vector<uint8_t>({0x92, 0xCD, 0x01, 0x00, 0x00})));
    REQUIRE(getBytesEqual(JobqMessages::AcceptedResponse(65536, 0).getBytes(),
                          std::vector<uint8_t>({0x92, 0xCE, 0x00, 0x01, 0x00, 0x00, 0x00})));
    REQUIRE(getBytesEqual(JobqMessages::AcceptedResponse(0x100000000, 0).getBytes(),
                          std::vector<uint8_t>(
                              {0x92, 0xCF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00})));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Header with the service alone is enough",
                 "[JobqMessages][JobHeader]")
{
    // service names of 1 and 32 bytes are valid, UTF-8 counts bytes
    const std::string mmiService = "mmi.service";
    const std::string accentedService = "d\xC3\xA9j\xC3\xA0-vu";
    const std::vector<std::string> services = {"a",
                                               std::string(32, 's'),
                                               mmiService,
                                               accentedService};
    for (size_t index = 0; index < services.size(); ++index) {
        const JobqMessages::SubmitRequest request(1,
                                                  getServiceHeader(services.at(index)),
                                                  std::vector<uint8_t>(),
                                                  "");
        const JobqMessages::SubmitRequest received(request.getBytes().data(),
                                                   request.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getJobHeader().service == services.at(index));
    }

    // 16 two-byte characters are 32 bytes, 17 are 33
    std::string accents;
    for (size_t index = 0; index < 16; ++index) {
        accents += "\xC3\xA9";
    }
    const JobqMessages::SubmitRequest accepted(1,
                                               getServiceHeader(accents),
                                               std::vector<uint8_t>(),
                                               "");
    const JobqMessages::SubmitRequest receivedAccepted(accepted.getBytes().data(),
                                                       accepted.getBytes().size());
    REQUIRE(receivedAccepted.getValid());
    const JobqMessages::SubmitRequest tooLong(1,
                                              getServiceHeader(accents + "\xC3\xA9"),
                                              std::vector<uint8_t>(),
                                              "");
    const JobqMessages::SubmitRequest receivedLong(tooLong.getBytes().data(),
                                                   tooLong.getBytes().size());
    REQUIRE(receivedLong.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Header refusals are malformed payloads",
                 "[JobqMessages][SubmitRequest][JobMessage][JobHeader]")
{
    // every case breaks one rule, the service pair is present unless the case removes it
    const std::vector<
        std::pair<std::string, std::vector<std::pair<std::string, std::vector<uint8_t>>>>>
        cases = {
            {"no keys", {}},
            {"missing service", {{"priority", getUintBytes(2)}}},
            {"service twice", {getServicePair(), getServicePair()}},
            {"priority twice",
             {getServicePair(), {"priority", getUintBytes(2)}, {"priority", getUintBytes(3)}}},
            {"unknown key twice",
             {getServicePair(), {"x", getUintBytes(1)}, {"x", getUintBytes(2)}}},
            {"service integer", {{"service", getUintBytes(1)}}},
            {"service binary", {{"service", getBinaryBytes({'a'})}}},
            {"service empty", {{"service", getStringBytes("")}}},
            {"service 33 bytes", {{"service", getStringBytes(std::string(33, 's'))}}},
            {"service invalid UTF-8", {{"service", {0xA2, 0xC3, 0x28}}}},
            {"priority 0", {getServicePair(), {"priority", getUintBytes(0)}}},
            {"priority 4", {getServicePair(), {"priority", getUintBytes(4)}}},
            {"priority 256", {getServicePair(), {"priority", getUintBytes(256)}}},
            {"priority negative", {getServicePair(), {"priority", getIntBytes(-1)}}},
            {"priority text", {getServicePair(), {"priority", getStringBytes("high")}}},
            {"priority boolean", {getServicePair(), {"priority", getBoolBytes(true)}}},
            {"deadline integer", {getServicePair(), {"deadline", getUintBytes(1767225600)}}},
            {"deadline text", {getServicePair(), {"deadline", getStringBytes("tomorrow")}}},
            {"deadline other extension", {getServicePair(), {"deadline", {0xD6, 0x05, 0, 0, 0, 1}}}},
            {"deadline 5 byte timestamp",
             {getServicePair(), {"deadline", {0xC7, 0x05, 0xFF, 0, 0, 0, 0, 1}}}},
            {"trace text", {getServicePair(), {"trace", getStringBytes("7")}}},
            {"trace negative", {getServicePair(), {"trace", getIntBytes(-7)}}},
            {"trace float", {getServicePair(), {"trace", {0xCA, 0x40, 0x00, 0x00, 0x00}}}},
        };
    for (size_t index = 0; index < cases.size(); ++index) {
        const std::vector<uint8_t> bytes = getJobBodyBytes(getHeaderBytes(cases.at(index).second),
                                                           std::vector<uint8_t>());
        INFO(cases.at(index).first);
        REQUIRE(getStatusType("submit", bytes) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(getStatusType("job", bytes) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }

    // a header that is no map, and keys that are no text
    REQUIRE(getStatusType("submit",
                          getJobBodyBytes(getArrayBytes({getStringBytes("render")}),
                                          std::vector<uint8_t>()))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(
        getStatusType("submit", getJobBodyBytes(getStringBytes("render"), std::vector<uint8_t>()))
        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("submit", getJobBodyBytes({0xC0}, std::vector<uint8_t>()))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("submit",
                          getJobBodyBytes(getMapBytes(
                                              {{getUintBytes(1), getUintBytes(2)},
                                               {getStringBytes("service"), getStringBytes("a")}}),
                                          std::vector<uint8_t>()))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Attempt of a job message must fit 32 bits",
                 "[JobqMessages][JobMessage][JobHeader]")
{
    // the attempt of a job is read and checked
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> good
        = {getServicePair(), {"attempt", getUintBytes(0xFFFFFFFF)}};
    REQUIRE(getStatusType("job", getJobBodyBytes(getHeaderBytes(good), std::vector<uint8_t>()))
            == Definitions::MessageStatusType::DECODED);
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> large
        = {getServicePair(), {"attempt", getUintBytes(0x100000000)}};
    REQUIRE(getStatusType("job", getJobBodyBytes(getHeaderBytes(large), std::vector<uint8_t>()))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> text = {getServicePair(),
                                                                            {"attempt",
                                                                             getStringBytes("2")}};
    REQUIRE(getStatusType("job", getJobBodyBytes(getHeaderBytes(text), std::vector<uint8_t>()))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Header holds at most eight keys",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // eight keys are the limit of the settings
    std::vector<std::pair<std::string, std::vector<uint8_t>>> pairs = {getServicePair()};
    for (size_t index = 1; index < JobqSettings::MAXIMUM_HEADER_KEY_COUNT; ++index) {
        pairs.push_back(std::make_pair("x-" + std::to_string(index), getUintBytes(index)));
    }
    REQUIRE(pairs.size() == JobqSettings::MAXIMUM_HEADER_KEY_COUNT);
    REQUIRE(getStatusType("submit", getJobBodyBytes(getHeaderBytes(pairs), std::vector<uint8_t>()))
            == Definitions::MessageStatusType::DECODED);

    // the ninth key is refused even when every key is valid, by the map limit of the library when that is as low
    pairs.push_back(std::make_pair(std::string("x-9"), getUintBytes(9)));
    const Definitions::MessageStatusType refusal
        = Settings::MaximumMapSize > JobqSettings::MAXIMUM_HEADER_KEY_COUNT
              ? Definitions::MessageStatusType::MALFORMED_PAYLOAD
              : Definitions::MessageStatusType::LIMIT_EXCEEDED;
    REQUIRE(getStatusType("submit", getJobBodyBytes(getHeaderBytes(pairs), std::vector<uint8_t>()))
            == refusal);
    REQUIRE(getStatusType("job", getJobBodyBytes(getHeaderBytes(pairs), std::vector<uint8_t>()))
            == refusal);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Priority of a job is one of the three lanes",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // every lane round-trips
    const std::vector<JobqDefinitions::PriorityType> priorities
        = {JobqDefinitions::PriorityType::LOW,
           JobqDefinitions::PriorityType::NORMAL,
           JobqDefinitions::PriorityType::HIGH};
    for (size_t index = 0; index < priorities.size(); ++index) {
        JobqMessages::JobHeader jobHeader = getServiceHeader("a");
        jobHeader.priorityType = priorities.at(index);
        const JobqMessages::SubmitRequest request(1, jobHeader, std::vector<uint8_t>(), "");
        const JobqMessages::SubmitRequest received(request.getBytes().data(),
                                                   request.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getJobHeader().priorityType == priorities.at(index));
    }

    // a writer that builds the unknown lane writes what a reader refuses
    JobqMessages::JobHeader unknown = getServiceHeader("a");
    unknown.priorityType = JobqDefinitions::PriorityType::UNKNOWN;
    const JobqMessages::SubmitRequest request(1, unknown, std::vector<uint8_t>(), "");
    REQUIRE(request.getValid());
    REQUIRE(getStatusType("submit", request.getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Deadline of a job is the timestamp extension",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // a deadline of zero is no deadline and is not written
    const JobqMessages::SubmitRequest none(1, getServiceHeader("a"), std::vector<uint8_t>(), "");
    const std::string noneText(none.getBytes().cbegin(), none.getBytes().cend());
    REQUIRE(noneText.find("deadline") == std::string::npos);

    // other values round-trip, around the three layouts of the timestamp
    const std::vector<int64_t> deadlines = {1,
                                            999,
                                            1000,
                                            1001,
                                            1500,
                                            4294967295000,
                                            4294967296000,
                                            17179869183999,
                                            17179869184000,
                                            1767225600123,
                                            -1,
                                            -1000,
                                            -1001,
                                            std::numeric_limits<int64_t>::max(),
                                            std::numeric_limits<int64_t>::min()};
    for (size_t index = 0; index < deadlines.size(); ++index) {
        JobqMessages::JobHeader jobHeader = getServiceHeader("a");
        jobHeader.deadline = std::chrono::milliseconds(deadlines.at(index));
        const JobqMessages::SubmitRequest request(1, jobHeader, std::vector<uint8_t>(), "");
        REQUIRE(request.getValid());
        const JobqMessages::SubmitRequest received(request.getBytes().data(),
                                                   request.getBytes().size());
        INFO(deadlines.at(index));
        REQUIRE(received.getValid());
        REQUIRE(received.getJobHeader().deadline == jobHeader.deadline);
    }

    // the writer takes the smallest layout, 32 bits for whole seconds, 64 bits for a fraction
    JobqMessages::JobHeader whole = getServiceHeader("a");
    whole.deadline = 5000ms;
    const std::vector<uint8_t> wholeBytes
        = JobqMessages::SubmitRequest(1, whole, std::vector<uint8_t>(), "").getBytes();
    const std::vector<uint8_t> thirtyTwo = {0xD6, 0xFF, 0x00, 0x00, 0x00, 0x05};
    REQUIRE(std::search(wholeBytes.cbegin(), wholeBytes.cend(), thirtyTwo.cbegin(), thirtyTwo.cend())
            != wholeBytes.cend());
    JobqMessages::JobHeader fraction = getServiceHeader("a");
    fraction.deadline = 5001ms;
    const std::vector<uint8_t> fractionBytes
        = JobqMessages::SubmitRequest(1, fraction, std::vector<uint8_t>(), "").getBytes();
    const std::vector<uint8_t> sixtyFour = {0xD7, 0xFF};
    REQUIRE(std::search(fractionBytes.cbegin(),
                        fractionBytes.cend(),
                        sixtyFour.cbegin(),
                        sixtyFour.cend())
            != fractionBytes.cend());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Deadline reader takes every layout and refuses bad nanoseconds",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // timestamp 32: whole seconds
    const std::vector<uint8_t> layout32 = {0xD6, 0xFF, 0x00, 0x00, 0x00, 0x0A};
    const std::vector<uint8_t> bytes32 = getJobBodyBytes(getHeaderBytes({getServicePair(),
                                                                         {"deadline", layout32}}),
                                                         std::vector<uint8_t>());
    const JobqMessages::SubmitRequest request32(bytes32.data(), bytes32.size());
    REQUIRE(request32.getValid());
    REQUIRE(request32.getJobHeader().deadline == 10000ms);

    // timestamp 64: 999999999 nanoseconds above 34 bits of seconds, the sub-millisecond part is dropped
    const uint64_t packed = (static_cast<uint64_t>(999999999) << static_cast<uint64_t>(34)) | 10;
    std::vector<uint8_t> layout64 = {0xD7, 0xFF};
    for (int shift = 56; shift >= 0; shift -= 8) {
        layout64.push_back(static_cast<uint8_t>((packed >> shift) & 0xFF));
    }
    const std::vector<uint8_t> bytes64 = getJobBodyBytes(getHeaderBytes({getServicePair(),
                                                                         {"deadline", layout64}}),
                                                         std::vector<uint8_t>());
    const JobqMessages::SubmitRequest request64(bytes64.data(), bytes64.size());
    REQUIRE(request64.getValid());
    REQUIRE(request64.getJobHeader().deadline == 10999ms);

    // timestamp 96 with a negative second, and a nanosecond count one above the largest
    const std::vector<uint8_t> layout96
        = {0xC7, 0x0C, 0xFF, 0x1D, 0xCD, 0x65, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const std::vector<uint8_t> bytes96 = getJobBodyBytes(getHeaderBytes({getServicePair(),
                                                                         {"deadline", layout96}}),
                                                         std::vector<uint8_t>());
    const JobqMessages::SubmitRequest request96(bytes96.data(), bytes96.size());
    REQUIRE(request96.getValid());
    REQUIRE(request96.getJobHeader().deadline == -500ms);
    std::vector<uint8_t> tooMany = layout96;
    tooMany.at(3) = 0x3B;
    tooMany.at(4) = 0x9A;
    tooMany.at(5) = 0xCA;
    tooMany.at(6) = 0x00;
    const std::vector<uint8_t> bytesMany = getJobBodyBytes(getHeaderBytes({getServicePair(),
                                                                           {"deadline", tooMany}}),
                                                           std::vector<uint8_t>());
    REQUIRE(getStatusType("submit", bytesMany) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // 999999999 is the largest count that is allowed
    std::vector<uint8_t> largest = layout96;
    largest.at(3) = 0x3B;
    largest.at(4) = 0x9A;
    largest.at(5) = 0xC9;
    largest.at(6) = 0xFF;
    const std::vector<uint8_t> bytesLargest
        = getJobBodyBytes(getHeaderBytes({getServicePair(), {"deadline", largest}}),
                          std::vector<uint8_t>());
    REQUIRE(getStatusType("submit", bytesLargest) == Definitions::MessageStatusType::DECODED);

    // a deadline of zero that a writer sent anyway is no deadline
    const std::vector<uint8_t> zero
        = getJobBodyBytes(getHeaderBytes({getServicePair(), {"deadline", getTimestampBytes(0ms)}}),
                          std::vector<uint8_t>());
    const JobqMessages::SubmitRequest zeroRequest(zero.data(), zero.size());
    REQUIRE(zeroRequest.getValid());
    REQUIRE(zeroRequest.getJobHeader().deadline == std::chrono::milliseconds::zero());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Trace id of a header covers the whole 64-bit range",
                 "[JobqMessages][SubmitRequest][JobHeader]")
{
    // zero is not written, every other value round-trips
    const std::vector<uint64_t> traceIds
        = {0, 1, 255, 256, 0xFFFFFFFF, 0x100000000, std::numeric_limits<uint64_t>::max()};
    for (size_t index = 0; index < traceIds.size(); ++index) {
        JobqMessages::JobHeader jobHeader = getServiceHeader("a");
        jobHeader.traceId = traceIds.at(index);
        const JobqMessages::SubmitRequest request(1, jobHeader, std::vector<uint8_t>(), "");
        const std::string text(request.getBytes().cbegin(), request.getBytes().cend());
        const bool written = text.find("trace") != std::string::npos;
        const bool traced = traceIds.at(index) != 0;
        REQUIRE(written == traced);
        const JobqMessages::SubmitRequest received(request.getBytes().data(),
                                                   request.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getJobHeader().traceId == traceIds.at(index));
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Payload of a job is limited to the maximum payload size",
                 "[JobqMessages][SubmitRequest][JobMessage]")
{
    // a payload of the maximum size passes, bytes of every value included, and is never decoded
    std::vector<uint8_t> payload(JobqSettings::MaximumPayloadSize);
    for (size_t index = 0; index < payload.size(); ++index) {
        payload.at(index) = static_cast<uint8_t>(index % 251);
    }
    const JobqMessages::SubmitRequest request(1, getServiceHeader("a"), payload, "");
    REQUIRE(request.getValid());
    const JobqMessages::SubmitRequest received(request.getBytes().data(), request.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(getBytesEqual(received.getPayload(), payload));
    const JobqMessages::JobMessage job(1, getServiceHeader("a"), payload);
    REQUIRE(job.getValid());
    REQUIRE(getStatusType("job", job.getBytes()) == Definitions::MessageStatusType::DECODED);

    // one byte more is built but refused by every reader
    payload.push_back(0);
    const JobqMessages::SubmitRequest large(1, getServiceHeader("a"), payload, "");
    REQUIRE(large.getValid());
    REQUIRE(getStatusType("submit", large.getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const JobqMessages::JobMessage largeJob(1, getServiceHeader("a"), payload);
    REQUIRE(getStatusType("job", largeJob.getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> resultBytes
        = JobqMessages::ResultMessage(1, 1, JobqDefinitions::JobqStatusType::DONE, payload, 0, 0, 0)
              .getBytes();
    REQUIRE(getStatusType("result", resultBytes)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Payload above the binary limit is not built",
                 "[JobqMessages][SubmitRequest][JobMessage][ResultMessage]")
{
    // the writer refuses a binary above the limit of the library and clears the fields
    const std::vector<uint8_t> payload(Settings::MaximumBinarySize + 1, 0x55);
    const JobqMessages::SubmitRequest request(42, getFullHeader(), payload, "");
    REQUIRE_FALSE(request.getValid());
    REQUIRE(request.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(request.getBytes().empty());
    REQUIRE(request.getJobId() == static_cast<uint64_t>(0));
    REQUIRE(request.getPayload().empty());
    REQUIRE(request.getJobHeader().service.empty());
    const JobqMessages::JobMessage job(42, getFullHeader(), payload);
    REQUIRE_FALSE(job.getValid());
    REQUIRE(job.getJobId() == static_cast<uint64_t>(0));
    const JobqMessages::ResultMessage
        result(42, 1, JobqDefinitions::JobqStatusType::DONE, payload, 0, 0, 0);
    REQUIRE_FALSE(result.getValid());
    REQUIRE(result.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(result.getJobId() == static_cast<uint64_t>(0));
    REQUIRE(result.getPayload().empty());
    REQUIRE(result.getJobqStatusType() == JobqDefinitions::JobqStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Accepted response can be built and received",
                 "[JobqMessages][AcceptedResponse]")
{
    // build and decode
    const JobqMessages::AcceptedResponse response(42, 7);
    REQUIRE(response.getValid());
    REQUIRE(getBytesEqual(response.getBytes(), std::vector<uint8_t>({0x92, 0x2A, 0x07})));
    const JobqMessages::AcceptedResponse received(response.getBytes().data(),
                                                  response.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(received.getQueuedCount() == static_cast<uint64_t>(7));

    // both fields cover the 64-bit range
    const JobqMessages::AcceptedResponse largest(std::numeric_limits<uint64_t>::max(),
                                                 std::numeric_limits<uint64_t>::max());
    const JobqMessages::AcceptedResponse receivedLargest(largest.getBytes().data(),
                                                         largest.getBytes().size());
    REQUIRE(receivedLargest.getJobId() == std::numeric_limits<uint64_t>::max());
    REQUIRE(receivedLargest.getQueuedCount() == std::numeric_limits<uint64_t>::max());
    const JobqMessages::AcceptedResponse zero(static_cast<uint64_t>(0), static_cast<uint64_t>(0));
    const JobqMessages::AcceptedResponse receivedZero(zero.getBytes().data(),
                                                      zero.getBytes().size());
    REQUIRE(receivedZero.getValid());
    REQUIRE(receivedZero.getJobId() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Rejected response can be built and received",
                 "[JobqMessages][RejectedResponse]")
{
    // build and decode every reason
    for (uint8_t number = 1; number <= 16; ++number) {
        const JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::toJobqStatusType(
            number);
        const JobqMessages::RejectedResponse response(7,
                                                      jobqStatusType,
                                                      static_cast<uint64_t>(1000 * number));
        REQUIRE(response.getValid());
        const JobqMessages::RejectedResponse received(response.getBytes().data(),
                                                      response.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getJobId() == static_cast<uint64_t>(7));
        REQUIRE(received.getJobqStatusType() == jobqStatusType);
        REQUIRE(received.getLimit() == static_cast<uint64_t>(1000 * number));
    }

    // a reason without a limit has zero
    const JobqMessages::RejectedResponse noLimit(std::numeric_limits<uint64_t>::max(),
                                                 JobqDefinitions::JobqStatusType::DRAINING,
                                                 0);
    const JobqMessages::RejectedResponse received(noLimit.getBytes().data(),
                                                  noLimit.getBytes().size());
    REQUIRE(received.getJobId() == std::numeric_limits<uint64_t>::max());
    REQUIRE(received.getLimit() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Ready message can be built and received",
                 "[JobqMessages][ReadyMessage]")
{
    // build and decode
    const JobqMessages::ReadyMessage ready(2, "worker-1", "render", 4);
    REQUIRE(ready.getValid());
    REQUIRE(getBytesEqual(ready.getBytes(),
                          std::vector<uint8_t>({0x94,
                                                0x02,
                                                0xA8,
                                                'w',
                                                'o',
                                                'r',
                                                'k',
                                                'e',
                                                'r',
                                                '-',
                                                '1',
                                                0xA6,
                                                'r',
                                                'e',
                                                'n',
                                                'd',
                                                'e',
                                                'r',
                                                0x04})));
    const JobqMessages::ReadyMessage received(ready.getBytes().data(), ready.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getProtocolVersion() == static_cast<uint64_t>(2));
    REQUIRE(received.getWorkerName() == "worker-1");
    REQUIRE(received.getService() == "render");
    REQUIRE(received.getCredit() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Ready message limits its names and its credit",
                 "[JobqMessages][ReadyMessage]")
{
    // the credit is 1 to the maximum
    for (uint32_t credit = 0; credit <= JobqSettings::MAXIMUM_WORKER_CREDIT + 2; ++credit) {
        const JobqMessages::ReadyMessage ready(2, "w", "s", credit);
        REQUIRE(ready.getValid());
        const bool inRange = credit >= 1 && credit <= JobqSettings::MAXIMUM_WORKER_CREDIT;
        INFO(credit);
        REQUIRE(getStatusType("ready", ready.getBytes())
                == (inRange ? Definitions::MessageStatusType::DECODED
                            : Definitions::MessageStatusType::MALFORMED_PAYLOAD));
    }
    REQUIRE(
        getStatusType("ready",
                      JobqMessages::ReadyMessage(2, "w", "s", std::numeric_limits<uint32_t>::max())
                          .getBytes())
        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the worker name has up to 32 bytes and may be empty, the service has 1 to 32
    REQUIRE(getStatusType("ready",
                          JobqMessages::ReadyMessage(2, std::string(32, 'w'), "s", 1).getBytes())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getStatusType("ready", JobqMessages::ReadyMessage(2, "", "s", 1).getBytes())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getStatusType("ready",
                          JobqMessages::ReadyMessage(2, std::string(33, 'w'), "s", 1).getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("ready",
                          JobqMessages::ReadyMessage(2, "w", std::string(32, 's'), 1).getBytes())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getStatusType("ready",
                          JobqMessages::ReadyMessage(2, "w", std::string(33, 's'), 1).getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("ready", JobqMessages::ReadyMessage(2, "w", "", 1).getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the broker decides about the protocol version, so every one of 8 bits decodes
    const std::vector<uint8_t> versions = {0, 1, 2, 3, 255};
    for (size_t index = 0; index < versions.size(); ++index) {
        const JobqMessages::ReadyMessage ready(versions.at(index), "w", "s", 1);
        const JobqMessages::ReadyMessage received(ready.getBytes().data(), ready.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getProtocolVersion() == versions.at(index));
    }
    std::vector<std::vector<uint8_t>> fields = getFieldBytes("ready");
    fields.at(0) = getUintBytes(256);
    REQUIRE(getStatusType("ready", getArrayBytes(fields))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Result message can be built and received",
                 "[JobqMessages][ResultMessage]")
{
    // an inline result
    const JobqMessages::ResultMessage
        inlineResult(42, 2, JobqDefinitions::JobqStatusType::DONE, {1, 2, 3}, 0, 3, 0x12345678);
    REQUIRE(inlineResult.getValid());
    const JobqMessages::ResultMessage received(inlineResult.getBytes().data(),
                                               inlineResult.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(received.getAttempt() == static_cast<uint64_t>(2));
    REQUIRE(received.getJobqStatusType() == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(getBytesEqual(received.getPayload(), std::vector<uint8_t>({1, 2, 3})));
    REQUIRE(received.getChunkCount() == static_cast<uint64_t>(0));
    REQUIRE(received.getResultSize() == static_cast<uint64_t>(3));
    REQUIRE(received.getResultChecksum() == static_cast<uint64_t>(0x12345678));

    // a chunked result announces its chunks, its size and its CRC32 with a payload that is empty
    const JobqMessages::ResultMessage chunked(std::numeric_limits<uint64_t>::max(),
                                              std::numeric_limits<uint32_t>::max(),
                                              JobqDefinitions::JobqStatusType::WORKER_FAILED,
                                              {},
                                              std::numeric_limits<uint64_t>::max(),
                                              std::numeric_limits<uint64_t>::max(),
                                              std::numeric_limits<uint32_t>::max());
    const JobqMessages::ResultMessage receivedChunked(chunked.getBytes().data(),
                                                      chunked.getBytes().size());
    REQUIRE(receivedChunked.getValid());
    REQUIRE(receivedChunked.getJobId() == std::numeric_limits<uint64_t>::max());
    REQUIRE(receivedChunked.getAttempt() == std::numeric_limits<uint32_t>::max());
    REQUIRE(receivedChunked.getJobqStatusType() == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(receivedChunked.getPayload().empty());
    REQUIRE(receivedChunked.getChunkCount() == std::numeric_limits<uint64_t>::max());
    REQUIRE(receivedChunked.getResultSize() == std::numeric_limits<uint64_t>::max());
    REQUIRE(receivedChunked.getResultChecksum() == std::numeric_limits<uint32_t>::max());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Failed and disconnect messages carry a reason and a text",
                 "[JobqMessages][FailedMessage][DisconnectMessage]")
{
    // failed
    const JobqMessages::FailedMessage failed(42,
                                             JobqDefinitions::JobqStatusType::DEAD_LETTERED,
                                             3,
                                             "worker lost three times");
    REQUIRE(failed.getValid());
    const JobqMessages::FailedMessage receivedFailed(failed.getBytes().data(),
                                                     failed.getBytes().size());
    REQUIRE(receivedFailed.getValid());
    REQUIRE(receivedFailed.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(receivedFailed.getJobqStatusType() == JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    REQUIRE(receivedFailed.getAttemptCount() == static_cast<uint64_t>(3));
    REQUIRE(receivedFailed.getReasonText() == "worker lost three times");

    // disconnect, with an empty text and with a text of the largest size
    const JobqMessages::DisconnectMessage disconnect(JobqDefinitions::JobqStatusType::UNKNOWN_WORKER,
                                                     "");
    const JobqMessages::DisconnectMessage receivedDisconnect(disconnect.getBytes().data(),
                                                             disconnect.getBytes().size());
    REQUIRE(receivedDisconnect.getJobqStatusType()
            == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(receivedDisconnect.getReasonText().empty());
    const std::string longText(Settings::MaximumStringSize, 'x');
    const JobqMessages::FailedMessage longFailed(1,
                                                 JobqDefinitions::JobqStatusType::CANCELLED,
                                                 1,
                                                 longText);
    const JobqMessages::FailedMessage receivedLong(longFailed.getBytes().data(),
                                                   longFailed.getBytes().size());
    REQUIRE(receivedLong.getValid());
    REQUIRE(receivedLong.getReasonText() == longText);

    // a text above the library limit is not built
    const JobqMessages::DisconnectMessage tooLong(JobqDefinitions::JobqStatusType::DRAINING,
                                                  std::string(Settings::MaximumStringSize + 1, 'x'));
    REQUIRE_FALSE(tooLong.getValid());
    REQUIRE(tooLong.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(tooLong.getReasonText().empty());
    REQUIRE(tooLong.getJobqStatusType() == JobqDefinitions::JobqStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Chunk and credit messages round-trip",
                 "[JobqMessages][ChunkMessage][CreditMessage]")
{
    // chunk
    const JobqMessages::ChunkMessage chunk(42, 2, 17, 18);
    REQUIRE(getBytesEqual(chunk.getBytes(), std::vector<uint8_t>({0x94, 0x2A, 0x02, 0x11, 0x12})));
    const JobqMessages::ChunkMessage receivedChunk(chunk.getBytes().data(), chunk.getBytes().size());
    REQUIRE(receivedChunk.getValid());
    REQUIRE(receivedChunk.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(receivedChunk.getAttempt() == static_cast<uint64_t>(2));
    REQUIRE(receivedChunk.getChunkIndex() == static_cast<uint64_t>(17));
    REQUIRE(receivedChunk.getChunkCount() == static_cast<uint64_t>(18));

    // the largest values
    const JobqMessages::ChunkMessage largest(std::numeric_limits<uint64_t>::max(),
                                             std::numeric_limits<uint32_t>::max(),
                                             std::numeric_limits<uint64_t>::max(),
                                             std::numeric_limits<uint64_t>::max());
    const JobqMessages::ChunkMessage receivedLargest(largest.getBytes().data(),
                                                     largest.getBytes().size());
    REQUIRE(receivedLargest.getValid());
    REQUIRE(receivedLargest.getChunkIndex() == std::numeric_limits<uint64_t>::max());

    // credit, 1 to the maximum worker credit
    const JobqMessages::CreditMessage credit(42, 2, 4);
    REQUIRE(getBytesEqual(credit.getBytes(), std::vector<uint8_t>({0x93, 0x2A, 0x02, 0x04})));
    const JobqMessages::CreditMessage receivedCredit(credit.getBytes().data(),
                                                     credit.getBytes().size());
    REQUIRE(receivedCredit.getValid());
    REQUIRE(receivedCredit.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(receivedCredit.getAttempt() == static_cast<uint64_t>(2));
    REQUIRE(receivedCredit.getCredit() == static_cast<uint64_t>(4));
    REQUIRE(getStatusType("credit", JobqMessages::CreditMessage(1, 1, 0).getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("credit", JobqMessages::CreditMessage(1, 1, 64).getBytes())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getStatusType("credit", JobqMessages::CreditMessage(1, 1, 65).getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Statistics message can be built and received",
                 "[JobqMessages][StatisticsMessage]")
{
    // build counters and two services
    std::vector<ControlMessages::ControlStatistic> counters(2);
    counters.at(0).name = "jobs.accepted";
    counters.at(0).value = 100000;
    counters.at(1).name = "jobs.done";
    counters.at(1).value = std::numeric_limits<uint64_t>::max();
    std::vector<JobqMessages::ServiceStatistic> services(2);
    services.at(0).service = "render";
    services.at(0).queuedCount = 5;
    services.at(0).runningCount = 2;
    services.at(0).workerCount = 3;
    services.at(0).deadLetterCount = 1;
    services.at(0).medianWaitTime = 12ms;
    services.at(0).tailWaitTime = 340ms;
    services.at(1).service = "encode";
    services.at(1).queuedCount = std::numeric_limits<uint64_t>::max();
    const JobqMessages::StatisticsMessage statistics("broker-a",
                                                     JobqDefinitions::PairStateType::ACTIVE,
                                                     true,
                                                     counters,
                                                     services);
    REQUIRE(statistics.getValid());

    // decode the bytes
    const JobqMessages::StatisticsMessage received(statistics.getBytes().data(),
                                                   statistics.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getBrokerName() == "broker-a");
    REQUIRE(received.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(received.getDraining());
    REQUIRE(received.getControlStatistics().size() == counters.size());
    REQUIRE(received.getControlStatistics().at(0).name == "jobs.accepted");
    REQUIRE(received.getControlStatistics().at(0).value == static_cast<uint64_t>(100000));
    REQUIRE(received.getControlStatistics().at(1).value == std::numeric_limits<uint64_t>::max());
    REQUIRE(received.getServiceStatistics().size() == services.size());
    REQUIRE(received.getServiceStatistics().at(0).service == "render");
    REQUIRE(received.getServiceStatistics().at(0).queuedCount == static_cast<uint64_t>(5));
    REQUIRE(received.getServiceStatistics().at(0).runningCount == static_cast<uint64_t>(2));
    REQUIRE(received.getServiceStatistics().at(0).workerCount == static_cast<uint64_t>(3));
    REQUIRE(received.getServiceStatistics().at(0).deadLetterCount == static_cast<uint64_t>(1));
    REQUIRE(received.getServiceStatistics().at(0).medianWaitTime == 12ms);
    REQUIRE(received.getServiceStatistics().at(0).tailWaitTime == 340ms);
    REQUIRE(received.getServiceStatistics().at(1).queuedCount
            == std::numeric_limits<uint64_t>::max());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Statistics message may be empty and keeps the layout of control counters",
                 "[JobqMessages][StatisticsMessage]")
{
    // no counters and no services
    const JobqMessages::StatisticsMessage empty("b",
                                                JobqDefinitions::PairStateType::PASSIVE,
                                                false,
                                                std::vector<ControlMessages::ControlStatistic>(),
                                                std::vector<JobqMessages::ServiceStatistic>());
    REQUIRE(getBytesEqual(empty.getBytes(),
                          std::vector<uint8_t>({0x95, 0xA1, 'b', 0x04, 0xC2, 0x90, 0x90})));
    const JobqMessages::StatisticsMessage received(empty.getBytes().data(), empty.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE_FALSE(received.getDraining());
    REQUIRE(received.getControlStatistics().empty());
    REQUIRE(received.getServiceStatistics().empty());

    // the counters are the array of [name, value] of a control response, so a control response reads them
    std::vector<ControlMessages::ControlStatistic> counters(1);
    counters.at(0).name = "jobs.accepted";
    counters.at(0).value = 7;
    const JobqMessages::StatisticsMessage statistics("b",
                                                     JobqDefinitions::PairStateType::PRIMARY,
                                                     false,
                                                     counters,
                                                     std::vector<JobqMessages::ServiceStatistic>());
    const std::string okText = "ok";
    const ControlMessages::ControlResponse response(ControlMessages::ControlCommandType::STATISTICS,
                                                    okText,
                                                    counters);
    const std::vector<uint8_t> counterBytes
        = {0x91, 0x92, 0xAD, 'j', 'o', 'b', 's', '.', 'a', 'c', 'c', 'e', 'p', 't', 'e', 'd', 0x07};
    REQUIRE(std::search(statistics.getBytes().cbegin(),
                        statistics.getBytes().cend(),
                        counterBytes.cbegin(),
                        counterBytes.cend())
            != statistics.getBytes().cend());
    REQUIRE(std::search(response.getBytes().cbegin(),
                        response.getBytes().cend(),
                        counterBytes.cbegin(),
                        counterBytes.cend())
            != response.getBytes().cend());

    // a negative wait time is written as zero
    std::vector<JobqMessages::ServiceStatistic> services(1);
    services.at(0).service = "s";
    services.at(0).medianWaitTime = -5ms;
    services.at(0).tailWaitTime = std::chrono::milliseconds::max();
    const JobqMessages::StatisticsMessage negative("b",
                                                   JobqDefinitions::PairStateType::ACTIVE,
                                                   false,
                                                   {},
                                                   services);
    const JobqMessages::StatisticsMessage receivedNegative(negative.getBytes().data(),
                                                           negative.getBytes().size());
    REQUIRE(receivedNegative.getValid());
    REQUIRE(receivedNegative.getServiceStatistics().at(0).medianWaitTime
            == std::chrono::milliseconds::zero());
    REQUIRE(receivedNegative.getServiceStatistics().at(0).tailWaitTime
            == std::chrono::milliseconds::max());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Statistics message refuses what the documentation refuses",
                 "[JobqMessages][StatisticsMessage]")
{
    // valid fields to break one at a time
    const std::vector<std::vector<uint8_t>> good = getFieldBytes("statistics");
    REQUIRE(getStatusType("statistics", getArrayBytes(good))
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> row = good.at(4);

    // pair state 0, 5 and 256, a draining flag that is no boolean, a broker name above 32 bytes
    const std::vector<std::pair<size_t, std::vector<uint8_t>>> replacements
        = {{1, getUintBytes(0)},
           {1, getUintBytes(5)},
           {1, getUintBytes(256)},
           {2, getUintBytes(1)},
           {2, {0xC0}},
           {0, getStringBytes(std::string(33, 'b'))},
           {0, getUintBytes(1)},
           {3, getUintBytes(1)},
           {3, getArrayBytes({getUintBytes(1)})},
           {3, getArrayBytes({getArrayBytes({getStringBytes("n")})})},
           {3, getArrayBytes({getArrayBytes({getUintBytes(1), getUintBytes(1)})})},
           {3, getArrayBytes({getArrayBytes({getStringBytes("n"), getStringBytes("v")})})},
           {3, getArrayBytes({getArrayBytes({getStringBytes("n"), getIntBytes(-1)})})},
           {4, getUintBytes(1)},
           {4, getArrayBytes({getUintBytes(1)})},
           {4, getArrayBytes({getArrayBytes({getStringBytes("s"), getUintBytes(1)})})},
           {4,
            getArrayBytes({getArrayBytes({getStringBytes(""),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1)})})},
           {4,
            getArrayBytes({getArrayBytes({getStringBytes(std::string(33, 's')),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1)})})},
           {4,
            getArrayBytes({getArrayBytes({getStringBytes("s"),
                                          getStringBytes("1"),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1)})})},
           {4,
            getArrayBytes({getArrayBytes({getStringBytes("s"),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getIntBytes(-1),
                                          getUintBytes(1)})})},
           {4,
            getArrayBytes({getArrayBytes({getStringBytes("s"),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(1),
                                          getUintBytes(0x8000000000000000)})})},
           {4, getArrayBytes({row, getUintBytes(1)})}};
    for (size_t index = 0; index < replacements.size(); ++index) {
        std::vector<std::vector<uint8_t>> fields = good;
        fields.at(replacements.at(index).first) = replacements.at(index).second;
        INFO(index);
        REQUIRE(getStatusType("statistics", getArrayBytes(fields))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }

    // a service row of a newer protocol with more fields is read as far as this build knows it
    std::vector<std::vector<uint8_t>> fields = good;
    fields.at(4) = getArrayBytes({getArrayBytes({getStringBytes("s"),
                                                 getUintBytes(1),
                                                 getUintBytes(1),
                                                 getUintBytes(1),
                                                 getUintBytes(1),
                                                 getUintBytes(1),
                                                 getUintBytes(1),
                                                 getUintBytes(9)})});
    REQUIRE(getStatusType("statistics", getArrayBytes(fields))
            == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Statistics message holds as many services as the library allows",
                 "[JobqMessages][StatisticsMessage]")
{
    // the services of a broker, up to the maximum, within the array limit of the build
    const size_t serviceCount = std::min(JobqSettings::MAXIMUM_SERVICE_COUNT,
                                         Settings::MaximumArraySize);
    std::vector<JobqMessages::ServiceStatistic> services(serviceCount);
    for (size_t index = 0; index < services.size(); ++index) {
        services.at(index).service = "service-" + std::to_string(index);
        services.at(index).queuedCount = index;
    }
    const JobqMessages::StatisticsMessage statistics("b",
                                                     JobqDefinitions::PairStateType::ACTIVE,
                                                     false,
                                                     {},
                                                     services);
    REQUIRE(statistics.getValid());
    const JobqMessages::StatisticsMessage received(statistics.getBytes().data(),
                                                   statistics.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getServiceStatistics().size() == serviceCount);
    REQUIRE(received.getServiceStatistics().at(serviceCount - 1).queuedCount == serviceCount - 1);

    // an array above the limit of the library is not built
    std::vector<ControlMessages::ControlStatistic> counters(Settings::MaximumArraySize + 1);
    const JobqMessages::StatisticsMessage tooMany("b",
                                                  JobqDefinitions::PairStateType::ACTIVE,
                                                  false,
                                                  counters,
                                                  std::vector<JobqMessages::ServiceStatistic>());
    REQUIRE_FALSE(tooMany.getValid());
    REQUIRE(tooMany.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(tooMany.getBytes().empty());
    REQUIRE(tooMany.getBrokerName().empty());
    REQUIRE(tooMany.getControlStatistics().empty());
    REQUIRE(tooMany.getPairStateType() == JobqDefinitions::PairStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Trace message can be built and received",
                 "[JobqMessages][TraceMessage]")
{
    // a step with a worker and an outcome
    const std::string serviceName = "render";
    const std::string workerName = "worker-1";
    const JobqMessages::TraceMessage trace(42,
                                           std::numeric_limits<uint64_t>::max(),
                                           JobqDefinitions::JobEventType::FINISHED,
                                           serviceName,
                                           workerName,
                                           2,
                                           JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(trace.getValid());
    const JobqMessages::TraceMessage received(trace.getBytes().data(), trace.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(received.getTraceId() == std::numeric_limits<uint64_t>::max());
    REQUIRE(received.getJobEventType() == JobqDefinitions::JobEventType::FINISHED);
    REQUIRE(received.getService() == "render");
    REQUIRE(received.getWorkerName() == "worker-1");
    REQUIRE(received.getAttempt() == static_cast<uint64_t>(2));
    REQUIRE(received.getJobqStatusType() == JobqDefinitions::JobqStatusType::DONE);

    // a step without a worker and without an outcome sends an empty name and zero
    const std::string noWorker;
    const JobqMessages::TraceMessage queued(1,
                                            0,
                                            JobqDefinitions::JobEventType::QUEUED,
                                            serviceName,
                                            noWorker,
                                            1,
                                            JobqDefinitions::JobqStatusType::UNKNOWN);
    const JobqMessages::TraceMessage receivedQueued(queued.getBytes().data(),
                                                    queued.getBytes().size());
    REQUIRE(receivedQueued.getValid());
    REQUIRE(receivedQueued.getWorkerName().empty());
    REQUIRE(receivedQueued.getJobqStatusType() == JobqDefinitions::JobqStatusType::UNKNOWN);
    REQUIRE(receivedQueued.getBytes().back() == static_cast<uint64_t>(0x00));

    // every event of the table is read
    const std::string shortService = "s";
    for (uint8_t number = 1; number <= 10; ++number) {
        const JobqMessages::TraceMessage step(1,
                                              0,
                                              JobqDefinitions::toJobEventType(number),
                                              shortService,
                                              noWorker,
                                              1,
                                              JobqDefinitions::JobqStatusType::UNKNOWN);
        const JobqMessages::TraceMessage receivedStep(step.getBytes().data(),
                                                      step.getBytes().size());
        REQUIRE(receivedStep.getValid());
        REQUIRE(fromJobEventType(receivedStep.getJobEventType()) == number);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Trace message refuses an unknown event and status",
                 "[JobqMessages][TraceMessage]")
{
    // an event of 0 or beyond the table, a status beyond the table, names above their limits
    const std::vector<std::pair<size_t, std::vector<uint8_t>>> replacements
        = {{2, getUintBytes(0)},
           {2, getUintBytes(11)},
           {2, getUintBytes(255)},
           {2, getUintBytes(256)},
           {6, getUintBytes(17)},
           {6, getUintBytes(255)},
           {6, getUintBytes(256)},
           {6, getStringBytes("DONE")},
           {3, getStringBytes("")},
           {3, getStringBytes(std::string(33, 's'))},
           {4, getStringBytes(std::string(33, 'w'))},
           {5, getUintBytes(0x100000000)},
           {1, getIntBytes(-1)}};
    for (size_t index = 0; index < replacements.size(); ++index) {
        std::vector<std::vector<uint8_t>> fields = getFieldBytes("trace");
        fields.at(replacements.at(index).first) = replacements.at(index).second;
        INFO(index);
        REQUIRE(getStatusType("trace", getArrayBytes(fields))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Peer state message can be built and received",
                 "[JobqMessages][PeerStateMessage]")
{
    // every state of the pair
    for (uint8_t number = 1; number <= 4; ++number) {
        const JobqMessages::PeerStateMessage message(JobqDefinitions::toPairStateType(number),
                                                     "broker-a");
        REQUIRE(message.getValid());
        const JobqMessages::PeerStateMessage received(message.getBytes().data(),
                                                      message.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(fromPairStateType(received.getPairStateType()) == number);
        REQUIRE(received.getBrokerName() == "broker-a");
    }

    // 0 and 5 are no state, the name has at most 32 bytes
    REQUIRE(
        getStatusType("peer_state",
                      JobqMessages::PeerStateMessage(JobqDefinitions::PairStateType::UNKNOWN, "b")
                          .getBytes())
        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("peer_state", getArrayBytes({getUintBytes(5), getStringBytes("b")}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("peer_state",
                          JobqMessages::PeerStateMessage(JobqDefinitions::PairStateType::ACTIVE,
                                                         std::string(32, 'b'))
                              .getBytes())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getStatusType("peer_state",
                          JobqMessages::PeerStateMessage(JobqDefinitions::PairStateType::ACTIVE,
                                                         std::string(33, 'b'))
                              .getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Dead letter list can be built and received",
                 "[JobqMessages][DeadLetterList]")
{
    // an empty listing is an empty array
    const JobqMessages::DeadLetterList empty(std::vector<JobqMessages::DeadLetter>{});
    REQUIRE(getBytesEqual(empty.getBytes(), std::vector<uint8_t>({0x90})));
    const JobqMessages::DeadLetterList receivedEmpty(empty.getBytes().data(),
                                                     empty.getBytes().size());
    REQUIRE(receivedEmpty.getValid());
    REQUIRE(receivedEmpty.getDeadLetters().empty());

    // two letters
    std::vector<JobqMessages::DeadLetter> deadLetters(2);
    deadLetters.at(0).jobId = std::numeric_limits<uint64_t>::max();
    deadLetters.at(0).clientName = "client-1";
    deadLetters.at(0).service = "render";
    deadLetters.at(0).jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
    deadLetters.at(0).attemptCount = 3;
    deadLetters.at(0).failedTime = std::chrono::milliseconds(1767225600123);
    deadLetters.at(1).jobId = 0;
    deadLetters.at(1).clientName = std::string(32, 'c');
    deadLetters.at(1).service = std::string(32, 's');
    deadLetters.at(1).jobqStatusType = JobqDefinitions::JobqStatusType::WORKER_FAILED;
    deadLetters.at(1).attemptCount = std::numeric_limits<uint32_t>::max();
    deadLetters.at(1).failedTime = std::chrono::milliseconds::max();
    const JobqMessages::DeadLetterList list(deadLetters);
    REQUIRE(list.getValid());
    const JobqMessages::DeadLetterList received(list.getBytes().data(), list.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getDeadLetters().size() == deadLetters.size());
    for (size_t index = 0; index < deadLetters.size(); ++index) {
        const JobqMessages::DeadLetter &expected = deadLetters.at(index);
        const JobqMessages::DeadLetter &actual = received.getDeadLetters().at(index);
        REQUIRE(actual.jobId == expected.jobId);
        REQUIRE(actual.clientName == expected.clientName);
        REQUIRE(actual.service == expected.service);
        REQUIRE(actual.jobqStatusType == expected.jobqStatusType);
        REQUIRE(actual.attemptCount == expected.attemptCount);
        REQUIRE(actual.failedTime == expected.failedTime);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Dead letter list holds at most the listed maximum",
                 "[JobqMessages][DeadLetterList]")
{
    // the limit of the listing is 100, the array limit of the library may be lower in a small build
    if (Settings::MaximumArraySize < JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT + 1) {
        const std::vector<JobqMessages::DeadLetter> tooMany(Settings::MaximumArraySize + 1);
        const JobqMessages::DeadLetterList list(tooMany);
        REQUIRE_FALSE(list.getValid());
        REQUIRE(list.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return;
    }
    std::vector<JobqMessages::DeadLetter> deadLetters(
        JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT);
    for (size_t index = 0; index < deadLetters.size(); ++index) {
        deadLetters.at(index).jobId = index;
        deadLetters.at(index).clientName = "client";
        deadLetters.at(index).service = "render";
        deadLetters.at(index).jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
        deadLetters.at(index).attemptCount = 3;
    }
    const JobqMessages::DeadLetterList list(deadLetters);
    REQUIRE(list.getValid());
    const JobqMessages::DeadLetterList received(list.getBytes().data(), list.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getDeadLetters().size() == JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT);
    REQUIRE(received.getDeadLetters().back().jobId
            == JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT - 1);

    // 101 letters are built by a writer that does not count, and every reader refuses them
    deadLetters.push_back(deadLetters.back());
    const JobqMessages::DeadLetterList tooMany(deadLetters);
    REQUIRE(tooMany.getValid());
    REQUIRE(getStatusType("dead_letters", tooMany.getBytes())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Dead letter refusals are malformed payloads",
                 "[JobqMessages][DeadLetterList]")
{
    // the valid letter, then one broken field at a time
    const std::vector<std::vector<uint8_t>> letter = {getUintBytes(1),
                                                      getStringBytes("client"),
                                                      getStringBytes("render"),
                                                      getUintBytes(6),
                                                      getUintBytes(3),
                                                      getUintBytes(1000)};
    REQUIRE(getStatusType("dead_letters", getArrayBytes({getArrayBytes(letter)}))
            == Definitions::MessageStatusType::DECODED);
    const std::vector<std::pair<size_t, std::vector<uint8_t>>> replacements
        = {{0, getStringBytes("1")},
           {1, getUintBytes(1)},
           {1, getStringBytes(std::string(33, 'c'))},
           {2, getStringBytes("")},
           {2, getStringBytes(std::string(33, 's'))},
           {3, getUintBytes(0)},
           {3, getUintBytes(17)},
           {4, getUintBytes(0x100000000)},
           {5, getIntBytes(-1)},
           {5, getUintBytes(0x8000000000000000)}};
    for (size_t index = 0; index < replacements.size(); ++index) {
        std::vector<std::vector<uint8_t>> broken = letter;
        broken.at(replacements.at(index).first) = replacements.at(index).second;
        INFO(index);
        REQUIRE(getStatusType("dead_letters", getArrayBytes({getArrayBytes(broken)}))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }

    // a letter with too few fields, one that is no array and a listing that is no array
    REQUIRE(getStatusType("dead_letters", getArrayBytes({getArrayBytes({getUintBytes(1)})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("dead_letters", getArrayBytes({getUintBytes(1)}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatusType("dead_letters", getUintBytes(1))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a letter of a newer protocol with a seventh field is read
    std::vector<std::vector<uint8_t>> newer = letter;
    newer.push_back(getUintBytes(1));
    REQUIRE(getStatusType("dead_letters", getArrayBytes({getArrayBytes(newer)}))
            == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Every message is an array with its exact field count",
                 "[JobqMessages][fieldCount]")
{
    // the bodies of the fixture have the field counts of the definitions
    const std::vector<std::pair<std::string, size_t>> counts
        = {{"submit", JobqDefinitions::SUBMIT_FIELD_COUNT},
           {"accepted", JobqDefinitions::ACCEPTED_FIELD_COUNT},
           {"rejected", JobqDefinitions::REJECTED_FIELD_COUNT},
           {"ready", JobqDefinitions::READY_FIELD_COUNT},
           {"job", JobqDefinitions::JOB_FIELD_COUNT},
           {"result", JobqDefinitions::RESULT_FIELD_COUNT},
           {"failed", JobqDefinitions::FAILED_FIELD_COUNT},
           {"disconnect", JobqDefinitions::DISCONNECT_FIELD_COUNT},
           {"chunk", JobqDefinitions::CHUNK_FIELD_COUNT},
           {"credit", JobqDefinitions::CREDIT_FIELD_COUNT},
           {"statistics", JobqDefinitions::STATISTICS_FIELD_COUNT},
           {"trace", JobqDefinitions::TRACE_FIELD_COUNT},
           {"peer_state", JobqDefinitions::PEER_STATE_FIELD_COUNT}};
    for (size_t index = 0; index < counts.size(); ++index) {
        const std::string &message = counts.at(index).first;
        INFO(message);
        REQUIRE(getFieldBytes(message).size() == counts.at(index).second);
        REQUIRE(getStatusType(message, getArrayBytes(getFieldBytes(message)))
                == Definitions::MessageStatusType::DECODED);
    }

    // the built messages write the same count in their array header
    REQUIRE(JobqMessages::SubmitRequest(1, getServiceHeader("a"), std::vector<uint8_t>(), "c")
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::SUBMIT_FIELD_COUNT);
    REQUIRE(JobqMessages::AcceptedResponse(1, 1).getBytes().at(0)
            == 0x90 + JobqDefinitions::ACCEPTED_FIELD_COUNT);
    REQUIRE(JobqMessages::RejectedResponse(1, JobqDefinitions::JobqStatusType::QUEUE_FULL, 1)
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::REJECTED_FIELD_COUNT);
    REQUIRE(JobqMessages::ReadyMessage(2, "w", "s", 1).getBytes().at(0)
            == 0x90 + JobqDefinitions::READY_FIELD_COUNT);
    REQUIRE(
        JobqMessages::JobMessage(1, getServiceHeader("a"), std::vector<uint8_t>()).getBytes().at(0)
        == 0x90 + JobqDefinitions::JOB_FIELD_COUNT);
    REQUIRE(JobqMessages::ResultMessage(1, 1, JobqDefinitions::JobqStatusType::DONE, {}, 0, 0, 0)
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::RESULT_FIELD_COUNT);
    REQUIRE(JobqMessages::FailedMessage(1, JobqDefinitions::JobqStatusType::CANCELLED, 1, "")
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::FAILED_FIELD_COUNT);
    REQUIRE(JobqMessages::DisconnectMessage(JobqDefinitions::JobqStatusType::DRAINING, "")
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::DISCONNECT_FIELD_COUNT);
    REQUIRE(JobqMessages::ChunkMessage(1, 1, 0, 1).getBytes().at(0)
            == 0x90 + JobqDefinitions::CHUNK_FIELD_COUNT);
    REQUIRE(JobqMessages::CreditMessage(1, 1, 1).getBytes().at(0)
            == 0x90 + JobqDefinitions::CREDIT_FIELD_COUNT);
    REQUIRE(JobqMessages::StatisticsMessage("b",
                                            JobqDefinitions::PairStateType::ACTIVE,
                                            false,
                                            std::vector<ControlMessages::ControlStatistic>(),
                                            std::vector<JobqMessages::ServiceStatistic>())
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::STATISTICS_FIELD_COUNT);
    const std::string shortService = "s";
    const std::string noWorker;
    REQUIRE(JobqMessages::TraceMessage(1,
                                       0,
                                       JobqDefinitions::JobEventType::QUEUED,
                                       shortService,
                                       noWorker,
                                       1,
                                       JobqDefinitions::JobqStatusType::UNKNOWN)
                .getBytes()
                .at(0)
            == 0x90 + JobqDefinitions::TRACE_FIELD_COUNT);
    REQUIRE(
        JobqMessages::PeerStateMessage(JobqDefinitions::PairStateType::ACTIVE, "b").getBytes().at(0)
        == 0x90 + JobqDefinitions::PEER_STATE_FIELD_COUNT);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Message with a missing or foreign field is a malformed payload",
                 "[JobqMessages][decode]")
{
    // every message but the listing fails with a field that is dropped or replaced
    for (size_t messageIndex = 0; messageIndex + 1 < messageNames.size(); ++messageIndex) {
        const std::string &message = messageNames.at(messageIndex);
        const std::vector<std::vector<uint8_t>> good = getFieldBytes(message);
        INFO(message);

        // an array with fewer fields, down to none, a submission of the older layout without its client name decodes
        const size_t requiredCount = message == "submit"
                                         ? JobqDefinitions::UNNAMED_SUBMIT_FIELD_COUNT
                                         : good.size();
        for (size_t count = 0; count < requiredCount; ++count) {
            const std::vector<std::vector<uint8_t>> fewer(good.cbegin(),
                                                          good.cbegin()
                                                              + static_cast<std::ptrdiff_t>(count));
            REQUIRE(getStatusType(message, getArrayBytes(fewer))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }

        // a field of a type that no field of the protocol has: nil, an empty array, a double
        const std::vector<std::vector<uint8_t>> foreign = {{0xC0},
                                                           {0x90},
                                                           {0xCB, 0x3F, 0xF0, 0, 0, 0, 0, 0, 0}};
        for (size_t field = 0; field < good.size(); ++field) {
            for (size_t other = 0; other < foreign.size(); ++other) {
                // the counters and the services of a statistics message may be empty arrays
                if (message == "statistics" && field >= 3 && other == 1) {
                    continue;
                }
                std::vector<std::vector<uint8_t>> broken = good;
                broken.at(field) = foreign.at(other);
                INFO(field);
                REQUIRE(getStatusType(message, getArrayBytes(broken))
                        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
            }
        }

        // fields behind the known ones come from a newer protocol and are left unread
        std::vector<std::vector<uint8_t>> newer = good;
        newer.push_back(getStringBytes("newer"));
        newer.push_back({0xC0});
        REQUIRE(getStatusType(message, getArrayBytes(newer))
                == Definitions::MessageStatusType::DECODED);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Message that is no array is a malformed payload",
                 "[JobqMessages][decode]")
{
    // MessagePack of every other type
    const std::vector<std::vector<uint8_t>> others = {{0xC0},
                                                      {0xC3},
                                                      {0x07},
                                                      getStringBytes("array"),
                                                      getBinaryBytes({1, 2}),
                                                      getMapBytes(
                                                          {{getStringBytes("a"), getUintBytes(1)}}),
                                                      getTimestampBytes(5000ms)};
    for (size_t messageIndex = 0; messageIndex < messageNames.size(); ++messageIndex) {
        for (size_t index = 0; index < others.size(); ++index) {
            INFO(messageNames.at(messageIndex));
            REQUIRE(getStatusType(messageNames.at(messageIndex), others.at(index))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Truncated and trailing bytes are refused with their own status",
                 "[JobqMessages][decode]")
{
    // every message of valid fields
    for (size_t messageIndex = 0; messageIndex < messageNames.size(); ++messageIndex) {
        const std::string &message = messageNames.at(messageIndex);
        const std::vector<uint8_t> bytes = getArrayBytes(getFieldBytes(message));
        INFO(message);
        REQUIRE(getStatusType(message, bytes) == Definitions::MessageStatusType::DECODED);

        // every prefix is cut inside the message
        for (size_t length = 0; length < bytes.size(); ++length) {
            const std::vector<uint8_t> prefix(bytes.cbegin(),
                                              bytes.cbegin() + static_cast<std::ptrdiff_t>(length));
            REQUIRE(getStatusType(message, prefix) == Definitions::MessageStatusType::TRUNCATED);
        }

        // bytes behind the message are never ignored
        std::vector<uint8_t> trailing = bytes;
        trailing.push_back(0x00);
        REQUIRE(getStatusType(message, trailing) == Definitions::MessageStatusType::TRAILING_BYTES);
        trailing.insert(trailing.end(), bytes.cbegin(), bytes.cend());
        REQUIRE(getStatusType(message, trailing) == Definitions::MessageStatusType::TRAILING_BYTES);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Declared sizes above the limits are refused before anything is allocated",
                 "[JobqMessages][decode][limits]")
{
    // an array of four billion elements, a map of four billion pairs, a string and a binary of four gigabytes
    const std::vector<std::vector<uint8_t>> hostile
        = {{0xDD, 0xFF, 0xFF, 0xFF, 0xFF},
           {0xDF, 0xFF, 0xFF, 0xFF, 0xFF},
           {0xDB, 0xFF, 0xFF, 0xFF, 0xFF},
           {0xC6, 0xFF, 0xFF, 0xFF, 0xFF},
           {0xC9, 0xFF, 0xFF, 0xFF, 0xFF, 0x01},
           {0x93, 0x01, 0xDF, 0xFF, 0xFF, 0xFF, 0xFF},
           {0x93, 0x01, 0x81, 0xA7, 's', 'e', 'r', 'v', 'i', 'c', 'e', 0xDB, 0xFF, 0xFF, 0xFF, 0xFF},
           {0x93,
            0x01,
            0x81,
            0xA7,
            's',
            'e',
            'r',
            'v',
            'i',
            'c',
            'e',
            0xA1,
            'a',
            0xC6,
            0xFF,
            0xFF,
            0xFF,
            0xFF},
           {0x95, 0xA1, 'b', 0x03, 0xC2, 0xDD, 0xFF, 0xFF, 0xFF, 0xFF, 0x90}};
    for (size_t messageIndex = 0; messageIndex < messageNames.size(); ++messageIndex) {
        for (size_t index = 0; index < hostile.size(); ++index) {
            bool consistent = false;
            const Definitions::MessageStatusType messageStatusType
                = getDecodedStatusType(messageNames.at(messageIndex), hostile.at(index), consistent);
            INFO(messageNames.at(messageIndex));
            INFO(index);
            REQUIRE(consistent);
            REQUIRE_FALSE(messageStatusType == Definitions::MessageStatusType::DECODED);
        }
    }

    // a message above the maximum message size is refused whole
    const std::vector<uint8_t> large(Settings::MaximumMessageSize + 1, 0x00);
    REQUIRE(getStatusType("submit", large) == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(getStatusType("dead_letters", large) == Definitions::MessageStatusType::TOO_LARGE);

    // a nesting above the limit of the build
    std::vector<uint8_t> nested(Settings::MaximumNestingDepth + 2, 0x91);
    nested.push_back(0x00);
    REQUIRE_FALSE(getStatusType("dead_letters", nested) == Definitions::MessageStatusType::DECODED);
    REQUIRE_FALSE(getStatusType("accepted", nested) == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestJobqMessages, "Empty input is no message", "[JobqMessages][decode]")
{
    // no bytes and a null pointer
    for (size_t messageIndex = 0; messageIndex < messageNames.size(); ++messageIndex) {
        REQUIRE(getStatusType(messageNames.at(messageIndex), std::vector<uint8_t>())
                == Definitions::MessageStatusType::TRUNCATED);
    }
    const JobqMessages::AcceptedResponse empty(nullptr, 0);
    REQUIRE_FALSE(empty.getValid());
    REQUIRE(empty.getBytes().empty());
    REQUIRE(empty.getJobId() == static_cast<uint64_t>(0));
    REQUIRE(empty.getQueuedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Refused message leaves its fields at their defaults",
                 "[JobqMessages][decode]")
{
    // a result with the right first fields and a wrong last one keeps none of them
    std::vector<std::vector<uint8_t>> fields = getFieldBytes("result");
    fields.at(6) = getStringBytes("crc");
    const std::vector<uint8_t> bytes = getArrayBytes(fields);
    const JobqMessages::ResultMessage result(bytes.data(), bytes.size());
    REQUIRE_FALSE(result.getValid());
    REQUIRE(result.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(result.getBytes().empty());
    REQUIRE(result.getJobId() == static_cast<uint64_t>(0));
    REQUIRE(result.getAttempt() == static_cast<uint64_t>(0));
    REQUIRE(result.getJobqStatusType() == JobqDefinitions::JobqStatusType::UNKNOWN);
    REQUIRE(result.getPayload().empty());
    REQUIRE(result.getChunkCount() == static_cast<uint64_t>(0));
    REQUIRE(result.getResultSize() == static_cast<uint64_t>(0));
    REQUIRE(result.getResultChecksum() == static_cast<uint64_t>(0));

    // a submission with a good job id and a bad header keeps nothing
    const std::vector<uint8_t> submitBytes = getJobBodyBytes(getHeaderBytes(
                                                                 {{"priority", getUintBytes(2)}}),
                                                             {1});
    const JobqMessages::SubmitRequest submit(submitBytes.data(), submitBytes.size());
    REQUIRE_FALSE(submit.getValid());
    REQUIRE(submit.getJobId() == static_cast<uint64_t>(0));
    REQUIRE(submit.getPayload().empty());
    REQUIRE(submit.getJobHeader().service.empty());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Decoded message does not depend on the received buffer",
                 "[JobqMessages][decode]")
{
    // decode, then overwrite the buffer
    JobqMessages::SubmitRequest built(42, getFullHeader(), {1, 2, 3}, "");
    std::vector<uint8_t> buffer = built.getBytes();
    const JobqMessages::SubmitRequest received(buffer.data(), buffer.size());
    std::fill(buffer.begin(), buffer.end(), 0xFF);
    REQUIRE(received.getValid());
    REQUIRE(received.getJobHeader().service == "render");
    REQUIRE(getBytesEqual(received.getPayload(), std::vector<uint8_t>({1, 2, 3})));
    REQUIRE(getBytesEqual(received.getBytes(), built.getBytes()));

    // a copy and an assignment carry the fields and the bytes
    const JobqMessages::SubmitRequest copy(received);
    JobqMessages::SubmitRequest assigned(1, getServiceHeader("other"), std::vector<uint8_t>(), "");
    assigned = received;
    REQUIRE(getBytesEqual(copy.getBytes(), received.getBytes()));
    REQUIRE(assigned.getJobId() == static_cast<uint64_t>(42));
    REQUIRE(assigned.getJobHeader().service == "render");
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Jobq message types lie in the jobq range and fit the envelope",
                 "[JobqMessages][MessageType]")
{
    // every message type of the bodies is in the range of the jobq protocol
    const std::vector<JobqDefinitions::MessageType> messageTypes
        = {JobqDefinitions::MessageType::SUBMIT,
           JobqDefinitions::MessageType::ACCEPTED,
           JobqDefinitions::MessageType::REJECTED,
           JobqDefinitions::MessageType::READY,
           JobqDefinitions::MessageType::JOB,
           JobqDefinitions::MessageType::RESULT,
           JobqDefinitions::MessageType::FAILED,
           JobqDefinitions::MessageType::DISCONNECT,
           JobqDefinitions::MessageType::CHUNK,
           JobqDefinitions::MessageType::CREDIT,
           JobqDefinitions::MessageType::STATISTICS,
           JobqDefinitions::MessageType::TRACE,
           JobqDefinitions::MessageType::PEER_STATE};
    for (size_t index = 0; index < messageTypes.size(); ++index) {
        const uint16_t value = JobqDefinitions::fromMessageType(messageTypes.at(index));
        REQUIRE(JobqDefinitions::isJobqMessageType(value));
        REQUIRE(value >= JobqDefinitions::MINIMUM_JOBQ_MESSAGE_TYPE);
        REQUIRE(value <= JobqDefinitions::MAXIMUM_JOBQ_MESSAGE_TYPE);
    }

    // the largest job fits the body limit of an envelope with the reserve of the settings
    REQUIRE(JobqSettings::MaximumPayloadSize + JobqSettings::JOB_HEADER_RESERVE_SIZE
            == Settings::MaximumBinarySize);
    const std::vector<uint8_t> payload(JobqSettings::MaximumPayloadSize, 0x01);
    JobqMessages::JobHeader jobHeader = getFullHeader();
    jobHeader.service = std::string(JobqSettings::MAXIMUM_SERVICE_NAME_SIZE, 's');
    jobHeader.traceId = std::numeric_limits<uint64_t>::max();
    jobHeader.attempt = std::numeric_limits<uint32_t>::max();
    const JobqMessages::JobMessage job(std::numeric_limits<uint64_t>::max(), jobHeader, payload);
    REQUIRE(job.getValid());
    REQUIRE(job.getBytes().size() <= Settings::MaximumBinarySize);
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Submit request matches its golden files",
                 "[JobqMessages][golden][SubmitRequest]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // the full submission, the smallest one and the one at every limit
    const std::vector<uint8_t> full = getGoldenBytesWithName("submit");
    REQUIRE_FALSE(full.empty());
    REQUIRE(
        getBytesEqual(JobqMessages::SubmitRequest(42, getFullHeader(), {'h', 'e', 'l', 'l', 'o'}, "")
                          .getBytes(),
                      full));
    const std::vector<uint8_t> minimal = getGoldenBytesWithName("submit_minimal");
    REQUIRE_FALSE(minimal.empty());
    REQUIRE(getBytesEqual(
        JobqMessages::SubmitRequest(1, getServiceHeader("a"), std::vector<uint8_t>(), "").getBytes(),
        minimal));
    JobqMessages::JobHeader limits;
    limits.service = std::string(32, 's');
    limits.priorityType = JobqDefinitions::PriorityType::LOW;
    limits.deadline = std::chrono::milliseconds(static_cast<int64_t>(1)
                                                << static_cast<uint64_t>(40));
    limits.traceId = std::numeric_limits<uint64_t>::max();
    std::vector<uint8_t> payload;
    for (size_t round = 0; round < 4; ++round) {
        for (size_t value = 0; value < 256; ++value) {
            payload.push_back(static_cast<uint8_t>(value));
        }
    }
    const std::vector<uint8_t> limitBytes = getGoldenBytesWithName("submit_limits");
    REQUIRE_FALSE(limitBytes.empty());
    const JobqMessages::SubmitRequest limitRequest(std::numeric_limits<uint64_t>::max(),
                                                   limits,
                                                   payload,
                                                   "");
    REQUIRE(getBytesEqual(limitRequest.getBytes(), limitBytes));
    const JobqMessages::SubmitRequest receivedLimits(limitBytes.data(), limitBytes.size());
    REQUIRE(receivedLimits.getValid());
    REQUIRE(receivedLimits.getJobId() == std::numeric_limits<uint64_t>::max());
    REQUIRE(getBytesEqual(receivedLimits.getPayload(), payload));
    REQUIRE(receivedLimits.getJobHeader().deadline == limits.deadline);
    REQUIRE(receivedLimits.getJobHeader().traceId == limits.traceId);
    REQUIRE(receivedLimits.getClientName().empty());

    // the client name is appended to the older layout, the files of that layout keep their bytes
    const std::vector<uint8_t> named = getGoldenBytesWithName("submit_named");
    REQUIRE_FALSE(named.empty());
    REQUIRE(getBytesEqual(JobqMessages::SubmitRequest(43,
                                                      getServiceHeader("render"),
                                                      {'n', 'a', 'm', 'e', 'd'},
                                                      "client-0000002a")
                              .getBytes(),
                          named));
    const std::vector<uint8_t> namedLimit = getGoldenBytesWithName("submit_named_limit");
    REQUIRE_FALSE(namedLimit.empty());
    const std::string longestName(JobqSettings::MAXIMUM_PEER_NAME_SIZE, 'c');
    REQUIRE(getBytesEqual(JobqMessages::SubmitRequest(44,
                                                      getServiceHeader("render"),
                                                      std::vector<uint8_t>(),
                                                      longestName)
                              .getBytes(),
                          namedLimit));
    const JobqMessages::SubmitRequest receivedNamed(namedLimit.data(), namedLimit.size());
    REQUIRE(receivedNamed.getValid());
    REQUIRE(receivedNamed.getClientName() == longestName);

    // the version 1 header and the header with keys of the future decode to the defaults
    const std::vector<uint8_t> version1 = getGoldenBytesWithName("submit_v1");
    const JobqMessages::SubmitRequest receivedVersion1(version1.data(), version1.size());
    REQUIRE(receivedVersion1.getValid());
    REQUIRE(receivedVersion1.getJobId() == static_cast<uint64_t>(5));
    REQUIRE(receivedVersion1.getJobHeader().service == "render");
    REQUIRE(receivedVersion1.getJobHeader().priorityType == JobqDefinitions::PriorityType::NORMAL);
    REQUIRE(receivedVersion1.getJobHeader().attempt == static_cast<uint64_t>(1));
    REQUIRE(getBytesEqual(receivedVersion1.getPayload(), std::vector<uint8_t>({'v', '1'})));
    const std::vector<uint8_t> extra = getGoldenBytesWithName("submit_extra_key");
    const JobqMessages::SubmitRequest receivedExtra(extra.data(), extra.size());
    REQUIRE(receivedExtra.getValid());
    REQUIRE(receivedExtra.getJobId() == static_cast<uint64_t>(6));
    REQUIRE(receivedExtra.getJobHeader().attempt == static_cast<uint64_t>(1));
    REQUIRE(
        getBytesEqual(receivedExtra.getPayload(), std::vector<uint8_t>({'e', 'x', 't', 'r', 'a'})));

    // values that are never read: an unknown key holds no UTF-8 and a bad timestamp, a fifth field no UTF-8
    const std::vector<uint8_t> unread = getGoldenBytesWithName("submit_unread_values");
    const JobqMessages::SubmitRequest receivedUnread(unread.data(), unread.size());
    REQUIRE(receivedUnread.getValid());
    REQUIRE(receivedUnread.getJobId() == static_cast<uint64_t>(8));
    REQUIRE(receivedUnread.getClientName() == "client-8");
    REQUIRE(receivedUnread.getJobHeader().service == "render");
    REQUIRE(receivedUnread.getJobHeader().deadline == std::chrono::milliseconds::zero());
    REQUIRE(getBytesEqual(receivedUnread.getPayload(),
                          std::vector<uint8_t>({'u', 'n', 'r', 'e', 'a', 'd'})));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Job message matches its golden files",
                 "[JobqMessages][golden][JobMessage]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // the job of the second attempt
    JobqMessages::JobHeader jobHeader = getServiceHeader("render");
    jobHeader.attempt = 2;
    const std::vector<uint8_t> bytes = getGoldenBytesWithName("job");
    REQUIRE_FALSE(bytes.empty());
    REQUIRE(getBytesEqual(JobqMessages::JobMessage((static_cast<uint64_t>(1)
                                                    << static_cast<uint64_t>(40))
                                                       + 5,
                                                   jobHeader,
                                                   {'h', 'e', 'l', 'l', 'o'})
                              .getBytes(),
                          bytes));
    const JobqMessages::JobMessage received(bytes.data(), bytes.size());
    REQUIRE(received.getValid());
    REQUIRE(received.getJobHeader().attempt == static_cast<uint64_t>(2));

    // the job of version 1
    const std::vector<uint8_t> version1 = getGoldenBytesWithName("job_v1");
    const JobqMessages::JobMessage receivedVersion1(version1.data(), version1.size());
    REQUIRE(receivedVersion1.getValid());
    REQUIRE(receivedVersion1.getJobId() == static_cast<uint64_t>(9));
    REQUIRE(receivedVersion1.getJobHeader().attempt == static_cast<uint64_t>(1));
    REQUIRE(receivedVersion1.getPayload().empty());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Simple messages match their golden files",
                 "[JobqMessages][golden]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // every message of fixed fields, built as the reference tool wrote it
    const uint64_t largest = std::numeric_limits<uint64_t>::max();
    REQUIRE(getBytesEqual(JobqMessages::AcceptedResponse(42, 7).getBytes(),
                          getGoldenBytesWithName("accepted")));
    REQUIRE(getBytesEqual(JobqMessages::RejectedResponse(largest,
                                                         JobqDefinitions::JobqStatusType::QUEUE_FULL,
                                                         10000)
                              .getBytes(),
                          getGoldenBytesWithName("rejected")));
    REQUIRE(getBytesEqual(JobqMessages::ReadyMessage(2, "worker-1", "render", 4).getBytes(),
                          getGoldenBytesWithName("ready")));
    REQUIRE(getBytesEqual(JobqMessages::ResultMessage(42,
                                                      1,
                                                      JobqDefinitions::JobqStatusType::DONE,
                                                      {'d', 'o', 'n', 'e'},
                                                      0,
                                                      4,
                                                      0)
                              .getBytes(),
                          getGoldenBytesWithName("result_inline")));
    REQUIRE(
        getBytesEqual(JobqMessages::ResultMessage(
                          42, 2, JobqDefinitions::JobqStatusType::DONE, {}, 3, 150000, 0xDEADBEEF)
                          .getBytes(),
                      getGoldenBytesWithName("result_chunked")));
    REQUIRE(getBytesEqual(JobqMessages::FailedMessage(42,
                                                      JobqDefinitions::JobqStatusType::DEAD_LETTERED,
                                                      3,
                                                      "worker lost three times")
                              .getBytes(),
                          getGoldenBytesWithName("failed")));
    REQUIRE(getBytesEqual(JobqMessages::DisconnectMessage(JobqDefinitions::JobqStatusType::DRAINING,
                                                          "draining")
                              .getBytes(),
                          getGoldenBytesWithName("disconnect")));
    REQUIRE(getBytesEqual(JobqMessages::ChunkMessage(42, 1, 2, 3).getBytes(),
                          getGoldenBytesWithName("chunk")));
    REQUIRE(getBytesEqual(JobqMessages::CreditMessage(42, 1, 4).getBytes(),
                          getGoldenBytesWithName("credit")));
    const std::string renderService = "render";
    const std::string workerName = "worker-1";
    const std::string noWorker;
    REQUIRE(getBytesEqual(JobqMessages::TraceMessage(42,
                                                     7,
                                                     JobqDefinitions::JobEventType::DISPATCHED,
                                                     renderService,
                                                     workerName,
                                                     1,
                                                     JobqDefinitions::JobqStatusType::UNKNOWN)
                              .getBytes(),
                          getGoldenBytesWithName("trace")));
    REQUIRE(getBytesEqual(JobqMessages::TraceMessage(42,
                                                     7,
                                                     JobqDefinitions::JobEventType::FINISHED,
                                                     renderService,
                                                     noWorker,
                                                     1,
                                                     JobqDefinitions::JobqStatusType::DONE)
                              .getBytes(),
                          getGoldenBytesWithName("trace_finished")));
    REQUIRE(getBytesEqual(JobqMessages::PeerStateMessage(JobqDefinitions::PairStateType::ACTIVE,
                                                         "broker-a")
                              .getBytes(),
                          getGoldenBytesWithName("peer_state")));
    REQUIRE_FALSE(getGoldenBytesWithName("accepted").empty());
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Statistics and dead letter list match their golden files",
                 "[JobqMessages][golden]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // the statistics of the reference tool
    std::vector<ControlMessages::ControlStatistic> counters(2);
    counters.at(0).name = "jobs.accepted";
    counters.at(0).value = 100000;
    counters.at(1).name = "jobs.done";
    counters.at(1).value = std::numeric_limits<uint64_t>::max();
    std::vector<JobqMessages::ServiceStatistic> services(2);
    services.at(0).service = "render";
    services.at(0).queuedCount = 5;
    services.at(0).runningCount = 2;
    services.at(0).workerCount = 3;
    services.at(0).deadLetterCount = 1;
    services.at(0).medianWaitTime = 12ms;
    services.at(0).tailWaitTime = 340ms;
    services.at(1).service = "encode";
    services.at(1).workerCount = 1;
    const std::vector<uint8_t> statisticsBytes = getGoldenBytesWithName("statistics");
    REQUIRE_FALSE(statisticsBytes.empty());
    REQUIRE(getBytesEqual(JobqMessages::StatisticsMessage("broker-a",
                                                          JobqDefinitions::PairStateType::ACTIVE,
                                                          false,
                                                          counters,
                                                          services)
                              .getBytes(),
                          statisticsBytes));
    const JobqMessages::StatisticsMessage received(statisticsBytes.data(), statisticsBytes.size());
    REQUIRE(received.getValid());
    REQUIRE(received.getServiceStatistics().at(1).workerCount == static_cast<uint64_t>(1));

    // the dead letters of the reference tool
    std::vector<JobqMessages::DeadLetter> deadLetters(2);
    deadLetters.at(0).jobId = 42;
    deadLetters.at(0).clientName = "client-1";
    deadLetters.at(0).service = "render";
    deadLetters.at(0).jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
    deadLetters.at(0).attemptCount = 3;
    deadLetters.at(0).failedTime = std::chrono::milliseconds(1767225600123);
    deadLetters.at(1).jobId = 41;
    deadLetters.at(1).clientName = "client-2";
    deadLetters.at(1).service = "render";
    deadLetters.at(1).jobqStatusType = JobqDefinitions::JobqStatusType::WORKER_FAILED;
    deadLetters.at(1).attemptCount = 1;
    deadLetters.at(1).failedTime = std::chrono::milliseconds(1767225500000);
    const std::vector<uint8_t> listBytes = getGoldenBytesWithName("dead_letters");
    REQUIRE_FALSE(listBytes.empty());
    REQUIRE(getBytesEqual(JobqMessages::DeadLetterList(deadLetters).getBytes(), listBytes));
    REQUIRE(getBytesEqual(JobqMessages::DeadLetterList(std::vector<JobqMessages::DeadLetter>())
                              .getBytes(),
                          getGoldenBytesWithName("dead_letters_empty")));
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Every valid golden file decodes and keeps its bytes",
                 "[JobqMessages][golden]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // decode every file as the message of its name
    for (size_t index = 0; index < validGoldenNames.size(); ++index) {
        const std::string &name = validGoldenNames.at(index);
        const std::vector<uint8_t> bytes = getGoldenBytesWithName(name);
        INFO(name);
        REQUIRE_FALSE(bytes.empty());
        REQUIRE(getStatusType(getMessageWithGoldenName(name), bytes)
                == Definitions::MessageStatusType::DECODED);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Every invalid golden file is a malformed payload",
                 "[JobqMessages][golden]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // decode every file as the message of its name
    for (size_t index = 0; index < invalidGoldenNames.size(); ++index) {
        const std::string &name = invalidGoldenNames.at(index);
        const std::vector<uint8_t> bytes = getGoldenBytesWithName(name);
        INFO(name);
        REQUIRE_FALSE(bytes.empty());
        REQUIRE(getStatusType(getMessageWithGoldenName(name), bytes)
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }
}

TEST_CASE_METHOD(TestJobqMessages,
                 "Truncated and mutated golden files never crash a reader",
                 "[JobqMessages][golden][robustness]")
{
    // the golden files need the limits of the default build
    skipWithoutDefaultLimits();

    // every valid and every invalid golden file, a byte has 256 values
    static constexpr size_t byteValueCount = 256;
    static constexpr size_t mutationBudget = 64 * (byteValueCount - 1);
    std::vector<std::string> goldenNames = validGoldenNames;
    goldenNames.insert(goldenNames.end(), invalidGoldenNames.cbegin(), invalidGoldenNames.cend());
    size_t receivedCount = 0;
    size_t refusedCount = 0;
    for (size_t index = 0; index < goldenNames.size(); ++index) {
        const std::string &name = goldenNames.at(index);
        const std::string message = getMessageWithGoldenName(name);
        const std::vector<uint8_t> golden = getGoldenBytesWithName(name);
        INFO(name);
        REQUIRE_FALSE(golden.empty());

        // every prefix is refused as truncated and keeps no bytes
        size_t untruncatedCount = 0;
        for (size_t length = 0; length < golden.size(); ++length) {
            const std::vector<uint8_t> prefix(golden.cbegin(),
                                              golden.cbegin() + static_cast<std::ptrdiff_t>(length));
            bool consistent = false;
            if (getDecodedStatusType(message, prefix, consistent)
                    != Definitions::MessageStatusType::TRUNCATED
                || !consistent) {
                ++untruncatedCount;
            }
        }
        REQUIRE(untruncatedCount == static_cast<size_t>(0));

        // every byte takes the other values, spread evenly in a file above 64 bytes
        const size_t valueStride = std::max(golden.size() * (byteValueCount - 1) / mutationBudget,
                                            static_cast<size_t>(1));
        std::vector<uint8_t> mutated = golden;
        size_t inconsistentCount = 0;
        for (size_t position = 0; position < golden.size(); ++position) {
            for (size_t offset = 1; offset < byteValueCount; offset += valueStride) {
                // a reader decodes the mutated bytes or refuses them, consistently
                mutated.at(position) = static_cast<uint8_t>(golden.at(position) + offset);
                bool consistent = false;
                const Definitions::MessageStatusType messageStatusType
                    = getDecodedStatusType(message, mutated, consistent);
                if (!consistent) {
                    ++inconsistentCount;
                }
                if (messageStatusType == Definitions::MessageStatusType::DECODED) {
                    ++receivedCount;
                } else {
                    ++refusedCount;
                }
            }
            mutated.at(position) = golden.at(position);
        }
        REQUIRE(inconsistentCount == static_cast<size_t>(0));
    }

    // mutations of values stay valid messages, the rest is refused
    REQUIRE(receivedCount > static_cast<size_t>(0));
    REQUIRE(refusedCount > receivedCount);
}
