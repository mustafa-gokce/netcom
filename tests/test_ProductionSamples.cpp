#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/ledger/include/Money.h"
#include "../core/include/Definitions.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestProductionSamples
{
public:
    /*
     * Production samples test fixture with the extension types that each sample of tests/test_data/production holds.
     */
    TestProductionSamples()
        : extensionTypes()
    {
        // initialize the extension types of every sample in the order of their bytes
        this->extensionTypes["fluentd_forward"] = std::vector<int8_t>({0, 0});
        this->extensionTypes["signalr_invocation"] = std::vector<int8_t>();
        this->extensionTypes["tarantool_decimal"] = std::vector<int8_t>({1});
        this->extensionTypes["tarantool_uuid"] = std::vector<int8_t>({2});
        this->extensionTypes["salt_job"] = std::vector<int8_t>();
    }
    ~TestProductionSamples() = default;

    /*
     * Read the bytes of a file, get false when the file can not be opened.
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
        return true;
    }

    /*
     * Read a sample of tests/test_data/production that tools/msgpack_reference.py --production wrote.
     * Get empty bytes when the file is in neither place.
     */
    [[nodiscard]] static std::vector<uint8_t> readSample(const std::string &name)
    {
        // try the copy that CMake put next to the test executable
        std::vector<uint8_t> content;
        if (readFile("tests/test_data/production/" + name + ".msgpack", content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/production/" + name + ".msgpack", content)) {
            return content;
        }

        // sample is missing
        return {};
    }

    /*
     * Get the extension types of a decoded object in the order of its bytes, nested ones included.
     */
    [[nodiscard]] static std::vector<int8_t> getExtensionTypes(const msgpack::object &object)
    {
        // walk the tree with a stack, the last pushed child is the next one in byte order
        std::vector<int8_t> types;
        std::vector<const msgpack::object *> pending(1, &object);
        while (!pending.empty()) {
            const msgpack::object *current = pending.back();
            pending.pop_back();
            if (current->type == msgpack::type::object_type::EXT) {
                types.push_back(current->via.ext.type());
            }
            if (current->type == msgpack::type::object_type::ARRAY) {
                for (uint32_t index = current->via.array.size; index > 0; --index) {
                    pending.push_back(&current->via.array.ptr[index - 1]);
                }
            }
            if (current->type == msgpack::type::object_type::MAP) {
                for (uint32_t index = current->via.map.size; index > 0; --index) {
                    pending.push_back(&current->via.map.ptr[index - 1].val);
                    pending.push_back(&current->via.map.ptr[index - 1].key);
                }
            }
        }
        return types;
    }

    /*
     * Get whether netcom's registry reads an extension: -1 as a timestamp and 1 as money of the currency table.
     */
    [[nodiscard]] static bool getKnownToNetcom(const msgpack::object &object)
    {
        // a timestamp of any of its three layouts
        std::chrono::milliseconds wallTime = 0ms;
        if (MessageReader::readTimestamp(object, wallTime)) {
            return true;
        }

        // money: the extension 1 of 11 bytes with a currency of the table
        std::vector<uint8_t> moneyBytes;
        Money::Money money;
        return MessageReader::readExtension(object, Definitions::MONEY_EXTENSION_TYPE, moneyBytes)
               && Money::readMoney(moneyBytes.data(), moneyBytes.size(), money)
                      == Money::MoneyStatusType::VALID;
    }

    /*
     * Get the extensions of a decoded object that netcom's registry does not read, nested ones included.
     */
    [[nodiscard]] static std::vector<int8_t> getUnknownExtensionTypes(const msgpack::object &object)
    {
        // every extension object of the tree
        std::vector<int8_t> types;
        std::vector<const msgpack::object *> pending(1, &object);
        while (!pending.empty()) {
            const msgpack::object *current = pending.back();
            pending.pop_back();
            if (current->type == msgpack::type::object_type::EXT && !getKnownToNetcom(*current)) {
                types.push_back(current->via.ext.type());
            }
            if (current->type == msgpack::type::object_type::ARRAY) {
                std::for_each(current->via.array.ptr,
                              current->via.array.ptr + current->via.array.size,
                              [&pending](const msgpack::object &element) {
                                  pending.push_back(&element);
                              });
            }
            if (current->type == msgpack::type::object_type::MAP) {
                std::for_each(current->via.map.ptr,
                              current->via.map.ptr + current->via.map.size,
                              [&pending](const msgpack::object_kv &pair) {
                                  pending.push_back(&pair.val);
                              });
            }
        }
        std::sort(types.begin(), types.end());
        types.erase(std::unique(types.begin(), types.end()), types.end());
        return types;
    }

    // delete copy and move operators
    TestProductionSamples(const TestProductionSamples &other) = delete;
    TestProductionSamples &operator=(const TestProductionSamples &other) = delete;
    TestProductionSamples(TestProductionSamples &&other) noexcept = delete;
    TestProductionSamples &operator=(TestProductionSamples &&other) noexcept = delete;

protected:
    std::map<std::string, std::vector<int8_t>> extensionTypes; // extension types of each sample by name
};

TEST_CASE_METHOD(TestProductionSamples,
                 "MessageInspector reads every sample and names its extension types",
                 "[ProductionSamples][testExtensionTypes]")
{
    // every sample is one object within the limits of the build, its extensions are where the layouts put them
    std::for_each(extensionTypes.cbegin(),
                  extensionTypes.cend(),
                  [](const std::pair<const std::string, std::vector<int8_t>> &sample) {
                      const std::vector<uint8_t> bytes = readSample(sample.first);
                      INFO("sample " << sample.first);
                      REQUIRE_FALSE(bytes.empty());
                      std::string text;
                      REQUIRE(MessageInspector::getMessageText(bytes.data(), bytes.size(), text)
                              == Definitions::MessageStatusType::DECODED);
                      MessageReader::MessageReader messageReader;
                      REQUIRE(messageReader.open(bytes.data(), bytes.size())
                              == Definitions::MessageStatusType::DECODED);
                      REQUIRE(getExtensionTypes(messageReader.getObject()) == sample.second);
                  });

    // the text of the inspector shows the EventTime of Fluentd as extension 0 of 8 bytes
    const std::vector<uint8_t> forward = readSample("fluentd_forward");
    std::string forwardText;
    REQUIRE(MessageInspector::getMessageText(forward.data(), forward.size(), forwardText)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE_FALSE(forwardText.find("ext 0 8 65 53 F1 00 07 5B CD 15") == std::string::npos);
}

TEST_CASE_METHOD(TestProductionSamples,
                 "Typed readers of netcom reject the extensions of other registries",
                 "[ProductionSamples][testRejectPolicy]")
{
    // the unknown types: EventTime 0, the decimal 1 that only shares its number with money, the UUID 2
    std::map<std::string, std::vector<int8_t>> unknownTypes;
    std::for_each(extensionTypes.cbegin(),
                  extensionTypes.cend(),
                  [&unknownTypes](const std::pair<const std::string, std::vector<int8_t>> &sample) {
                      const std::vector<uint8_t> bytes = readSample(sample.first);
                      MessageReader::MessageReader messageReader;
                      REQUIRE(messageReader.open(bytes.data(), bytes.size())
                              == Definitions::MessageStatusType::DECODED);
                      unknownTypes[sample.first] = getUnknownExtensionTypes(
                          messageReader.getObject());
                  });
    REQUIRE(unknownTypes.at("fluentd_forward") == std::vector<int8_t>({0}));
    REQUIRE(unknownTypes.at("tarantool_decimal") == std::vector<int8_t>({1}));
    REQUIRE(unknownTypes.at("tarantool_uuid") == std::vector<int8_t>({2}));
    REQUIRE(unknownTypes.at("signalr_invocation").empty());
    REQUIRE(unknownTypes.at("salt_job").empty());

    // the fleet decoder takes a sample with the timestamp -1 and refuses the same sample with an EventTime
    const std::vector<uint8_t> eventTime = {0x65, 0x53, 0xF1, 0x00, 0x07, 0x5B, 0xCD, 0x15};
    MessageWriter::MessageWriter timestampWriter;
    MessageWriter::MessageWriter eventTimeWriter;
    timestampWriter.writeArray(4);
    eventTimeWriter.writeArray(4);
    timestampWriter.writeUint(1);
    eventTimeWriter.writeUint(1);
    timestampWriter.writeTimestamp(1700000000123ms);
    eventTimeWriter.writeExtension(0, eventTime.data(), eventTime.size());
    timestampWriter.writeInt(2150);
    eventTimeWriter.writeInt(2150);
    timestampWriter.writeUint(0);
    eventTimeWriter.writeUint(0);
    const FleetMessages::Sample timestampSample(timestampWriter.getData(),
                                                timestampWriter.getSize());
    REQUIRE(timestampSample.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    const FleetMessages::Sample eventTimeSample(eventTimeWriter.getData(),
                                                eventTimeWriter.getSize());
    REQUIRE(eventTimeSample.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the ledger refuses the decimal of Tarantool as money, although both are the extension 1
    const std::vector<uint8_t> decimal = readSample("tarantool_decimal");
    MessageReader::MessageReader decimalReader;
    std::vector<msgpack::object> tuple;
    REQUIRE(decimalReader.open(decimal.data(), decimal.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(MessageReader::readArray(decimalReader.getObject(), 3, tuple));
    std::vector<uint8_t> moneyBytes;
    REQUIRE(MessageReader::readExtension(tuple[2], Definitions::MONEY_EXTENSION_TYPE, moneyBytes));
    Money::Money money;
    REQUIRE(Money::readMoney(moneyBytes.data(), moneyBytes.size(), money)
            == Money::MoneyStatusType::MALFORMED);
}

TEST_CASE_METHOD(TestProductionSamples,
                 "MessageReader keeps the extensions of other registries as opaque type and bytes",
                 "[ProductionSamples][testOpaquePolicy]")
{
    // the UUID of Tarantool stays an extension of type 2 with its 16 bytes
    const std::vector<uint8_t> uuid = readSample("tarantool_uuid");
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> tuple;
    REQUIRE(messageReader.open(uuid.data(), uuid.size()) == Definitions::MessageStatusType::DECODED);
    REQUIRE(MessageReader::readArray(messageReader.getObject(), 2, tuple));
    std::vector<uint8_t> uuidBytes;
    REQUIRE(MessageReader::readExtension(tuple[1], 2, uuidBytes));
    REQUIRE(TestSupport::getHexText(uuidBytes) == "F8 1D 4F AE 7D EC 11 D0 A7 65 00 A0 C9 1E 6B F6");

    // an opaque extension is written again as it came, every sample in its shortest form
    std::for_each(extensionTypes.cbegin(),
                  extensionTypes.cend(),
                  [](const std::pair<const std::string, std::vector<int8_t>> &sample) {
                      const std::vector<uint8_t> bytes = readSample(sample.first);
                      MessageReader::MessageReader sampleReader;
                      REQUIRE(sampleReader.open(bytes.data(), bytes.size())
                              == Definitions::MessageStatusType::DECODED);
                      MessageWriter::MessageWriter messageWriter;
                      messageWriter.writeObject(sampleReader.getObject());
                      INFO("sample " << sample.first);
                      REQUIRE(messageWriter.getBytes() == bytes);
                  });
}

TEST_CASE_METHOD(TestProductionSamples,
                 "A broker forwards the body of an envelope with every extension untouched",
                 "[ProductionSamples][testForwardPolicy]")
{
    // the body travels as bin, the broker reads the header and builds the next envelope around the same body
    std::for_each(extensionTypes.cbegin(),
                  extensionTypes.cend(),
                  [](const std::pair<const std::string, std::vector<int8_t>> &sample) {
                      const std::vector<uint8_t> bytes = readSample(sample.first);
                      const Envelope::Envelope envelope(0x0101, 7, 1700000000123ms, bytes);
                      REQUIRE(envelope.getValid());
                      const Envelope::Envelope received(envelope.getBytes().data(),
                                                        envelope.getBytes().size());
                      const Envelope::Envelope forwarded(received.getMessageType(),
                                                         received.getRequestId(),
                                                         received.getSentTime(),
                                                         received.getBody());
                      INFO("sample " << sample.first);
                      REQUIRE(forwarded.getBody() == bytes);
                      REQUIRE(forwarded.getBytes() == envelope.getBytes());
                  });
}
