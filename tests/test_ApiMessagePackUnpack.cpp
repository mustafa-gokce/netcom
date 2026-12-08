#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

#if not defined(MSGPACK_NO_BOOST)
#error "The build must define MSGPACK_NO_BOOST, so that no Boost adaptor is used"
#endif

using namespace netcom;

/*
 * Color type that the test sends through MSGPACK_ADD_ENUM.
 */
enum class ColorType : uint8_t {
    UNKNOWN = 0, // unknown color
    RED = 1,     // red color
    GREEN = 2,   // green color
};

MSGPACK_ADD_ENUM(ColorType)

/*
 * Calls of the reference function, filled by the function through the user data pointer.
 */
struct ReferenceRecord
{
    size_t callCount = 0;                                                  // number of calls
    msgpack::type::object_type lastType = msgpack::type::object_type::NIL; // type of the last call
    size_t lastSize = 0;                                                   // size of the last call
    size_t minimumSize = 0; // sizes below this are copied
};

class TestApiMessagePackUnpack
{
public:
    /*
     * MessagePack unpack API test fixture.
     */
    TestApiMessagePackUnpack() = default;
    ~TestApiMessagePackUnpack() = default;

    /*
     * Get whether the address or the thread sanitizer is on, both stop the process on a huge allocation.
     */
    [[nodiscard]] static bool isSanitizerOn()
    {
        // GCC and recent Clang define the macros, older Clang answers through __has_feature
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
        return true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
        return true;
#else
        return false;
#endif
#else
        return false;
#endif
    }

    /*
     * Get the bytes as upper case hex text.
     */
    [[nodiscard]] static std::string getHex(const std::string &bytes)
    {
        // expose the bytes as hex text
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    }

    /*
     * Get the bytes of hex text such as "92 01 C0".
     */
    [[nodiscard]] static std::string getBytes(const std::string &hexText)
    {
        // convert every hex pair to a byte
        std::string bytes;
        size_t position = 0;
        while (position + 1 < hexText.size()) {
            // every pair must be two hex digits
            uint32_t value = 0;
            if (!Utils::parseUint32("0x" + hexText.substr(position, 2), value)) {
                return std::string();
            }
            bytes.push_back(static_cast<char>(value));
            position += 3;
        }

        // expose the bytes
        return bytes;
    }

    /*
     * Get the limits that the netcom reader gives to the unpacker, the ext limit counts the type byte.
     */
    [[nodiscard]] static msgpack::unpack_limit getNetcomLimit()
    {
        // expose the limits of the build settings
        return msgpack::unpack_limit(Settings::MaximumArraySize,
                                     Settings::MaximumMapSize,
                                     Settings::MaximumStringSize,
                                     Settings::MaximumBinarySize,
                                     Settings::MaximumExtensionSize + 1,
                                     Settings::MaximumNestingDepth);
    }

    /*
     * Get whether the unpacker references a str, bin or ext of at least the minimum size of the record.
     */
    [[nodiscard]] static bool getReference(const msgpack::type::object_type type,
                                           const size_t size,
                                           void *userData)
    {
        // count the call and keep what was asked
        ReferenceRecord *record = static_cast<ReferenceRecord *>(userData);
        ++record->callCount;
        record->lastType = type;
        record->lastSize = size;

        // reference only the large payloads
        return size >= record->minimumSize;
    }

    /*
     * Count the call of a finalizer of a zone in the counter that the data points to.
     */
    static void countFinalizer(void *data)
    {
        // count one run
        size_t *counter = static_cast<size_t *>(data);
        ++(*counter);
    }

    // delete copy and move operators
    TestApiMessagePackUnpack(const TestApiMessagePackUnpack &other) = delete;
    TestApiMessagePackUnpack &operator=(const TestApiMessagePackUnpack &other) = delete;
    TestApiMessagePackUnpack(TestApiMessagePackUnpack &&other) noexcept = delete;
    TestApiMessagePackUnpack &operator=(TestApiMessagePackUnpack &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "The pinned msgpack-c is 9.0.0 with the version 3 API and without Boost",
                 "[ApiMessagePackUnpack][testPinnedVersion]")
{
    // check the version of the headers
    REQUIRE(std::string(msgpack_version()) == "9.0.0");
    REQUIRE(msgpack_version_major() == 9);
    REQUIRE(msgpack_version_minor() == 0);
    REQUIRE(msgpack_version_revision() == 0);

    // check the API version that the build sets
    REQUIRE(MSGPACK_DEFAULT_API_VERSION == 3);

    // the old name of the handle is still an alias
    REQUIRE(std::is_same<msgpack::unpacked, msgpack::object_handle>::value);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Unpack hands out an object handle that owns the zone of the object",
                 "[ApiMessagePackUnpack][testObjectHandle]")
{
    // unpack the array [1, "a"]
    const std::string bytes = getBytes("92 01 A1 61");
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());

    // read the object through the three accessors of the handle
    REQUIRE(handle.get().type == msgpack::type::object_type::ARRAY);
    REQUIRE((*handle).via.array.size == static_cast<uint32_t>(2));
    REQUIRE(handle->via.array.ptr[0].via.u64 == static_cast<uint64_t>(1));

    // the handle owns a zone that holds the elements
    REQUIRE_FALSE(handle.zone() == nullptr);

    // a handle can not be copied, only moved
    REQUIRE_FALSE(std::is_copy_constructible<msgpack::object_handle>::value);
    REQUIRE(std::is_move_constructible<msgpack::object_handle>::value);

    // a handle without an object holds nil and no zone
    const msgpack::object_handle emptyHandle;
    REQUIRE(emptyHandle.get().is_nil());
    REQUIRE(emptyHandle.zone() == nullptr);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "A moved handle keeps the objects alive and a clone owns a deep copy",
                 "[ApiMessagePackUnpack][testObjectHandleMove]")
{
    // unpack a map and move the handle
    const std::string bytes = getBytes("81 A1 61 A3 61 62 63");
    msgpack::object_handle firstHandle = msgpack::unpack(bytes.data(), bytes.size());
    const msgpack::object_handle secondHandle = static_cast<msgpack::object_handle &&>(firstHandle);
    REQUIRE(secondHandle.get().via.map.ptr[0].val.as<std::string>() == "abc");

    // the first handle gave its zone away
    REQUIRE(firstHandle.zone() == nullptr);

    // clone the object into a handle of its own
    msgpack::object_handle cloneHandle = msgpack::clone(secondHandle.get());
    REQUIRE(cloneHandle.get() == secondHandle.get());
    REQUIRE_FALSE(cloneHandle.zone() == nullptr);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Every object type shows its value through the via union",
                 "[ApiMessagePackUnpack][testObjectViaOfEveryType]")
{
    // nil and boolean
    const msgpack::object_handle nilHandle = msgpack::unpack("\xC0", 1);
    REQUIRE(nilHandle.get().type == msgpack::type::object_type::NIL);
    const msgpack::object_handle trueHandle = msgpack::unpack("\xC3", 1);
    REQUIRE(trueHandle.get().type == msgpack::type::object_type::BOOLEAN);
    REQUIRE(trueHandle.get().via.boolean);

    // integers
    const std::string positiveBytes = getBytes("CF FF FF FF FF FF FF FF FF");
    const msgpack::object_handle positiveHandle = msgpack::unpack(positiveBytes.data(),
                                                                  positiveBytes.size());
    REQUIRE(positiveHandle.get().type == msgpack::type::object_type::POSITIVE_INTEGER);
    REQUIRE(positiveHandle.get().via.u64 == std::numeric_limits<uint64_t>::max());
    const std::string negativeBytes = getBytes("D3 80 00 00 00 00 00 00 00");
    const msgpack::object_handle negativeHandle = msgpack::unpack(negativeBytes.data(),
                                                                  negativeBytes.size());
    REQUIRE(negativeHandle.get().type == msgpack::type::object_type::NEGATIVE_INTEGER);
    REQUIRE(negativeHandle.get().via.i64 == std::numeric_limits<int64_t>::min());

    // floats
    const std::string floatBytes = getBytes("CA 40 20 00 00");
    const msgpack::object_handle floatHandle = msgpack::unpack(floatBytes.data(), floatBytes.size());
    REQUIRE(floatHandle.get().type == msgpack::type::object_type::FLOAT32);
    REQUIRE(floatHandle.get().via.f64 == Catch::Approx(2.5));
    const std::string doubleBytes = getBytes("CB 40 04 00 00 00 00 00 00");
    const msgpack::object_handle doubleHandle = msgpack::unpack(doubleBytes.data(),
                                                                doubleBytes.size());
    REQUIRE(doubleHandle.get().type == msgpack::type::object_type::FLOAT64);
    REQUIRE(doubleHandle.get().via.f64 == Catch::Approx(2.5));

    // str, bin and ext
    const std::string strBytes = getBytes("A2 68 69");
    const msgpack::object_handle strHandle = msgpack::unpack(strBytes.data(), strBytes.size());
    REQUIRE(strHandle.get().type == msgpack::type::object_type::STR);
    REQUIRE(std::string(strHandle.get().via.str.ptr, strHandle.get().via.str.size) == "hi");
    const std::string binBytes = getBytes("C4 02 00 FF");
    const msgpack::object_handle binHandle = msgpack::unpack(binBytes.data(), binBytes.size());
    REQUIRE(binHandle.get().type == msgpack::type::object_type::BIN);
    REQUIRE(getHex(std::string(binHandle.get().via.bin.ptr, binHandle.get().via.bin.size))
            == "00 FF");
    const std::string extBytes = getBytes("D5 07 AB CD");
    const msgpack::object_handle extHandle = msgpack::unpack(extBytes.data(), extBytes.size());
    REQUIRE(extHandle.get().type == msgpack::type::object_type::EXT);
    REQUIRE(extHandle.get().via.ext.type() == static_cast<int8_t>(7));
    REQUIRE(getHex(std::string(extHandle.get().via.ext.data(), extHandle.get().via.ext.size))
            == "AB CD");

    // array and map
    const std::string mapBytes = getBytes("82 A1 61 01 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
    const msgpack::object_handle mapHandle = msgpack::unpack(mapBytes.data(), mapBytes.size());
    REQUIRE(mapHandle.get().type == msgpack::type::object_type::MAP);
    REQUIRE(mapHandle.get().via.map.size == static_cast<uint32_t>(2));
    REQUIRE(mapHandle.get().via.map.ptr[1].key.as<std::string>() == "b");
    const msgpack::object &arrayObject = mapHandle.get().via.map.ptr[1].val;
    REQUIRE(arrayObject.type == msgpack::type::object_type::ARRAY);
    REQUIRE(arrayObject.via.array.size == static_cast<uint32_t>(3));
    REQUIRE(arrayObject.via.array.ptr[2].is_nil());
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "The numeric values of the object types are fixed",
                 "[ApiMessagePackUnpack][testObjectTypeValues]")
{
    // check the values that the msgpack-c header assigns
    REQUIRE(static_cast<int>(msgpack::type::object_type::NIL) == 0x00);
    REQUIRE(static_cast<int>(msgpack::type::object_type::BOOLEAN) == 0x01);
    REQUIRE(static_cast<int>(msgpack::type::object_type::POSITIVE_INTEGER) == 0x02);
    REQUIRE(static_cast<int>(msgpack::type::object_type::NEGATIVE_INTEGER) == 0x03);
    REQUIRE(static_cast<int>(msgpack::type::object_type::FLOAT64) == 0x04);
    REQUIRE(static_cast<int>(msgpack::type::object_type::STR) == 0x05);
    REQUIRE(static_cast<int>(msgpack::type::object_type::BIN) == 0x06);
    REQUIRE(static_cast<int>(msgpack::type::object_type::ARRAY) == 0x07);
    REQUIRE(static_cast<int>(msgpack::type::object_type::MAP) == 0x08);
    REQUIRE(static_cast<int>(msgpack::type::object_type::EXT) == 0x09);
    REQUIRE(static_cast<int>(msgpack::type::object_type::FLOAT32) == 0x0A);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Unpack accepts the data with an offset, a referenced flag or both",
                 "[ApiMessagePackUnpack][testUnpackOverloads]")
{
    // unpack two messages, 1 and "ab"
    const std::string bytes = getBytes("01 A2 61 62");

    // without anything
    const msgpack::object_handle plainHandle = msgpack::unpack(bytes.data(), bytes.size());
    REQUIRE(plainHandle.get().as<int>() == 1);

    // with an offset that moves behind the first message
    size_t offset = 0;
    const msgpack::object_handle firstHandle = msgpack::unpack(bytes.data(), bytes.size(), offset);
    REQUIRE(firstHandle.get().as<int>() == 1);
    REQUIRE(offset == static_cast<size_t>(1));
    const msgpack::object_handle secondHandle = msgpack::unpack(bytes.data(), bytes.size(), offset);
    REQUIRE(secondHandle.get().as<std::string>() == "ab");
    REQUIRE(offset == bytes.size());

    // with the referenced flag, which stays false for a copying call
    bool referenced = true;
    const msgpack::object_handle flagHandle = msgpack::unpack(bytes.data(),
                                                              bytes.size(),
                                                              referenced);
    REQUIRE(flagHandle.get().as<int>() == 1);
    REQUIRE_FALSE(referenced);

    // with offset and flag
    size_t flagOffset = 1;
    const msgpack::object_handle bothHandle = msgpack::unpack(bytes.data(),
                                                              bytes.size(),
                                                              flagOffset,
                                                              referenced);
    REQUIRE(bothHandle.get().as<std::string>() == "ab");
    REQUIRE(flagOffset == bytes.size());

    // into a handle that the caller owns
    msgpack::object_handle outputHandle;
    msgpack::unpack(outputHandle, bytes.data(), bytes.size());
    REQUIRE(outputHandle.get().as<int>() == 1);
    size_t outputOffset = 1;
    msgpack::unpack(outputHandle, bytes.data(), bytes.size(), outputOffset);
    REQUIRE(outputHandle.get().as<std::string>() == "ab");
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Bytes after the first object are ignored without an offset",
                 "[ApiMessagePackUnpack][testTrailingBytesAreIgnored]")
{
    // unpack two messages as if there was one
    const std::string bytes = getBytes("01 02");
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    REQUIRE(handle.get().as<int>() == 1);

    // the offset reveals the second message, a strict reader requires that it ends at the size
    size_t offset = 0;
    const msgpack::object_handle strictHandle = msgpack::unpack(bytes.data(), bytes.size(), offset);
    REQUIRE(strictHandle.get().as<int>() == 1);
    REQUIRE(offset < bytes.size());
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Unpack copies str, bin and ext by default",
                 "[ApiMessagePackUnpack][testCopyByDefault]")
{
    // unpack a str, a bin and an ext
    std::string bytes = getBytes("93 A3 61 62 63 C4 02 01 02 D4 05 07");
    bool referenced = true;
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size(), referenced);
    REQUIRE_FALSE(referenced);

    // the payloads are not inside the input
    const char *inputBegin = bytes.data();
    const char *inputEnd = bytes.data() + bytes.size();
    const char *strPointer = handle.get().via.array.ptr[0].via.str.ptr;
    const char *binPointer = handle.get().via.array.ptr[1].via.bin.ptr;
    const char *extPointer = handle.get().via.array.ptr[2].via.ext.ptr;
    REQUIRE((strPointer < inputBegin || strPointer >= inputEnd));
    REQUIRE((binPointer < inputBegin || binPointer >= inputEnd));
    REQUIRE((extPointer < inputBegin || extPointer >= inputEnd));

    // overwrite the input, the objects keep their values
    std::fill(bytes.begin(), bytes.end(), 'X');
    REQUIRE(handle.get().via.array.ptr[0].as<std::string>() == "abc");
    REQUIRE(getHex(std::string(handle.get().via.array.ptr[1].via.bin.ptr,
                               handle.get().via.array.ptr[1].via.bin.size))
            == "01 02");
    REQUIRE(handle.get().via.array.ptr[2].via.ext.type() == static_cast<int8_t>(5));
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "A reference function lets payloads point into the input",
                 "[ApiMessagePackUnpack][testReferenceFunction]")
{
    // unpack with a function that references payloads of three bytes and more
    std::string bytes = getBytes("93 A1 61 C4 03 01 02 03 D4 05 07");
    ReferenceRecord record;
    record.minimumSize = 3;
    bool referenced = false;
    size_t offset = 0;
    const msgpack::unpack_reference_func referenceFunction = &getReference;
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(),
                                                          bytes.size(),
                                                          offset,
                                                          referenced,
                                                          referenceFunction,
                                                          &record);

    // the function was asked once per str, bin and ext with the payload size
    REQUIRE(record.callCount == static_cast<size_t>(3));
    REQUIRE(record.lastType == msgpack::type::object_type::EXT);
    REQUIRE(record.lastSize == static_cast<size_t>(2));
    REQUIRE(referenced);

    // the small str was copied, the bin points into the input
    const char *inputBegin = bytes.data();
    const char *inputEnd = bytes.data() + bytes.size();
    const char *strPointer = handle.get().via.array.ptr[0].via.str.ptr;
    const char *binPointer = handle.get().via.array.ptr[1].via.bin.ptr;
    REQUIRE((strPointer < inputBegin || strPointer >= inputEnd));
    REQUIRE((binPointer >= inputBegin && binPointer < inputEnd));

    // changing the input changes the referenced bin and not the copied str
    bytes.at(6) = static_cast<char>(0x7F);
    REQUIRE(getHex(std::string(binPointer, handle.get().via.array.ptr[1].via.bin.size))
            == "01 7F 03");
    REQUIRE(handle.get().via.array.ptr[0].as<std::string>() == "a");

    // a function that answers false copies everything
    ReferenceRecord copyRecord;
    copyRecord.minimumSize = std::numeric_limits<size_t>::max();
    bool copyReferenced = true;
    size_t copyOffset = 0;
    const msgpack::object_handle copyHandle = msgpack::unpack(bytes.data(),
                                                              bytes.size(),
                                                              copyOffset,
                                                              copyReferenced,
                                                              referenceFunction,
                                                              &copyRecord);
    REQUIRE_FALSE(copyReferenced);
    const char *copiedPointer = copyHandle.get().via.array.ptr[1].via.bin.ptr;
    REQUIRE((copiedPointer < inputBegin || copiedPointer >= inputEnd));
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "A zone allocates, runs its finalizers and can be reused",
                 "[ApiMessagePackUnpack][testZone]")
{
    // allocate aligned memory, std::align leaves a pointer that is aligned already as it is
    msgpack::zone zone;
    static constexpr size_t alignedSize = 24;
    static constexpr size_t alignment = 8;
    void *aligned = zone.allocate_align(alignedSize, alignment);
    REQUIRE_FALSE(aligned == nullptr);
    void *checkedPointer = aligned;
    size_t space = alignedSize;
    REQUIRE(std::align(alignment, alignedSize, checkedPointer, space) == aligned);
    REQUIRE(space == alignedSize);

    // allocate unaligned memory
    void *unaligned = zone.allocate_no_align(3);
    REQUIRE_FALSE(unaligned == nullptr);

    // allocate more than a chunk holds
    void *large = zone.allocate_no_align(100000);
    REQUIRE_FALSE(large == nullptr);

    // push finalizers, clear() runs them and the zone stays usable
    size_t finalizerCount = 0;
    zone.push_finalizer(&countFinalizer, &finalizerCount);
    zone.push_finalizer(&countFinalizer, &finalizerCount);
    REQUIRE(finalizerCount == static_cast<size_t>(0));
    zone.clear();
    REQUIRE(finalizerCount == static_cast<size_t>(2));
    REQUIRE_FALSE(zone.allocate_no_align(8) == nullptr);

    // the destructor runs the finalizers that are left
    {
        msgpack::zone shortLivedZone;
        shortLivedZone.push_finalizer(&countFinalizer, &finalizerCount);
    }
    REQUIRE(finalizerCount == static_cast<size_t>(3));

    // swap exchanges the finalizers of two zones
    size_t swappedCount = 0;
    msgpack::zone firstZone;
    msgpack::zone secondZone;
    firstZone.push_finalizer(&countFinalizer, &swappedCount);
    firstZone.swap(secondZone);
    firstZone.clear();
    REQUIRE(swappedCount == static_cast<size_t>(0));
    secondZone.clear();
    REQUIRE(swappedCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Unpack into one zone for many messages and clear the zone between them",
                 "[ApiMessagePackUnpack][testZoneReuse]")
{
    // unpack the same message in several rounds into one zone, the objects live until clear()
    const std::string bytes = getBytes("92 A3 61 62 63 91 01");
    msgpack::zone zone;
    static constexpr size_t roundCount = 3;
    for (size_t round = 0; round < roundCount; ++round) {
        CAPTURE(round);
        const msgpack::object object = msgpack::unpack(zone, bytes.data(), bytes.size());
        REQUIRE(object.type == msgpack::type::object_type::ARRAY);
        REQUIRE(object.via.array.ptr[0].as<std::string>() == "abc");
        zone.clear();
    }

    // unpack with an offset and a reference flag into the zone
    size_t offset = 0;
    bool referenced = true;
    const msgpack::object offsetObject = msgpack::unpack(zone,
                                                         bytes.data(),
                                                         bytes.size(),
                                                         offset,
                                                         referenced);
    REQUIRE(offsetObject.via.array.size == static_cast<uint32_t>(2));
    REQUIRE(offset == bytes.size());
    REQUIRE_FALSE(referenced);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "An object converts to C++ types with as, convert and convert_if_not_nil",
                 "[ApiMessagePackUnpack][testConvert]")
{
    // convert with as<T>(), which returns the value
    const std::string bytes = getBytes("93 01 A1 61 C0");
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    const msgpack::object &object = handle.get();
    REQUIRE(object.via.array.ptr[0].as<int>() == 1);
    REQUIRE(object.via.array.ptr[1].as<std::string>() == "a");
    REQUIRE(object.as<std::vector<msgpack::object>>().size() == static_cast<size_t>(3));

    // convert into an existing value
    int number = 0;
    object.via.array.ptr[0].convert(number);
    REQUIRE(number == 1);

    // convert_if_not_nil leaves the value alone for nil and reports it
    int unchanged = 42;
    REQUIRE_FALSE(object.via.array.ptr[2].convert_if_not_nil(unchanged));
    REQUIRE(unchanged == 42);
    REQUIRE(object.via.array.ptr[0].convert_if_not_nil(unchanged));
    REQUIRE(unchanged == 1);

    // a nil converts to an empty optional
    REQUIRE_FALSE(object.via.array.ptr[2].as<std::optional<int>>().has_value());
    REQUIRE(object.via.array.ptr[0].as<std::optional<int>>().value() == 1);

    // a whole array converts to a tuple
    const std::tuple<int, std::string, msgpack::type::nil_t> tuple
        = object.as<std::tuple<int, std::string, msgpack::type::nil_t>>();
    REQUIRE(std::get<0>(tuple) == 1);
    REQUIRE(std::get<1>(tuple) == "a");
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Converting to a narrower or another type throws type_error",
                 "[ApiMessagePackUnpack][testNarrowingConversions]")
{
    // 300 does not fit into 8 bits and the error text is only std::bad_cast
    msgpack::sbuffer buffer;
    msgpack::pack(buffer, 300);
    const msgpack::object_handle integerHandle = msgpack::unpack(buffer.data(), buffer.size());
    REQUIRE(integerHandle.get().as<uint16_t>() == static_cast<uint16_t>(300));
    REQUIRE(integerHandle.get().as<int64_t>() == static_cast<int64_t>(300));
    REQUIRE_THROWS_AS(integerHandle.get().as<uint8_t>(), msgpack::type_error);
    REQUIRE_THROWS_AS(integerHandle.get().as<int8_t>(), msgpack::type_error);
    REQUIRE_THROWS_AS(integerHandle.get().as<std::string>(), msgpack::type_error);
    REQUIRE_THROWS_AS(integerHandle.get().as<std::vector<int>>(), msgpack::type_error);
    REQUIRE(std::string(msgpack::type_error().what()) == "std::bad_cast");

    // a negative number does not fit into an unsigned type
    msgpack::sbuffer negativeBuffer;
    msgpack::pack(negativeBuffer, -1);
    const msgpack::object_handle negativeHandle = msgpack::unpack(negativeBuffer.data(),
                                                                  negativeBuffer.size());
    REQUIRE_THROWS_AS(negativeHandle.get().as<uint32_t>(), msgpack::type_error);
    REQUIRE(negativeHandle.get().as<int32_t>() == -1);

    // an integer converts to a floating point type, a float does not convert to an integer
    REQUIRE(integerHandle.get().as<double>() == Catch::Approx(300.0));
    REQUIRE(integerHandle.get().as<float>() == Catch::Approx(300.0));
    msgpack::sbuffer doubleBuffer;
    msgpack::pack(doubleBuffer, 0.1);
    const msgpack::object_handle doubleHandle = msgpack::unpack(doubleBuffer.data(),
                                                                doubleBuffer.size());
    REQUIRE(doubleHandle.get().as<double>() == Catch::Approx(0.1));
    REQUIRE(doubleHandle.get().as<float>() == Catch::Approx(0.1).margin(0.0000001));
    REQUIRE_THROWS_AS(doubleHandle.get().as<int>(), msgpack::type_error);

    // a bin converts to std::string and a str converts to std::vector<char>
    const std::string binBytes = getBytes("C4 02 61 62");
    const msgpack::object_handle binHandle = msgpack::unpack(binBytes.data(), binBytes.size());
    REQUIRE(binHandle.get().as<std::string>() == "ab");
    const std::string strBytes = getBytes("A2 61 62");
    const msgpack::object_handle strHandle = msgpack::unpack(strBytes.data(), strBytes.size());
    REQUIRE(strHandle.get().as<std::vector<char>>() == std::vector<char>({'a', 'b'}));
}

TEST_CASE_METHOD(
    TestApiMessagePackUnpack,
    "An enum of MSGPACK_ADD_ENUM packs as its integer and converts back within its underlying type",
    "[ApiMessagePackUnpack][testEnumRange]")
{
    // pack the enum
    msgpack::sbuffer buffer;
    msgpack::pack(buffer, ColorType::GREEN);
    REQUIRE(getHex(std::string(buffer.data(), buffer.size())) == "02");

    // unpack a value that no enumerator has: the library does not check the range
    const std::string bytes = getBytes("63");
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    const ColorType color = handle.get().as<ColorType>();
    REQUIRE(static_cast<int>(color) == 99);

    // a value above the range of the underlying type is refused
    const std::string wideBytes = getBytes("CD 01 2C");
    const msgpack::object_handle wideHandle = msgpack::unpack(wideBytes.data(), wideBytes.size());
    REQUIRE_THROWS_AS(wideHandle.get().as<ColorType>(), msgpack::type_error);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Objects compare deeply and print as JSON-like text",
                 "[ApiMessagePackUnpack][testObjectCompareAndPrint]")
{
    // unpack the map of the lecture twice
    const std::string bytes = getBytes("82 A1 61 01 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
    const msgpack::object_handle firstHandle = msgpack::unpack(bytes.data(), bytes.size());
    const msgpack::object_handle secondHandle = msgpack::unpack(bytes.data(), bytes.size());
    REQUIRE(firstHandle.get() == secondHandle.get());

    // print the object
    std::ostringstream text;
    text << firstHandle.get();
    REQUIRE(text.str() == "{\"a\":1,\"b\":[1,2.5,null]}");

    // bin and ext print only their size, they are no text
    std::ostringstream binText;
    const std::string binBytes = getBytes("C4 02 61 62");
    const msgpack::object_handle binHandle = msgpack::unpack(binBytes.data(), binBytes.size());
    binText << binHandle.get();
    REQUIRE(binText.str() == "\"BIN(size:2)\"");
    std::ostringstream extText;
    const std::string extBytes = getBytes("D4 01 AB");
    const msgpack::object_handle extHandle = msgpack::unpack(extBytes.data(), extBytes.size());
    extText << extHandle.get();
    REQUIRE(extText.str() == "\"EXT(type:1,size:1)\"");

    // another content is another object
    const std::string otherBytes = getBytes(
        "82 A1 61 02 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
    const msgpack::object_handle otherHandle = msgpack::unpack(otherBytes.data(), otherBytes.size());
    REQUIRE_FALSE(firstHandle.get() == otherHandle.get());
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Every unpack failure is an exception with a type of its own",
                 "[ApiMessagePackUnpack][testExceptionTypes]")
{
    // the exceptions form a hierarchy under unpack_error and std::runtime_error
    REQUIRE(std::is_base_of<std::runtime_error, msgpack::unpack_error>::value);
    REQUIRE(std::is_base_of<msgpack::unpack_error, msgpack::parse_error>::value);
    REQUIRE(std::is_base_of<msgpack::unpack_error, msgpack::insufficient_bytes>::value);
    REQUIRE(std::is_base_of<msgpack::unpack_error, msgpack::size_overflow>::value);
    REQUIRE(std::is_base_of<msgpack::size_overflow, msgpack::array_size_overflow>::value);
    REQUIRE(std::is_base_of<msgpack::size_overflow, msgpack::map_size_overflow>::value);
    REQUIRE(std::is_base_of<msgpack::size_overflow, msgpack::str_size_overflow>::value);
    REQUIRE(std::is_base_of<msgpack::size_overflow, msgpack::bin_size_overflow>::value);
    REQUIRE(std::is_base_of<msgpack::size_overflow, msgpack::ext_size_overflow>::value);
    REQUIRE(std::is_base_of<msgpack::size_overflow, msgpack::depth_size_overflow>::value);

    // the reserved byte is a parse error
    const std::string reserved = getBytes("C1");
    REQUIRE_THROWS_AS(msgpack::unpack(reserved.data(), reserved.size()), msgpack::parse_error);
    REQUIRE_THROWS_AS(msgpack::unpack(reserved.data(), reserved.size()), msgpack::unpack_error);

    // a truncated message lacks bytes
    const std::string truncated = getBytes("93 01 02");
    REQUIRE_THROWS_AS(msgpack::unpack(truncated.data(), truncated.size()),
                      msgpack::insufficient_bytes);
    REQUIRE_THROWS_AS(msgpack::unpack(nullptr, 0), msgpack::insufficient_bytes);

    // the six sizes are checked against their limit
    const msgpack::unpack_limit limit(2, 2, 4, 4, 4, 2);
    const std::string array = getBytes("93 01 02 03");
    REQUIRE_THROWS_AS(msgpack::unpack(array.data(), array.size(), nullptr, nullptr, limit),
                      msgpack::array_size_overflow);
    const std::string map = getBytes("83 01 01 02 02 03 03");
    REQUIRE_THROWS_AS(msgpack::unpack(map.data(), map.size(), nullptr, nullptr, limit),
                      msgpack::map_size_overflow);
    const std::string str = getBytes("A5 61 62 63 64 65");
    REQUIRE_THROWS_AS(msgpack::unpack(str.data(), str.size(), nullptr, nullptr, limit),
                      msgpack::str_size_overflow);
    const std::string bin = getBytes("C4 05 01 02 03 04 05");
    REQUIRE_THROWS_AS(msgpack::unpack(bin.data(), bin.size(), nullptr, nullptr, limit),
                      msgpack::bin_size_overflow);
    const std::string ext = getBytes("C7 04 01 01 02 03 04");
    REQUIRE_THROWS_AS(msgpack::unpack(ext.data(), ext.size(), nullptr, nullptr, limit),
                      msgpack::ext_size_overflow);
    const std::string depth = getBytes("91 91 91 01");
    REQUIRE_THROWS_AS(msgpack::unpack(depth.data(), depth.size(), nullptr, nullptr, limit),
                      msgpack::depth_size_overflow);

    // every overflow is a size_overflow and an unpack_error
    REQUIRE_THROWS_AS(msgpack::unpack(depth.data(), depth.size(), nullptr, nullptr, limit),
                      msgpack::size_overflow);
    REQUIRE_THROWS_AS(msgpack::unpack(depth.data(), depth.size(), nullptr, nullptr, limit),
                      msgpack::unpack_error);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Each limit accepts its size and refuses one more",
                 "[ApiMessagePackUnpack][testLimitBoundaries]")
{
    // array limit 2 counts the elements
    const msgpack::unpack_limit arrayLimit(2, 100, 100, 100, 100, 100);
    const std::string array2 = getBytes("92 01 02");
    REQUIRE(
        msgpack::unpack(array2.data(), array2.size(), nullptr, nullptr, arrayLimit).get().via.array.size
        == static_cast<uint32_t>(2));
    const std::string array3 = getBytes("93 01 02 03");
    REQUIRE_THROWS_AS(msgpack::unpack(array3.data(), array3.size(), nullptr, nullptr, arrayLimit),
                      msgpack::array_size_overflow);

    // map limit 2 counts the pairs
    const msgpack::unpack_limit mapLimit(100, 2, 100, 100, 100, 100);
    const std::string map2 = getBytes("82 01 01 02 02");
    REQUIRE(msgpack::unpack(map2.data(), map2.size(), nullptr, nullptr, mapLimit).get().via.map.size
            == static_cast<uint32_t>(2));
    const std::string map3 = getBytes("83 01 01 02 02 03 03");
    REQUIRE_THROWS_AS(msgpack::unpack(map3.data(), map3.size(), nullptr, nullptr, mapLimit),
                      msgpack::map_size_overflow);

    // str limit 4 counts the bytes
    const msgpack::unpack_limit strLimit(100, 100, 4, 100, 100, 100);
    const std::string str4 = getBytes("A4 61 62 63 64");
    REQUIRE(msgpack::unpack(str4.data(), str4.size(), nullptr, nullptr, strLimit).get().via.str.size
            == static_cast<uint32_t>(4));
    const std::string str5 = getBytes("A5 61 62 63 64 65");
    REQUIRE_THROWS_AS(msgpack::unpack(str5.data(), str5.size(), nullptr, nullptr, strLimit),
                      msgpack::str_size_overflow);

    // bin limit 4 counts the bytes
    const msgpack::unpack_limit binLimit(100, 100, 100, 4, 100, 100);
    const std::string bin4 = getBytes("C4 04 01 02 03 04");
    REQUIRE(msgpack::unpack(bin4.data(), bin4.size(), nullptr, nullptr, binLimit).get().via.bin.size
            == static_cast<uint32_t>(4));
    const std::string bin5 = getBytes("C4 05 01 02 03 04 05");
    REQUIRE_THROWS_AS(msgpack::unpack(bin5.data(), bin5.size(), nullptr, nullptr, binLimit),
                      msgpack::bin_size_overflow);

    // ext limit 16 counts the type byte too, so 15 data bytes pass and 16 do not
    const msgpack::unpack_limit extLimit(100, 100, 100, 100, 16, 100);
    const std::string ext15 = getBytes("C7 0F 01") + std::string(15, 'x');
    REQUIRE(
        msgpack::unpack(ext15.data(), ext15.size(), nullptr, nullptr, extLimit).get().via.ext.size
        == static_cast<uint32_t>(15));
    const std::string ext16 = getBytes("D8 01") + std::string(16, 'x');
    REQUIRE_THROWS_AS(msgpack::unpack(ext16.data(), ext16.size(), nullptr, nullptr, extLimit),
                      msgpack::ext_size_overflow);

    // depth limit 2 allows an array in an array and refuses a third level
    const msgpack::unpack_limit depthLimit(100, 100, 100, 100, 100, 2);
    const std::string depth2 = getBytes("91 91 01");
    REQUIRE(
        msgpack::unpack(depth2.data(), depth2.size(), nullptr, nullptr, depthLimit).get().via.array.size
        == static_cast<uint32_t>(1));
    const std::string depth3 = getBytes("91 91 91 01");
    REQUIRE_THROWS_AS(msgpack::unpack(depth3.data(), depth3.size(), nullptr, nullptr, depthLimit),
                      msgpack::depth_size_overflow);

    // a scalar has no depth and an empty array counts as one level
    const std::string scalar = getBytes("01");
    const msgpack::unpack_limit noDepthLimit(100, 100, 100, 100, 100, 0);
    REQUIRE(
        msgpack::unpack(scalar.data(), scalar.size(), nullptr, nullptr, noDepthLimit).get().as<int>()
        == 1);
    const std::string emptyArray = getBytes("90");
    REQUIRE_THROWS_AS(msgpack::unpack(emptyArray.data(),
                                      emptyArray.size(),
                                      nullptr,
                                      nullptr,
                                      noDepthLimit),
                      msgpack::depth_size_overflow);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "The default limits are 0xFFFFFFFF, which means none",
                 "[ApiMessagePackUnpack][testDefaultLimits]")
{
    // read the six values of a default limit
    const msgpack::unpack_limit defaultLimit;
    REQUIRE(defaultLimit.array() == static_cast<size_t>(0xFFFFFFFF));
    REQUIRE(defaultLimit.map() == static_cast<size_t>(0xFFFFFFFF));
    REQUIRE(defaultLimit.str() == static_cast<size_t>(0xFFFFFFFF));
    REQUIRE(defaultLimit.bin() == static_cast<size_t>(0xFFFFFFFF));
    REQUIRE(defaultLimit.ext() == static_cast<size_t>(0xFFFFFFFF));
    REQUIRE(defaultLimit.depth() == static_cast<size_t>(0xFFFFFFFF));

    // read the limit that the build gives to the reader, the ext limit with its type byte
    const msgpack::unpack_limit netcomLimit = getNetcomLimit();
    REQUIRE(netcomLimit.array() == Settings::MaximumArraySize);
    REQUIRE(netcomLimit.map() == Settings::MaximumMapSize);
    REQUIRE(netcomLimit.str() == Settings::MaximumStringSize);
    REQUIRE(netcomLimit.bin() == Settings::MaximumBinarySize);
    REQUIRE(netcomLimit.ext() == Settings::MaximumExtensionSize + 1);
    REQUIRE(netcomLimit.depth() == Settings::MaximumNestingDepth);

    // without a limit even a very deep nesting unpacks
    std::string deep(100000, static_cast<char>(0x91));
    deep.push_back(static_cast<char>(0x01));
    const msgpack::object_handle deepHandle = msgpack::unpack(deep.data(), deep.size());
    REQUIRE(deepHandle.get().type == msgpack::type::object_type::ARRAY);

    // the limit of the reader stops the same input at the depth that the build allows
    REQUIRE_THROWS_AS(msgpack::unpack(deep.data(), deep.size(), nullptr, nullptr, netcomLimit),
                      msgpack::depth_size_overflow);
}

TEST_CASE_METHOD(
    TestApiMessagePackUnpack,
    "Array and map counts meet the limit at once, str, bin and ext lengths with their bytes",
    "[ApiMessagePackUnpack][testDeclaredSizes]")
{
    // an array of four billion elements in five bytes: the limit stops it before any allocation
    const std::string hugeArray = getBytes("DD FF FF FF FF");
    REQUIRE_THROWS_AS(msgpack::unpack(hugeArray.data(),
                                      hugeArray.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::array_size_overflow);

    // the same for a map
    const std::string hugeMap = getBytes("DF FF FF FF FF");
    REQUIRE_THROWS_AS(msgpack::unpack(hugeMap.data(),
                                      hugeMap.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::map_size_overflow);

    // a huge str, bin or ext header without its bytes is incomplete, its limit waits for the bytes
    const std::string hugeStr = getBytes("DB FF FF FF FF");
    REQUIRE_THROWS_AS(msgpack::unpack(hugeStr.data(),
                                      hugeStr.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::insufficient_bytes);
    const std::string hugeBin = getBytes("C6 FF FF FF FF");
    REQUIRE_THROWS_AS(msgpack::unpack(hugeBin.data(),
                                      hugeBin.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::insufficient_bytes);
    const std::string hugeExt = getBytes("C9 FF FF FF FF 01");
    REQUIRE_THROWS_AS(msgpack::unpack(hugeExt.data(),
                                      hugeExt.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::insufficient_bytes);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "Without limits an array of four billion elements ends in bad_alloc",
                 "[ApiMessagePackUnpack][testHugeCountWithoutLimits]")
{
    // the default limit allows the count, so the zone asks for memory that does not exist
    const std::string hugeArray = getBytes("DD FF FF FF FF");

    // a sanitizer stops the process on such an allocation instead of throwing
    if (!isSanitizerOn()) {
        REQUIRE_THROWS_AS(msgpack::unpack(hugeArray.data(), hugeArray.size()), std::bad_alloc);
    }

    // with the limits of the build the same bytes are an array_size_overflow
    REQUIRE_THROWS_AS(msgpack::unpack(hugeArray.data(),
                                      hugeArray.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::array_size_overflow);
}

TEST_CASE_METHOD(TestApiMessagePackUnpack,
                 "The ext limit counts the type byte of the extension",
                 "[ApiMessagePackUnpack][testExtensionLimitCountsTypeByte]")
{
    // a fixext 16 has 16 data bytes and needs an ext limit of 17
    const std::string fixext16 = getBytes("D8 01") + std::string(16, 'x');
    const msgpack::unpack_limit sixteen(100, 100, 100, 100, 16, 100);
    const msgpack::unpack_limit seventeen(100, 100, 100, 100, 17, 100);
    REQUIRE_THROWS_AS(msgpack::unpack(fixext16.data(), fixext16.size(), nullptr, nullptr, sixteen),
                      msgpack::ext_size_overflow);
    REQUIRE(msgpack::unpack(fixext16.data(), fixext16.size(), nullptr, nullptr, seventeen)
                .get()
                .via.ext.size
            == static_cast<uint32_t>(16));
}

TEST_CASE_METHOD(
    TestApiMessagePackUnpack,
    "An array with exactly the maximum number of elements passes and one more is refused",
    "[ApiMessagePackUnpack][testWideInputWithLimits]")
{
    // unpack an array with exactly the maximum number of elements, the count fits an array 16 header
    REQUIRE(Settings::MaximumArraySize < static_cast<size_t>(0xFFFF));
    std::string bytes = getBytes("DC");
    bytes.push_back(static_cast<char>((Settings::MaximumArraySize >> 8) & 0xFF));
    bytes.push_back(static_cast<char>(Settings::MaximumArraySize & 0xFF));
    bytes.append(Settings::MaximumArraySize, static_cast<char>(0xC0));
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(),
                                                          bytes.size(),
                                                          nullptr,
                                                          nullptr,
                                                          getNetcomLimit());
    REQUIRE(handle.get().via.array.size == static_cast<uint32_t>(Settings::MaximumArraySize));

    // one element more is refused
    std::string tooMany = getBytes("DC");
    tooMany.push_back(static_cast<char>(((Settings::MaximumArraySize + 1) >> 8) & 0xFF));
    tooMany.push_back(static_cast<char>((Settings::MaximumArraySize + 1) & 0xFF));
    tooMany.append(Settings::MaximumArraySize + 1, static_cast<char>(0xC0));
    REQUIRE_THROWS_AS(msgpack::unpack(tooMany.data(),
                                      tooMany.size(),
                                      nullptr,
                                      nullptr,
                                      getNetcomLimit()),
                      msgpack::array_size_overflow);
}
