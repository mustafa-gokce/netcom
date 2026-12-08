#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

/*
 * Color that MSGPACK_ADD_ENUM writes as the integer of its underlying type.
 */
enum class ColorType : uint8_t {
    UNKNOWN = 0, // unknown color
    RED = 1,     // red color
    GREEN = 2,   // green color
};

MSGPACK_ADD_ENUM(ColorType)

/*
 * Point that MSGPACK_DEFINE writes as an array, the order of the members is the contract.
 */
struct ArrayPoint
{
    int32_t x = 0; // horizontal position
    int32_t y = 0; // vertical position
    MSGPACK_DEFINE(x, y)
};

/*
 * Point of the next version that appends the member z to the array form.
 */
struct ArrayPoint3
{
    int32_t x = 0; // horizontal position
    int32_t y = 0; // vertical position
    int32_t z = 0; // depth, new in this version
    MSGPACK_DEFINE_ARRAY(x, y, z)
};

/*
 * Point that MSGPACK_DEFINE_MAP writes as a map with the member names as keys.
 */
struct MapPoint
{
    int32_t x = 0; // horizontal position
    int32_t y = 0; // vertical position
    MSGPACK_DEFINE_MAP(x, y)
};

/*
 * Point of the next version with a new key z, an old message without it leaves the value.
 */
struct MapPoint3
{
    int32_t x = 0; // horizontal position
    int32_t y = 0; // vertical position
    int32_t z = 0; // depth, new in this version
    MSGPACK_DEFINE_MAP(x, y, z)
};

/*
 * Point whose map keys are chosen with MSGPACK_NVP and differ from the member names.
 */
struct NamedPoint
{
    int32_t x = 0; // horizontal position, key px
    int32_t y = 0; // vertical position, key py
    MSGPACK_DEFINE_MAP(MSGPACK_NVP("px", x), MSGPACK_NVP("py", y))
};

/*
 * Base record with one member.
 */
struct BaseRecord
{
    int32_t id = 0; // identifier of the record
    MSGPACK_DEFINE(id)
};

/*
 * Derived record that writes its base as the first element with MSGPACK_BASE.
 */
struct DerivedRecord : public BaseRecord
{
    std::string name;                     // name of the record
    ColorType color = ColorType::UNKNOWN; // color of the record
    MSGPACK_DEFINE(MSGPACK_BASE(BaseRecord), name, color)
};

/*
 * Record with a nested type in a vector, the adaptors of the members compose.
 */
struct PointTrack
{
    std::string label;              // label of the line
    std::vector<ArrayPoint> points; // points of the line
    MSGPACK_DEFINE(label, points)
};

/*
 * Get the bytes of a value as upper case hex text.
 */
[[nodiscard]] std::string getPackedHex(const msgpack::sbuffer &buffer);

/*
 * Print a PASS or FAIL line with the bytes and count a failure.
 */
void printCheck(const std::string &label,
                bool correct,
                const std::string &hexText,
                size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_25_msgpack_define", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // MSGPACK_DEFINE writes an array in the order of the members
    size_t mismatchCount = 0;
    ArrayPoint arrayPoint;
    arrayPoint.x = 1;
    arrayPoint.y = 2;
    msgpack::sbuffer buffer;
    msgpack::pack(buffer, arrayPoint);
    msgpack::object_handle handle = msgpack::unpack(buffer.data(), buffer.size());
    const ArrayPoint arrayBack = handle.get().as<ArrayPoint>();
    printCheck("MSGPACK_DEFINE x=1 y=2",
               getPackedHex(buffer) == "92 01 02" && arrayBack.x == 1 && arrayBack.y == 2,
               getPackedHex(buffer),
               mismatchCount);

    // an old message with fewer elements leaves the new member as it was, the array form only grows at the end
    ArrayPoint3 newerPoint;
    newerPoint.z = 99;
    handle.get().convert(newerPoint);
    printCheck("array form, old message into the new type z stays 99",
               newerPoint.x == 1 && newerPoint.y == 2 && newerPoint.z == 99,
               "z=" + std::to_string(newerPoint.z),
               mismatchCount);

    // a new message with more elements is read by the old type, which ignores the extra element
    ArrayPoint3 sentPoint;
    sentPoint.x = 3;
    sentPoint.y = 4;
    sentPoint.z = 5;
    buffer.clear();
    msgpack::pack(buffer, sentPoint);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const ArrayPoint olderPoint = handle.get().as<ArrayPoint>();
    printCheck("array form, new message into the old type drops z",
               getPackedHex(buffer) == "93 03 04 05" && olderPoint.x == 3 && olderPoint.y == 4,
               getPackedHex(buffer),
               mismatchCount);

    // MSGPACK_DEFINE_MAP writes the member names as keys
    MapPoint mapPoint;
    mapPoint.x = 1;
    mapPoint.y = 2;
    buffer.clear();
    msgpack::pack(buffer, mapPoint);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const MapPoint mapBack = handle.get().as<MapPoint>();
    printCheck("MSGPACK_DEFINE_MAP x=1 y=2",
               getPackedHex(buffer) == "82 A1 78 01 A1 79 02" && mapBack.x == 1 && mapBack.y == 2,
               getPackedHex(buffer),
               mismatchCount);

    // a map without the new key leaves the value, the keys are the contract in the map form
    MapPoint3 newerMapPoint;
    newerMapPoint.z = 99;
    handle.get().convert(newerMapPoint);
    printCheck("map form, old message into the new type z stays 99",
               newerMapPoint.x == 1 && newerMapPoint.y == 2 && newerMapPoint.z == 99,
               "z=" + std::to_string(newerMapPoint.z),
               mismatchCount);

    // MSGPACK_NVP names the key
    NamedPoint namedPoint;
    namedPoint.x = 7;
    namedPoint.y = 8;
    buffer.clear();
    msgpack::pack(buffer, namedPoint);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const NamedPoint namedBack = handle.get().as<NamedPoint>();
    printCheck("MSGPACK_NVP px=7 py=8",
               getPackedHex(buffer) == "82 A2 70 78 07 A2 70 79 08" && namedBack.x == 7
                   && namedBack.y == 8,
               getPackedHex(buffer),
               mismatchCount);

    // MSGPACK_BASE writes the base class as the first element, an enum as its integer
    DerivedRecord derived;
    derived.id = 5;
    derived.name = "ab";
    derived.color = ColorType::GREEN;
    buffer.clear();
    msgpack::pack(buffer, derived);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const DerivedRecord derivedBack = handle.get().as<DerivedRecord>();
    printCheck("MSGPACK_BASE and MSGPACK_ADD_ENUM",
               getPackedHex(buffer) == "93 91 05 A2 61 62 02" && derivedBack.id == 5
                   && derivedBack.name == "ab" && derivedBack.color == ColorType::GREEN,
               getPackedHex(buffer),
               mismatchCount);

    // MSGPACK_ADD_ENUM checks only the underlying type, so 99 becomes a color that no enumerator has
    const std::string outOfRange(1, static_cast<char>(99));
    handle = msgpack::unpack(outOfRange.data(), outOfRange.size());
    const ColorType unknownColor = handle.get().as<ColorType>();
    printCheck("MSGPACK_ADD_ENUM accepts 99",
               static_cast<uint8_t>(unknownColor) == 99,
               "63",
               mismatchCount);

    // nested types and containers compose
    PointTrack track;
    track.label = "L";
    ArrayPoint first;
    first.x = 1;
    first.y = 2;
    ArrayPoint second;
    second.x = 3;
    second.y = 4;
    track.points.push_back(first);
    track.points.push_back(second);
    buffer.clear();
    msgpack::pack(buffer, track);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const PointTrack trackBack = handle.get().as<PointTrack>();
    printCheck("nested vector of points",
               getPackedHex(buffer) == "92 A1 4C 92 92 01 02 92 03 04" && trackBack.label == "L"
                   && trackBack.points.size() == 2 && trackBack.points.at(1).y == 4,
               getPackedHex(buffer),
               mismatchCount);

    // the library writes its messages by hand
    Utils::printLine(
        "netcom writes its messages with MessageWriter and checks them with MessageReader, "
        "not with these macros");

    // every round trip must match
    if (mismatchCount != 0) {
        Utils::logWarning("Some round trips differ");
        return 1;
    }

    // report that every round trip matched
    Utils::printLine("every round trip matched");

    // example finished successfully
    return 0;
}

std::string getPackedHex(const msgpack::sbuffer &buffer)
{
    using namespace netcom;

    // expose the bytes as hex text
    return Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()), buffer.size());
}

void printCheck(const std::string &label,
                const bool correct,
                const std::string &hexText,
                size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + label + "  " + hexText);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}
